/* Module mb_assets (0x800A6474 .. 0x800A9504): the frame driver, model and
 * texture loading, light-map upload, object and texture lookup, node
 * matrices, the projection of a vertex list and the screen dump.
 *
 * Models are numbered in load order (G_MB_MODEL_COUNT).  Each has an
 * objects.rom image (G_MB_MODEL_BASE) holding a header, 0x8C-byte object
 * definitions, 0x50-byte MBTexture records and two sorted name tables, and a
 * textures.rom file with the texel data, uploaded to texture memory either
 * at load time, on first use (MBOX_FindTexture -> MBBGLoadTexture) or in
 * chunks by the background loader (MBOX_BGLoadModelStart / ...Done). */
#include <string.h>
#include <xmmintrin.h>
#include "gdl_fp.h"
#include "mb_assets.h"
#include "math/gdl_math.h"
#include "libc/gdl_libc.h"
#include "mb_tree.h" /* MBSetTileViewport, mb_tree_800adb2c/6c/80 */
#define FN_READ_CP0_COUNT 0x80010FBCu /* ReadCp0Count() */
void gdl_guest_idle(void); /* wait-for-interrupt hook: the interrupt model runs here (weak no-op in game_main.c) */

#define MODEL_BASE(m) GPTR(gaddr, G_MB_MODEL_BASE)[m]
#define OBJ_TABLE(m) GPTR(MBObjectTable, G_MB_OBJECT_TABLES)[m]
#define MODEL_INFO(m) GPTR(MBModelInfo, G_MB_MODEL_INFO)[m]
#define MODEL_INFO_ADDR(m) (G_MB_MODEL_INFO + (uint32_t)(m) * (uint32_t)sizeof(MBModelInfo))
#define MODEL_DIR_ADDR(m) (MODEL_INFO_ADDR(m) + 0x10u)
#define BG_LOAD(m) GPTR(MBBGLoad, G_MB_BG_LOAD)[m]
#define MODEL_COUNT GVAR(int32_t, G_MB_MODEL_COUNT)
#define BG_MODEL GVAR(int32_t, G_MB_BG_MODEL)
#define S32(a) GVAR(int32_t, a)
#define STREAM_STATE(s) GVAR(int32_t, (s) + FS_STATE)

/* ---- bridges to guest routines ---- */
static void status_led(uint32_t code, uint32_t mask7f) { gdl_call_i4(FN_STATUS_LED, code, mask7f, 0, 0); }
static void debug_printf(gaddr fmt, uint32_t a1, uint32_t a2, uint32_t a3) { gdl_call_i4(FN_DEBUG_PRINTF, fmt, a1, a2, a3); }
static void fatal_error(gaddr fmt, uint32_t a1, uint32_t a2, uint32_t a3) { gdl_call_i4(FN_FATAL_ERROR, fmt, a1, a2, a3); }
static gaddr heap_top(void) { return gdl_call_i4(FN_HEAP_TOP, 0, 0, 0, 0); }
static int32_t heap_free(void) { return (int32_t)gdl_call_i4(FN_HEAP_FREE, 0, 0, 0, 0); }
static void heap_alloc(int32_t bytes) { gdl_call_i4(FN_HEAP_ALLOC, (uint32_t)bytes, 0, 0, 0); }
static int32_t file_size(gaddr dir, gaddr name) { return (int32_t)gdl_call_i4(FN_FILE_SIZE, dir, name, 0, 0); }

/* ---- callee-saved register width on paths (s0-s7, fp) ----
 * The original's children save callee-saved registers with SW and restore them with LW: a register such a child saved
 * comes back as the sign extension of its low word, a register nobody saved keeps its full 64-bit value.  The lookups
 * below reach the C library's bsearch on some paths only, so they return s7 (MBTextureNameById: s0..s7) either way.
 * mb_sx collects the registers a word-saving child restored since the current function began; a function that
 * publishes its registers (DV_GPR_VOLATILE_OUT in its test) brackets its body with mb_sx_begin / mb_sx_end. */
static uint32_t mb_sx;
static uint32_t mb_sx_begin(void)
{
    uint32_t outer = mb_sx;
    mb_sx = 0;
    return outer;
}
static void mb_sx_end(uint32_t outer, uint32_t mask)
{
    for (uint32_t k = 16u; k <= 30u; ++k) {
        if (!(mask >> k & 1u))
            continue;
        uint64_t v = gdl_guest_gpr_read64(k);
        gdl_guest_gpr_out_set(k, (mb_sx >> k & 1u) ? (uint64_t)(int64_t)(int32_t)v : v);
    }
    mb_sx |= outer;
}

/* gaddr bsearch(key, base, count, size, compare) of the C library; it saves and restores s0..s7 as words */
static gaddr bsearch_guest(gaddr key, gaddr base, int32_t count, uint32_t size, gaddr compare)
{
    gdl_guest_regs r = { { key, base, (uint32_t)count, size } };
    r.stack[0] = compare;
    r.stack_words = 1;
    gdl_guest_call(FN_BSEARCH, &r);
    mb_sx |= UINT32_C(0x00FF0000);
    return r.v0;
}

/* s32 FileRead(dir, name, offset, bytes, dest) */
static int32_t file_read(gaddr dir, gaddr name, int32_t offset, int32_t bytes, gaddr dest)
{
    gdl_guest_regs r = { { dir, name, (uint32_t)offset, (uint32_t)bytes } };
    r.stack[0] = dest;
    r.stack_words = 1;
    gdl_guest_call(FN_FILE_READ, &r);
    return (int32_t)r.v0;
}

/* s32 FileLoadInto 0x800C4F8C (dir, name, limit, dest): FileRead of the whole file, fatal above limit */
static int32_t file_load(gaddr dir, gaddr name, int32_t limit, gaddr dest)
{
    return (int32_t)gdl_call_i4(FN_FILE_LOAD_INTO, dir, name, (uint32_t)limit, dest);
}

/* gaddr FileStreamStart(dir, name, offset, chunk, dest, callback) */
static gaddr file_stream_start(gaddr dir, gaddr name, int32_t offset, int32_t chunk, gaddr dest, gaddr callback)
{
    gdl_guest_regs r = { { dir, name, (uint32_t)offset, (uint32_t)chunk } };
    r.stack[0] = dest;
    r.stack[1] = callback;
    r.stack_words = 2;
    gdl_guest_call(FN_FILE_STREAM_START, &r);
    return r.v0;
}

/* s32 MBUploadTextures(textures, buffer, buffer_file_offset, count, tmem) */
static int32_t upload_textures(gaddr textures, gaddr buffer, int32_t file_offset, int32_t count, int32_t tmem)
{
    gdl_guest_regs r = { { textures, buffer, (uint32_t)file_offset, (uint32_t)count } };
    r.stack[0] = (uint32_t)tmem;
    r.stack_words = 1;
    gdl_guest_call(FN_MB_UPLOAD_TEXTURES, &r);
    return (int32_t)r.v0;
}

static int32_t texture_bytes(gaddr tex) { return MBTextureBytes(GPTR(const MBTexture, tex)); }

/* CP0 Count */
static uint32_t read_count(void) { return gdl_call_i4(FN_READ_CP0_COUNT, 0, 0, 0, 0); }

/* hardware keep-alive write of the long loaders */
static void load_keepalive(void) { gdl_hw_write8(HW_LOAD_KEEPALIVE, 0); }

/* "AAANULLOBJ" with its NUL: the original copies it as word, word, half, byte */
static void copy_null_object_name(gaddr key) { memcpy(GPTR(char, key), GPTR(const char, S_NULL_OBJECT), 11); }

/* 0x800A6474
 * Draw one frame: clear, advance the particle tick, draw every view, then the
 * queued text, and keep the frame statistics.  When drawing is aborted the
 * renderer is re-initialised and the statistics are reset. */
