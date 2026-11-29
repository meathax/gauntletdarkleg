/* MB renderer routines missing from docs/symbols/ghidra_functions.tsv (see unlisted_mb.h).  Float rules: gdl_fp.h. */
#include "gdl_fp.h"
#include "mb_core.h"
#include "mb_draw.h"
#include "unlisted_mb.h"
#include "guest_fp_ops.h"
#include "../libm/gdl_libm.h"

static float from_bits(uint32_t u) { float f; __builtin_memcpy(&f, &u, 4); return f; }

#define U32AT(base, off) (*(uint32_t *)((uint8_t *)(base) + (off)))
#define F32AT(base, off) (*(float *)((uint8_t *)(base) + (off)))

#define G_MB_FLAG_A754 0x8024A754u      /* u32: set to 1 by MBSetFlagA754 */
#define G_REENT_PTR 0x8021D2B4u         /* gaddr: the libm reentrancy block that the expf wrapper 0x80115A94 passes */
#define FN_FOG_TABLE_W 0x80106F68u      /* float W of fog table entry i (a0 = i) */
#define G_WAIT_GATE_BE4A4 0x80158CDCu   /* u32 */

/* ===== mb_core ===== */

/* 0x800A108C  Store the raw word `bits` in the depth bias field (+0xC8) of the current view. */
void MBViewSetDepthBiasBits(uint32_t bits) { U32AT(GPTR(uint8_t, GVAR(gaddr, G_MB_CUR_VIEW)), 0xC8) = bits; }

/* 0x800A109C  Store v in the W scale field (+0x10) of the current view. */
void MBViewSetWScale(float v) { F32AT(GPTR(uint8_t, GVAR(gaddr, G_MB_CUR_VIEW)), 0x10) = v; }

/* 0x800A1164  Sort callback: 1 when the float at b+0x30 is greater than the one at a+0x30, -1 when it is smaller, 0 when equal. */
int32_t MBCompareField30(const uint8_t *a, const uint8_t *b)
{
    float d = gfp_sub(F32AT(b, 0x30), F32AT(a, 0x30), 0x800A116Cu);
    if (gfp_lt(0.0f, d, 0x800A1174u)) return 1;
    return gfp_lt(d, 0.0f, 0x800A1180u) ? -1 : 0;
}

/* 0x800A2620  Replace bits 24..27 of the node flags (+4) by `bits` (the caller has shifted them into place; other bits of
 * `bits` are or-ed in as they are). */
void MBNodeSetFlagBits24(uint8_t *node, uint32_t bits) { U32AT(node, 4) = (U32AT(node, 4) & 0xF0FFFFFFu) | bits; }

/* 0x800A317C  First texture-memory allocation cursor (G_MB_TMEM word 0). */
uint32_t MBTmemCursor0(void) { return GVAR(uint32_t, G_MB_TMEM); }

/* 0x800A31A8  The counter word of G_MB_TMEM (word 8). */
uint32_t MBTmemCounter(void) { return GVAR(uint32_t, G_MB_TMEM + 0x20); }

/* 0x800A31B4  Raise the four cursors (words 0..3 of G_MB_TMEM, unsigned) to at least v. */
void MBTmemRaiseCursors(uint32_t v)
{
    uint32_t *t = GPTR(uint32_t, G_MB_TMEM);
    if (t[0] < v) t[0] = v;
    if (t[1] < v) t[1] = v;
    if (t[2] < v) t[2] = v;
    if (t[3] < v) t[3] = v;
}

/* 0x800A3204  Place `size` bytes of texture memory.  The 8 MB are four 2 MB banks; the cursors are words 0..3 of G_MB_TMEM and
 * words 5..7 are the next-bank starting cursors.  start == -1 begins at cursor 0, -2 at cursor 2, any other value is the
 * first address.  A block that ends beyond its bank moves to the start cursor of the next bank (word 5, 6, 7 for banks 1,
 * 2, 3), a block that ends beyond 8 MB fails (-1).  On success the cursors the block now lies below are raised to its end
 * and its first address is returned. */
