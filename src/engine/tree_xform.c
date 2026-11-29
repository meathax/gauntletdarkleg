/* MB renderer, module mb_tree, part 8 (wave 1): the vertex transforms of the C drawing path.  Each routine turns a
 * vertex list into G_MB_XFORM_VERTS entries (screen position snapped to 1/16 pixel, w, texture coordinates over z) and
 * adds the shade its vertex format asks for.  The projection part is the one of MBXformVertsProject (mb_assets.c);
 * they differ in the source vertex format and the shade:
 *   MBXformVertsLit      24-byte float vertices, one normal each, shade from the light record (diffuse + ambient)
 *   MBXformVertsLitEnv   the same, plus environment-map texture coordinates from the view-space normal
 *   MBXformVertsPrelit   24-byte vertices carrying a pre-lit brightness byte at +0x16
 *   MBXformVertsPrelit2  packed stream (6- and 12-byte entries, 8.8 fixed point positions) with a brightness byte
 *   MBXformVertsChrome   24-byte vertices with 16-bit texture coordinates and one constant shade
 * A vertex whose link half-word is non-zero copies the screen data of the vertex `link` places further on (0x7FFF:
 * skipped); MBXformCopyVertexClip does that when the view-space position is kept (G_MB_CLIP_FLAGS non-zero). */
#include <math.h>
#include "gdl_fp.h"
#include "mb_core.h"
#include "mb_assets.h"
#include "mb_tree.h"
#include "math/gdl_fpx.h"
#include "libm/gdl_libm.h"

#define G_MB_CLIP_FLAGS_ADDR 0x80244F14u /* u32: non-zero = the transforms keep the view-space position */

typedef struct XfCtx {
    float m[12];
    float xscale, yscale, xcenter, ycenter, wscale;
    uint32_t keep;
} XfCtx;

static void xf_setup(XfCtx *c, const float *matrix)
{
    const MBView *v = GPTR(const MBView, GVAR(gaddr, G_MB_CUR_VIEW));
    int i;

    for (i = 0; i < 12; i++)
        c->m[i] = matrix[i];
    c->xscale = v->xscale;
    c->yscale = v->yscale;
    c->xcenter = v->xcenter;
    c->ycenter = v->ycenter;
    c->wscale = v->wscale;
    c->keep = GVAR(uint32_t, G_MB_CLIP_FLAGS_ADDR);
}

/* The screen data of a linked vertex: all of it (with the view-space position) when the position is kept, else only
 * sx, sy and w.  Returns w, which the caller scales the texture coordinates with. */
static float xf_copy(const XfCtx *c, MBXformVert *d, const MBXformVert *from)
{
    if (c->keep != 0)
        return MBXformCopyVertexClip(d, from);
    {
        const uint32_t *fs = (const uint32_t *)from;
        uint32_t *dd = (uint32_t *)d, x = fs[0], ww = fs[5], y;

        dd[0] = x;
        y = fs[1];
        dd[5] = ww;
        dd[1] = y;
        return gdl_bits_float(ww);
    }
}

/* The PCs of the projection instructions of one transform routine, in their raw order (xf_project_fx). */
typedef struct XfPcs {
    uint32_t z_mul, z_madd1, z_madd2, z_add, z_eq, w_div;
    uint32_t x_mul, x_madd1, y_mul, x_madd2, x_add, y_madd1, y_madd2, y_add;
    uint32_t sx_mul, sx_madd, sy_mul, sx_add, sy_madd, sy_add, sx_sub, w_mul, sy_sub;
    unsigned order; /* XF_ORDER_*: the instruction schedule of the routine */
    uint32_t pk[6]; /* XF_ORDER_A_PACKED: CVT.S.W and MUL.S of the 8.8 position y, x, z */
} XfPcs;
/* The schedules: A (Prelit, Chrome) interleaves the x and y rows and the x and y snaps; B (Lit) forms both row
 * products first and snaps x before forming the y product; C (LitEnv) is B with the x row product formed between
 * the z compare and the 1/z division. */
