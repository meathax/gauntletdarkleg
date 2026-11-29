/* MB renderer, mesh drawing: shade values, texture coordinates and the vertex words of the mesh walkers.
 * Shades and the second texture coordinate set live in the shade cache (8 bytes a slot), the first
 * texture coordinates in the uv cache; a stream item either computes a new value or reuses a slot. */
#include <math.h>
#include "gdl_fp.h"
#include "mb_draw.h"
#include "gdl_guest_fp_ops.h" /* every FP instruction is reported at its raw PC (precise FP traps) */

#define U32(a) GVAR(uint32_t, (a))
#define GC_FIFO_PTR 0x374u
#define GC_FIFO_ROOM 0x37Cu
#define FN_SQRT_FALLBACK 0x80116EE4u /* the library square root the code calls when sqrt.s gives NaN */

static float *cache_pair(gaddr cache, int32_t slot) { return GPTR(float, GVAR(gaddr, cache) + ((uint32_t)slot << 3)); }

/* 0x800B8408
 * Type 5/0xC: the shade is the item's own byte (the shade slot word) times the scale plus the offset, clamped:
 * C.LT.S 255 < v, v stored in its delay slot, then 255 or (C.LT.S v < 0) 0. */
void MBMeshShadeByteCmd(MBMeshCtx *c)
{
    float v = gfp_madd(gfp_cvt_s_w(c->shade_slot, 0x800B840Cu), c->shade_scale, c->shade_offset, 0x800B8420u);
    const int high = gfp_lt(255.0f, v, 0x800B8424u);

    c->shade = v;
    if (high)
        c->shade = 255.0f;
    else if (gfp_lt(v, 0.0f, 0x800B843Cu))
        c->shade = 0.0f;
    cache_pair(G_MESH_SHADE_CACHE, c->shade_slot)[0] = c->shade;
}

/* 0x800B8464
 * Type 9: every vertex gets the offset as its shade. */
void MBMeshShadeConst(MBMeshCtx *c)
{
    c->shade = c->shade_offset;
    cache_pair(G_MESH_SHADE_CACHE, c->shade_slot)[0] = c->shade_offset;
}

/* 0x800B8484
 * Type 0xB: the shade is the next byte of aux stream B times the scale plus the offset, clamped to 0..255. */
void MBMeshShadeByteAux(MBMeshCtx *c)
{
    float scale = c->shade_scale, offset = c->shade_offset;
    float v = gfp_madd(gfp_cvt_s_w(GVAR(uint8_t, c->aux_b), 0x800B84A0u), scale, offset, 0x800B84A4u);
    const int high = gfp_lt(255.0f, v, 0x800B84A8u);

    c->shade = v;
    if (high)
        c->shade = 255.0f;
    if (gfp_lt(c->shade, 0.0f, 0x800B84C0u))
        c->shade = 0.0f;
    c->aux_b = c->aux_b + 1;
    cache_pair(G_MESH_SHADE_CACHE, c->shade_slot)[0] = c->shade;
}

/* Raw PCs of the FP instructions of the environment coordinates (the two copies, in type E and type F). */
enum { EP_M5, EP_M4, EP_Z1, EP_M3, EP_ZR, EP_Y1, EP_YR, EP_YY, EP_X1, EP_XR, EP_XX, EP_ZZ, EP_SMALL, EP_SQRT, EP_NAN,
       EP_DIV, EP_U, EP_U_SMALL, EP_U2, EP_V, EP_V2, EP_T2, EP_S2, EP_COUNT };
static const uint32_t env_pc_e[EP_COUNT] = {
    0x800B8558u, 0x800B8564u, 0x800B856Cu, 0x800B8574u, 0x800B8578u, 0x800B8584u, 0x800B8588u, 0x800B8594u,
    0x800B8598u, 0x800B859Cu, 0x800B85ACu, 0x800B85B0u, 0x800B85B4u, 0x800B85C4u, 0x800B85C8u, 0x800B85E8u,
    0x800B85F0u, 0x800B85F0u, 0x800B8614u, 0x800B8620u, 0x800B8634u, 0x800B8640u, 0x800B8650u };