int32_t MBTmemAllocRange(int32_t start, uint32_t size)
{
    uint32_t *t = GPTR(uint32_t, G_MB_TMEM);
    uint32_t end;

    if (start == -1) start = (int32_t)t[0];
    else if (start == -2) start = (int32_t)t[2];
    end = (uint32_t)start + size;
    if (!(0x1FFFFF < start) && 0x200000u < end) { start = (int32_t)t[5]; end = (uint32_t)start + size; }
    if (!(0x3FFFFF < start) && 0x400000u < end) { start = (int32_t)t[6]; end = (uint32_t)start + size; }
    if (!(0x5FFFFF < start) && 0x600000u < end) { start = (int32_t)t[7]; end = (uint32_t)start + size; }
    if (0x800000u < end) return -1;
    if (!(0x1FFFFF < start)) {
        t[0] = end;
    } else if (!(0x3FFFFF < start)) {
        t[1] = end;
        if (0x1FFFFFu < t[0]) t[0] = end; else t[5] = end;
    } else if (!(0x5FFFFF < start)) {
        t[2] = end;
        if (0x3FFFFFu < t[1]) t[1] = end; else t[6] = end;
        if (0x3FFFFFu < t[0]) t[0] = end;
    } else {
        t[3] = end;
        if (0x5FFFFFu < t[2]) t[2] = end; else t[7] = end;
        if (0x5FFFFFu < t[1]) t[1] = end;
        if (0x5FFFFFu < t[0]) t[0] = end;
    }
    return start;
}

/* The record of texture `idx` of a model block: 140 bytes each from block + 104; its sub-records are 32 bytes each:
 * +0x1C the entry count, +0x20 the offset of the entry array (8-byte entries) inside the block. */
static uint8_t *tex_rec(gaddr base, uint32_t idx) { return GPTR(uint8_t, base + 140u * idx + 104u); }

/* 0x800A57B4  Set the halfword at +6 of entries of sub-record `sub` of texture `id` (model << 16 | index):
 * sel >= 0 sets entry sel only (fails, 0, when sel is beyond the last entry), sel == -1 all entries, sel < -1 the first -sel
 * entries (all when there are fewer).  Returns 1. */
int32_t MBTextureEntrySetWord6(uint32_t id, int32_t sub, int32_t sel, uint16_t value)
{
    gaddr base = GVAR(gaddr, G_MB_MODEL_BASE + 4u * (id >> 16));
    uint8_t *rec = tex_rec(base, id & 0xFFFFu);
    int32_t last = (int32_t)U32AT(rec + 32 * sub, 0x1C) - 1;
    int32_t first = 0;
    int32_t n;
    gaddr entries;

    if (sel >= 0) {
        if (last < sel) return 0;
        last = sel;
        first = sel;
    } else if (sel < -1) {
        n = (int32_t)(0u - (uint32_t)sel);
        if (!(last < n)) last = (int32_t)((uint32_t)n - 1u);
    }
    entries = base + U32AT(rec + 32 * sub, 0x20);
    if (!(last < first)) {
        uint8_t *p = GPTR(uint8_t, entries + 8u * (uint32_t)first);
        do {
            *(uint16_t *)(p + 6) = value;
            first++;
            if (last < first) break;
            p += 8;
        } while (1);
    }
    return 1;
}

/* 0x800A587C  The halfword at +6 of entry `index` of sub-record `sub` of texture `id`; 0 when index is not below the entry count. */
uint32_t MBTextureEntryGetWord6(uint32_t id, int32_t sub, int32_t index)
{
    gaddr base = GVAR(gaddr, G_MB_MODEL_BASE + 4u * (id >> 16));
    uint8_t *sr = tex_rec(base, id & 0xFFFFu) + 32 * sub;

    if (!(index < (int32_t)U32AT(sr, 0x1C))) return 0;
    return *(uint16_t *)GPTR(uint8_t, base + U32AT(sr, 0x20) + 8u * (uint32_t)index + 6u);
}