enum { XF_ORDER_A, XF_ORDER_B, XF_ORDER_C, XF_ORDER_A_PACKED };
/* A_PACKED (Prelit2) is A with the 8.8 fixed point position converted inside the z row: y and x before the first
 * product, z before the second. */

/* xf_project with precise FP events: the same values, every FP instruction reported at its raw PC in the raw order
 * (z first; the x and y rows interleaved; the screen snap of x and y interleaved with the w scale). */
static float xf_project_fx(const XfCtx *c, GdlFx *fx, const XfPcs *p, MBXformVert *d, float x, float y, float z,
                           const int16_t *pk)
{
    const float *m = c->m;
    const float snap = 1048576.0f;
    float t, u, vz, vx, vy, w, sx, sy;

    int zero;

    if (p->order == XF_ORDER_A_PACKED) {
        y = FX_MUL(*fx, p->pk[1], FX_CVT_S_W(*fx, p->pk[0], (int32_t)pk[1]), 0.00390625f);
        x = FX_MUL(*fx, p->pk[3], FX_CVT_S_W(*fx, p->pk[2], (int32_t)pk[0]), 0.00390625f);
        t = FX_MUL(*fx, p->z_mul, m[5], y);
        z = FX_MUL(*fx, p->pk[5], FX_CVT_S_W(*fx, p->pk[4], (int32_t)pk[2]), 0.00390625f);
    } else {
        t = FX_MUL(*fx, p->z_mul, m[5], y);
    }
    t = FX_MADD(*fx, p->z_madd1, m[2], x, t);
    t = FX_MADD(*fx, p->z_madd2, m[8], z, t);
    vz = FX_ADD(*fx, p->z_add, t, m[11]);
    zero = FX_EQ(*fx, p->z_eq, vz, 0.0f);
    if (p->order == XF_ORDER_C)
        t = FX_MUL(*fx, p->x_mul, m[3], y);
    w = zero ? 65535.0f : FX_DIV(*fx, p->w_div, 1.0f, vz);
    if (p->order == XF_ORDER_A || p->order == XF_ORDER_A_PACKED) {
        t = FX_MUL(*fx, p->x_mul, m[3], y);
        t = FX_MADD(*fx, p->x_madd1, m[0], x, t);
        u = FX_MUL(*fx, p->y_mul, m[4], y);
        t = FX_MADD(*fx, p->x_madd2, m[6], z, t);
    } else {
        if (p->order == XF_ORDER_B)
            t = FX_MUL(*fx, p->x_mul, m[3], y);
        u = FX_MUL(*fx, p->y_mul, m[4], y);
        t = FX_MADD(*fx, p->x_madd1, m[0], x, t);
        t = FX_MADD(*fx, p->x_madd2, m[6], z, t);
    }
    vx = FX_ADD(*fx, p->x_add, t, m[9]);
    u = FX_MADD(*fx, p->y_madd1, m[1], x, u);
    u = FX_MADD(*fx, p->y_madd2, m[7], z, u);
    vy = FX_ADD(*fx, p->y_add, u, m[10]);
    if (c->keep != 0) {
        d->x = vx;
        d->y = vy;
        d->z = vz;
    }
    t = FX_MUL(*fx, p->sx_mul, vx, w);
    sx = FX_MADD(*fx, p->sx_madd, t, c->xscale, c->xcenter);
    if (p->order == XF_ORDER_A || p->order == XF_ORDER_A_PACKED) {
        u = FX_MUL(*fx, p->sy_mul, vy, w);
        sx = FX_ADD(*fx, p->sx_add, sx, snap);
    } else {
        sx = FX_ADD(*fx, p->sx_add, sx, snap);
        u = FX_MUL(*fx, p->sy_mul, vy, w);
    }
    sy = FX_MADD(*fx, p->sy_madd, u, c->yscale, c->ycenter);
    sy = FX_ADD(*fx, p->sy_add, sy, snap);
    sx = FX_SUB(*fx, p->sx_sub, sx, snap);
    w = FX_MUL(*fx, p->w_mul, w, c->wscale);
    sy = FX_SUB(*fx, p->sy_sub, sy, snap);
    d->w = w;
    d->sx = sx;
    d->sy = sy;
    return w;
}