static const uint32_t env_pc_f[EP_COUNT] = {
    0x800B8760u, 0x800B876Cu, 0x800B8774u, 0x800B877Cu, 0x800B8780u, 0x800B878Cu, 0x800B8790u, 0x800B8794u,
    0x800B87A0u, 0x800B87A4u, 0x800B87B4u, 0x800B87B8u, 0x800B87BCu, 0x800B87CCu, 0x800B87D0u, 0x800B87F0u,
    0x800B87F4u, 0x800B87C8u, 0x800B880Cu, 0x800B8818u, 0x800B8830u, 0x800B883Cu, 0x800B884Cu };

/* The normal (nx, ny, nz) rotated by the object matrix, to the environment texture coordinates the type E and
 * F vertices carry in place of a shade: u = 210 + 56 * x', v = 100 - 166 * y' with the rotated normal made unit
 * length (zero when it is shorter than 1e-4).  Leaves them in u2_raw/v2_raw and times w in s2/t2, and stores
 * them in the shade cache slot.  `nx` is the first stream value, `ny` multiplies the matrix columns 3..5.
 * `pc` holds the raw PCs of this copy; the aux cursor of type E (`aux_step`) moves between the two last MUL.S. */
static void env_coords(MBMeshCtx *c, float nx, float ny, float nz, const uint32_t *pc, uint32_t aux_step)
{
    const float *m = GPTR(float, c->matrix_ptr);
    float zr, yr, xr, a, b, d, len2, inv = 0.0f, w, t2, s2;
    float *slot;

    a = gfp_mul(m[5], ny, pc[EP_M5]);
    b = gfp_mul(m[4], ny, pc[EP_M4]);
    a = gfp_madd(m[2], nx, a, pc[EP_Z1]);
    d = gfp_mul(m[3], ny, pc[EP_M3]);
    zr = gfp_madd(m[8], nz, a, pc[EP_ZR]);
    b = gfp_madd(m[1], nx, b, pc[EP_Y1]);
    yr = gfp_madd(m[7], nz, b, pc[EP_YR]);
    len2 = gfp_mul(yr, yr, pc[EP_YY]);
    d = gfp_madd(m[0], nx, d, pc[EP_X1]);
    xr = gfp_madd(m[6], nz, d, pc[EP_XR]);
    len2 = gfp_madd(xr, xr, len2, pc[EP_XX]);
    len2 = gfp_madd(zr, zr, len2, pc[EP_ZZ]);
    if (gfp_lt(len2, gdl_bits_float(0x38D1B717u), pc[EP_SMALL])) { /* 1e-4 */
        a = gfp_mul(xr, inv, pc[EP_U_SMALL]);
    } else {
        inv = gfp_sqrt(len2, pc[EP_SQRT]);
        if (!gfp_eq(inv, inv, pc[EP_NAN]))
            inv = gdl_call_f1(FN_SQRT_FALLBACK, len2);
        inv = gfp_div(1.0f, inv, pc[EP_DIV]);
        a = gfp_mul(xr, inv, pc[EP_U]);
    }
    c->u2_raw = gfp_madd(a, 56.0f, 210.0f, pc[EP_U2]);
    a = gfp_mul(gfp_neg(yr), inv, pc[EP_V]);
    c->v2_raw = gfp_madd(a, 166.0f, 100.0f, pc[EP_V2]);
    w = c->w;
    t2 = gfp_mul(c->v2_raw, w, pc[EP_T2]);
    c->aux_b = c->aux_b + aux_step;
    s2 = gfp_mul(c->u2_raw, w, pc[EP_S2]);
    c->t2 = t2;
    c->s2 = s2;
    slot = cache_pair(G_MESH_SHADE_CACHE, c->shade_slot);
    slot[0] = c->u2_raw;
    slot[1] = c->v2_raw;
}

/* 0x800B84F4
 * Type 0xE: the normal is four bytes of aux stream B (shade slot, then x, y and z as signed bytes in 1/128). */