void MBDrawFrame(void)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    MBFrameStats *st = GPTR(MBFrameStats, G_MB_FRAME_STATS);
    uint32_t start, drawn, t0, ticks;
    float f, hz;

    /* The original's frame (0x28 bytes): the views drawn below leave addresses of their stack locals in the
     * mesh context (0x80208770), so the callees must run at the original's stack pointer. */
    gdl_guest_frame(0x28);
    start = read_count();

    GVAR(uint32_t, G_MB_FRAME_START) = start;
    GVAR(uint32_t, G_MB_FRAME_COUNT) += 1;
    gdl_call_i4(FN_GR_BUFFER_CLEAR, GVAR(uint32_t, G_MB_CLEAR_COLOR), 0, 0xFFFF, 0);
    gdl_call_i4(FN_MB_PSYS_FRAME_TICK, 0, 0, 0, 0);
    if (gdl_call_i4(FN_MB_DRAW_ALL_VIEWS, 0, 0, 0, 0) != 0) {
        gdl_call_i4(FN_MB_REINIT_AFTER_ABORT, 0, 0, 0, 0);
        st->draw_ticks = 0;
        st->frame_ticks = 1;
        GVAR(uint32_t, G_MB_FRAME_STATS) = 0; /* fps = +0.0 */
        GVAR(uint32_t, G_MB_FRAME_END) = read_count();
        gdl_guest_frame_release();
        return;
    }
    gdl_call_i4(FN_MB_FLUSH_TEXT, 0, 0, 0, 0);
    drawn = read_count() - start;
    gdl_call_i4(FN_GDBG_106D94, 5, 0, 0, 0);
    gdl_call_i4(FN_GR_CONSTANT_COLOR, 0xFFFFFFFFu, 0, 0, 0);
    t0 = read_count();
    st->stat_ticks = read_count() - t0;
    gdl_call_i4(FN_MB_FRAME_HELPER, 0, 0, 0, 0);
    st->draw_ticks = drawn;
    ticks = read_count() - GVAR(uint32_t, G_MB_FRAME_END);
    st->frame_ticks = ticks;
    /* the tick count is unsigned: converted through double (exact), then rounded once to float */
    f = (float)(double)ticks;
    hz = (float)GVAR(int32_t, G_CPU_HZ);
    st->fps = hz / (f + f);
    GVAR(uint32_t, G_MB_FRAME_END) = read_count();
    GVAR(uint32_t, G_MB_FRAMES_DRAWN) += 1;
    gdl_guest_frame_release();
}

/* 0x800A65CC
 * Copy the first word of src (after spaces, tabs and newlines) to dst in
 * upper case, up to a NUL, space, tab or newline, and terminate it.  The
 * character class is looked up with the signed character, as the original
 * does (bytes >= 0x80 index below the table). */
void MBTexNameCopyToken(char *dst, const char *src)
{
    int8_t c;

    while (*src == ' ' || *src == '\t' || *src == '\n')
        src++;
    c = (int8_t)*src;
    if (c != 0 && c != ' ' && c != '\t') {
        do {
            uint8_t u = (uint8_t)c;
            if (c == '\n')
                break;
            if (GVAR(uint8_t, G_CTYPE_1 + (int32_t)c) & 2)
                u = (uint8_t)(u - 0x20);
            src++;
            *dst++ = (char)u;
            c = (int8_t)*src;
        } while (c != 0 && c != ' ' && c != '\t');
    }
    *dst = 0;
}

/* 0x800A6678
 * Object record of an object id (model << 16 | index), 0 when the model or
 * the index does not exist.  In an indexed image the index is searched in
 * the records' index field; otherwise it is the record number. */
gaddr MBObjectRecordFind(int32_t object_id)
{
    int32_t model = object_id >> 16, index = object_id & 0xFFFF, i;

    if (!(model < MODEL_COUNT))
        return 0;
    if (MB_IMG_WORD(MODEL_BASE(model), MB_IMG_INDEXED) == 0) {
        if (index < OBJ_TABLE(model).count)
            return OBJ_TABLE(model).objects + (uint32_t)index * 0x18u;
        return 0;
    }
    for (i = 0; i < OBJ_TABLE(model).count; i++) {
        gaddr rec = OBJ_TABLE(model).objects + (uint32_t)i * 0x18u;
        if (GPTR(MBObjectRecord, rec)->index == index)
            return rec;
    }
    return 0;
}

/* 0x800A6740  Same as MBObjectRecordFind (a separate entry point of the original). */
gaddr MBObjectRecordFind2(int32_t object_id)
{
    return MBObjectRecordFind(object_id);
}

/* 0x800A675C  Float at +0x10 of an object record, 0 for an unknown object. */
float MBObjectRecordF10(int32_t object_id)
{
    gaddr rec = MBObjectRecordFind(object_id);

    if (rec == 0)
        return 0.0f;
    return GPTR(MBObjectRecord, rec)->f10;
}

/* 0x800A6788  bsearch comparison of object names: 15 characters; a null name compares as -1. */
int32_t MBObjectNameCompare(gaddr a, gaddr b)
{
    if (a == 0 || b == 0)
        return -1;
    return gdl_strncmp(GPTR(const char, a), GPTR(const char, b), 15);
}

/* Search the object tables of models first..last for a name. */
static gaddr find_object_record(gaddr key, int32_t *model, int32_t last)
{
    gaddr found = 0;

    for (; *model <= last; (*model)++) {
        found = bsearch_guest(key, OBJ_TABLE(*model).objects, OBJ_TABLE(*model).count, 0x18, 0x800A6788u);
        if (found != 0)
            break;
    }
    return found;
}

/* 0x800A67B8
 * Object id of a named object, searched in models first..last (first < 0:
 * from 0; last outside the loaded models: the last one).  An empty name
 * means "AAANULLOBJ".  When the name is not found: mode -1 returns -1, mode 1
 * prints a message, mode 2 is fatal, and in every mode but -1 the id of
 * "AAANULLOBJ" (searched in all models) is returned; failing that, fatal. */
static int32_t find_object(gaddr name, int32_t first, int32_t last, int32_t mode)
{
    gaddr key = gdl_guest_alloca(16), found;
    int32_t model = 0, index;

    if (-1 < first)
        model = first;
    if (last < 0 || !(last < MODEL_COUNT))
        last = MODEL_COUNT - 1;
    if (name == 0 || GVAR(int8_t, name) == 0)
        copy_null_object_name(key);
    else
        gdl_strncpy(GPTR(char, key), GPTR(const char, name), 16);
    found = find_object_record(key, &model, last);
    if (found == 0) {
        if (mode == -1)
            return -1;
        if (mode == 1)
            debug_printf(S_FIND_OBJECT_FAIL, key, 0, 0);
        else if (mode == 2)
            fatal_error(S_FIND_OBJECT_FAIL, key, 0, 0);
        model = 0;
        copy_null_object_name(key);
        for (; model < MODEL_COUNT; model++) {
            found = bsearch_guest(key, OBJ_TABLE(model).objects, OBJ_TABLE(model).count, 0x18, 0x800A6788u);
            if (found != 0)
                break;
        }
        if (found == 0)
            fatal_error(S_FIND_OBJECT_NULL, name, key, 0);
    }
    if (MB_IMG_WORD(MODEL_BASE(model), MB_IMG_INDEXED) == 0)
        /* record number: (found - objects) / 24, done as an exact multiply by the inverse of 3 */
        index = (int32_t)((uint32_t)(found - OBJ_TABLE(model).objects) * 0xAAAAAAABu) >> 3;
    else
        /* LH at 0x800A6A04: after the fatal "not found" message found is 0 and the original takes an address fault here */
        index = (int16_t)(gdl_guest_load8_checked(0x800A6A04u, found + 0x14u) |
                          (uint32_t)gdl_guest_load8_checked(0x800A6A04u, found + 0x15u) << 8);
    return (int32_t)(((uint32_t)index & 0xFFFFu) | ((uint32_t)model << 16));
}

int32_t MBOX_FindObject(gaddr name, int32_t first, int32_t last, int32_t mode)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    uint32_t outer = mb_sx_begin();
    int32_t id = find_object(name, first, last, mode);

    mb_sx_end(outer, UINT32_C(0x00800000));   /* s7: only bsearch saves it */
    return id;
}

/* 0x800A6A3C  Object id of a name in any model; unknown names give the "AAANULLOBJ" id. */
int32_t MBOX_FindObjectQuiet(gaddr name)
{
    return MBOX_FindObject(name, -1, -1, 0);
}

/* 0x800A6A60
 * Object id of a name; when the lookup gives id 0, the first object whose
 * name contains the given text (in model order) instead, or 0. */
int32_t MBOX_FindObjectSubstring(gaddr name)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    int32_t id = MBOX_FindObject(name, -1, -1, 0), model, i;

    if (id != 0)
        return id;
    for (model = 0; model < MODEL_COUNT; model++) {
        for (i = 0; i < OBJ_TABLE(model).count; i++) {
            if (gdl_strstr(GPTR(const char, OBJ_TABLE(model).objects + (uint32_t)i * 0x18u), GPTR(const char, name))) {
                int32_t index = i;
                if (MB_IMG_WORD(MODEL_BASE(model), MB_IMG_INDEXED) != 0)
                    index = GPTR(MBObjectRecord, OBJ_TABLE(model).objects + (uint32_t)i * 0x18u)->index;
                return (int32_t)(((uint32_t)index & 0xFFFFu) | ((uint32_t)model << 16));
            }
        }
    }
    return 0;
}

/* 0x800A6B80  Give a node the object of a name (message when unknown). */
void MBSetObjectByName(gaddr node, gaddr name)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    MBSetObject(GPTR(MBNode, node), MBOX_FindObject(name, -1, -1, 1));
}