/* ===== mb_assets ===== */

/* 0x800A6C1C  bsearch comparison of two texture-name records: the difference of their halfwords at +0x1E (the index), signed. */
int32_t MBTextureIdCompare(const uint8_t *a, const uint8_t *b) { return (int32_t)*(const int16_t *)(a + 0x1E) - (int32_t)*(const int16_t *)(b + 0x1E); }

/* 0x800A7B4C  Set the word 0x8024A754 to 1. */
void MBSetFlagA754(void) { GVAR(uint32_t, G_MB_FLAG_A754) = 1; }

/* 0x800A8550  FileStreamStart callback of the objects.rom read: unless the word at +0x14 is 2 the destination (+8) advances by the
 * size just read (+0xC). */
void MBBGObjectStreamCallback(uint8_t *s)
{
    if (U32AT(s, 0x14) != 2) U32AT(s, 8) = U32AT(s, 8) + U32AT(s, 0xC);
}

/* 0x800A9260  Copy the first screen words (+0, +4 and +0x14: sx, sy, w) of a transformed vertex; the loads and stores interleave as
 * in the original (the two vertices may overlap). */
float MBXformCopyScreen(uint8_t *dst, const uint8_t *src)
{
    float sx = F32AT(src, 0), w = F32AT(src, 0x14), sy;

    F32AT(dst, 0) = sx;
    sy = F32AT(src, 4);
    F32AT(dst, 0x14) = w;
    F32AT(dst, 4) = sy;
    return w; /* f0 still holds w at the return (callers use it) */
}

/* 0x800A8AB4  Empty. */
void MBNopA8AB4(void) {}

/* 0x800A8ABC  Three words of the record at +0x74 of texture `id` (model block base = the block of the model in the top halfword,
 * arithmetic shift): *out_b = base + word +0x1C, *out_a = word +8, result base + word +0xC.  The store to out_b happens
 * before word +8 is read. */
uint32_t MBTextureLevelInfo(uint32_t id, uint32_t *out_a, uint32_t *out_b)
{
    gaddr base = GVAR(gaddr, G_MB_MODEL_BASE + 4u * (uint32_t)((int32_t)id >> 16));
    uint8_t *rec = GPTR(uint8_t, base + 140u * (id & 0xFFFFu) + 0x74u);
    uint32_t w1c = U32AT(rec, 0x1C);
    uint32_t wc = U32AT(rec, 0xC);
    uint32_t w8;

    *out_b = base + w1c;
    w8 = U32AT(rec, 8);
    *out_a = w8;
    return base + wc;
}

/* The expf wrapper at 0x80115A94: expf with the reentrancy block of the executable. */
static float expf_wrapper(float x) { return gdl_expf_impl(GVAR(gaddr, G_REENT_PTR), x); }

/* 0x800A8B14  0 for x < -50, otherwise expf(x). */
float ExpFloorZero(float x)
{
    if (x < from_bits(0xC2480000u)) return 0.0f;
    return expf_wrapper(x);
}

/* 0x800A8B4C  powf(2, n * 0.25): the W step of the fog table. */
float Pow2Quarter(int32_t n)
{
    float y = (float)n * from_bits(0x3E800000u);
    return gdl_pow(from_bits(0x40000000u), y);
}

static float fog_w(int32_t i)
{
    gdl_guest_regs r = { { (uint32_t)i } };
    gdl_guest_call(FN_FOG_TABLE_W, &r);
    return gdl_bits_float(r.f0);
}

/* 0x800A8B80  Build the 64-entry exponential fog table (the Glide fog table): with k = max(density, 1e-4) * the view's W scale
 * and w(i) the W of table entry i, entry i = 255 * clamp((1 - exp(-k w(i))) / (1 - exp(-k w(63))), 0, 1), truncated. */
