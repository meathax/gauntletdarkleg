/* MB renderer, mesh drawing: the strip clipper front end of the clipped walkers.  The walkers keep the last
 * four vertices of a strip in a ring (G_MESH_RING, 0x40 bytes a record) and call MBMeshClipEmit* after every vertex:
 * a triangle whose three vertices are all outside one plane is dropped, one with a vertex outside some plane is left
 * to the clipper function (G_MESH_CLIPPER, called by MBMeshClipFinish*), and a triangle that is wholly inside is
 * written to the FIFO as part of the strip packet (header word and two vertices for the first, header word and one
 * vertex after).  MBMeshClipFinish* then record the vertex in the ring and advance it. */
#include "gdl_fp.h"
#include "mb_draw.h"
#include "mb_mesh_asm.h"
#include "gdl_guest_fp_ops.h" /* every FP instruction is reported at its raw PC (precise FP traps) */

#define U32(a) GVAR(uint32_t, (a))
#define F32(a) GVAR(float, (a))
#define GC_FIFO_PTR 0x374u
#define GC_FIFO_ROOM 0x37Cu

#define G_MESH_RING 0x8021D258u    /* gaddr: 4 ring records of 0x40 bytes (+4 position slot, +8 uv slot, +0xC shade slot, +0x34 shade) */
#define G_MESH_CLIPPER 0x80157E80u /* gaddr: the clipper routine (the game keeps 0x800C1AC0 here) */
#define RING_SHIFT 6

/* Ring record of the vertex `back` places before the one about to be written. */
static gaddr ring_record(const MBMeshCtx *c, uint32_t back)
{
    return GVAR(gaddr, G_MESH_RING) + (((c->ring_index - back) & 3) << RING_SHIFT);
}

static const MBMeshPos *ring_pos(gaddr rec) { return GPTR(MBMeshPos, GVAR(gaddr, G_MESH_POS_CACHE) + (U32(rec + 4) << 5)); }
static const float *ring_pair(gaddr cache, uint32_t slot) { return GPTR(float, GVAR(gaddr, cache) + (slot << 3)); }

/* The common start of both emitters.  `strip_bytes` is the strip's remaining FIFO bytes before this vertex; it
 * is lowered by the vertex size.  Returns 1 when the triangle must be written (all three vertices inside). */
static int clip_decide(MBMeshCtx *c, uint32_t vertex_bytes)
{
    uint32_t mode, a, b, d, any;

    c->strip_bytes = (int32_t)((uint32_t)c->strip_bytes - vertex_bytes);
    mode = c->mode_e4;
    if (mode != 0) {
        c->pad_108 = 0;
        c->outside = 0;
        c->mode_e4 = mode - 1;
        return 0;
    }
    a = c->outcode;
    b = c->outcode_1;
    d = c->outcode_2;
    if (a & b & d) {
        c->pad_108 = 0;
        c->outside = 0;
        return 0;
    }
    any = a | b | d;
    c->outside = any;
    return any == 0;
}

/* After writing a triangle: the strip packet header is rewritten with the fan bit of the first header. */
static void after_first_triangle(MBMeshCtx *c)
{
    c->pad_108 = 1;
    c->hdr_f8 = c->hdr_f8 & 0xFEFFFFFFu;
    c->hdr_f8 = c->hdr_f8 | (c->hdr_fc & 0x01000000u);
}

/* The six words of a ring vertex as MBMeshEmitVertex sends them: x, y, shade, W, s*w, t*w. */
static void ring_vertex(const MBMeshCtx *c, gaddr rec, gaddr out, uint32_t pc, uint32_t pc_t)
{
    const MBMeshPos *pos = ring_pos(rec);
    const float *uv = ring_pair(G_MESH_UV_CACHE, U32(rec + 8));
    float w = pos->w, s, t;

    /* sx, sy, W and the shade go to the FIFO before the two MADD.S/MUL.S pairs (precise FP: `pc` is the
     * first MADD.S, `pc_t` the MADD.S of t) */
    F32(out) = pos->sx;
    F32(out + 4) = pos->sy;
    F32(out + 0xC) = w;
    F32(out + 8) = F32(rec + 0x34);
    s = gfp_mul(w, gfp_madd(uv[0], c->uv_scale_s, c->uv_ofs_s, pc), pc + 0x04u);
    t = gfp_mul(w, gfp_madd(uv[1], c->uv_scale_t, c->uv_ofs_t, pc_t), pc_t + 0x04u);
    F32(out + 0x10) = s;
    F32(out + 0x14) = t;
}