/* 0x800A6BC0  New object node for a named object (message when unknown). */
gaddr MBNewObjectNodeByName(gaddr name, gaddr matrix, gaddr parent, uint32_t flags)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    return MBNewObjectNode(MBOX_FindObject(name, -1, -1, 1), matrix, parent, flags);
}

/* 0x800A6C2C  Texture name record of a texture id (bsearch on the index field), 0 when unknown. */
static gaddr texture_name_by_id(int32_t texture_id)
{
    int32_t model = texture_id >> 16;
    gaddr key;

    if (!(model < MODEL_COUNT))
        return 0;
    key = gdl_guest_alloca(0x24);
    GPTR(MBTextureName, key)->index = (int16_t)texture_id;
    return bsearch_guest(key, MODEL_INFO(model).textures, MODEL_INFO(model).count, 0x24, FN_TEXTURE_ID_COMPARE);
}

gaddr MBTextureNameById(int32_t texture_id)
{
    uint32_t outer = mb_sx_begin();
    gaddr rec = texture_name_by_id(texture_id);

    mb_sx_end(outer, UINT32_C(0x00FF0000));   /* s0..s7: saved only by the bsearch, which a bad id skips */
    return rec;
}

/* 0x800A6CA0  As MBTextureNameById, with the "???" record for an unknown id. */
gaddr MBTextureNameByIdOrUnknown(int32_t texture_id)
{
    gaddr rec = MBTextureNameById(texture_id);

    return rec != 0 ? rec : S_UNKNOWN_TEXTURE;
}

/* 0x800A6CCC  bsearch comparison of texture names: 30 characters. */
int32_t MBTextureNameCompare(const char *a, const char *b)
{
    return gdl_strncmp(a, b, 30);
}

/* 0x800A6CE8
 * Texture id of a name (first word, upper case), searched in models
 * first..last as MBOX_FindObject.  The name record is stored at *out when out
 * is not null.  Unknown names: mode -1 returns -1 (out untouched); mode 1
 * prints, mode 2 is fatal, and those modes and the others store 0 and return
 * 0.  A model whose textures are deferred gets this texture uploaded now,
 * except in mode 3. */
static int32_t find_texture(gaddr name, gaddr out, int32_t first, int32_t last, int32_t mode)
{
    gaddr key = gdl_guest_alloca(0x28), found = 0;
    int32_t model, id;

    MBTexNameCopyToken(GPTR(char, key), GPTR(const char, name));
    if (!(-1 < first))
        first = 0;
    if (last < 0 || !(last < MODEL_COUNT))
        last = MODEL_COUNT - 1;
    for (model = first; model <= last; model++) {
        found = bsearch_guest(key, MODEL_INFO(model).textures, MODEL_INFO(model).count, 0x24, 0x800A6CCCu);
        if (found != 0)
            break;
    }
    if (found == 0) {
        if (mode == -1)
            return -1;
        if (mode == 1)
            debug_printf(S_FIND_TEXTURE_FAIL, key, 0, 0);
        else if (mode == 2)
            fatal_error(S_FIND_TEXTURE_FAIL, key, 0, 0);
        if (out != 0)
            GVAR(gaddr, out) = 0;
        return 0;
    }
    id = (int32_t)(((uint32_t)GPTR(MBTextureName, found)->index & 0xFFFFu) | ((uint32_t)model << 16));
    if (mode != 3 && MODEL_INFO(model).deferred != 0)
    {
        MBBGLoadTexture(model, GPTR(MBTextureName, found)->index, 1, 0);
        mb_sx |= UINT32_C(0x40FF0000);   /* it saves and restores s0..s7 and fp as words */
    }
    if (out != 0)
        GVAR(gaddr, out) = found;
    return id;
}

int32_t MBOX_FindTexture(gaddr name, gaddr out, int32_t first, int32_t last, int32_t mode)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    uint32_t outer = mb_sx_begin();
    int32_t id = find_texture(name, out, first, last, mode);

    mb_sx_end(outer, UINT32_C(0x40800000));   /* s7: bsearch and MBBGLoadTexture save it; fp: MBBGLoadTexture */
    return id;
}

/* 0x800A6E94  MBOX_FindTexture over all models with the given mode. */
int32_t MBOX_FindTextureMode(gaddr name, gaddr out, int32_t mode)
{
    return MBOX_FindTexture(name, out, 0, MODEL_COUNT - 1, mode);
}

/* 0x800A6EC0  MBOX_FindTexture over all models, silent. */
int32_t MBOX_FindTextureQuiet(gaddr name, gaddr out)
{
    return MBOX_FindTexture(name, out, 0, MODEL_COUNT - 1, 0);
}

/* 0x800A6EEC  Forget every model: renderer reset, texture memory and work heap reset. */
void MBModelsReset(void)
{
    gdl_call_i4(FN_MB_CORE_63AC, 0, 0, 0, 0);
    MODEL_COUNT = 0;
    BG_MODEL = -1;
    MBTmemReset();
    mb_tree_800adb80();
    gdl_call_i4(FN_HEAP_RESET, 0, 0, 0, 0);
    gdl_call_i4(FN_MB_DRAW_BB600, 0, 0, 0, 0);
}

/* 0x800A6F38  Return to the models kept by MBModelsSave. */
void MBModelsRestore(void)
{
    MBTmemRestore();
    gdl_call_i4(FN_HEAP_RESTORE, 0, 0, 0, 0);
    mb_tree_800adb2c();
    MODEL_COUNT = S32(G_MB_SAVED_MODEL_COUNT);
}

/* 0x800A6F74  Remember the models loaded so far (texture memory, heap, count). */
void MBModelsSave(void)
{
    MBTmemSave();
    gdl_call_i4(FN_HEAP_SAVE, 0, 0, 0, 0);
    mb_tree_800adb6c();
    S32(G_MB_SAVED_MODEL_COUNT) = MODEL_COUNT;
}

/* 0x800A6FB0
 * Reserve the next model number and heap room for the objects.rom image of a
 * directory (fatal beyond 256 models or without room).  The image itself is
 * loaded later. */
int32_t MBOX_AllocModel(gaddr dir)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    int32_t model = MODEL_COUNT, size;
    gaddr base;

    MODEL_COUNT = model + 1;
    if (!(model < MB_MAX_MODELS))
        fatal_error(S_ALLOC_MODEL_MAX, (uint32_t)model, 0, 0);
    base = heap_top();
    size = file_size(dir, S_OBJECTS_ROM);
    if (heap_free() < size)
        fatal_error(S_NO_MEM_MODEL, dir, 0, 0);
    heap_alloc(size);
    MODEL_BASE(model) = base;
    S32(G_MB_MODEL_SIZE + 4u * (uint32_t)model) = size;
    return model;
}

/* 0x800A707C
 * Set up the lookup tables of a loaded image: object records, texture name
 * records, and (unless the image says they are numbered) the texture
 * numbers of the name records. */
void MBModelFixup(int32_t model)
{
    gaddr base = MODEL_BASE(model);
    MBObjectTable *ot = &OBJ_TABLE(model);
    MBModelInfo *info = &MODEL_INFO(model);
    int32_t i;

    ot->objects = base + (uint32_t)MB_IMG_WORD(base, MB_IMG_OBJ_RECORDS);
    ot->count = MB_IMG_WORD(base, MB_IMG_INDEXED);
    if (MB_IMG_WORD(base, MB_IMG_INDEXED) == 0)
        ot->count = MB_IMG_WORD(base, MB_IMG_OBJECTS);
    info->textures = base + (uint32_t)MB_IMG_WORD(base, MB_IMG_TEX_NAME_OFS);
    if (((uint32_t)MB_IMG_WORD(base, MB_IMG_FORMAT) & 0xFFFF0000u) != 0xF00B0000u) {
        for (i = 0; i < MB_IMG_WORD(base, MB_IMG_TEXTURES); i++) {
            GPTR(MBTextureName, info->textures)[i].b1d = 0;
            GPTR(MBTextureName, info->textures)[i].index = (int16_t)i;
        }
        MB_IMG_WORD(base, MB_IMG_TEX_NAMES) = MB_IMG_WORD(base, MB_IMG_TEXTURES);
    }
    info->count = MB_IMG_WORD(base, MB_IMG_TEX_NAMES);
}

/* 0x800A7168
 * Load the model of a directory: its objects.rom image (into the model's
 * reserved room, or, for model < 0, a new model at the top of the heap of at
 * most image_limit bytes), its tables, and its textures.  For a reserved
 * model all textures are uploaded; for a new one, textures <= 0 uploads them
 * (texture memory argument textures - 1) and loads the light maps, and
 * textures > 0 reads that many bytes of textures.rom (deferred != 0: upload
 * on first use; otherwise the whole file and all records now).  The status
 * display shows the progress. */
