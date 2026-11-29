/* MB renderer, mesh drawing: the stream walkers of the mesh path.  Each walker runs the items of one mesh
 * stream until its end item: it reads a command, starts a strip, changes the texture, or builds one vertex
 * from the per-vertex routines (mb_draw_mesh.c, mb_draw_shade.c) and sends it.  The float streams
 * (types 2, 3, 5, 7, 0xC, 0xD, 0xF) have four-byte commands whose flags choose between new and reused
 * position, shade and texture coordinates; the indexed streams (types 9, 0xA, 0xB, 0xE) have 16-bit words.
 * The walkers with "Clip" in the name keep the vertices in view space and hand each strip to the clipper. */
#include "gdl_fp.h"
#include "mb_draw.h"

#define U8(a) GVAR(uint8_t, (a))
#define U16(a) GVAR(uint16_t, (a))
#define U32(a) GVAR(uint32_t, (a))

/* ---- routines the walkers call that are not in this file ---- */
#define clip_emit MBMeshClipEmit
#define clip_emit_uv MBMeshClipEmitUv
#define clip_finish MBMeshClipFinish
#define clip_finish_uv MBMeshClipFinishUv
#define tex_change MBMeshTexChange
#define tex_change_indexed MBMeshTexChangeIndexed
#define tex_change2 MBMeshTexChange2
#define tex_change2_indexed MBMeshTexChange2Indexed

/* The shade callback of the mesh type (ctx +0xB4 or +0xB8): one of this file's family, or any guest routine. */
static void call_shade(MBMeshCtx *c, gaddr fn)
{
    switch (fn) {
    case 0x800B8408u: MBMeshShadeByteCmd(c); break;
    case 0x800B8464u: MBMeshShadeConst(c); break;
    case 0x800B8484u: MBMeshShadeByteAux(c); break;
    case 0x800B84F4u: MBMeshShadeTypeE(c); break;
    case 0x800B8694u: MBMeshShadeType10(c); break;
    case 0x800B86B0u: MBMeshShadeLit(c); break;
    case 0x800B8728u: MBMeshShadeTypeF(c); break;
    case 0x800B8C20u: MBMeshShadeReuseE(c); break;
    case 0x800B8C88u: MBMeshShadeTypeEKeep(c); break;
    case 0x800B8CB4u: MBMeshShadeNextSlot(c); break;
    default: gdl_call_i4(fn, gdl_guest(c), 0, 0, 0); break;
    }
}

/* ---- the command of the float streams ---- */

/* Read the four-byte command at the cursor: flags, uv slot, shade slot, position slot.  Returns the class
 * (flags & 0xE0): 0 vertex, 0x20/0x40/0x60/0x80 strip start with a vertex, 0xA0 texture, 0xC0 two textures,
 * 0xE0 end. */
static uint32_t float_command(MBMeshCtx *c)
{
    gaddr cmd = c->cmd;

    c->item = U8(cmd);
    c->uv_slot = U8(cmd + 1);
    c->shade_slot = U8(cmd + 2);
    c->cmd = cmd + 4;
    c->pos_slot = U8(cmd + 3);
    return c->item & 0xE0u;
}

/* Vertex flags of a float command that are valid: multiples of four up to 0x1C. */
static int float_flags_ok(uint32_t flags) { return flags < 0x1Du && (flags & 3) == 0; }

/* 0x800B60A4
 * Float stream, no clipping, with a shade callback (types 2, 3, 5, 0xC, 0xF). */
void MBMeshRunInline(MBMeshCtx *c)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    do {
        switch (float_command(c)) {
        case 0x20:
        case 0x40:
            c->mode_e4 = 2;
            /* fall through */
        case 0x60:
        case 0x80:
            MBMeshStripHeader(c);
            c->item = c->item & 0x1C;
            break;
        case 0xC0:
            tex_change2(c);
            continue;
        case 0xA0:
            tex_change(c);
            continue;
        case 0xE0:
            c->done = 1;
            continue;
        default: /* 0 */
            break;
        }
        {
            uint32_t flags = c->item;

            if (!float_flags_ok(flags)) {
                MBDrawStatusCode(STATUS_LED_FATAL, 0);
                continue;
            }
            if (flags & 0x10)
                MBMeshReusePosition(c);
            else
                MBMeshXformVertex(c);
            if (flags & 8)
                MBMeshReuseShade(c);
            else
                call_shade(c, c->shade_fn);
            if (flags & 4)
                MBMeshReuseUv(c);
            else
                MBMeshNewUvFloat(c);
            MBMeshEmitVertex(c);
        }
    } while (c->done == 0);
}

/* 0x800B6318
 * The same with clipping: the strip start makes the clip flags first (MBMeshStripFlags for 0x20/0x40), vertices
 * go to the clipper. */