/* light_dir with precise FP: pc[0..8] are the three row products, then madd / nmadd of each row (the original's
 * order); NMADD.S is the negated MADD.S (one event). */
static void light_dir_fx(const XfCtx *c, GdlFx *fx, const uint32_t *pc, const float *l, float *lx, float *ly, float *lz)
{
    const float *m = c->m;
    float L0 = l[10], L1 = l[11], L2 = l[12];
    float a = FX_MUL(*fx, pc[0], m[1], L1), b = FX_MUL(*fx, pc[1], m[4], L1), d = FX_MUL(*fx, pc[2], m[7], L1);

    a = FX_MADD(*fx, pc[3], m[0], L0, a);
    a = -FX_MADD(*fx, pc[4], m[2], L2, a);
    b = FX_MADD(*fx, pc[5], m[3], L0, b);
    b = -FX_MADD(*fx, pc[6], m[5], L2, b);
    d = FX_MADD(*fx, pc[7], m[6], L0, d);
    d = -FX_MADD(*fx, pc[8], m[8], L2, d);
    *lx = a;
    *ly = b;
    *lz = d;
}

/* lit_shade with precise FP: pc[0..6] = dot product (mul, madd, madd), the 0 clamp, scale * dot + ambient, the 255
 * clamp and the second 0 clamp. */
static float lit_shade_fx(GdlFx *fx, const uint32_t *pc, const float *n, float lx, float ly, float lz, float scale,
                          float ambient)
{
    float dot = FX_MUL(*fx, pc[0], n[1], ly);

    dot = FX_MADD(*fx, pc[1], n[0], lx, dot);
    dot = FX_MADD(*fx, pc[2], n[2], lz, dot);
    if (!FX_LE(*fx, pc[3], 0.0f, dot))
        dot = 0.0f;
    dot = FX_MADD(*fx, pc[4], dot, scale, ambient);
    if (FX_LT(*fx, pc[5], 255.0f, dot))
        return 255.0f;
    if (!FX_LE(*fx, pc[6], 0.0f, dot))
        return 0.0f;
    return dot;
}

/* 0x800A9504
 * Lit transform: the shade is the diffuse light of the vertex normal (list +8, 12 bytes each) for the light record at
 * list +0xC, scaled by list +0x14 times the light's intensity, plus list +0x10. */
static const XfPcs xf_pcs_lit = {
    0x800A96BCu, 0x800A96CCu, 0x800A96D0u, 0x800A96D4u, 0x800A96D8u, 0x800A96F0u,
    0x800A9708u, 0x800A971Cu, 0x800A9718u, 0x800A9720u, 0x800A9724u, 0x800A9728u, 0x800A9730u, 0x800A9738u,
    0x800A9748u, 0x800A9754u, 0x800A975Cu, 0x800A9758u, 0x800A9768u, 0x800A976Cu, 0x800A9770u, 0x800A9778u, 0x800A977Cu,
    XF_ORDER_B,
};
static const uint32_t xf_light_lit[9] = { 0x800A9608u, 0x800A9618u, 0x800A9628u, 0x800A9630u, 0x800A9634u,
                                          0x800A9638u, 0x800A963Cu, 0x800A9640u, 0x800A9644u };
static const uint32_t xf_shade_lit[7] = { 0x800A9798u, 0x800A97A8u, 0x800A97ACu, 0x800A97B0u, 0x800A97BCu, 0x800A97C0u,
                                          0x800A97D4u };