void MBMeshShadeTypeE(MBMeshCtx *c)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr b = c->aux_b;
    float k = gdl_bits_float(0x3C000000u); /* 1/128 */
    float nx = gfp_mul(gfp_cvt_s_w(GVAR(int8_t, b + 1), 0x800B8524u), k, 0x800B8528u);
    float nz = gfp_mul(gfp_cvt_s_w(GVAR(int8_t, b + 3), 0x800B8530u), k, 0x800B8538u);
    float ny = gfp_mul(gfp_cvt_s_w(GVAR(int8_t, b + 2), 0x800B8544u), k, 0x800B854Cu);

    c->shade_slot = GVAR(uint8_t, b);
    env_coords(c, nx, ny, nz, env_pc_e, 4);
}

/* 0x800B8694
 * Type 0x10 shade: the constant shade of type 9. */
void MBMeshShadeType10(MBMeshCtx *c)
{
    MBMeshShadeConst(c);
}

/* 0x800B86B0
 * Type 2/3: the normal (three floats) is taken from the command stream; the shade is the offset plus the scale
 * times the shade value already in the context (set by the walker's lighting step), clamped to 0..255. */
void MBMeshShadeLit(MBMeshCtx *c)
{
    const float *n = GPTR(float, c->cmd);
    float v;
    int high;

    c->nrm[0] = n[0];
    v = gfp_madd(c->shade_scale, c->shade, c->shade_offset, 0x800B86CCu);
    c->nrm[1] = n[1];
    c->cmd = c->cmd + 0xC;
    high = gfp_lt(255.0f, v, 0x800B86E8u);
    c->nrm[2] = n[2];
    if (high)
        v = 255.0f;
    else if (!gfp_le(0.0f, v, 0x800B8704u))
        v = 0.0f;
    c->shade = v;
    /* SWXC1 $f1 in the delay slot of the return (MIPS IV: fs in bits 15:11).  Until 2026-11-26 the port,
     * like MAME 0.289's mips3 interpreter, stored $f0 (+0.0) here instead. */
    cache_pair(G_MESH_SHADE_CACHE, c->shade_slot)[0] = v;
}

/* 0x800B8728
 * Type 0xF: the normal is three floats of the command stream, rotated like type E. */
void MBMeshShadeTypeF(MBMeshCtx *c)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    const float *n = GPTR(float, c->cmd);
    float nx = n[0], ny = n[1], nz = n[2];

    c->cmd = c->cmd + 0xC;
    env_coords(c, nx, ny, nz, env_pc_f, 0);
}

/* 0x800B8890
 * Reuse the shade of the shade slot. */
void MBMeshReuseShade(MBMeshCtx *c)
{
    c->shade = cache_pair(G_MESH_SHADE_CACHE, c->shade_slot)[0];
}

/* ================= texture coordinates ================= */

/* 0x800B88AC
 * New texture coordinates, two floats of the command stream, through the texture animation offset and scale and
 * times w; the raw pair goes to the uv cache. */
void MBMeshNewUvFloat(MBMeshCtx *c)
{
    const float *uv = GPTR(float, c->cmd);
    float w = c->w, u = uv[0], v = uv[1], s, t;
    float *slot;

    c->u_raw = u;
    s = gfp_madd(u, c->uv_scale_s, c->uv_ofs_s, 0x800B88D0u);
    c->v_raw = v;
    t = gfp_madd(v, c->uv_scale_t, c->uv_ofs_t, 0x800B88E8u);
    t = gfp_mul(t, w, 0x800B88F0u);
    c->cmd = c->cmd + 8;
    s = gfp_mul(s, w, 0x800B8900u);
    c->t = t;
    c->s = s;
    slot = cache_pair(G_MESH_UV_CACHE, c->uv_slot);
    slot[0] = c->u_raw;
    slot[1] = c->v_raw;
}

/* 0x800B8930
 * The same for the vertices that also carry u*w and v*w without the animation (s2, t2). */
