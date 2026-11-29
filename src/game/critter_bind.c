/* Module "critter" (0x80092FA4 .. 0x8009C044), part 11 (wave 1): the loading
 * chain that binds a critter file to the game: effect/sound names of the SFXX
 * and DAMG tables, move animations, node indexes, animation trees and the
 * background load of the animation file.  See critter.h.
 *
 * Verified (ledger): CritterSfxBind .. CritterAnimBind (0x800931D4 .. 0x800937E4 except the file loaders).  CritterTypeInit,
 * CritterTypesInit, CritterLoadStart and CritterLoadPoll are compared only in a private build with call-logging models
 * (docs/symbols/evidence/dc_critter/README.md, wave 1): not yet verified for the ledger. */
#include "gdl_fp.h"
#include "game/critter.h"
#include "game/anim.h"
#include "libc/gdl_libc.h"

#define I16(a) GVAR(int16_t, a)
#define U32(a) GVAR(uint32_t, a)
#define I32(a) GVAR(int32_t, a)

#define FN_EFFECT_ADD_CUSTOM 0x800711BCu /* EffectAddCustom(file, name, depth_bias, transparency) */
#define FN_FIND_TEXTURE_QUIET 0x800A6EC0u /* MBOX_FindTextureQuiet(name, 0) */
#define FN_AUDIO_FIND_SOUND  0x80044934u /* AudioFindSound(name, 0, 1) */
#define FN_WORLD_NAME_BY_ID  0x8004F5CCu /* WorldNameById(id) */
#define FN_ATREE_MATCH_CRT   0x8006DC98u /* AtreeMatch(file, name, report) */
#define FN_WORLD_ANIM_RESERVE 0x8004E7CCu /* WorldAnimFileReserve(dir, out) */
#define FN_TEXMOD_SCROLL_CRT 0x8006F17Cu /* TexmodAddScroll(file, model) */
#define FN_BG_LOAD_START_CRT 0x800A8578u /* MBOX_BGLoadModelStart(dir, model) */
#define FN_BG_LOAD_DONE_CRT  0x800A86E8u /* MBOX_BGLoadModelDone() */
#define FN_SPRINTF_CRT       0x8011BA20u /* sprintf(buf, fmt, ...) */
#define FN_ATREE_FILE_LOAD   0x8004E708u /* AtreeFileLoad(name, out, a, b) (shared model in the harness) */
#define FN_ATREE_ALLOC_CRT   0x8006DB20u /* (animation file, model): called when the stream is complete (guest code) */
#define FN_FILE_SIZE_CRT     0x800C5354u /* FileSize(dir, name) (shared model) */
#define FN_FILE_STREAM_CRT   0x800C5B18u /* FileStreamStart(dir, name, offset, chunk, dest, callback) (shared model) */
#define FN_CRT_STREAM_ADVANCE 0x80093BCCu /* CritterStreamAdvance, the stream callback */
#define STR_CRT_NO_ANIM      0x80132B08u /* "Critter %s: unable to find anim %s" */
#define STR_CRT_NO_DESC      0x80132B2Cu /* "Unable to find critter desc '%s'" */
#define STR_CRT_NO_MATCH     0x80132B50u /* "Unable to match critter. Desc=%s subtype=%d" */
#define STR_CRT_PATH_SUB     0x80132B7Cu /* "monsters/%s/%s" */
#define STR_CRT_PATH         0x80132B8Cu /* "monsters/%s" */
#define STR_CRT_ATREE_NAME   0x80132B98u /* "%s%s" */
#define STR_CRT_NO_ATREE     0x80132BA0u /* "Critter can not find atree %s" */
#define STR_CRT_CHILD_FIRST  0x80132BC0u /* "Child critter defined before parent" */
#define STR_CRT_ANIM_ROM     0x80132BE4u /* "anim.rom" */

/* 0x800931D4  Bind one SFXX entry and the entries it chains to (+0x04):
 * flash and particle entries (flags 0x0F000100) name a texture
 * (MBOX_FindTextureQuiet), the others add a custom effect from the critter's
 * animation file; an unresolved sound name (+0x20) becomes a sound id (-1
 * when empty).  An entry whose effect (+8) or sound (+0xC) is not negative is
 * kept. */