/* 0x800B8D8C
 * After a vertex of a float strip: write the triangle (the previous two vertices from the ring, this vertex from
 * the context) to the FIFO when it is wholly inside the view. */
void MBMeshClipEmit(MBMeshCtx *c)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr gc = c->gc, p;
    uint32_t old_bytes = (uint32_t)c->strip_bytes, used = 0;

    if (!clip_decide(c, 0x18))
        return;
    if (c->pad_108 != 0) {
        p = U32(gc + GC_FIFO_PTR);
        U32(p) = c->hdr_f8;
    } else {
        if ((int32_t)U32(gc + GC_FIFO_ROOM) < (int32_t)(old_bytes + 0x30))
            gdl_call_i4(FN_GR_MAKE_ROOM, old_bytes + 0x30, STR_MESH_FIFO_FILE, 0, 0);
        p = U32(gc + GC_FIFO_PTR);
        U32(p) = c->hdr_fc;
        ring_vertex(c, ring_record(c, 2), p + 4, 0x800B8EC8u, 0x800B8EDCu);
        ring_vertex(c, ring_record(c, 1), p + 0x1C, 0x800B8F54u, 0x800B8F6Cu);
        used = 0x30;
        p += used;
        after_first_triangle(c);
    }
    F32(p + 4) = c->px;
    F32(p + 8) = c->py;
    F32(p + 0xC) = c->shade;
    F32(p + 0x10) = c->w;
    F32(p + 0x14) = c->s;
    F32(p + 0x18) = c->t;
    U32(gc + GC_FIFO_PTR) = p + 0x1C;
    U32(gc + GC_FIFO_ROOM) = U32(gc + GC_FIFO_ROOM) - 0x1C - used;
}

/* The seven words of a ring vertex of the type 7 strips: x, y, W and the two texture coordinate pairs times w, picked
 * by the context mode (+0xB0): 3 = raw coordinates and shade-slot pair both times w, 4 = animated and raw coordinates
 * of the same slot, otherwise animated coordinates and the pair in the shade cache. */
static void ring_vertex_uv(const MBMeshCtx *c, gaddr rec, float *out, uint32_t pc)
{
    /* precise FP: `pc` is the first MUL.S of the mode 3 copy; mode 4 at +0x30, the others at +0x80 */
    const MBMeshPos *pos = ring_pos(rec);
    const float *uv = ring_pair(G_MESH_UV_CACHE, U32(rec + 8));
    float w = pos->w, f3, f2, f6, f5;

    if (c->mode == 3) {
        f3 = gfp_mul(uv[0], w, pc);
        f2 = gfp_mul(uv[1], w, pc + 0x08u);
        f6 = f3;
        f5 = f2;
    } else if (c->mode != 4) {
        const float *sc = ring_pair(G_MESH_SHADE_CACHE, U32(rec + 0xC));

        f3 = gfp_mul(w, gfp_madd(uv[0], c->uv_scale_s, c->uv_ofs_s, pc + 0x80u), pc + 0x84u);
        f2 = gfp_mul(w, gfp_madd(uv[1], c->uv_scale_t, c->uv_ofs_t, pc + 0x98u), pc + 0xA0u);
        f6 = gfp_mul(w, sc[0], pc + 0xACu);
        f5 = gfp_mul(w, sc[1], pc + 0xB4u);
    } else {
        float u = uv[0], v;

        f6 = gfp_mul(u, w, pc + 0x30u);
        f3 = gfp_mul(gfp_madd(c->uv_scale_s, u, c->uv_ofs_s, pc + 0x38u), w, pc + 0x3Cu);
        v = uv[1];
        f5 = gfp_mul(v, w, pc + 0x48u);
        f2 = gfp_mul(gfp_madd(c->uv_scale_t, v, c->uv_ofs_t, pc + 0x50u), w, pc + 0x58u);
    }
    out[0] = pos->sx;
    out[1] = pos->sy;
    out[2] = w;
    out[3] = f3;
    out[4] = f2;
    out[5] = f6;
    out[6] = f5;
}