void MBXformVertsLit(gaddr list, const float *matrix)
{
    /* hand mark: one prologue saves s0..s7 and fp and one epilogue restores them on every return path (own_flow.tsv
     * lists it as partial because of the JALR to the copy routine) */
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp */
    FX_DECL(fx);
    XfCtx c;
    const float *l = GPTR(const float, GVAR(gaddr, list + 12));
    float lx, ly, lz, scale, ambient;
    int32_t n = GVAR(int32_t, list + 4);
    gaddr src = GVAR(gaddr, list), nrm = GVAR(gaddr, list + 8), dst = GVAR(gaddr, G_MB_XFORM_VERTS);

    xf_setup(&c, matrix);
    scale = FX_MUL(fx, 0x800A95F8u, GVAR(float, list + 20), l[14]);
    light_dir_fx(&c, &fx, xf_light_lit, l, &lx, &ly, &lz);
    ambient = GVAR(float, list + 16);
    for (; n > 0; n--, src += 0x18, dst += 0x28, nrm += 12) {
        const float *s = GPTR(const float, src);
        MBXformVert *d = GPTR(MBXformVert, dst);
        int16_t link = *(const int16_t *)(s + 5);
        float w;

        if (link != 0) {
            if (link == 0x7FFF)
                continue;
            FX_SYNC(fx);
            w = xf_copy(&c, d, GPTR(const MBXformVert, dst + (uint32_t)(int32_t)link * 0x28u));
        } else {
            w = xf_project_fx(&c, &fx, &xf_pcs_lit, d, s[0], s[1], s[2], 0);
        }
        d->shade = lit_shade_fx(&fx, xf_shade_lit, GPTR(const float, nrm), lx, ly, lz, scale, ambient);
        d->s_over_z = FX_MUL(fx, 0x800A97E4u, s[3], w);
        d->t_over_z = FX_MUL(fx, 0x800A97F0u, s[4], w);
    }
    FX_SYNC(fx);
}

/* 0x800A9878
 * Lit transform with environment mapping: shade as MBXformVertsLit; the texture coordinates come from the normal
 * rotated into view space and normalised: s = (nx / |n| * 56 + 210) * w, t = (-ny / |n| * 166 + 100) * w.  A NaN
 * square root calls the library routine (0x80116EE4); both coordinates are stored after both products. */
static const XfPcs xf_pcs_litenv = {
    0x800A9A34u, 0x800A9A44u, 0x800A9A48u, 0x800A9A4Cu, 0x800A9A5Cu, 0x800A9A70u,
    0x800A9A64u, 0x800A9A80u, 0x800A9A7Cu, 0x800A9A84u, 0x800A9A88u, 0x800A9A94u, 0x800A9A98u, 0x800A9AA0u,
    0x800A9AB0u, 0x800A9ABCu, 0x800A9AC4u, 0x800A9AC0u, 0x800A9AD0u, 0x800A9AD4u, 0x800A9AD8u, 0x800A9AE0u, 0x800A9AE4u,
    XF_ORDER_C,
};
static const uint32_t xf_light_litenv[9] = { 0x800A998Cu, 0x800A999Cu, 0x800A99ACu, 0x800A99B0u, 0x800A99B4u,
                                             0x800A99B8u, 0x800A99BCu, 0x800A99C0u, 0x800A99C4u };
static const uint32_t xf_shade_litenv[7] = { 0x800A9B00u, 0x800A9B10u, 0x800A9B14u, 0x800A9B18u, 0x800A9B28u, 0x800A9B34u,
                                             0x800A9B48u };