void CritterSfxBind(gaddr hdr, int32_t idx, gaddr anim_file)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr e;

    if (idx < 0)
        return;
    e = U32(hdr + CHD_SFXX_PTR) + (uint32_t)idx * 0x48u;
    if (I32(e + 8u) < 0) {
        if ((U32(e) & 0x0F000100u) == 0)
            I32(e + 8u) = (int32_t)gdl_call_i4(FN_EFFECT_ADD_CUSTOM, anim_file, e + 0x10u, (uint32_t)(int32_t)I16(e + 0x30u), (uint32_t)(int32_t)I16(e + 0x32u));
        else
            I32(e + 8u) = (int32_t)gdl_call_i4(FN_FIND_TEXTURE_QUIET, e + 0x10u, 0, 0, 0);
    }
    if (I32(e + 0xCu) < 0) {
        if ((int8_t)GVAR(uint8_t, e + 0x20u) == 0)
            I32(e + 0xCu) = -1;
        else
            I32(e + 0xCu) = (int32_t)gdl_call_i4(FN_AUDIO_FIND_SOUND, e + 0x20u, 0, 1, 0);
    }
    CritterSfxBind(hdr, I32(e + 4u), anim_file);
}

/* 0x800932AC  Bind a DAMG entry: its four SFXX references (+0x3C, +0x40,
 * +0x42, +0x3E); a kind-6 entry (+0) hides the boss level's generators. */
void CritterDamgBind(gaddr hdr, int32_t idx, gaddr anim_file)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr d;

    if (idx < 0)
        return;
    d = U32(hdr + CHD_DAMG_PTR) + (uint32_t)idx * 0x48u;
    CritterSfxBind(hdr, I16(d + 0x3Cu), anim_file);
    CritterSfxBind(hdr, I16(d + 0x40u), anim_file);
    CritterSfxBind(hdr, I16(d + 0x42u), anim_file);
    CritterSfxBind(hdr, I16(d + 0x3Eu), anim_file);
    if (I16(d) == 6)
        U32(G_CRT_GEN_HIDE) = 1;
}

/* 0x800933B0  Bind a critter type to its animation set (+0x114): its moves
 * (a ranged move kind 0x30..0x39 sets type flag 0x10000; the animation named
 * at +0x18 is looked up in the set; node index, DAMG and SFXX references),
 * its hit-zone nodes and its own SFXX references; then the table pointers
 * +0x100 (moves), +0x108 (zone definitions) and +0x104 (move groups). */
void CritterTypeBind(gaddr type)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    gaddr hdr = U32(type + 0x10Cu);
    gaddr set = U32(type + CTY_ANIM_SET);
    gaddr moves = U32(hdr + CHD_MOVE_PTR) + (uint32_t)(int32_t)I16(type + 0xEEu) * 0x80u;
    gaddr zones = U32(hdr + CHD_NODE_PTR) + (uint32_t)(int32_t)I16(type + 0xF6u) * 0x48u;

    if (set == 0)
        return;
    {
        int32_t i;
        gaddr m = moves;

        for (i = 0; i < I16(type + CTY_MOVE_COUNT); i++, m += 0x80u) {
            if (U32(m) - 0x30u < 10u)
                U32(type + CTY_FLAGS) = U32(type + CTY_FLAGS) | 0x10000u;
            if (I16(m + 0x54u) < 0) {
                if (GVAR(uint8_t, m + 0x18u) != 0) {
                    int16_t seq = (int16_t)AnimSetFindSeq(GPTR(const uint32_t, set), GPTR(const char, m + 0x18u));

                    I16(m + 0x54u) = seq;
                    if (seq < 0) {
                        gdl_call_i4(FN_DEBUG_PRINTF_CRT, STR_CRT_NO_ANIM, U32(type + CTY_FILE) + 0x10u, m + 0x18u, 0);
                        I16(m + 0x54u) = 0;
                    }
                }
                I16(m + 0x56u) = (int16_t)CritterNodeIndex(type, m + 0x28u, 0x10);
                CritterDamgBind(hdr, I16(m + 0x5Cu), U32(U32(type + CTY_FILE) + 0x20u));
                CritterDamgBind(hdr, I16(m + 0x5Eu), U32(U32(type + CTY_FILE) + 0x20u));
                CritterSfxBind(hdr, I16(m + 0x74u), U32(U32(type + CTY_FILE) + 0x20u));
                CritterSfxBind(hdr, I16(m + 0x78u), U32(U32(type + CTY_FILE) + 0x20u));
            }
        }
        for (i = 0, m = zones; i < I16(type + CTY_ZONE_COUNT); i++, m += 0x48u)
            I16(m + 0x10u) = (int16_t)CritterNodeIndex(type, m, 0x10);
    }
    CritterSfxBind(hdr, I16(type + 0xDCu), U32(U32(type + CTY_FILE) + 0x20u));
    CritterSfxBind(hdr, I16(type + 0xDEu), U32(U32(type + CTY_FILE) + 0x20u));
    U32(type + CTY_MOVES) = moves;
    U32(type + 0x108u) = zones;
    U32(type + CTY_GROUPS) = U32(hdr + CHD_PTRN_PTR) + (uint32_t)(int32_t)I16(type + 0xF2u) * 0x44u;
}