void MBMeshRunInlineClip(MBMeshCtx *c)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    do {
        switch (float_command(c)) {
        case 0x20:
        case 0x40:
            MBMeshStripFlags(c);
            /* fall through */
        case 0x60:
        case 0x80:
            MBMeshStripBegin(c);
            c->item = c->item & 0x1C;
            break;
        case 0xC0:
            tex_change2(c);
            continue;
        case 0xA0:
            tex_change(c);
            continue;
        case 0xE0:
            c->done = 1;
            continue;
        default: /* 0 */
            break;
        }
        {
            uint32_t flags = c->item;

            if (!float_flags_ok(flags)) {
                MBDrawStatusCode(STATUS_LED_FATAL, 0);
                continue;
            }
            if (flags & 0x10)
                MBMeshReusePositionClip(c);
            else
                MBMeshXformVertexClip(c);
            if (flags & 8)
                MBMeshReuseShade(c);
            else
                call_shade(c, c->shade_fn);
            if (flags & 4)
                MBMeshReuseUv(c);
            else
                MBMeshNewUvFloat(c);
            clip_emit(c);
            clip_finish(c);
        }
    } while (c->done == 0);
}

/* 0x800B6998
 * Float stream with two texture coordinate sets (type 7), no clipping: the second set is two s16 of the
 * command stream, kept in the shade slot; the first are two s16 as well. */
void MBMeshRunInlineUv(MBMeshCtx *c)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    do {
        switch (float_command(c)) {
        case 0x20:
        case 0x40:
            c->mode_e4 = 2;
            /* fall through */
        case 0x60:
        case 0x80:
            MBMeshStripHeaderUv(c);
            c->item = c->item & 0x1C;
            break;
        case 0xC0:
            tex_change2(c);
            continue;
        case 0xA0:
            tex_change(c);
            continue;
        case 0xE0:
            c->done = 1;
            continue;
        default: /* 0 */
            break;
        }
        {
            uint32_t flags = c->item;

            if (!float_flags_ok(flags)) {
                MBDrawStatusCode(STATUS_LED_FATAL, 0);
                continue;
            }
            if (flags & 0x10)
                MBMeshReusePosition(c);
            else
                MBMeshXformVertex(c);
            if (flags & 8)
                MBMeshReuseUv2Shade(c);
            else
                MBMeshNewUv2S16(c);
            if (flags & 4)
                MBMeshReuseUv(c);
            else
                MBMeshNewUvS16(c);
            MBMeshEmitVertexUv(c);
        }
    } while (c->done == 0);
}

/* 0x800B6BFC
 * The same with clipping. */
void MBMeshRunInlineUvClip(MBMeshCtx *c)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    do {
        switch (float_command(c)) {
        case 0x20:
        case 0x40:
            MBMeshStripFlags(c);
            /* fall through */
        case 0x60:
        case 0x80:
            MBMeshStripHeaderUvClip(c);
            c->item = c->item & 0x1C;
            break;
        case 0xC0:
            tex_change2(c);
            continue;
        case 0xA0:
            tex_change(c);
            continue;
        case 0xE0:
            c->done = 1;
            continue;
        default: /* 0 */
            break;
        }
        {
            uint32_t flags = c->item;

            if (!float_flags_ok(flags)) {
                MBDrawStatusCode(STATUS_LED_FATAL, 0);
                continue;
            }
            if (flags & 0x10)
                MBMeshReusePositionClip(c);
            else
                MBMeshXformVertexClip(c);
            if (flags & 8)
                MBMeshReuseUv2Shade(c);
            else
                MBMeshNewUv2S16(c);
            if (flags & 4)
                MBMeshReuseUv(c);
            else
                MBMeshNewUvS16(c);
            clip_emit_uv(c);
            clip_finish_uv(c);
        }
    } while (c->done == 0);
}

/* 0x800B7504
 * Float stream with texture coordinates only (type 0xD), no clipping: the shade bit of the flags is ignored. */
void MBMeshRunTypeD(MBMeshCtx *c)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    do {
        switch (float_command(c)) {
        case 0x20:
        case 0x40:
            c->mode_e4 = 2;
            /* fall through */
        case 0x60:
        case 0x80:
            MBMeshStripHeader(c);
            c->item = c->item & 0x1C;
            break;
        case 0xC0:
            tex_change2(c);
            continue;
        case 0xA0:
            tex_change(c);
            continue;
        case 0xE0:
            c->done = 1;
            continue;
        default: /* 0 */
            break;
        }
        {
            uint32_t flags = c->item;

            if (!float_flags_ok(flags)) {
                MBDrawStatusCode(STATUS_LED_FATAL, 0);
                continue;
            }
            if (flags & 0x10)
                MBMeshReusePosition(c);
            else
                MBMeshXformVertex(c);
            if (flags & 4)
                MBMeshReuseUv2(c);
            else
                MBMeshNewUvFloat2(c);
            MBMeshEmitVertexUv(c);
        }
    } while (c->done == 0);
}