void MBFogTableBuildExp(uint8_t *table, float density)
{
    uint8_t *view = GPTR(uint8_t, GVAR(gaddr, G_MB_CUR_VIEW));
    float lim = from_bits(0x38D1B717u); /* 1e-4 */
    float wscale = F32AT(view, 0x10);
    float k = density;
    float e63, inv;
    int32_t i;

    if (!(lim <= density)) k = lim;
    k = k * wscale;
    e63 = ExpFloorZero(-(k * fog_w(63)));
    inv = 1.0f / (1.0f - e63);
    for (i = 0; i < 64; i++) {
        float e = ExpFloorZero(-(k * fog_w(i)));
        float f = (1.0f - e) * inv;
        if (1.0f < f) f = 1.0f;
        else if (!(0.0f <= f)) f = 0.0f;
        f = f * 255.0f;
        if (from_bits(0x4F000000u) <= f) /* 2^31: the unsigned conversion path of the original (f never reaches it) */
            table[i] = (uint8_t)(int32_t)(f - from_bits(0x4F000000u));
        else
            table[i] = (uint8_t)(int32_t)f;
    }
}

/* 0x800A9224  Empty. */
void MBNopA9224(void) {}

/* ===== mb_draw ===== */

/* 0x800B3FFC  Empty. */
void MBNopB3FFC(void) {}

/* 0x800B9430  Store three floats of a mesh vertex record (+0x1C, +0x20, +0x28) in the position cache entry whose slot is the word
 * at +0x84 (32-byte entries; the slot is read again before each store). */
void MBMeshStorePosScreen(const uint8_t *v)
{
    gaddr base = GVAR(gaddr, G_MESH_POS_CACHE);
    F32AT(GPTR(uint8_t, base + (U32AT(v, 0x84) << 5)), 0) = F32AT(v, 0x1C);
    F32AT(GPTR(uint8_t, base + (U32AT(v, 0x84) << 5)), 4) = F32AT(v, 0x20);
    F32AT(GPTR(uint8_t, base + (U32AT(v, 0x84) << 5)), 8) = F32AT(v, 0x28);
}

/* 0x800B9474  Store the float at +0 of the record in the shade cache entry (8 bytes each) whose slot is the word at +0x88. */
void MBMeshStoreShadeA(const uint8_t *v)
{
    gaddr slot = U32AT(v, 0x88);
    gaddr base = GVAR(gaddr, G_MESH_SHADE_CACHE);
    F32AT(GPTR(uint8_t, base + (slot << 3)), 0) = F32AT(v, 0);
}

/* 0x800B9490  Store the floats at +0x34 and +0x38 in the uv cache entry (8 bytes each) whose slot is the word at +0x8C
 * (read again before the second store). */
void MBMeshStoreUv(const uint8_t *v)
{
    gaddr base = GVAR(gaddr, G_MESH_UV_CACHE);
    F32AT(GPTR(uint8_t, base + (U32AT(v, 0x8C) << 3)), 0) = F32AT(v, 0x34);
    F32AT(GPTR(uint8_t, base + (U32AT(v, 0x8C) << 3)), 4) = F32AT(v, 0x38);
}

/* 0x800B94C0  Store the floats at +0x44 and +0x48 in the shade cache entry whose slot is the word at +0x88. */
void MBMeshStoreShadeB(const uint8_t *v)
{
    gaddr base = GVAR(gaddr, G_MESH_SHADE_CACHE);
    F32AT(GPTR(uint8_t, base + (U32AT(v, 0x88) << 3)), 0) = F32AT(v, 0x44);
    F32AT(GPTR(uint8_t, base + (U32AT(v, 0x88) << 3)), 4) = F32AT(v, 0x48);
}

/* ===== mb_psys ===== */