int32_t MBOX_LoadModel(gaddr dir, int32_t image_limit, int32_t textures, int32_t deferred, int32_t model)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    int32_t is_new = 0, got;
    gaddr base;

    status_led(0xF8, 1);
    if (model < 0) {
        is_new = -model;
        model = MODEL_COUNT;
    }
    if (!(model < MB_MAX_MODELS))
        fatal_error(S_LOAD_MODEL_MAX, (uint32_t)model, 0, 0);
    gdl_strcpy(GPTR(char, MODEL_DIR_ADDR(model)), GPTR(const char, dir));
    base = is_new ? heap_top() : MODEL_BASE(model);
    got = file_load(dir, S_OBJECTS_ROM, image_limit, base);
    MODEL_BASE(model) = base;
    GPTR(gaddr, G_MB_MODEL_TEXTURES)[model] = MB_IMG_TEX_ARRAY(base);
    status_led(0xF0, 1);
    if (is_new) {
        heap_alloc(image_limit != 0 ? image_limit : got);
        S32(G_MB_MODEL_SIZE + 4u * (uint32_t)model) = image_limit;
        if (image_limit == 0)
            S32(G_MB_MODEL_SIZE + 4u * (uint32_t)model) = got;
    }
    MBModelFixup(model);
    MODEL_INFO(model).deferred = 0;
    status_led(0xC8, 1);
    MODEL_INFO(model).tex_file_size = file_size(dir, S_TEXTURES_ROM);
    if (!is_new) {
        MBLoadTextures(dir, base, S32(G_MB_MODEL_TMEM + 4u * (uint32_t)model));
    } else if (textures <= 0) {
        S32(G_MB_MODEL_TMEM + 4u * (uint32_t)model) = MBLoadTextures(dir, base, textures - 1);
        status_led(0x9C, 1);
        MBLoadLightMaps(model);
        MODEL_COUNT += 1;
    } else {
        gaddr buffer = heap_top();
        int32_t count = deferred;
        if (deferred != 0) {
            got = file_read(dir, S_TEXTURES_ROM, 0, textures, buffer);
            MODEL_INFO(model).deferred = 1;
        } else {
            got = file_load(dir, S_TEXTURES_ROM, heap_free(), buffer);
            count = MB_IMG_WORD(base, MB_IMG_TEXTURES);
        }
        load_keepalive();
        if (got != 0) {
            int32_t tmem = is_new ? -1 : S32(G_MB_MODEL_TMEM + 4u * (uint32_t)model);
            int32_t r = upload_textures(MB_IMG_TEX_ARRAY(base), buffer, 0, count, tmem);
            S32(G_MB_MODEL_TMEM + 4u * (uint32_t)model) = r;
        }
        MODEL_COUNT += 1;
    }
    status_led(0xCC, 1);
    return model;
}

/* 0x800A74C4  Load a directory as a new model with all its textures. */
int32_t MBOX_LoadModelNew(gaddr dir)
{
    return MBOX_LoadModel(dir, 0, 0, 0, -1);
}

/* 0x800A74F0  Load a directory as a new model, reading `textures` bytes of textures.rom. */
int32_t MBOX_LoadModelDeferred(gaddr dir, int32_t textures, int32_t deferred)
{
    return MBOX_LoadModel(dir, 0, textures, deferred, -1);
}

/* 0x800A7520
 * Read and upload `count` textures of a model starting at `first` (first < 0:
 * 0) into the buffer (0: the top of the heap).  The byte count read is that
 * of the model's first `count` textures, not of the ones from `first` on
 * (as in the original). */
void MBBGLoadTexture(int32_t model, int32_t first, int32_t count, gaddr buffer)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    gaddr base, texs, tex;
    int32_t bytes = 0, i;

    status_led(0xF8, 1);
    base = MODEL_BASE(model);
    if (!(-1 < first))
        first = 0;
    if (buffer == 0)
        buffer = heap_top();
    texs = MB_IMG_TEX_ARRAY(base);
    for (i = 0; i < count; i++)
        bytes += texture_bytes(texs + (uint32_t)i * 0x50u);
    tex = texs + (uint32_t)first * 0x50u;
    file_read(MODEL_DIR_ADDR(model), S_TEXTURES_ROM, (int32_t)GPTR(MBTexture, tex)->data_offset, bytes, buffer);
    upload_textures(tex, buffer, (int32_t)GPTR(MBTexture, tex)->data_offset, count,
                    S32(G_MB_MODEL_TMEM + 4u * (uint32_t)model));
    status_led(0xCC, 1);
}

/* 0x800A768C
 * Upload every texture of an image from textures.rom: the file is read in
 * pieces of at most the free heap (in 512-byte units) starting at the
 * 512-byte boundary below a texture, as many following textures as fit go
 * with it.  tmem is the texture-memory argument of the first piece and
 * advances by each piece's size unless it is -1 or -2.  Returns the result
 * of the first upload. */
int32_t MBLoadTextures(gaddr dir, gaddr image, int32_t tmem)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr buffer = heap_top(), texs;
    int32_t avail = heap_free() & ~0x1FF, result = 0, n, i = 0;

    texs = MB_IMG_TEX_ARRAY(image);
    n = MB_IMG_WORD(image, MB_IMG_TEXTURES);
    while (i < n) {
        gaddr tex = texs + (uint32_t)i * 0x50u;
        int32_t offset = (int32_t)(GPTR(MBTexture, tex)->data_offset & ~0x1FFu), span, j, r;
        load_keepalive();
        file_read(dir, S_TEXTURES_ROM, offset, avail, buffer);
        span = texture_bytes(tex);
        span = (int32_t)GPTR(MBTexture, tex)->data_offset - offset + span;
        for (j = i + 1; j < n; j++) {
            gaddr t = texs + (uint32_t)j * 0x50u;
            int32_t b = texture_bytes(t), end = (int32_t)GPTR(MBTexture, t)->data_offset - offset;
            if (end < 0)
                break;
            end += b;
            if (!(end < avail))
                break;
            if (span < end)
                span = end;
        }
        load_keepalive();
        r = upload_textures(tex, buffer, offset, j - i, tmem);
        if (!((uint32_t)(tmem + 2) < 2u))
            tmem += span;
        if (i == 0)
            result = r;
        i = j;
    }
    return result;
}

/* 0x800A784C  Number of models; the object-table and model-info array addresses where asked. */
int32_t MBModelTables(gaddr *objects_out, gaddr *info_out)
{
    if (objects_out != 0)
        *objects_out = G_MB_OBJECT_TABLES;
    if (info_out != 0)
        *info_out = G_MB_MODEL_INFO;
    return MODEL_COUNT;
}

/* 0x800A7878  File offset just past the last texture of a model: where its light maps begin. */
int32_t MBLightMapFileStart(int32_t model)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr base = MODEL_BASE(model), last;
    int32_t bytes;

    last = MB_IMG_TEX_ARRAY(base) + (uint32_t)MB_IMG_WORD(base, MB_IMG_TEXTURES) * 0x50u - 0x50u;
    bytes = texture_bytes(last);
    return (int32_t)GPTR(MBTexture, last)->data_offset + bytes;
}

/* 0x800A78F8  Background model number plus one, 0 when none is loading. */
int32_t MBBGModelPlusOne(void)
{
    int32_t bg = BG_MODEL;

    if (!(bg >= 0))
        return 0;
    return bg + 1;
}

/* 0x800A7918
 * Stream callback of the background texture and light-map reads: after each
 * chunk, advance the destination; the last chunk is shortened to the limit
 * G_MB_LOAD_LIMIT and a chunk starting at it stops the stream. */
void BGLoadTexture(gaddr s)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    int32_t done, chunk, limit;

    if (!(BG_MODEL >= 0))
        fatal_error(S_BGLT_NO_MODEL, (uint32_t)BG_MODEL, 0, 0);
    if (S32(G_MB_LOAD_MAX) < S32(s + FS_DONE_BYTES))
        fatal_error(S_BGLT_OVERRUN, (uint32_t)S32(s + FS_DONE_BYTES), (uint32_t)S32(G_MB_LOAD_MAX), 0);
    if (STREAM_STATE(s) == 2)
        return;
    done = S32(s + FS_DONE_BYTES);
    chunk = S32(s + FS_CHUNK);
    limit = S32(G_MB_LOAD_LIMIT);
    if (!(limit < done + chunk)) {
        S32(s + FS_DEST) += chunk;
    } else if (done < limit) {
        S32(s + FS_DEST) += chunk;
        S32(s + FS_CHUNK) = limit - done;
    } else {
        STREAM_STATE(s) = 1;
    }
}

/* 0x800A79D8
 * Bytes of one vertex of a type-7 strip by its format code (bits 2..4 of the
 * strip command); other codes show 0xF8 on the status display and give 0. */