/* 0x800B76E0
 * The same with clipping. */
void MBMeshRunTypeDClip(MBMeshCtx *c)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    do {
        switch (float_command(c)) {
        case 0x20:
        case 0x40:
            MBMeshStripFlags(c);
            /* fall through */
        case 0x60:
        case 0x80:
            MBMeshStripBegin(c);
            c->item = c->item & 0x1C;
            break;
        case 0xC0:
            tex_change2(c);
            continue;
        case 0xA0:
            tex_change(c);
            continue;
        case 0xE0:
            c->done = 1;
            continue;
        default: /* 0 */
            break;
        }
        {
            uint32_t flags = c->item;

            if (!float_flags_ok(flags)) {
                MBDrawStatusCode(STATUS_LED_FATAL, 0);
                continue;
            }
            if (flags & 0x10)
                MBMeshReusePositionClip(c);
            else
                MBMeshXformVertexClip(c);
            if (flags & 4)
                MBMeshReuseUv2(c);
            else
                MBMeshNewUvFloat2(c);
            clip_emit_uv(c);
            clip_finish_uv(c);
        }
    } while (c->done == 0);
}

/* ---- the 16-bit words of the indexed streams ---- */

/* Read the next 16-bit word into the item. */
static void indexed_word(MBMeshCtx *c)
{
    gaddr cmd = c->cmd;

    c->cmd = cmd + 2;
    c->item = U16(cmd);
}

/* The vertex word of the type 9 / 0xA / 0xB streams: bits 0..6 position slot, bit 7 reuse position, bit 8 reuse
 * uv, bits 9.. uv slot.  Returns 0 for the four legal combinations, so always. */
static void indexed_vertex(MBMeshCtx *c, int clip)
{
    uint32_t sel;

    c->pos_slot = (int32_t)(c->item & 0x7F);
    c->uv_slot = (int32_t)c->item >> 9;
    sel = c->item & 0x180;
    if (sel & 0x80)
        clip ? MBMeshReusePositionClip(c) : MBMeshReusePosition(c);
    else
        clip ? MBMeshXformVertexS16Clip(c) : MBMeshXformVertexS16(c);
    if (sel & 0x100)
        MBMeshReuseUv(c);
    else
        MBMeshNewUvS16(c);
    call_shade(c, c->shade_fn);
}

/* The strip packet word of an indexed escape (op & 0xC000 == 0x8000): the packet header of the mesh without the
 * culling bits. */
static uint32_t strip_header_word(uint32_t op, uint32_t base)
{
    return (op & 0x3FF) | ((op << 11) & 0x01C00000u) | base;
}

/* 0x800B6594
 * Indexed stream, no clipping (types 9, 0xA, 0xB). */
void MBMeshRunIndexed(MBMeshCtx *c)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    do {
        indexed_word(c);
        if (c->item == 0xFFFF) {
            uint32_t op = U16(c->cmd);

            c->item = op;
            c->cmd = c->cmd + 2;
            switch (op & 0xC000) {
            case 0x4000:
                tex_change2_indexed(c);
                continue;
            case 0x0000:
                tex_change_indexed(c);
                continue;
            case 0xC000:
                c->done = 1;
                continue;
            default: /* 0x8000: strip start, the first vertex follows */
                c->hdr_f8 = strip_header_word(op, 0xA803);
                c->strip_bytes = (int32_t)((c->item & 0x3C0) >> 6) * 24 + 4;
                MBMeshStripHeaderIndexed(c);
                indexed_word(c);
                break;
            }
        }
        indexed_vertex(c, 0);
        MBMeshEmitVertex(c);
    } while (c->done == 0);
}

/* 0x800B678C
 * Indexed stream with clipping.  A strip of the pattern 0xB (item & 0x3F) gets its packet header and flags built
 * here, the others are begun in the clipper. */
void MBMeshRunIndexedClip(MBMeshCtx *c)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    do {
        indexed_word(c);
        if (c->item == 0xFFFF) {
            uint32_t op = U16(c->cmd);

            c->item = op;
            c->cmd = c->cmd + 2;
            switch (op & 0xC000) {
            case 0x4000:
                tex_change2_indexed(c);
                continue;
            case 0x0000:
                tex_change_indexed(c);
                continue;
            case 0xC000:
                c->done = 1;
                continue;
            default: /* 0x8000 */
                c->strip_bytes = (int32_t)((op & 0x3C0) >> 6) * 24 + 4;
                MBMeshStripBeginIndexed(c);
                if ((c->item & 0x3F) == 0xB) {
                    c->hdr_f8 = ((c->item << 11) & 0x01C00000u) | 0xA803;
                    MBMeshStripFlagsIndexed(c);
                }
                indexed_word(c);
                break;
            }
        }
        indexed_vertex(c, 1);
        clip_emit(c);
        clip_finish(c);
    } while (c->done == 0);
}