void MBMeshNewUvFloat2(MBMeshCtx *c)
{
    const float *uv = GPTR(float, c->cmd);
    float u = uv[0], v = uv[1];
    float su, tv, s, t;
    float *slot;

    c->u_raw = u;
    su = gfp_mul(u, c->w, 0x800B895Cu);
    c->v_raw = v;
    tv = gfp_mul(v, c->w, 0x800B896Cu);
    s = gfp_mul(gfp_madd(c->u_raw, c->uv_scale_s, c->uv_ofs_s, 0x800B8978u), c->w, 0x800B897Cu);
    t = gfp_mul(gfp_madd(c->v_raw, c->uv_scale_t, c->uv_ofs_t, 0x800B898Cu), c->w, 0x800B8990u);
    c->cmd = c->cmd + 8;
    c->t = t;
    c->s2 = su;
    c->t2 = tv;
    c->s = s;
    slot = cache_pair(G_MESH_UV_CACHE, c->uv_slot);
    slot[0] = c->u_raw;
    slot[1] = c->v_raw;
}

/* 0x800B89D0
 * Reuse the texture coordinates of the uv slot. */
void MBMeshReuseUv(MBMeshCtx *c)
{
    const float *slot = cache_pair(G_MESH_UV_CACHE, c->uv_slot);
    float s, t;

    c->u_raw = slot[0];
    c->v_raw = slot[1];
    s = gfp_mul(gfp_madd(c->uv_scale_s, c->u_raw, c->uv_ofs_s, 0x800B8A10u), c->w, 0x800B8A14u);
    t = gfp_mul(gfp_madd(c->uv_scale_t, c->v_raw, c->uv_ofs_t, 0x800B8A24u), c->w, 0x800B8A28u);
    c->s = s;
    c->t = t;
}

/* 0x800B8A38
 * Reuse the uv slot, with s2/t2 (u*w, v*w). */
void MBMeshReuseUv2(MBMeshCtx *c)
{
    const float *slot = cache_pair(G_MESH_UV_CACHE, c->uv_slot);
    float u = slot[0], v, su, tv, s, t;

    c->u_raw = u;
    su = gfp_mul(u, c->w, 0x800B8A70u);
    v = slot[1];
    c->v_raw = v;
    tv = gfp_mul(v, c->w, 0x800B8A7Cu);
    s = gfp_mul(gfp_madd(c->uv_scale_s, c->u_raw, c->uv_ofs_s, 0x800B8A8Cu), c->w, 0x800B8A90u);
    t = gfp_mul(gfp_madd(c->uv_scale_t, c->v_raw, c->uv_ofs_t, 0x800B8AA0u), c->w, 0x800B8AA4u);
    c->s2 = su;
    c->t2 = tv;
    c->s = s;
    c->t = t;
}

/* 0x800B8ABC
 * New texture coordinates as two s16 of the command stream (texels). */
void MBMeshNewUvS16(MBMeshCtx *c)
{
    const int16_t *uv = GPTR(int16_t, c->cmd);
    float w = c->w, u, v, s, t;
    float *slot;

    u = gfp_cvt_s_w(uv[0], 0x800B8AD8u);
    c->u_raw = u;
    s = gfp_madd(u, c->uv_scale_s, c->uv_ofs_s, 0x800B8AE4u);
    v = gfp_cvt_s_w(uv[1], 0x800B8AF8u);
    c->v_raw = v;
    t = gfp_mul(gfp_madd(v, c->uv_scale_t, c->uv_ofs_t, 0x800B8B00u), w, 0x800B8B14u);
    c->cmd = c->cmd + 4;
    s = gfp_mul(s, w, 0x800B8B24u);
    c->t = t;
    c->s = s;
    slot = cache_pair(G_MESH_UV_CACHE, c->uv_slot);
    slot[0] = c->u_raw;
    slot[1] = c->v_raw;
}

/* 0x800B8B54
 * Second texture coordinate set as two s16 of the command stream, times w; kept in the shade cache. */
void MBMeshNewUv2S16(MBMeshCtx *c)
{
    const int16_t *uv = GPTR(int16_t, c->cmd);
    float w = c->w, u, v, s2, t2;
    float *slot;

    u = gfp_cvt_s_w(uv[0], 0x800B8B68u);
    c->u2_raw = u;
    v = gfp_cvt_s_w(uv[1], 0x800B8B7Cu);
    c->v2_raw = v;
    t2 = gfp_mul(v, w, 0x800B8B90u);
    c->cmd = c->cmd + 4;
    s2 = gfp_mul(u, w, 0x800B8BA0u);
    c->t2 = t2;
    c->s2 = s2;
    slot = cache_pair(G_MESH_SHADE_CACHE, c->shade_slot);
    slot[0] = c->u2_raw;
    slot[1] = c->v2_raw;
}