int32_t MBType7VertexBytes(int32_t code)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    switch (code) {
    case 0x00: return 24;
    case 0x04: case 0x08: return 20;
    case 0x0C: return 16;
    case 0x10: return 12;
    case 0x14: case 0x18: return 8;
    case 0x1C: case 0xA0: return 4;
    default:
        gdl_call_i4(FN_STATUS_LED_BYTE, 0xF8, 0, 0, 0);
        return 0;
    }
}

/* 0x800A7AB0
 * Texture record of a light map from its tLOD and textureMode words: LOD
 * range, format, size (halved per aspect step along the shorter side) and
 * data address.  Returns the aspect step count (tLOD bits 21..22). */
int32_t MBLightMapDescriptor(MBTexture *tex, uint32_t data, uint32_t tlod, uint32_t texture_mode)
{
    int32_t aspect;

    tex->small_lod = (uint8_t)((tlod & 0x3F) >> 2);
    tex->large_lod = (uint8_t)((tlod & 0xFC0) >> 8);
    tex->data = data;
    *(uint16_t *)((uint8_t *)tex + 0x18) = 0;
    tex->flags = 0;
    tex->format = (uint8_t)((texture_mode & 0xF00) >> 8);
    /* the MIPS shift uses the low five bits of the count */
    tex->width = (uint16_t)(1u << ((8u - tex->small_lod) & 31u));
    tex->height = (uint16_t)(1u << ((8u - tex->small_lod) & 31u));
    aspect = (int32_t)((tlod >> 21) & 3);
    if (tlod & 0x100000)
        tex->height = (uint16_t)(tex->height >> aspect);
    else
        tex->width = (uint16_t)(tex->width >> aspect);
    tex->tmem_addr = 0;
    return aspect;
}

/* 0x800A7B5C
 * Upload the light map of one strip (strip words: +0 offset in textures.rom,
 * +4 textureMode, +8 tLOD) from the staging buffer and replace the offset
 * word by the texture base address.  The same offset as the previous call
 * reuses its result.  Returns the bytes uploaded, 0 for a reuse, or minus
 * the size when the light map is not inside the buffer. */
int32_t MBLightMapUploadOne(gaddr strip, int32_t model)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    /* The texture record is a local of the original's frame (sp+0x18) of which only some fields are set;
     * it is kept at the same place, so that the fields not set hold what the original's hold. */
    gaddr frame = gdl_guest_frame(0x80), tex = frame + 0x18;
    uint32_t offset = GVAR(uint32_t, strip), start;
    MBTexture *t = GPTR(MBTexture, tex);
    int32_t aspect, bytes, base, r;

    if (offset == GVAR(uint32_t, G_MB_LM_LAST_OFFSET)) {
        GVAR(int32_t, strip) = S32(G_MB_LM_LAST_RESULT);
        gdl_guest_frame_release();
        return 0;
    }
    aspect = MBLightMapDescriptor(t, offset, GVAR(uint32_t, strip + 8), GVAR(uint32_t, strip + 4));
    bytes = (int32_t)(MBMipRangeUnits(t->small_lod, t->large_lod, aspect, t->format) << 3);
    start = GVAR(uint32_t, G_MB_LM_FILE_START);
    if (offset < start || start + GVAR(uint32_t, G_MB_LOAD_LIMIT) < offset + (uint32_t)bytes) {
        gdl_guest_frame_release();
        return -bytes;
    }
    GVAR(uint32_t, G_MB_LM_LAST_OFFSET) = offset;
    S32(G_MB_LM_BYTES) += bytes;
    r = upload_textures(tex, GVAR(gaddr, G_MB_LOAD_BUFFER), (int32_t)start, 1, -2);
    GVAR(uint32_t, strip + 8) &= 0x0073FFFFu;
    base = (r + (int32_t)0xFFC00000) >> 3;
    if (t->format < 8)
        base -= (int32_t)GPTR(uint32_t, G_MB_TEX_MIP_OFFSET)[t->large_lod * 4 + aspect] / 2;
    else
        base -= (int32_t)GPTR(uint32_t, G_MB_TEX_MIP_OFFSET)[t->large_lod * 4 + aspect];
    S32(G_MB_LM_LAST_RESULT) = base;
    GVAR(int32_t, strip) = base;
    gdl_guest_frame_release();
    return bytes;
}

/* 0x800A7CE0
 * Walk the type-7 (light-mapped) strips of every object of the background
 * model and upload the light maps found in the staging buffer; a strip done
 * gets bit 31 of its tLOD word.  G_MB_LM_PENDING ends as the lowest offset
 * still missing (-1: none). */
void MBLightMapWalkStrips(void)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr base = MODEL_BASE(BG_MODEL), objdef;
    int32_t k, j;

    S32(G_MB_LM_PENDING) = -1;
    for (k = 0, objdef = base + MB_IMG_OBJDEFS; k < MB_IMG_WORD(base, MB_IMG_OBJECTS); k++, objdef += MB_OBJDEF_SIZE) {
        for (j = 0; j < (int32_t)GPTR(MBObjectDef, objdef)->lod_count; j++) {
            MBLod *lod = &GPTR(MBObjectDef, objdef)->lod[j];
            gaddr p;
            uint8_t c;
            if (!(lod->flags & MB_LOD_MESH_PATH) || lod->normal_offset_or_mesh_type != 7)
                continue;
            p = gdl_guest(lod) + lod->tri_offset;
            c = GVAR(uint8_t, p);
            if (c == 0xE0)
                continue;
            do {
                uint32_t code = c;
                gaddr strip = p + 0xC;
                load_keepalive();
                if ((uint32_t)((c & 0xE0) - 0x20) < 0x61u) {
                    p += 0x14;
                    code = c & 0x1C;
                    if (!(GVAR(uint32_t, strip + 8) & 0x80000000u)) {
                        int32_t offset = S32(strip);
                        if (MBLightMapUploadOne(strip, BG_MODEL) >= 0)
                            GVAR(uint32_t, strip + 8) |= 0x80000000u;
                        else if (S32(G_MB_LM_PENDING) < 0 || offset < S32(G_MB_LM_PENDING))
                            S32(G_MB_LM_PENDING) = offset;
                    }
                }
                p += (uint32_t)MBType7VertexBytes((int32_t)code);
                c = GVAR(uint8_t, p);
            } while (c != 0xE0);
        }
    }
}

/* 0x800A7ED4
 * One step of the light-map load of the background model: when the
 * previous chunk has arrived, upload what it holds; when nothing is missing,
 * unlock the heap and return 1; otherwise start reading the next chunk of
 * textures.rom (at most 0x2000 bytes per read) from the 512-byte boundary
 * below the light-map area (first chunk) or below the lowest missing light
 * map, and return 0.  Returns 1 when
 * no background model is loading, 0 while a read is in progress. */
int32_t MBLoadLightMapsStep(void)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    MBBGLoad *st;
    int32_t start;

    if (!(BG_MODEL >= 0))
        return 1;
    st = &BG_LOAD(BG_MODEL);
    if (st->lightmap_stream != 0) {
        if (STREAM_STATE(st->lightmap_stream) != 2)
            return 0;
        MBLightMapWalkStrips();
        STREAM_STATE(st->lightmap_stream) = -1;
    }
    if (!(S32(G_MB_LM_PENDING) >= 0)) {
        gdl_call_i4(FN_HEAP_UNLOCK, 0, 0, 0, 0);
        return 1;
    }
    /* the first chunk starts where the light maps begin, the next ones at the lowest missing offset */
    if (!(S32(G_MB_LM_FILE_START) >= 0))
        start = MBLightMapFileStart(BG_MODEL);
    else
        start = S32(G_MB_LM_PENDING);
    S32(G_MB_LM_FILE_START) = start & ~0x1FF;
    {
        int32_t bg = BG_MODEL, max = S32(G_MB_LOAD_MAX), chunk;
        gaddr buffer = GVAR(gaddr, G_MB_LOAD_BUFFER);
        S32(G_MB_LOAD_LIMIT) = max;
        chunk = max < 0x2001 ? max : 0x2000;
        st->lightmap_stream = file_stream_start(MODEL_DIR_ADDR(bg), S_TEXTURES_ROM, S32(G_MB_LM_FILE_START), chunk,
                                                buffer, FN_BG_LOAD_TEXTURE_CB);
    }
    return 0;
}

/* 0x800A8010
 * Prepare the light-map load of the background model: staging buffer of
 * 0x20200 bytes at the top of the heap (fatal without room), heap locked. */
int32_t MBLoadLightMapsStart(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    int32_t avail;

    if (!(BG_MODEL >= 0))
        return 0;
    S32(G_MB_LM_FILE_START) = -1;
    S32(G_MB_LM_LAST_OFFSET) = -1;
    S32(G_MB_LM_PENDING) = 0;
    S32(G_MB_LM_BYTES) = 0;
    S32(G_MB_LM_42BC) = 0;
    GVAR(gaddr, G_MB_LOAD_BUFFER) = heap_top();
    avail = heap_free();
    if (!(0x201FF < avail))
        fatal_error(S_NO_MEM_LIGHTMAPS, (uint32_t)avail, 0x20200, 0);
    S32(G_MB_LOAD_MAX) = 0x20200;
    S32(G_MB_LOAD_LIMIT) = 0x20200;
    gdl_call_i4(FN_HEAP_LOCK, 0, 0, 0, 0);
    BG_LOAD(BG_MODEL).lightmap_stream = 0;
    return 1;
}