/* ---- type E: the shade callbacks depend on the texture ---- */
#define G_TEX_SHADE_TABLE 0x801572D8u /* 24-byte records by texture index; word +0x14 & 3: shade comes from the environment table */
#define FN_SHADE_TYPE_E 0x800B84F4u
#define FN_SHADE_REUSE_E 0x800B8C20u
#define FN_SHADE_TYPE_E_KEEP 0x800B8C88u
#define FN_SHADE_NEXT_SLOT 0x800B8CB4u

/* After a two-texture change in a type E stream: the new item selects the shade routines. */
static void type_e_shade_for_texture(MBMeshCtx *c)
{
    uint32_t index = (c->item & 0x3F00) >> 8;
    gaddr rec = G_TEX_SHADE_TABLE + index * 24;

    if (U32(rec + 0x14) & 3) {
        c->shade_fn = FN_SHADE_TYPE_E;
        c->shade_fn2 = FN_SHADE_REUSE_E;
        c->mode = 2;
    } else {
        c->shade_fn = FN_SHADE_TYPE_E_KEEP;
        c->shade_fn2 = FN_SHADE_NEXT_SLOT;
        c->mode = 3;
    }
}

/* After a one-texture change: the next-slot routines. */
static void type_e_shade_plain(MBMeshCtx *c)
{
    c->mode = 3;
    c->shade_fn = FN_SHADE_TYPE_E_KEEP;
    c->shade_fn2 = FN_SHADE_NEXT_SLOT;
}

/* The vertex word of the type E streams: bits 0..6 position slot, 7 reuse position, 8 reuse uv, 9 select the second
 * callback, bits 10.. uv slot.  Then the shade callback and the vertex words. */
static void type_e_vertex(MBMeshCtx *c, int clip)
{
    uint32_t sel = c->item & 0x380;

    c->pos_slot = (int32_t)(c->item & 0x7F);
    c->uv_slot = (int32_t)c->item >> 10;
    if (sel & 0x80)
        clip ? MBMeshReusePositionClip(c) : MBMeshReusePosition(c);
    else
        clip ? MBMeshXformVertexS16Clip(c) : MBMeshXformVertexS16(c);
    if (sel & 0x100)
        MBMeshReuseUv(c);
    else
        MBMeshNewUvS16(c);
    call_shade(c, (sel & 0x200) ? c->shade_fn2 : c->shade_fn);
}

/* 0x800B6E68
 * Indexed stream with the environment shade (type 0xE), no clipping. */
void MBMeshRunIndexedE(MBMeshCtx *c)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    do {
        indexed_word(c);
        if (c->item == 0xFFFF) {
            uint32_t op = U16(c->cmd);

            c->item = op;
            c->cmd = c->cmd + 2;
            switch (op & 0xC000) {
            case 0x4000:
                tex_change2_indexed(c);
                type_e_shade_for_texture(c);
                continue;
            case 0x0000:
                tex_change_indexed(c);
                type_e_shade_plain(c);
                continue;
            case 0xC000:
                c->done = 1;
                continue;
            default: /* 0x8000 */
                c->hdr_f8 = strip_header_word(op, 0x2A003);
                c->strip_bytes = (int32_t)((c->item & 0x3C0) >> 6) * 28 + 4;
                MBMeshStripHeaderIndexed(c);
                indexed_word(c);
                break;
            }
        }
        type_e_vertex(c, 0);
        MBMeshEmitVertexUv(c);
    } while (c->done == 0);
}

/* 0x800B71B0
 * The same with clipping. */
void MBMeshRunIndexedEClip(MBMeshCtx *c)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    do {
        indexed_word(c);
        if (c->item == 0xFFFF) {
            uint32_t op = U16(c->cmd);

            c->item = op;
            c->cmd = c->cmd + 2;
            switch (op & 0xC000) {
            case 0x4000:
                tex_change2_indexed(c);
                type_e_shade_for_texture(c);
                continue;
            case 0x0000:
                tex_change_indexed(c);
                type_e_shade_plain(c);
                continue;
            case 0xC000:
                c->done = 1;
                continue;
            default: /* 0x8000 */
                c->strip_bytes = (int32_t)((op & 0x3C0) >> 6) * 28 + 4;
                MBMeshStripBeginIndexed(c);
                if ((c->item & 0x3F) == 0xB) {
                    c->hdr_f8 = ((c->item << 11) & 0x01C00000u) | 0x2A003;
                    MBMeshStripFlagsIndexed(c);
                }
                indexed_word(c);
                break;
            }
        }
        type_e_vertex(c, 1);
        clip_emit_uv(c);
        clip_finish_uv(c);
    } while (c->done == 0);
}