void MBXformVertsLitEnv(gaddr list, const float *matrix)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    FX_DECL(fx);
    XfCtx c;
    const float *m;
    const float *l = GPTR(const float, GVAR(gaddr, list + 12));
    float lx, ly, lz, scale, ambient;
    int32_t n = GVAR(int32_t, list + 4);
    gaddr src = GVAR(gaddr, list), nrm = GVAR(gaddr, list + 8), dst = GVAR(gaddr, G_MB_XFORM_VERTS);

    xf_setup(&c, matrix);
    m = c.m;
    scale = FX_MUL(fx, 0x800A9974u, GVAR(float, list + 20), l[14]);
    light_dir_fx(&c, &fx, xf_light_litenv, l, &lx, &ly, &lz);
    ambient = GVAR(float, list + 16);
    for (; n > 0; n--, src += 0x18, dst += 0x28, nrm += 12) {
        const float *s = GPTR(const float, src);
        const float *nv = GPTR(const float, nrm);
        MBXformVert *d = GPTR(MBXformVert, dst);
        int16_t link = *(const int16_t *)(s + 5);
        float w, ex, ey, ez, nx, len2, inv;

        if (link != 0) {
            if (link == 0x7FFF)
                continue;
            FX_SYNC(fx);
            w = xf_copy(&c, d, GPTR(const MBXformVert, dst + (uint32_t)(int32_t)link * 0x28u));
        } else {
            w = xf_project_fx(&c, &fx, &xf_pcs_litenv, d, s[0], s[1], s[2], 0);
        }
        d->shade = lit_shade_fx(&fx, xf_shade_litenv, nv, lx, ly, lz, scale, ambient);
        /* the normal in view space: the three row products, then each row finished in the order y, z, x */
        {
            float a = FX_MUL(fx, 0x800A9B58u, m[4], nv[1]);
            float b = FX_MUL(fx, 0x800A9B60u, m[5], nv[1]);
            float e = FX_MUL(fx, 0x800A9B70u, m[3], nv[1]);

            a = FX_MADD(fx, 0x800A9B74u, m[1], nv[0], a);
            ey = FX_MADD(fx, 0x800A9B78u, m[7], nv[2], a);
            b = FX_MADD(fx, 0x800A9B7Cu, m[2], nv[0], b);
            ez = FX_MADD(fx, 0x800A9B80u, m[8], nv[2], b);
            len2 = FX_MUL(fx, 0x800A9B84u, ey, ey);
            e = FX_MADD(fx, 0x800A9B88u, m[0], nv[0], e);
            ex = FX_MADD(fx, 0x800A9B8Cu, m[6], nv[2], e);
        }
        len2 = FX_MADD(fx, 0x800A9B9Cu, ex, ex, len2);
        len2 = FX_MADD(fx, 0x800A9BA0u, ez, ez, len2);
        if (FX_LT(fx, 0x800A9BA4u, len2, 0.0001f)) {
            inv = 0.0f;
            nx = FX_MUL(fx, 0x800A9BB8u, ex, inv);
        } else {
            float r = FX_SQRT(fx, 0x800A9BACu, len2);

            if (!FX_EQ(fx, 0x800A9BBCu, r, r)) {
                FX_SYNC(fx);
                r = gdl_sqrt(len2);
            }
            inv = FX_DIV(fx, 0x800A9BD8u, 1.0f, r);
            nx = FX_MUL(fx, 0x800A9BDCu, ex, inv);
        }
        {
            float v2 = FX_MUL(fx, 0x800A9BF4u, FX_NEG(ey), inv);
            float u = FX_MADD(fx, 0x800A9BF8u, nx, 56.0f, 210.0f);
            float su, tv;

            su = FX_MUL(fx, 0x800A9C04u, u, w);
            v2 = FX_MADD(fx, 0x800A9C10u, v2, 166.0f, 100.0f);
            tv = FX_MUL(fx, 0x800A9C14u, v2, w);
            d->s_over_z = su;
            d->t_over_z = tv;
        }
    }
    FX_SYNC(fx);
}

/* 0x800A9CA0
 * Pre-lit transform: the shade is the brightness byte at +0x16 of the vertex times list +0x14 plus list +0x10.
 * Precise FP: every FP instruction is reported at its raw PC; a linked vertex calls the copy routine (a call in the
 * original, through a register: MBXformCopyVertexClip or the plain copy at 0x800A9260). */
