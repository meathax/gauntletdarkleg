/* MB renderer, mesh drawing: the per-vertex routines of the mesh walkers.  Each takes the mesh context and does
 * one step of a stream item: write a strip packet header to the Voodoo FIFO, transform a position into the
 * position cache, produce a shade or a second texture coordinate set, turn the texture coordinates into the
 * words of the vertex, send the vertex to the FIFO.  The walkers (mb_draw_walk.c) call them in the order
 * the vertex flags select. */
#include "gdl_fp.h"
#include "mb_draw.h"
#include "gdl_guest_fp_ops.h" /* every FP instruction is reported at its raw PC (precise FP traps) */

#define U32(a) GVAR(uint32_t, (a))
#define F32(a) GVAR(float, (a))
#define CTX(c) ((MBMeshCtx *)(c))

/* ---- the Glide command FIFO ---- */
#define GC_FIFO_PTR 0x374u  /* gaddr: next free word of the command FIFO */
#define GC_FIFO_ROOM 0x37Cu /* u32: bytes of room left */

/* Make sure `bytes` of room are left in the FIFO: the Glide routine that waits for the hardware and moves
 * the FIFO pointer is called through the bridge (decomp_verify models it, so that the call is what is compared). */
static void fifo_room(gaddr gc, uint32_t bytes, uint32_t file, uint32_t line)
{
    if (U32(gc + GC_FIFO_ROOM) < bytes)
        gdl_call_i4(FN_GR_MAKE_ROOM, bytes, file, line, 0);
}

/* Append one word to the FIFO (the room was reserved by the caller). */
static void fifo_put(gaddr gc, uint32_t word)
{
    gaddr p = U32(gc + GC_FIFO_PTR);

    U32(p) = word;
    U32(gc + GC_FIFO_PTR) = p + 4;
    U32(gc + GC_FIFO_ROOM) = U32(gc + GC_FIFO_ROOM) - 4;
}

static MBMeshPos *pos_entry(int32_t slot) { return GPTR(MBMeshPos, GVAR(gaddr, G_MESH_POS_CACHE) + ((uint32_t)slot << 5)); }

/* ================= strip packet headers ================= */

/* 0x800B78C4
 * Float stream strip start: the item's two words (bytes needed, packet header) follow the command; the header
 * goes to the FIFO. */
void MBMeshStripHeader(MBMeshCtx *c)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr cmd = c->cmd;
    uint32_t bytes = U32(cmd), header = U32(cmd + 4);

    c->cmd = cmd + 8;
    fifo_room(c->gc, bytes, STR_MESH_FIFO_FILE, 0);
    fifo_put(c->gc, header);
}

/* 0x800B793C
 * Indexed stream strip start: the packet header was built from the item (ctx +0xF8). */
void MBMeshStripHeaderIndexed(MBMeshCtx *c)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr gc = c->gc;

    fifo_room(gc, c->strip_bytes, STR_MESH_FIFO_FILE, 0);
    fifo_put(gc, c->hdr_f8);
}

/* 0x800B79A8
 * Clipped float stream, strip start (flag 0x20/0x40): the packet flags come from the second word of the item
 * without the culling bits; the packet is written later by the clipper (+0xF8 for a triangle strip, +0xFC with
 * the fan flags). */
void MBMeshStripFlags(MBMeshCtx *c)
{
    uint32_t flags = U32(c->cmd + 4) & 0xFFFFFC27u;

    c->mode_e4 = 2;
    c->hdr_f8 = flags;
    c->hdr_fc = flags | 0xC8u;
    c->hdr_f8 = flags | 0x50u;
}

/* 0x800B79DC
 * Clipped float stream: begin a strip.  The vertices go to the clipper first: twice the stated bytes are needed. */
void MBMeshStripBegin(MBMeshCtx *c)
{
    gaddr cmd = c->cmd;
    uint32_t bytes = U32(cmd);

    c->cmd = cmd + 8;
    c->pad_108 = 0;
    c->strip_bytes = (int32_t)(bytes << 1);
    fifo_room(c->gc, bytes << 1, STR_MESH_FIFO_FILE, 0);
}