/* Second coordinate set of the shade slot times w (two copies: `pc` is the first MUL.S, the second at +0x10). */
static void reuse_uv2_shade(MBMeshCtx *c, uint32_t pc)
{
    const float *slot = cache_pair(G_MESH_SHADE_CACHE, c->shade_slot);
    float s2, t2;

    c->u2_raw = slot[0];
    s2 = gfp_mul(c->u2_raw, c->w, pc);
    c->v2_raw = slot[1];
    t2 = gfp_mul(c->v2_raw, c->w, pc + 0x10u);
    c->s2 = s2;
    c->t2 = t2;
}

/* 0x800B8BD0
 * Reuse the second coordinate set of the shade slot. */
void MBMeshReuseUv2Shade(MBMeshCtx *c)
{
    reuse_uv2_shade(c, 0x800B8C00u);
}

/* 0x800B8C20
 * Type E: take the next byte of aux stream B as the shade slot and reuse its environment coordinates (its own
 * copy of MBMeshReuseUv2Shade). */
void MBMeshShadeReuseE(MBMeshCtx *c)
{
    gaddr b = c->aux_b;

    c->aux_b = b + 1;
    c->shade_slot = GVAR(uint8_t, b);
    reuse_uv2_shade(c, 0x800B8C68u);
}

/* 0x800B8C88
 * Type E with a new normal: compute the coordinates and then take the next byte as the shade slot (MBMeshShadeNextSlot). */
void MBMeshShadeTypeEKeep(MBMeshCtx *c)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    MBMeshShadeTypeE(c);
    MBMeshShadeNextSlot(c);
}

/* 0x800B8CB4
 * Take the next byte of aux stream B as the shade slot; the vertex keeps its texture coordinates as the second set. */
void MBMeshShadeNextSlot(MBMeshCtx *c)
{
    gaddr b = c->aux_b;
    float s = c->s, t = c->t;

    c->aux_b = b + 1;
    c->s2 = s;
    c->t2 = t;
    c->shade_slot = GVAR(uint8_t, b);
}

/* ================= vertex words ================= */

/* 0x800B8CE4
 * Send one vertex to the FIFO: x, y, shade, W, s*w, t*w. */
void MBMeshEmitVertex(MBMeshCtx *c)
{
    gaddr gc = c->gc;
    float *p = GPTR(float, U32(gc + GC_FIFO_PTR));

    p[0] = c->px;
    p[1] = c->py;
    p[2] = c->shade;
    p[3] = c->w;
    p[4] = c->s;
    p[5] = c->t;
    U32(gc + GC_FIFO_PTR) = U32(gc + GC_FIFO_PTR) + 0x18;
    U32(gc + GC_FIFO_ROOM) = U32(gc + GC_FIFO_ROOM) - 0x18;
}

/* 0x800B8D34
 * Send one two-texture vertex: x, y, W, s*w, t*w, s2*w, t2*w. */
void MBMeshEmitVertexUv(MBMeshCtx *c)
{
    gaddr gc = c->gc;
    float *p = GPTR(float, U32(gc + GC_FIFO_PTR));

    p[0] = c->px;
    p[1] = c->py;
    p[2] = c->w;
    p[3] = c->s;
    p[4] = c->t;
    p[5] = c->s2;
    p[6] = c->t2;
    U32(gc + GC_FIFO_PTR) = U32(gc + GC_FIFO_PTR) + 0x1C;
    U32(gc + GC_FIFO_ROOM) = U32(gc + GC_FIFO_ROOM) - 0x1C;
}

/* 0x800B8CDC
 * An empty routine (nothing calls it directly; the clip emitters call the function at 0x80157E80, which the game
 * points at 0x800C1AC0, and a test points it here). */
void MBMeshNop(void)
{
}