/* 0x800935B8  Bind every type of a critter header (0: the global one). */
void CritterTypesBind(gaddr hdr)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    int32_t i;

    if (hdr == 0)
        hdr = G_CRT_HEADER_ADDR;
    for (i = 0; i < (int32_t)U32(hdr + CHD_TYPE_COUNT); i++)
        CritterTypeBind(U32(hdr + CHD_TYPE_PTR) + (uint32_t)i * CTY_SIZE);
}

/* 0x80093624  Index of the node description named `name` in the header's DESC
 * table (16 characters compared), or -1 after "Unable to find critter desc". */
int32_t CritterFindDesc(gaddr hdr, gaddr name)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    int32_t i;

    if (hdr == 0)
        hdr = G_CRT_HEADER_ADDR;
    for (i = 0; i < (int32_t)U32(hdr + CHD_DESC_COUNT); i++) {
        if (gdl_strncmp(GPTR(const char, name), GPTR(const char, U32(hdr + CHD_DESC_PTR) + (uint32_t)i * 0x24u), 0x10u) == 0)
            return i;
    }
    gdl_call_i4(FN_DEBUG_PRINTF_CRT, STR_CRT_NO_DESC, name, 0, 0);
    return -1;
}

/* 0x800936C4  The type record whose description is `name` and subtype
 * `subtype` (0 and a message when none matches; no caller). */
gaddr CritterMatch(gaddr hdr, gaddr name, int32_t subtype)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    int32_t desc;
    int32_t i;

    if (hdr == 0)
        hdr = G_CRT_HEADER_ADDR;
    desc = CritterFindDesc(hdr, name);
    if (desc < 0)
        return 0;
    for (i = 0; i < (int32_t)U32(hdr + CHD_TYPE_COUNT); i++) {
        gaddr t = U32(hdr + CHD_TYPE_PTR) + (uint32_t)i * CTY_SIZE;

        if (I16(t) == desc && I16(t + 2u) == subtype)
            return t;
    }
    gdl_call_i4(FN_DEBUG_PRINTF_CRT, STR_CRT_NO_MATCH, name, (uint32_t)subtype, 0);
    return 0;
}

/* 0x80093770  Path of a critter file record: "monsters/<name>" or, for a
 * record of kind 3 (+0x18), "monsters/<name>/<world name>". */
void CritterPath(gaddr buf, gaddr rec)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    if (I16(rec + 0x18u) == 3) {
        gaddr w = gdl_call_i4(FN_WORLD_NAME_BY_ID, 3, 0, 0, 0);

        gdl_call_i4(FN_SPRINTF_CRT, buf, STR_CRT_PATH_SUB, rec, w);
    } else {
        gdl_call_i4(FN_SPRINTF_CRT, buf, STR_CRT_PATH, rec, 0);
    }
}

/* 0x800937E4  Find a type's animation tree set (+0x114): by the name
 * "<file name><type name>" in the file's animation file, or (parent index
 * +0xFA >= 0) taken from that parent type, which must have it (fatal "Child
 * critter defined before parent"); then the added animations (+0x110 list)
 * are matched and the three node indexes (+0x4C, +0x4E, +0x50) found. */