/* 0x800B7A30
 * Clipped indexed stream, strip start with the cull flag pattern of type 0xB: the same flag rewrite as
 * MBMeshStripFlags, from the header already built. */
void MBMeshStripFlagsIndexed(MBMeshCtx *c)
{
    uint32_t flags = c->hdr_f8;

    c->mode_e4 = 2;
    c->hdr_fc = flags | 0xC8u;
    c->hdr_f8 = flags | 0x50u;
}

/* 0x800B7A54
 * Clipped indexed stream: begin a strip (twice the bytes needed). */
void MBMeshStripBeginIndexed(MBMeshCtx *c)
{
    uint32_t bytes = (uint32_t)c->strip_bytes << 1;

    c->pad_108 = 0;
    c->strip_bytes = (int32_t)bytes;
    fifo_room(c->gc, bytes, STR_MESH_FIFO_FILE, 0);
}

/* 0x800B7A9C
 * Two-texture-coordinate float stream (type 7): strip start with five words in the item (bytes, three header
 * words, a fifth): packet header from the context, then three of the item's words. */
void MBMeshStripHeaderUv(MBMeshCtx *c)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gaddr gc = c->gc, item = c->cmd;
    uint32_t bytes = U32(item) + 0x10, last = U32(item + 4);
    gaddr p;

    c->cmd = item + 0x14;
    c->strip_bytes = (int32_t)bytes;
    fifo_room(gc, bytes, STR_MESH_FIFO_FILE, 0);
    p = U32(gc + GC_FIFO_PTR);
    U32(p) = c->hdr_18c;
    U32(p + 4) = U32(item + 0xC);
    U32(p + 8) = U32(item + 0x10);
    U32(p + 0x10) = last;
    U32(p + 0xC) = U32(item + 8);
    U32(gc + GC_FIFO_ROOM) = U32(gc + GC_FIFO_ROOM) - 0x14u;
    U32(gc + GC_FIFO_PTR) = p + 0x14;
}

/* 0x800B7B4C
 * The same for the clipped type 7 stream: twice the vertex bytes, four words written. */
void MBMeshStripHeaderUvClip(MBMeshCtx *c)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr item = c->cmd, gc = c->gc;
    uint32_t bytes = (U32(item) << 1) + 0x10;
    gaddr p;

    c->cmd = item + 0x14;
    c->pad_108 = 0;
    c->strip_bytes = (int32_t)bytes;
    fifo_room(gc, bytes, STR_MESH_FIFO_FILE, 0);
    p = U32(gc + GC_FIFO_PTR);
    U32(p) = c->hdr_18c;
    U32(p + 4) = U32(item + 0xC);
    U32(p + 8) = U32(item + 0x10);
    U32(p + 0xC) = U32(item + 8);
    U32(gc + GC_FIFO_ROOM) = U32(gc + GC_FIFO_ROOM) - 0x10u;
    U32(gc + GC_FIFO_PTR) = p + 0x10;
}

/* ================= positions ================= */

/* Perspective divide, shared by the four transforms: C.EQ.S z, 0 at `pc_ceq`, then DIV.S 1/z at pc_ceq + 0x18
 * (z == 0 gives the largest w the hardware takes; a NaN z compares unequal and divides).  The matrix has the
 * projection scale in it (unclipped walkers) or not (clipped ones, which scale after the outcode).  py is
 * stored in the delay slot of the branch, after the compare.  Returns 1/z. */
static float inverse_z(MBMeshCtx *c, float py, uint32_t pc_ceq)
{
    const int zero = gfp_eq(c->pz, 0.0f, pc_ceq);

    c->py = py;
    return zero ? gdl_bits_float(0x477FFF00u) : gfp_div(1.0f, c->pz, pc_ceq + 0x18u);
}

/* Transform the float position at the command cursor by the context matrix (m = ctx +0x4C): pz, then px,
 * then py, each one MUL.S, two MADD.S and an ADD.S (p = m[k+3]*y, + m[k]*x, + m[k+6]*z, + m[k+9]), pz and
 * px stored as soon as they are done.  `pc` is the first MUL.S; then 1/z.  Returns 1/z. */