static const XfPcs xf_pcs_prelit = {
    0x800A9E00u, 0x800A9E10u, 0x800A9E18u, 0x800A9E1Cu, 0x800A9E20u, 0x800A9E38u,
    0x800A9E50u, 0x800A9E5Cu, 0x800A9E68u, 0x800A9E70u, 0x800A9E78u, 0x800A9E80u, 0x800A9E88u, 0x800A9E90u,
    0x800A9EA0u, 0x800A9EA4u, 0x800A9EA8u, 0x800A9EACu, 0x800A9EB0u, 0x800A9EB4u, 0x800A9EB8u, 0x800A9EBCu, 0x800A9EC0u,
};
void MBXformVertsPrelit(gaddr list, const float *matrix)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    FX_DECL(fx);
    XfCtx c;
    int32_t n = GVAR(int32_t, list + 4);
    gaddr src = GVAR(gaddr, list), dst = GVAR(gaddr, G_MB_XFORM_VERTS);
    float ambient, scale;

    xf_setup(&c, matrix);
    ambient = GVAR(float, list + 16);
    scale = GVAR(float, list + 20);
    for (; n > 0; n--, src += 0x18, dst += 0x28) {
        const float *s = GPTR(const float, src);
        MBXformVert *d = GPTR(MBXformVert, dst);
        int16_t link = *(const int16_t *)(s + 5);
        float w, sh;

        if (link != 0) {
            if (link == 0x7FFF)
                continue;
            FX_SYNC(fx);
            w = xf_copy(&c, d, GPTR(const MBXformVert, dst + (uint32_t)(int32_t)link * 0x28u));
        } else {
            w = xf_project_fx(&c, &fx, &xf_pcs_prelit, d, s[0], s[1], s[2], 0);
        }
        d->s_over_z = FX_MUL(fx, 0x800A9ED4u, s[3], w);
        d->t_over_z = FX_MUL(fx, 0x800A9EE0u, s[4], w);
        sh = FX_CVT_S_W(fx, 0x800A9EF0u, (int32_t)*((const uint8_t *)s + 22));
        sh = FX_MADD(fx, 0x800A9EF4u, sh, scale, ambient);
        if (!FX_LE(fx, 0x800A9EF8u, sh, 255.0f))
            sh = 255.0f;
        if (!FX_LE(fx, 0x800A9F00u, 0.0f, sh))
            sh = 0.0f;
        d->shade = sh;
    }
    FX_SYNC(fx);
}

/* 0x800A9F7C
 * Pre-lit transform of a packed stream.  Each entry starts with a byte: 0 = a full vertex of 12 bytes (+1 brightness,
 * +2 s, +4 t as 16-bit values with two fractional bits; +6, +8, +10 the position as 8.8 fixed point), else a 6-byte
 * link that copies the screen data of the vertex that many places back.  The shade is the brightness times list
 * +0x14 plus list +0x10. */
static const XfPcs xf_pcs_prelit2 = {
    0x800AA0FCu, 0x800AA110u, 0x800AA118u, 0x800AA11Cu, 0x800AA120u, 0x800AA138u,
    0x800AA14Cu, 0x800AA154u, 0x800AA15Cu, 0x800AA164u, 0x800AA16Cu, 0x800AA174u, 0x800AA17Cu, 0x800AA188u,
    0x800AA198u, 0x800AA19Cu, 0x800AA1A0u, 0x800AA1A4u, 0x800AA1A8u, 0x800AA1ACu, 0x800AA1B0u, 0x800AA1B4u, 0x800AA1B8u,
    XF_ORDER_A_PACKED,
    { 0x800AA0DCu, 0x800AA0E0u, 0x800AA0ECu, 0x800AA0F0u, 0x800AA104u, 0x800AA10Cu },
};
void MBXformVertsPrelit2(gaddr list, const float *matrix)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    FX_DECL(fx);
    XfCtx c;
    float ambient = GVAR(float, list + 16), scale = GVAR(float, list + 20);
    int32_t n = GVAR(int32_t, list + 4);
    gaddr src = GVAR(gaddr, list), dst = GVAR(gaddr, G_MB_XFORM_VERTS);

    xf_setup(&c, matrix);
    for (; n > 0; n--, dst += 0x28) {
        const uint8_t *s = GPTR(const uint8_t, src);
        MBXformVert *d = GPTR(MBXformVert, dst);
        uint32_t back = s[0];
        float w, sh;

        if (back != 0) {
            FX_SYNC(fx);
            w = xf_copy(&c, d, GPTR(const MBXformVert, dst - back * 0x28u));
        } else {
            int16_t pos[3];

            pos[0] = *(const int16_t *)(s + 6);
            pos[1] = *(const int16_t *)(s + 8);
            pos[2] = *(const int16_t *)(s + 10);
            w = xf_project_fx(&c, &fx, &xf_pcs_prelit2, d, 0.0f, 0.0f, 0.0f, pos);
        }
        w = FX_MUL(fx, 0x800AA1D0u, w, 0.25f);
        d->s_over_z = FX_MUL(fx, 0x800AA1E0u, FX_CVT_S_W(fx, 0x800AA1DCu, (int32_t)*(const int16_t *)(s + 2)), w);
        d->t_over_z = FX_MUL(fx, 0x800AA1F4u, FX_CVT_S_W(fx, 0x800AA1F0u, (int32_t)*(const int16_t *)(s + 4)), w);
        sh = FX_MADD(fx, 0x800AA208u, FX_CVT_S_W(fx, 0x800AA204u, (int32_t)s[1]), scale, ambient);
        if (!FX_LE(fx, 0x800AA20Cu, sh, 255.0f))
            sh = 255.0f;
        if (!FX_LE(fx, 0x800AA214u, 0.0f, sh))
            sh = 0.0f;
        d->shade = sh;
        src += (s[0] == 0) ? 12u : 6u;
    }
    FX_SYNC(fx);
}