/* 0x800B9008
 * The same for the type 7 strips (seven words a vertex). */
void MBMeshClipEmitUv(MBMeshCtx *c)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr gc = c->gc, p;
    uint32_t old_bytes = (uint32_t)c->strip_bytes, used = 0;

    if (!clip_decide(c, 0x1C))
        return;
    if (c->pad_108 != 0) {
        p = U32(gc + GC_FIFO_PTR);
        U32(p) = c->hdr_f8;
    } else {
        float v[7];

        if ((int32_t)U32(gc + GC_FIFO_ROOM) < (int32_t)(old_bytes + 0x38))
            gdl_call_i4(FN_GR_MAKE_ROOM, old_bytes + 0x38, STR_MESH_FIFO_FILE, 0, 0);
        p = U32(gc + GC_FIFO_PTR);
        U32(p) = c->hdr_fc;
        ring_vertex_uv(c, ring_record(c, 2), v, 0x800B9150u);
        for (int i = 0; i < 7; i++) F32(p + 4 + 4 * (uint32_t)i) = v[i];
        ring_vertex_uv(c, ring_record(c, 1), v, 0x800B929Cu);
        for (int i = 0; i < 7; i++) F32(p + 0x20 + 4 * (uint32_t)i) = v[i];
        used = 0x38;
        p += used;
        after_first_triangle(c);
    }
    F32(p + 4) = c->px;
    F32(p + 8) = c->py;
    F32(p + 0xC) = c->w;
    F32(p + 0x10) = c->s;
    F32(p + 0x14) = c->t;
    F32(p + 0x18) = c->s2;
    F32(p + 0x1C) = c->t2;
    U32(gc + GC_FIFO_PTR) = p + 0x20;
    U32(gc + GC_FIFO_ROOM) = U32(gc + GC_FIFO_ROOM) - 0x20 - used;
}

/* Record the vertex in the ring, hand a triangle with an outside vertex to the clipper, advance the ring and the
 * outcode history.  `shade`: the float strips also keep the vertex's shade. */
static void clip_finish(MBMeshCtx *c, int shade)
{
    gaddr rec = GVAR(gaddr, G_MESH_RING) + (c->ring_index << RING_SHIFT);
    uint32_t prev, cur;

    U32(rec + 4) = (uint32_t)c->pos_slot;
    U32(rec + 8) = (uint32_t)c->uv_slot;
    U32(rec) = 0;
    U32(rec + 0xC) = (uint32_t)c->shade_slot;
    if (shade)
        F32(rec + 0x34) = c->shade;
    if (c->outside != 0) {
        gaddr fn = GVAR(gaddr, G_MESH_CLIPPER);

        if (fn == 0x800B8CDCu)
            MBMeshNop();
        else if (fn == 0x800C1AC0u)
            MBMeshAsmClipTri(c); /* the clipper the game installs (mb_mesh_asm_clip.c): it reads the live condition code 3 */
        else
            gdl_call_i4(fn, gdl_guest(c), 0, 0, 0);
        c->pad_108 = 0;
    }
    prev = c->outcode_1;
    cur = c->outcode;
    c->ring_index = (c->ring_index + 1) & 3;
    c->hdr_fc = c->hdr_fc ^ 0x01000000u;
    c->outcode_2 = prev;
    c->outcode_1 = cur;
}

/* 0x800B94F0
 * After a float strip vertex was written or dropped. */
void MBMeshClipFinish(MBMeshCtx *c)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    clip_finish(c, 1);
}

/* 0x800B9594
 * The same for the type 7 strips (no shade value is kept). */
void MBMeshClipFinishUv(MBMeshCtx *c)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    clip_finish(c, 0);
}