static float xform_float(MBMeshCtx *c, const float *v, uint32_t pc)
{
    const float *m = c->matrix;
    float t;

    t = gfp_mul(m[5], v[1], pc);
    t = gfp_madd(m[2], v[0], t, pc + 0x0Cu);
    t = gfp_madd(m[8], v[2], t, pc + 0x1Cu);
    c->pz = gfp_add(t, m[11], pc + 0x20u);
    t = gfp_mul(m[3], v[1], pc + 0x30u);
    t = gfp_madd(m[0], v[0], t, pc + 0x3Cu);
    t = gfp_madd(m[6], v[2], t, pc + 0x4Cu);
    c->px = gfp_add(t, m[9], pc + 0x50u);
    t = gfp_mul(m[4], v[1], pc + 0x60u);
    t = gfp_madd(m[1], v[0], t, pc + 0x6Cu);
    t = gfp_madd(m[7], v[2], t, pc + 0x7Cu);
    t = gfp_add(t, m[10], pc + 0x80u);
    return inverse_z(c, t, pc + 0x8Cu);
}

/* The same from three s16 at aux stream A in 1/256 units (CVT.S.W and MUL.S by 1/256 each, x and y first),
 * with the three rows interleaved as the original schedules them.  `pc` is the first CVT.S.W. */
static float xform_s16(MBMeshCtx *c, uint32_t pc)
{
    const int16_t *v = GPTR(int16_t, c->aux_a);
    const float *m = c->matrix;
    const float scale = gdl_bits_float(0x3B800000u); /* 1/256 */
    float x, y, z, tz, tx, ty, t;

    x = gfp_mul(gfp_cvt_s_w(v[0], pc), scale, pc + 0x04u);
    y = gfp_mul(gfp_cvt_s_w(v[1], pc + 0x10u), scale, pc + 0x14u);
    tz = gfp_mul(m[5], y, pc + 0x1Cu);
    z = gfp_mul(gfp_cvt_s_w(v[2], pc + 0x28u), scale, pc + 0x2Cu);
    tz = gfp_madd(m[2], x, tz, pc + 0x38u);
    tz = gfp_madd(m[8], z, tz, pc + 0x3Cu);
    tx = gfp_mul(m[3], y, pc + 0x48u);
    t = gfp_add(tz, m[11], pc + 0x4Cu);
    tx = gfp_madd(m[0], x, tx, pc + 0x58u);
    tx = gfp_madd(m[6], z, tx, pc + 0x5Cu);
    ty = gfp_mul(m[4], y, pc + 0x68u);
    c->pz = t;
    tx = gfp_add(tx, m[9], pc + 0x74u);
    ty = gfp_madd(m[1], x, ty, pc + 0x78u);
    ty = gfp_madd(m[7], z, ty, pc + 0x84u);
    ty = gfp_add(ty, m[10], pc + 0x88u);
    c->px = tx;
    return inverse_z(c, ty, pc + 0x98u);
}

/* Screen position of the unclipped vertex (`pc`: the first MADD.S): sx = xcenter + px * w, sy likewise,
 * W = w * wscale; the cursor (`cursor`, advanced by `step`) moves after the last MUL.S; the cache keeps
 * (sx, sy, W) of the slot. */
static void screen_unclipped(MBMeshCtx *c, float w, gaddr *cursor, uint32_t step, uint32_t pc)
{
    const MBView *view = GPTR(MBView, GVAR(gaddr, G_MB_CUR_VIEW));
    MBMeshPos *e;

    c->w = w;
    c->px = gfp_madd(c->px, w, view->xcenter_mesh, pc);
    c->py = gfp_madd(c->py, w, view->ycenter_mesh, pc + 0x14u);
    w = gfp_mul(w, view->wscale_mesh, pc + 0x2Cu);
    *cursor = *cursor + step;
    c->w = w;
    e = pos_entry(c->pos_slot);
    e->sx = c->px;
    e->sy = c->py;
    e->w = c->w;
}

/* 0x800B7BF4
 * Float position (12 bytes at the command cursor), no clipping: transform, project, cache. */
void MBMeshXformVertex(MBMeshCtx *c)
{
    float w;

    c->pos_ptr = c->cmd;
    w = xform_float(c, GPTR(float, c->cmd), 0x800B7C04u);
    screen_unclipped(c, w, &c->cmd, 0xC, 0x800B7CD0u);
}