#define G_GR_CUR_GC_ 0x8025821Cu           /* gaddr: current Glide context (+0x374 FIFO write pointer, +0x37C bytes left) */
#define S_EMIT_TRIANGLE_FILE_2 0x80135D7Cu /* source file name of the FIFO room request of this copy */

/* 0x800C1508  A copy of MBEmitTriangle (0x800C131C) without the 8-byte-aligned path, which has no caller: write the 0x4C-byte type-3
 * packet (header 0x0180A8CB, then words 0, 1, 2, 5, 3, 4 of each of the three 24-byte vertices) to the Glide command
 * FIFO with word stores only, asking for room first when fewer than 0x4C bytes are left (the request names a different
 * file string).  Each vertex is read completely before its six words are written. */
void MBEmitTriangleWords(gaddr v0, gaddr v1, gaddr v2)
{
    gaddr gc = GVAR(uint32_t, G_GR_CUR_GC_);
    gaddr fifo = GVAR(uint32_t, gc + 0x374);
    int32_t room = GVAR(int32_t, gc + 0x37C) - 0x4C;
    gaddr verts[3];
    gaddr out;

    if (room < 0) {
        gdl_call_i4(FN_GR_MAKE_ROOM, 0x4C, S_EMIT_TRIANGLE_FILE_2, v2, 0);
        fifo = GVAR(uint32_t, gc + 0x374);
        room = GVAR(int32_t, gc + 0x37C) - 0x4C;
    }
    GVAR(int32_t, gc + 0x37C) = room;
    GVAR(uint32_t, fifo) = 0x0180A8CBu;
    verts[0] = v0;
    verts[1] = v1;
    verts[2] = v2;
    out = fifo + 4;
    for (int v = 0; v < 3; v++) {
        uint32_t w0 = GVAR(uint32_t, verts[v]), w1 = GVAR(uint32_t, verts[v] + 4), w2 = GVAR(uint32_t, verts[v] + 8);
        uint32_t w5 = GVAR(uint32_t, verts[v] + 20), w3 = GVAR(uint32_t, verts[v] + 12), w4 = GVAR(uint32_t, verts[v] + 16);
        GVAR(uint32_t, out) = w0;
        GVAR(uint32_t, out + 4) = w1;
        GVAR(uint32_t, out + 8) = w2;
        GVAR(uint32_t, out + 12) = w5;
        GVAR(uint32_t, out + 16) = w3;
        GVAR(uint32_t, out + 20) = w4;
        out += 24;
    }
    GVAR(uint32_t, gc + 0x374) = fifo + 0x4C;
}

/* 0x800BE4A4  Wait gate: spins for ever when the word 0x80158CDC is 0 (the loop is the self-branch `beqz v0` at 0x800BE4B8 with
 * v0 = 0, nothing can end it: a terminal spin, with v0 = 0 and a0 = 0x80160000 from the delay slot and every other register the
 * caller's); when it is 1 the word is cleared. */
void mb_psys_800be4a4_hang(void)
{
    if (GVAR(uint32_t, G_WAIT_GATE_BE4A4) == 0) {
        uint64_t r[32];
        for (uint32_t k = 0; k < 32u; ++k)
            r[k] = k ? gdl_guest_gpr_read64(k) : 0u;
        r[2] = 0;
        r[4] = (uint64_t)(int64_t)(int32_t)0x80160000u;
        gdl_guest_terminal_transfer(0x800BE4B8u, 0xFFFFFFFEu, r);
    }
    if (GVAR(uint32_t, G_WAIT_GATE_BE4A4) == 1) GVAR(uint32_t, G_WAIT_GATE_BE4A4) = 0;
}

/* 0x800BE4D8  Wait until the word at p is non-zero (it is changed by an interrupt) and return it. */
uint32_t mb_psys_800be4d8_hang(const volatile uint32_t *p)
{
    while (*p == 0) {}
    return *p;
}