/* 0x800A80E8  Load the light maps of a model synchronously (fatal after 7.5 s). */
void MBLoadLightMaps(int32_t model)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    uint32_t start = read_count(), limit;

    BG_MODEL = model;
    MBLoadLightMapsStart();
    limit = (uint32_t)S32(G_CPU_HZ) * 15u;
    while (MBLoadLightMapsStep() == 0) {
        if (limit < (read_count() - start) * 2u)
            fatal_error(S_LIGHTMAP_TIMEOUT, 0, 0, 0);
        load_keepalive();
    }
    BG_MODEL = -1;
}

/* 0x800A8198
 * One step of the background texture load: when the previous chunk has
 * arrived, upload its textures; when all are done, unlock the heap and
 * return 1; otherwise start reading the next chunk (from the 512-byte
 * boundary below the next texture, as many textures as fit in the staging
 * buffer) and return 0. */
int32_t BGLoadTextureDone(void)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    int32_t bg = BG_MODEL, n, i, j, span, size, chunk, tmem;
    MBBGLoad *st;
    gaddr base, texs;

    if (!(bg >= 0))
        return 1;
    st = &BG_LOAD(bg);
    base = MODEL_BASE(bg);
    texs = MB_IMG_TEX_ARRAY(base);
    n = MB_IMG_WORD(base, MB_IMG_TEXTURES);
    if (st->texture_stream != 0) {
        if (STREAM_STATE(st->texture_stream) != 2)
            return 0;
        upload_textures(texs + (uint32_t)S32(G_MB_BGT_NEXT) * 0x50u, GVAR(gaddr, G_MB_LOAD_BUFFER), S32(G_MB_BGT_FILE_OFFSET),
                        S32(G_MB_BGT_COUNT), S32(G_MB_BGT_TMEM));
        S32(G_MB_BGT_NEXT) += S32(G_MB_BGT_COUNT);
        STREAM_STATE(st->texture_stream) = -1;
    }
    i = S32(G_MB_BGT_NEXT);
    if (!(i < n)) {
        gdl_call_i4(FN_HEAP_UNLOCK, 0, 0, 0, 0);
        return 1;
    }
    S32(G_MB_BGT_FILE_OFFSET) = (int32_t)(GPTR(MBTexture, texs + (uint32_t)i * 0x50u)->data_offset & ~0x1FFu);
    span = texture_bytes(texs + (uint32_t)i * 0x50u);
    i = S32(G_MB_BGT_NEXT);
    span = (int32_t)GPTR(MBTexture, texs + (uint32_t)i * 0x50u)->data_offset - S32(G_MB_BGT_FILE_OFFSET) + span;
    for (j = i + 1; j < n; j++) {
        gaddr t = texs + (uint32_t)j * 0x50u;
        int32_t b = texture_bytes(t), end = (int32_t)GPTR(MBTexture, t)->data_offset - S32(G_MB_BGT_FILE_OFFSET);
        if (end < 0)
            break;
        end += b;
        if (!(end < S32(G_MB_LOAD_MAX)))
            break;
        if (span < end)
            span = end;
    }
    S32(G_MB_LOAD_LIMIT) = span;
    if (S32(G_MB_LOAD_MAX) < span)
        fatal_error(S_BGLTD_MAX, (uint32_t)span, (uint32_t)S32(G_MB_LOAD_MAX), 0);
    size = S32(G_MB_LOAD_LIMIT);
    tmem = S32(G_MB_BGT_TMEM);
    chunk = size < 0x2001 ? size : 0x2000;
    i = S32(G_MB_BGT_NEXT);
    S32(G_MB_BGT_COUNT) = j - i;
    if (!(tmem < 0))
        S32(G_MB_BGT_TMEM) = tmem + size;
    if (S32(G_MB_LOAD_DEBUG) > 0) {
        gdl_guest_regs r = { { S_BGLTD_LOADING, (uint32_t)S32(G_MB_BGT_FILE_OFFSET),
                               (uint32_t)(S32(G_MB_BGT_FILE_OFFSET) + size), (uint32_t)i } };
        r.stack[0] = (uint32_t)j;
        r.stack_words = 1;
        gdl_guest_call(FN_DEBUG_PRINTF, &r);
    }
    st->texture_stream = file_stream_start(MODEL_DIR_ADDR(bg), S_TEXTURES_ROM, S32(G_MB_BGT_FILE_OFFSET), chunk,
                                           GVAR(gaddr, G_MB_LOAD_BUFFER), FN_BG_LOAD_TEXTURE_CB);
    return 0;
}

/* 0x800A8480
 * Prepare the background texture load: start at texture 0 with the given
 * texture-memory argument, mark the model's textures as not deferred and
 * not uploaded, staging buffer of 0x30200 bytes (fatal without room), heap
 * locked.  Returns 0 when no background model is loading. */
int32_t MBBGLoadTexturesStart(int32_t tmem)
{
    int32_t bg = BG_MODEL, avail;

    if (bg < 0)
        return 0;
    S32(G_MB_BGT_NEXT) = 0;
    S32(G_MB_BGT_TMEM) = tmem;
    BG_LOAD(bg).texture_stream = 0;
    MODEL_INFO(bg).deferred = 0;
    S32(G_MB_MODEL_TMEM + 4u * (uint32_t)bg) = -1;
    GVAR(gaddr, G_MB_LOAD_BUFFER) = heap_top();
    avail = heap_free();
    if (!(0x301FF < avail))
        fatal_error(S_NO_MEM_TEXTURES, (uint32_t)avail, 0, 0);
    S32(G_MB_LOAD_MAX) = 0x30200;
    S32(G_MB_LOAD_LIMIT) = 0x30200;
    gdl_call_i4(FN_HEAP_LOCK, 0, 0, 0, 0);
    return 1;
}

/* 0x800A8578
 * Start loading a directory in the background as model `model` (< 0: a new
 * model with heap room for its image).  Only one background load at a time. */
int32_t MBOX_BGLoadModelStart(gaddr dir, int32_t model)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    MBBGLoad *st;

    if (BG_MODEL >= 0)
        fatal_error(S_BG_START_BUSY, (uint32_t)BG_MODEL, 0, 0);
    if (model < 0) {
        int32_t size;
        gaddr base;
        model = MODEL_COUNT;
        MODEL_COUNT = model + 1;
        if (!(model < MB_MAX_MODELS))
            fatal_error(S_BG_START_MAX, (uint32_t)model, 0, 0);
        base = heap_top();
        size = file_size(dir, S_OBJECTS_ROM);
        if (heap_free() < size)
            fatal_error(S_NO_MEM_MODEL, dir, 0, 0);
        heap_alloc(size);
        MODEL_BASE(model) = base;
        S32(G_MB_MODEL_SIZE + 4u * (uint32_t)model) = size;
    }
    st = &BG_LOAD(model);
    BG_MODEL = model;
    st->object_stream = 0;
    st->texture_stream = 0;
    st->lightmap_stream = 0;
    st->state = 0;
    st->done = 0;
    st->start_count = read_count();
    gdl_strcpy(GPTR(char, MODEL_DIR_ADDR(model)), GPTR(const char, dir));
    MODEL_INFO(model).tex_file_size = file_size(dir, S_TEXTURES_ROM);
    BG_MODEL = model;
    return model;
}

/* 0x800A86E8
 * Advance the background load by one state: 0 start the objects.rom read,
 * 1 wait for it and set up the tables, 2 prepare the textures, 3 load them
 * chunk by chunk, 4 prepare the light maps, 5 load them, 6 finished.
 * Returns 1 when finished or idle, else 0.  A state that lasts longer than
 * 7.5 s is fatal. */