/* 0x800AA2A4
 * Chrome transform: texture coordinates are the vertex's 16-bit values (+0xC, +0xE, two fractional bits) times w, and
 * every vertex gets the constant shade list +0x14 (stored between the t product and its store, as the original). */
static const XfPcs xf_pcs_chrome = {
    0x800AA3E8u, 0x800AA3F8u, 0x800AA3FCu, 0x800AA400u, 0x800AA408u, 0x800AA420u,
    0x800AA438u, 0x800AA444u, 0x800AA450u, 0x800AA458u, 0x800AA45Cu, 0x800AA464u, 0x800AA468u, 0x800AA470u,
    0x800AA480u, 0x800AA484u, 0x800AA488u, 0x800AA48Cu, 0x800AA490u, 0x800AA494u, 0x800AA498u, 0x800AA49Cu, 0x800AA4A0u,
};
void MBXformVertsChrome(gaddr list, const float *matrix)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    FX_DECL(fx);
    XfCtx c;
    float shade = GVAR(float, list + 20);
    int32_t n = GVAR(int32_t, list + 4);
    gaddr src = GVAR(gaddr, list), dst = GVAR(gaddr, G_MB_XFORM_VERTS);

    xf_setup(&c, matrix);
    for (; n > 0; n--, src += 0x18, dst += 0x28) {
        const float *s = GPTR(const float, src);
        MBXformVert *d = GPTR(MBXformVert, dst);
        int16_t link = *(const int16_t *)((const uint8_t *)s + 20);
        float w, tz;

        if (link != 0) {
            if (link == 0x7FFF)
                continue;
            FX_SYNC(fx);
            w = xf_copy(&c, d, GPTR(const MBXformVert, dst + (uint32_t)(int32_t)link * 0x28u));
        } else {
            w = xf_project_fx(&c, &fx, &xf_pcs_chrome, d, s[0], s[1], s[2], 0);
        }
        w = FX_MUL(fx, 0x800AA4B8u, w, 0.25f);
        d->s_over_z = FX_MUL(fx, 0x800AA4C8u, FX_CVT_S_W(fx, 0x800AA4C4u, (int32_t)*(const int16_t *)((const uint8_t *)s + 12)), w);
        tz = FX_MUL(fx, 0x800AA4DCu, FX_CVT_S_W(fx, 0x800AA4D8u, (int32_t)*(const int16_t *)((const uint8_t *)s + 14)), w);
        d->shade = shade;
        d->t_over_z = tz;
    }
    FX_SYNC(fx);
}