/* 0x800B7D44
 * The same from three s16 at aux stream A, in 1/256 units. */
void MBMeshXformVertexS16(MBMeshCtx *c)
{
    float w = xform_s16(c, 0x800B7D58u);

    screen_unclipped(c, w, &c->aux_a, 6, 0x800B7E30u);
}

/* Outcode of the clip-space position (px, py, pz) of the clipped vertex, in the context (+0xE8): one C.LT.S
 * per plane (`pc`: the first), a NaN sets no bit; the outcode is cleared after the first compare. */
static void outcode(MBMeshCtx *c, uint32_t pc)
{
    const MBView *view = GPTR(MBView, GVAR(gaddr, G_MB_CUR_VIEW));
    const float x = c->px, y = c->py, z = c->pz;
    const int right = gfp_lt(z, x, pc);

    c->outcode = 0;
    if (right)
        c->outcode = MB_MESH_OUT_RIGHT;
    if (gfp_lt(x, gfp_neg(z), pc + 0x20u))
        c->outcode |= MB_MESH_OUT_LEFT;
    if (gfp_lt(z, y, pc + 0x40u))
        c->outcode |= MB_MESH_OUT_TOP;
    if (gfp_lt(y, gfp_neg(z), pc + 0x64u))
        c->outcode |= MB_MESH_OUT_BOTTOM;
    if (gfp_lt(z, view->near_z, pc + 0x88u))
        c->outcode |= MB_MESH_OUT_NEAR;
}

/* Clipped vertex (`pc`: the first outcode compare): keep the clip-space position and the outcode in the
 * cache, then scale to the screen (px * w * halfw + xcenter, likewise y; W = w * wscale) and advance the
 * cursor after the last MUL.S. */
static void screen_clipped(MBMeshCtx *c, float w, gaddr *cursor, uint32_t step, uint32_t pc)
{
    const MBView *view = GPTR(MBView, GVAR(gaddr, G_MB_CUR_VIEW));
    MBMeshPos *e = pos_entry(c->pos_slot);
    float sx, sy;

    c->w = w;
    outcode(c, pc);
    e->x = c->px;
    e->y = c->py;
    e->z = c->pz;
    e->outcode = c->outcode;
    sx = gfp_mul(c->px, w, pc + 0x104u);
    sy = gfp_mul(c->py, w, pc + 0x114u);
    c->px = gfp_madd(sx, view->halfw, view->xcenter_mesh, pc + 0x118u);
    c->py = gfp_madd(sy, view->halfh, view->ycenter_mesh, pc + 0x128u);
    w = gfp_mul(w, view->wscale_mesh, pc + 0x140u);
    *cursor = *cursor + step;
    c->w = w;
    e->sx = c->px;
    e->sy = c->py;
    e->w = c->w;
}

/* 0x800B7EA4
 * Float position, clipped walkers: transform without the projection scale, outcode, cache the clip-space
 * position, then project. */
void MBMeshXformVertexClip(MBMeshCtx *c)
{
    float w;

    c->pos_ptr = c->cmd;
    w = xform_float(c, GPTR(float, c->cmd), 0x800B7EB8u);
    screen_clipped(c, w, &c->cmd, 0xC, 0x800B7F78u);
}

/* 0x800B8100
 * The same from three s16 at aux stream A. */
void MBMeshXformVertexS16Clip(MBMeshCtx *c)
{
    float w = xform_s16(c, 0x800B8118u);

    screen_clipped(c, w, &c->aux_a, 6, 0x800B81E4u);
}

/* 0x800B836C
 * Reuse a cached position (slot +0x84): sx, sy and W of the slot. */
void MBMeshReusePosition(MBMeshCtx *c)
{
    const MBMeshPos *e = pos_entry(c->pos_slot);

    c->px = e->sx;
    c->py = e->sy;
    c->w = e->w;
}

/* 0x800B83B0
 * The same for the clipped walkers, which also take the slot's outcode. */
void MBMeshReusePositionClip(MBMeshCtx *c)
{
    const MBMeshPos *e = pos_entry(c->pos_slot);

    c->px = e->sx;
    c->py = e->sy;
    c->w = e->w;
    c->outcode = e->outcode;
}