int32_t MBOX_BGLoadModelDone(void)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    int32_t bg = BG_MODEL;
    MBBGLoad *st;

    if (!(bg >= 0))
        return 1;
    st = &BG_LOAD(bg);
    if ((uint32_t)S32(G_CPU_HZ) * 15u < (read_count() - st->start_count) * 2u)
        fatal_error(S_BG_DONE_TIMEOUT, st->state, 0, 0);
    switch (st->state) {
    case 0: {
        int32_t size = S32(G_MB_MODEL_SIZE + 4u * (uint32_t)bg);
        st->object_stream = file_stream_start(MODEL_DIR_ADDR(bg), S_OBJECTS_ROM, 0, size < 0x2001 ? size : 0x2000,
                                              MODEL_BASE(bg), FN_BG_STREAM_OBJECTS_CB);
        st->state = 1;
        break;
    }
    case 1:
        if (STREAM_STATE(st->object_stream) == 0)
            break;
        STREAM_STATE(st->object_stream) = -1;
        GPTR(gaddr, G_MB_MODEL_TEXTURES)[bg] = MB_IMG_TEX_ARRAY(MODEL_BASE(bg));
        MBModelFixup(bg);
        st->object_stream = 0;
        st->state = 2;
        st->start_count = read_count();
        break;
    case 2:
        st->state = MBBGLoadTexturesStart(-1) != 0 ? 3 : 4;
        break;
    case 3:
        if (BGLoadTextureDone() == 0)
            break;
        st->texture_stream = 0;
        st->state = 4;
        st->start_count = read_count();
        break;
    case 4:
        st->state = MBLoadLightMapsStart() != 0 ? 5 : 6;
        break;
    case 5:
        if (MBLoadLightMapsStep() == 0)
            break;
        st->lightmap_stream = 0;
        st->state = 6;
        st->start_count = read_count();
        break;
    case 6:
        BG_MODEL = -1;
        st->done = 1;
        return 1;
    default:
        break;
    }
    return 0;
}

/* 0x800A8928
 * Bring a matrix into the local space of a node: from the root down, apply
 * the inverse of each node's matrix (only the translation for nodes with
 * flag 4). */
void MBMatrixToNodeSpace(float *matrix, gaddr node)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    MBNode *n;

    if (node == 0)
        return;
    n = GPTR(MBNode, node);
    MBMatrixToNodeSpace(matrix, n->parent);
    if (!(n->flags & 4)) {
        float inv[12];
        MatInverseRigid(n->matrix, inv);
        MatConcat3x4(inv, matrix, matrix);
    } else {
        matrix[9] = matrix[9] - n->matrix[9];
        matrix[10] = matrix[10] - n->matrix[10];
        matrix[11] = matrix[11] - n->matrix[11];
    }
}

/* 0x800A89C4
 * World matrix of a node: its own matrix plus an optional offset, then each
 * ancestor's matrix (only the translation for nodes with flag 4).  Returns
 * 1 when the node and all its ancestors have flag 4 (translation only). */
int32_t MBNodeWorldMatrix(gaddr node, float *out, const float *offset)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    MBNode *n = GPTR(MBNode, node);
    int32_t translation_only;
    gaddr p;

    MatCopy3x4(n->matrix, out);
    if (offset != 0) {
        out[9] = out[9] + offset[0];
        out[10] = out[10] + offset[1];
        out[11] = out[11] + offset[2];
    }
    translation_only = (n->flags >> 2) & 1;
    for (p = n->parent; p != 0; p = GPTR(MBNode, p)->parent) {
        MBNode *a = GPTR(MBNode, p);
        if (!(a->flags & 4)) {
            MatConcat3x4(a->matrix, out, out);
            translation_only = 0;
        } else {
            float x = a->matrix[9] + out[9], y = out[10], z;
            out[9] = x;
            y = a->matrix[10] + y;
            z = out[11];
            out[10] = y;
            z = a->matrix[11] + z;
            out[11] = z;
        }
    }
    return translation_only;
}

/* 0x800A8CCC
 * Read a w x h region of the screen at (x, y) into the top of the heap (16
 * bits per pixel) and return its address; 0 with a message when the heap
 * has no room. */
gaddr MBScreenGrab(int32_t x, int32_t y, int32_t w, int32_t h)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gdl_guest_regs r;
    gaddr buffer;

    gdl_call_i4(FN_GSST_102418, 0, 0, 0, 0);
    if (heap_free() < (w * h) << 1) {
        int32_t avail = heap_free();
        debug_printf(S_NO_MEM_SCREEN, (uint32_t)avail, (uint32_t)((S32(G_SCREEN_H) * S32(G_SCREEN_W)) << 1), 0);
        return 0;
    }
    buffer = heap_top();
    r = (gdl_guest_regs){ { 0, (uint32_t)x, (uint32_t)y, (uint32_t)w } };
    r.stack[0] = (uint32_t)h;
    r.stack[1] = (uint32_t)(S32(G_SCREEN_W) << 1);
    r.stack[2] = buffer;
    r.stack_words = 3;
    gdl_guest_call(FN_LFB_READ_REGION, &r);
    return buffer;
}

/* 0x800A8DAC  The whole screen (MBScreenGrab). */
gaddr MBScreenGrabFull(void)
{
    return MBScreenGrab(0, 0, S32(G_SCREEN_W), S32(G_SCREEN_H));
}

/* 0x800A8DDC
 * Ask the file system (request 0x102) to prepare a file of `bytes` bytes and
 * wait for the answer; 0x3005 when no request block is free. */
int32_t MBScreenDumpPrepareFile(gaddr file, int32_t bytes)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr ioq = gdl_call_i4(FN_QIO_GETIOQ, 0, 0, 0, 0), arg;
    int32_t r;

    if (ioq == 0)
        return 0x3005;
    arg = gdl_guest_alloca(0x38);
    gdl_call_i4(FN_OS_MEMSET, arg, 0, 0x34, 0);
    GVAR(uint32_t, arg) = 0x40;
    GVAR(int32_t, arg + 0x24) = bytes;
    GVAR(uint32_t, ioq + 0xC) = gdl_call_i4(FN_LIBC_119028, file, 0, 0, 0);
    r = (int32_t)gdl_call_i4(FN_QIO_E922C, ioq, 0x102, arg, 0);
    if (r == 0) {
        /* the original reads the answer word after each pass of the interrupt model, also the first time */
        do
            gdl_guest_idle();
        while ((r = GVAR(volatile int32_t, ioq + 0x14)) == 0);
    }
    gdl_call_i4(FN_QIO_FREEIOQ, ioq, 0, 0, 0);
    return r;
}

/* Request a buffer swap and wait for the vertical-blank handler to do it. */
static void wait_swap(void)
{
    GVAR(volatile int32_t, G_SWAP_REQUEST) = GVAR(volatile int32_t, G_SWAP_DONE) + 1;
    while (GVAR(volatile int32_t, G_SWAP_REQUEST) != GVAR(volatile int32_t, G_SWAP_DONE))
        gdl_guest_idle();
}

/* 0x800A8E80
 * Write screen/screendumpNN.rom: the scene drawn as 2 x 2 tiles (2 x 3 at a
 * 256-line screen; one tile when `single`), each read back in strips of a
 * quarter of the screen, then a message.  Returns index + 1 on success,
 * index otherwise. */
int32_t MBScreenDump(int32_t index, int32_t single)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    int32_t tiles_x = 2, tiles_y = 2, ok, rows, strip_h, stride, tx, ty;
    gaddr view = GVAR(gaddr, G_MB_CUR_VIEW), name = gdl_guest_alloca(0x68), msg = gdl_guest_alloca(0x50), fp;

    if (S32(G_SCREEN_H) == 0x100)
        tiles_y = 3;
    if (single != 0) {
        tiles_x = 1;
        tiles_y = 1;
    }
    gdl_call_i4(FN_SPRINTF, name, S_SCREENDUMP_NAME, (uint32_t)index, 0);
    fp = gdl_call_i4(FN_FOPEN, name, S_MODE_WPLUS, 0, 0);
    if (fp == 0) {
        debug_printf(S_CANNOT_OPEN, name, 0, 0);
        return index;
    }
    if ((uint8_t)MBScreenDumpPrepareFile(fp, S32(G_SCREEN_W) * S32(G_SCREEN_H) * (tiles_x << 1) * tiles_y) != 0) {
        gdl_call_i4(FN_FCLOSE, fp, 0, 0, 0);
        debug_printf(S_ERROR_OPENING, name, 0, 0);
        return index;
    }
    gdl_call_i4(FN_MB_SCREENDUMP_E5AC, 0, 0, 0, 0);
    ok = 1;
    rows = S32(G_SCREEN_H) / 4;
    strip_h = S32(G_SCREEN_H) / rows;
    stride = (S32(G_SCREEN_W) * strip_h) << 1;
    for (ty = 0; ty < tiles_y && ok; ty++) {
        for (tx = 0; tx < tiles_x && ok; tx++) {
            int32_t s, y;
            MBSetTileViewport(tiles_x, tiles_y, tx, ty);
            MBDrawFrame();
            gdl_call_i4(FN_MB_SCREENDUMP_E5AC, 0, 0, 0, 0);
            wait_swap();
            for (s = 0, y = 0; s < rows; s++, y += strip_h) {
                gaddr buf = MBScreenGrab(0, y, S32(G_SCREEN_W), 4);
                int32_t r;
                if (buf == 0) {
                    ok = 0;
                    break;
                }
                r = (int32_t)gdl_call_i4(FN_FWRITE, buf, 1, (uint32_t)stride, fp);
                if (r < 0) {
                    gdl_call_i4(FN_QIO_ERRMSG, (uint32_t)-r, msg, 0x50, 0);
                    debug_printf(msg, 0, 0, 0);
                }
            }
        }
    }
    MBViewComputeProjection(GPTR(MBView, view)->hfov, GPTR(MBView, view)->vfov);
    MBDrawFrame();
    wait_swap();
    gdl_call_i4(FN_FCLOSE, fp, 0, 0, 0);
    gdl_call_i4(FN_MESSAGE_SCREEN, 1, 6, ok ? S_SCREENDUMP_OK : S_SCREENDUMP_FAILED, (uint32_t)index);
    MBDrawFrame();
    wait_swap();
    gdl_call_i4(FN_TIME_DELAY, 0x78, 0, 0, 0);
    return index + ok;
}