void CritterAnimBind(gaddr type)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x40);

    if (U32(type + CTY_ANIM_SET) != 0) {
        gdl_guest_frame_release();
        return;
    }
    {
        int16_t parent = I16(type + 0xFAu);

        if (parent < 0) {
            gaddr buf = frame + 0x10u;

            gdl_call_i4(FN_SPRINTF_CRT, buf, STR_CRT_ATREE_NAME, U32(type + CTY_FILE) + 0x10u, type + 4u);
            U32(type + CTY_ANIM_SET) = gdl_call_i4(FN_ATREE_MATCH_CRT, U32(U32(type + CTY_FILE) + 0x20u), buf, 0, 0);
            if (U32(type + CTY_ANIM_SET) == 0)
                gdl_call_i4(FN_DEBUG_PRINTF_CRT, STR_CRT_NO_ATREE, buf, 0, 0);
        } else {
            gaddr p = U32(U32(type + 0x10Cu) + CHD_TYPE_PTR) + (uint32_t)(int32_t)parent * CTY_SIZE;

            U32(type + CTY_ANIM_SET) = U32(p + CTY_ANIM_SET);
            if (U32(p + CTY_ANIM_SET) == 0)
                gdl_call_i4(FN_FATAL_ERROR_CRT, STR_CRT_CHILD_FIRST, 0, 0, 0);
        }
    }
    {
        gaddr a;

        for (a = U32(type + CTY_ADDA_HEAD); a != 0; a = U32(a + 0x24u))
            U32(a + 0x20u) = gdl_call_i4(FN_ATREE_MATCH_CRT, U32(U32(type + CTY_FILE) + 0x20u), a + 4u, 1, 0);
    }
    I16(type + 0x4Cu) = (int16_t)CritterNodeIndex(type, type + 0x1Cu, 0x10);
    I16(type + 0x4Eu) = (int16_t)CritterNodeIndex(type, type + 0x2Cu, 0x10);
    I16(type + 0x50u) = (int16_t)CritterNodeIndex(type, type + 0x3Cu, 0x10);
    gdl_guest_frame_release();
}

/* 0x80093914  Link one type to its header, its file record (DESC entry
 * +0xFC) and, once, load that record's animation file: without `load` the
 * file is only reserved (state 1), with it loaded at once (state 2, then 3
 * after the scroll textures); `load` also binds the animation set.  A type
 * with a subtype (+2 >= 0) is entered in the type table. */
void CritterTypeInit(gaddr hdr, gaddr type, int32_t load)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr desc;
    gaddr frame = gdl_guest_frame(0x40);

    U32(type + 0x10Cu) = hdr;
    desc = U32(hdr + CHD_DESC_PTR) + (uint32_t)(int32_t)I16(type) * 0x24u;
    U32(type + CTY_FILE) = desc;
    if (I16(desc + 0x1Au) < 0) {
        gaddr buf = frame + 0x10u;

        CritterPath(buf, desc);
        if (load == 0) {
            I16(desc + 0x1Au) = (int16_t)gdl_call_i4(FN_WORLD_ANIM_RESERVE, buf, desc + 0x20u, 0, 0);
            I16(desc + 0x1Cu) = 1;
        } else {
            I16(desc + 0x1Au) = (int16_t)gdl_call_i4(FN_ATREE_FILE_LOAD, buf, desc + 0x20u, 0, 0xFFFFFFFFu);
            I16(desc + 0x1Cu) = 2;
            if (U32(desc + 0x20u) != 0) {
                gdl_call_i4(FN_TEXMOD_SCROLL_CRT, U32(desc + 0x20u), (uint32_t)(int32_t)I16(desc + 0x1Au), 0, 0);
                I16(desc + 0x1Cu) = 3;
            }
        }
        I16(desc + 0x1Eu) = (int16_t)I32(G_CRITTER_FRAME);
    }
    if (load == 0) {
        I16(type + CTY_ANIM_SET) = 0;
        I16(type + CTY_ANIM_SET + 2u) = 0;
    } else {
        CritterAnimBind(type);
    }
    if (I16(type + 2u) >= 0)
        U32(G_CRITTER_TYPES + (uint32_t)(int32_t)I16(type + 2u) * 4u + (uint32_t)(int32_t)I16(desc + 0x18u) * 0x18u) = type;
    gdl_guest_frame_release();
}