/* 0x800A922C
 * Copy the screen position, w and view-space position of a transformed
 * vertex.  The original leaves the w value in f0, and the caller
 * (MBXformVertsProject) uses it as the vertex's 1/z factor: it is returned. */
float MBXformCopyVertexClip(MBXformVert *dst, const MBXformVert *src)
{
    const uint32_t *s = (const uint32_t *)src;
    uint32_t *d = (uint32_t *)dst, x = s[0], w = s[5], y;

    d[0] = x;
    y = s[1];
    d[5] = w;
    d[1] = y;
    d[6] = s[6];
    d[7] = s[7];
    d[8] = s[8];
    return gdl_bits_float(w);
}

/* Precise FP events of MBXformVertsProject: every FP instruction of the original is reported at its PC with its
 * Invalid / Divide-by-zero / Overflow causes (gdl_guest_fp_instruction; a zero cause clears FCR31.Cause), so a case in
 * which the original traps is compared up to the trapping instruction instead of being skipped.  As the verifier's
 * interpreter (and the R5000 without the Unimplemented-Operation path) counts it: a NaN operand is Invalid; the
 * multiply-add rounds the product and then adds (two host operations, one event). */
static uint32_t xp_causes(unsigned mxcsr_flags, int nan_operand)
{
    return ((mxcsr_flags & 0x01u) || nan_operand ? GDL_FP_INVALID : 0u) | ((mxcsr_flags & 0x04u) ? GDL_FP_DIVZERO : 0u) |
           ((mxcsr_flags & 0x08u) ? GDL_FP_OVERFLOW : 0u);
}
/* out of line: the host flags then belong to this one operation */
__attribute__((noinline)) static float xp_h_add(float a, float b) { return a + b; }
__attribute__((noinline)) static float xp_h_sub(float a, float b) { return a - b; }
__attribute__((noinline)) static float xp_h_mul(float a, float b) { return a * b; }
__attribute__((noinline)) static float xp_h_div(float a, float b) { return a / b; }
static float xp_run(float (*op)(float, float), float a, float b, unsigned *flags)
{
    const unsigned before = _mm_getcsr();
    float v;

    _mm_setcsr(before & ~0x3Fu);
    v = op(a, b);
    *flags |= _mm_getcsr() & 0x3Fu;
    _mm_setcsr(before);
    return v;
}
static float xp_bin(float (*op)(float, float), float a, float b, uint32_t pc)
{
    unsigned flags = 0;
    float v = xp_run(op, a, b, &flags);

    gdl_guest_fp_instruction(xp_causes(flags, a != a || b != b), pc);
    return v;
}
static float xp_add(float a, float b, uint32_t pc) { return xp_bin(xp_h_add, a, b, pc); }
static float xp_sub(float a, float b, uint32_t pc) { return xp_bin(xp_h_sub, a, b, pc); }
static float xp_mul(float a, float b, uint32_t pc) { return xp_bin(xp_h_mul, a, b, pc); }
static float xp_div(float a, float b, uint32_t pc) { return xp_bin(xp_h_div, a, b, pc); }
/* MADD.S: a * b rounded, plus c */
static float xp_madd(float a, float b, float c, uint32_t pc)
{
    unsigned flags = 0;
    float p = xp_run(xp_h_mul, a, b, &flags), v = xp_run(xp_h_add, p, c, &flags);

    gdl_guest_fp_instruction(xp_causes(flags, a != a || b != b || c != c), pc);
    return v;
}
/* C.EQ.S */
static int xp_eq(float a, float b, uint32_t pc)
{
    gdl_guest_fp_instruction(xp_causes(0u, a != a || b != b), pc);
    return a == b;
}

/* 0x800A927C
 * Transform and project a list of vertices (list words: +0 source array of
 * 0x18-byte vertices x, y, z, s, t, link; +4 count) into G_MB_XFORM_VERTS
 * with a 3x4 matrix and the current view.  A vertex whose link half-word is
 * nonzero copies the vertex `link` places further on (0x7FFF: skipped).  The
 * view-space position is kept when G_MB_CLIP_FLAGS is nonzero; the screen
 * position is snapped to 1/16 pixel by adding and removing 2^20. */
void MBXformVertsProject(gaddr list, const float *matrix)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    const MBView *v = GPTR(const MBView, GVAR(gaddr, G_MB_CUR_VIEW));
    const float m0 = matrix[0], m1 = matrix[1], m2 = matrix[2], m3 = matrix[3], m4 = matrix[4], m5 = matrix[5];
    const float m6 = matrix[6], m7 = matrix[7], m8 = matrix[8], m9 = matrix[9], m10 = matrix[10], m11 = matrix[11];
    const float xscale = v->xscale, yscale = v->yscale, xcenter = v->xcenter, ycenter = v->ycenter, wscale = v->wscale;
    const float snap = 1048576.0f;
    uint32_t keep = GVAR(uint32_t, G_MB_CLIP_FLAGS);
    int32_t n = GVAR(int32_t, list + 4);
    gaddr src = GVAR(gaddr, list), dst = GVAR(gaddr, G_MB_XFORM_VERTS);

    for (; n > 0; n--, src += 0x18, dst += 0x28) {
        const float *s = GPTR(const float, src);
        MBXformVert *d = GPTR(MBXformVert, dst);
        int16_t link = *(const int16_t *)(s + 5);
        float w;
        if (link != 0) {
            const MBXformVert *from;
            if (link == 0x7FFF)
                continue;
            from = GPTR(const MBXformVert, dst + (uint32_t)(int32_t)link * 0x28u);
            if (keep != 0)
                w = MBXformCopyVertexClip(d, from);
            else {
                /* code_800a9260: sx, w and sy only */
                const uint32_t *fs = (const uint32_t *)from;
                uint32_t *dd = (uint32_t *)d, x = fs[0], ww = fs[5], y;
                dd[0] = x;
                y = fs[1];
                dd[5] = ww;
                dd[1] = y;
                w = gdl_bits_float(ww);
            }
        } else {
            float t, u, z, x, y, sx, sy;
            /* the original's instruction order (each at its PC) */
            t = xp_mul(m5, s[1], 0x800A93B8u);
            t = xp_madd(m2, s[0], t, 0x800A93C8u);
            t = xp_madd(m8, s[2], t, 0x800A93CCu);
            z = xp_add(t, m11, 0x800A93D0u);
            if (xp_eq(z, 0.0f, 0x800A93D8u))
                w = 65535.0f;
            else
                w = xp_div(1.0f, z, 0x800A93F0u);
            t = xp_mul(m3, s[1], 0x800A9408u);
            t = xp_madd(m0, s[0], t, 0x800A9418u);
            t = xp_madd(m6, s[2], t, 0x800A9420u);
            u = xp_mul(m4, s[1], 0x800A9424u);
            x = xp_add(t, m9, 0x800A9428u);
            u = xp_madd(m1, s[0], u, 0x800A9430u);
            u = xp_madd(m7, s[2], u, 0x800A9434u);
            y = xp_add(u, m10, 0x800A943Cu);
            if (keep != 0) {
                d->x = x;
                d->y = y;
                d->z = z;
            }
            sx = xp_mul(x, w, 0x800A944Cu);
            sx = xp_madd(sx, xscale, xcenter, 0x800A9450u); /* x * w * xscale + xcenter */
            sy = xp_mul(y, w, 0x800A9454u);
            sx = xp_add(sx, snap, 0x800A9458u);
            sy = xp_madd(sy, yscale, ycenter, 0x800A945Cu); /* y * w * yscale + ycenter */
            sy = xp_add(sy, snap, 0x800A9460u);
            sx = xp_sub(sx, snap, 0x800A9464u);
            w = xp_mul(w, wscale, 0x800A9468u);
            sy = xp_sub(sy, snap, 0x800A946Cu);
            d->w = w;
            d->sx = sx;
            d->sy = sy;
        }
        d->s_over_z = xp_mul(s[3], w, 0x800A9480u);
        d->t_over_z = xp_mul(s[4], w, 0x800A948Cu);
    }
}