/* 0x80093A44  CritterTypeInit for every type of a loaded header (0: the global one). */
void CritterTypesInit(gaddr hdr, int32_t load)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    int32_t i;

    gdl_guest_frame(0x28);
    if (hdr == 0)
        hdr = G_CRT_HEADER_ADDR;
    if (U32(hdr) != 0) {
        for (i = 0; i < (int32_t)U32(hdr + CHD_TYPE_COUNT); i++)
            CritterTypeInit(hdr, U32(hdr + CHD_TYPE_PTR) + (uint32_t)i * CTY_SIZE, load);
    }
    gdl_guest_frame_release();
}

/* 0x80093AD8  Start the background load of the first critter file in state 1
 * (reserved): the model is requested and the record remembered in
 * G_CRT_LOAD_REC; returns 1.  Files in state 3 are bound on the way.
 * Returns 0 when there is nothing to start. */
int32_t CritterLoadStart(gaddr hdr)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    int32_t i;
    gaddr frame = gdl_guest_frame(0x50);

    if (hdr == 0)
        hdr = G_CRT_HEADER_ADDR;
    if (U32(hdr) == 0) {
        gdl_guest_frame_release();
        return 0;
    }
    for (i = 0; i < (int32_t)U32(hdr + CHD_TYPE_COUNT); i++) {
        gaddr type = U32(hdr + CHD_TYPE_PTR) + (uint32_t)i * CTY_SIZE;
        gaddr desc = U32(type + CTY_FILE);

        if (desc != 0) {
            if (I16(desc + 0x1Cu) == 1) {
                gaddr buf = frame + 0x10u;

                CritterPath(buf, desc);
                gdl_call_i4(FN_BG_LOAD_START_CRT, buf, (uint32_t)(int32_t)I16(desc + 0x1Au), 0, 0);
                U32(G_CRT_LOAD_REC) = desc;
                U32(G_CRT_LOAD_STREAM) = 0;
                gdl_guest_frame_release();
                return 1;
            }
            if (I16(desc + 0x1Cu) == 3)
                CritterAnimBind(type);
        }
    }
    gdl_guest_frame_release();
    return 0;
}

/* 0x80093BF4  Advance the load started by CritterLoadStart (state 1: wait
 * for the model, then stream "anim.rom" in chunks of at most `limit` bytes;
 * state 2: once the stream completes, state 3 and the texture scroll).
 * Returns 1 when finished (also when nothing is streaming), else 0. */
int32_t CritterLoadPoll(int32_t limit)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gaddr rec = U32(G_CRT_LOAD_REC);
    gaddr frame = gdl_guest_frame(0x50);
    int32_t done = 1;

    if (I16(rec + 0x1Cu) == 1) {
        done = 0;
        if (gdl_call_i4(FN_BG_LOAD_DONE_CRT, 0, 0, 0, 0) != 0) {
            gaddr buf = frame + 0x18u;
            uint32_t size, chunk;
            gdl_guest_regs r = { { 0 } };

            I16(rec + 0x1Cu) = 2;
            CritterPath(buf, rec);
            size = gdl_call_i4(FN_FILE_SIZE_CRT, buf, STR_CRT_ANIM_ROM, 0, 0);
            chunk = (limit < (int32_t)size) ? (uint32_t)limit : size;
            r.a[0] = buf;
            r.a[1] = STR_CRT_ANIM_ROM;
            r.a[2] = 0;
            r.a[3] = chunk;
            r.stack[0] = U32(rec + 0x20u);
            r.stack[1] = FN_CRT_STREAM_ADVANCE;
            r.stack_words = 2;
            gdl_guest_call(FN_FILE_STREAM_CRT, &r);
            U32(G_CRT_LOAD_STREAM) = r.v0;
        }
    } else if (U32(G_CRT_LOAD_STREAM) == 0) {
        done = 1;
    } else if (U32(U32(G_CRT_LOAD_STREAM) + 0x14u) == 0) {
        done = 0;
    } else {
        U32(U32(G_CRT_LOAD_STREAM) + 0x14u) = 0xFFFFFFFFu;
        I16(rec + 0x1Cu) = 3;
        gdl_call_i4(FN_ATREE_ALLOC_CRT, U32(rec + 0x20u), (uint32_t)(int32_t)I16(rec + 0x1Au), 0, 0);
        gdl_call_i4(FN_TEXMOD_SCROLL_CRT, U32(rec + 0x20u), (uint32_t)(int32_t)I16(rec + 0x1Au), 0, 0);
        done = 1;
    }
    gdl_guest_frame_release();
    return done;
}
