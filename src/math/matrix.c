/* 3x4 matrix helpers. */
#include "gdl_fp.h"
#include "gdl_math.h"
#include "math/gdl_fpx.h"
#include "engine/gdl_engine.h"

/* 0x800C61B8 */
void MatCopy3x4(const float *src, float *dst)
{
    for (int row = 0; row < 4; row++)
        for (int col = 0; col < 3; col++)
            dst[row * 3 + col] = src[row * 3 + col];
}

/* 0x800C6200 */
void MatCopy3x3(const float *src, float *dst)
{
    for (int row = 0; row < 3; row++)
        for (int col = 0; col < 3; col++)
            dst[row * 3 + col] = src[row * 3 + col];
}

/* 0x800C62BC */
void Mat3TransposeInPlace(float *m)
{
    float m1 = m[1], m3 = m[3], m6 = m[6], m7 = m[7];
    m[3] = m1;
    m[6] = m[2];
    float m5 = m[5];
    m[1] = m3;
    m[2] = m6;
    m[5] = m7;
    m[7] = m5;
}

/* 0x800C62F0 */
void Mat3Transpose(const float *src, float *dst)
{
    dst[0] = src[0];
    dst[1] = src[3];
    dst[2] = src[6];
    dst[3] = src[1];
    dst[4] = src[4];
    dst[5] = src[7];
    dst[6] = src[2];
    dst[7] = src[5];
    dst[8] = src[8];
}

/* 0x800C6434  dst[row][col] = src[row][col] * scale[col]; each product is stored before the next element is read
 * (the MUL.S at 0x800C6454). */
void Mat3ScaleColumns(const float *src, float *dst, const float *scale)
{
    FX_DECL(fx);
    for (int row = 0; row < 3; row++)
        for (int col = 0; col < 3; col++)
            dst[row * 3 + col] = FX_MUL(fx, 0x800C6454u, src[row * 3 + col], scale[col]);
    FX_SYNC(fx);
}

/* One row of a product by the rotation of parent (p0..p8): x = (l1 * p3 + l0 * p0) + l2 * p6, likewise y and z, in the
 * order of the original: the three products with l1 first, then the multiply-adds of x, y and z.  pc[0..2] are the
 * MUL.S, pc[3..8] the MADD.S of the row.  The three results are stored after all nine operations. */
static void concat_row(GdlFx *fx, const float *p, float l0, float l1, float l2, float *out, const uint32_t *pc)
{
    float x = FX_MUL(*fx, pc[0], l1, p[3]);
    float y = FX_MUL(*fx, pc[1], l1, p[4]);
    float z = FX_MUL(*fx, pc[2], l1, p[5]);
    x = FX_MADD(*fx, pc[3], l0, p[0], x);
    x = FX_MADD(*fx, pc[4], l2, p[6], x);
    y = FX_MADD(*fx, pc[5], l0, p[1], y);
    y = FX_MADD(*fx, pc[6], l2, p[7], y);
    z = FX_MADD(*fx, pc[7], l0, p[2], z);
    z = FX_MADD(*fx, pc[8], l2, p[8], z);
    out[0] = x;
    out[1] = y;
    out[2] = z;
}

/* The translation row (l0, l1, l2 = local[9..11]): out[9] = ((l1 * p3 + l0 * p0) + l2 * p6) + parent[9] etc.  The
 * original interleaves the three sums; parent[10] and parent[11] are read after out[9] and out[10] are stored.
 * pc[] are the addresses of: mul x, mul y, madd x, madd x, add x, mul z, madd y, madd y, add y, madd z, madd z, add z. */
static void concat_translation(GdlFx *fx, const float *p, const float *parent, float l0, float l1, float l2, float *out,
                               const uint32_t *pc)
{
    float x = FX_MUL(*fx, pc[0], l1, p[3]);
    float y = FX_MUL(*fx, pc[1], l1, p[4]);
    x = FX_MADD(*fx, pc[2], l0, p[0], x);
    x = FX_MADD(*fx, pc[3], l2, p[6], x);
    x = FX_ADD(*fx, pc[4], x, parent[9]);
    float z = FX_MUL(*fx, pc[5], l1, p[5]);
    y = FX_MADD(*fx, pc[6], l0, p[1], y);
    out[9] = x;
    y = FX_MADD(*fx, pc[7], l2, p[7], y);
    y = FX_ADD(*fx, pc[8], y, parent[10]);
    z = FX_MADD(*fx, pc[9], l0, p[2], z);
    out[10] = y;
    z = FX_MADD(*fx, pc[10], l2, p[8], z);
    z = FX_ADD(*fx, pc[11], z, parent[11]);
    out[11] = z;
}

/* 0x800C698C  out = local * parent (row vectors), translation included.
 * The rotation of parent is read once up front; each row of local is read
 * just before that row of out is written; the translation of parent is read
 * one element at a time, each after the previous element of out was stored. */
void MatConcat3x4(const float *parent, const float *local, float *out)
{
    static const uint32_t row_pc[3][9] = {
        { 0x800C69A4u, 0x800C69B4u, 0x800C69C4u, 0x800C69C8u, 0x800C69CCu, 0x800C69D0u, 0x800C69D4u, 0x800C69D8u, 0x800C69DCu },
        { 0x800C69F0u, 0x800C69F4u, 0x800C6A00u, 0x800C6A04u, 0x800C6A08u, 0x800C6A0Cu, 0x800C6A10u, 0x800C6A14u, 0x800C6A18u },
        { 0x800C6A2Cu, 0x800C6A30u, 0x800C6A3Cu, 0x800C6A40u, 0x800C6A44u, 0x800C6A48u, 0x800C6A4Cu, 0x800C6A50u, 0x800C6A54u },
    };
    static const uint32_t translation_pc[12] = { 0x800C6A68u, 0x800C6A78u, 0x800C6A7Cu, 0x800C6A80u, 0x800C6A84u, 0x800C6A88u,
                                                 0x800C6A8Cu, 0x800C6A98u, 0x800C6A9Cu, 0x800C6AA0u, 0x800C6AACu, 0x800C6AB0u };
    FX_DECL(fx);
    float p[9];

    for (int i = 0; i < 9; i++)
        p[i] = parent[i];
    for (int row = 0; row < 3; row++)
        concat_row(&fx, p, local[row * 3], local[row * 3 + 1], local[row * 3 + 2], out + row * 3, row_pc[row]);
    concat_translation(&fx, p, parent, local[9], local[10], local[11], out, translation_pc);
    FX_SYNC(fx);
}

/* 0x800C6ABC  As MatConcat3x4, with row r of the rotation of local multiplied
 * by scale[r] first (three MUL.S, 8 bytes apart, before the row).  The translation row is not scaled.  The rotation
 * of parent is read after the first row of local is scaled. */
void MatConcat3x4Scaled(const float *parent, const float *local, float *out, const float *scale)
{
    static const uint32_t scale_pc[3] = { 0x800C6AC4u, 0x800C6B34u, 0x800C6B80u };
    static const uint32_t row_pc[3][9] = {
        { 0x800C6AE4u, 0x800C6AF4u, 0x800C6B04u, 0x800C6B08u, 0x800C6B0Cu, 0x800C6B10u, 0x800C6B14u, 0x800C6B18u, 0x800C6B1Cu },
        { 0x800C6B48u, 0x800C6B4Cu, 0x800C6B50u, 0x800C6B54u, 0x800C6B58u, 0x800C6B5Cu, 0x800C6B60u, 0x800C6B64u, 0x800C6B68u },
        { 0x800C6B94u, 0x800C6B98u, 0x800C6B9Cu, 0x800C6BA0u, 0x800C6BA4u, 0x800C6BA8u, 0x800C6BACu, 0x800C6BB0u, 0x800C6BB4u },
    };
    static const uint32_t translation_pc[12] = { 0x800C6BC8u, 0x800C6BD8u, 0x800C6BDCu, 0x800C6BE0u, 0x800C6BE4u, 0x800C6BE8u,
                                                 0x800C6BECu, 0x800C6BF8u, 0x800C6BFCu, 0x800C6C00u, 0x800C6C0Cu, 0x800C6C10u };
    FX_DECL(fx);
    float p[9];

    for (int row = 0; row < 3; row++) {
        const float s = scale[row];
        const float l0 = FX_MUL(fx, scale_pc[row], local[row * 3], s);
        const float l1 = FX_MUL(fx, scale_pc[row] + 8u, local[row * 3 + 1], s);
        const float l2 = FX_MUL(fx, scale_pc[row] + 16u, local[row * 3 + 2], s);
        if (row == 0)
            for (int i = 0; i < 9; i++)
                p[i] = parent[i];
        concat_row(&fx, p, l0, l1, l2, out + row * 3, row_pc[row]);
    }
    concat_translation(&fx, p, parent, local[9], local[10], local[11], out, translation_pc);
    FX_SYNC(fx);
}

/* out[i] = (v1 * m[i1] + v0 * m[i0]) + v2 * m[i2] for the three rows of a vector product; each result is stored before
 * the next row of m is read.  pc is the address of the first MUL.S; every copy of the routine has the same layout:
 * MUL.S, MADD.S at +0x10 and +0x14 for the first row, then +0x20 / +0x2C / +0x30 and +0x3C / +0x48 / +0x4C. */
static void rotate_rows(const float *v, float *out, const float *m, const int idx[9], uint32_t pc)
{
    static const uint32_t off[9] = { 0x00u, 0x10u, 0x14u, 0x20u, 0x2Cu, 0x30u, 0x3Cu, 0x48u, 0x4Cu };
    FX_DECL(fx);
    const float v1 = v[1], v0 = v[0], v2 = v[2];

    for (int row = 0; row < 3; row++) {
        float t = FX_MUL(fx, pc + off[row * 3], v1, m[idx[row * 3 + 1]]);
        t = FX_MADD(fx, pc + off[row * 3 + 1], v0, m[idx[row * 3]], t);
        out[row] = FX_MADD(fx, pc + off[row * 3 + 2], v2, m[idx[row * 3 + 2]], t);
    }
    FX_SYNC(fx);
}

/* 0x800C6DBC  out = M * v (v as a column): rotates by the transpose, i.e.
 * the inverse rotation for an orthonormal matrix. */
void MatRotateVecInverse(const float *v, float *out, const float *m)
{
    static const int idx[9] = { 0, 1, 2, 3, 4, 5, 6, 7, 8 };
    rotate_rows(v, out, m, idx, 0x800C6DC8u);
}

/* 0x800C6E98  out = v * M (rotation only). */
void MatRotateVec(const float *v, float *out, const float *m)
{
    static const int idx[9] = { 0, 3, 6, 1, 4, 7, 2, 5, 8 };
    rotate_rows(v, out, m, idx, 0x800C6EA4u);
}

/* 0x800C710C  Instruction-for-instruction the same routine as MatRotateVec;
 * the game links both copies and calls each from different modules. */
void MatRotateVec2(const float *v, float *out, const float *m)
{
    static const int idx[9] = { 0, 3, 6, 1, 4, 7, 2, 5, 8 };
    rotate_rows(v, out, m, idx, 0x800C7118u);
}

/* 0x800C7090  out = v * M + translation: ((v1 * m[3] + v0 * m[0]) + v2 * m[6]) + m[9] etc. */
void MatTransformPoint(const float *v, float *out, const float *m)
{
    static const uint32_t pc[3][4] = { { 0x800C7098u, 0x800C70A8u, 0x800C70B4u, 0x800C70B8u },
                                       { 0x800C70C4u, 0x800C70CCu, 0x800C70D8u, 0x800C70DCu },
                                       { 0x800C70E8u, 0x800C70F0u, 0x800C70FCu, 0x800C7100u } };
    FX_DECL(fx);
    const float v1 = v[1], v0 = v[0], v2 = v[2];

    for (int col = 0; col < 3; col++) {
        float t = FX_MUL(fx, pc[col][0], v1, m[3 + col]);
        t = FX_MADD(fx, pc[col][1], v0, m[col], t);
        t = FX_MADD(fx, pc[col][2], v2, m[6 + col], t);
        out[col] = FX_ADD(fx, pc[col][3], t, m[9 + col]);
    }
    FX_SYNC(fx);
}

/* 0x800C7170  out = (v - translation) * transpose(M): world to local for an
 * orthonormal matrix.  The third difference is taken after the first product. */
void MatInverseTransformPoint(const float *v, float *out, const float *m)
{
    FX_DECL(fx);
    const float d0 = FX_SUB(fx, 0x800C7178u, v[0], m[9]);
    const float d1 = FX_SUB(fx, 0x800C7184u, v[1], m[10]);
    float t = FX_MUL(fx, 0x800C7194u, d1, m[1]);
    const float d2 = FX_SUB(fx, 0x800C7198u, v[2], m[11]);

    t = FX_MADD(fx, 0x800C71A4u, d0, m[0], t);
    out[0] = FX_MADD(fx, 0x800C71A8u, d2, m[2], t);
    t = FX_MUL(fx, 0x800C71B4u, d1, m[4]);
    t = FX_MADD(fx, 0x800C71C0u, d0, m[3], t);
    out[1] = FX_MADD(fx, 0x800C71C4u, d2, m[5], t);
    t = FX_MUL(fx, 0x800C71D0u, d1, m[7]);
    t = FX_MADD(fx, 0x800C71DCu, d0, m[6], t);
    out[2] = FX_MADD(fx, 0x800C71E0u, d2, m[8], t);
    FX_SYNC(fx);
}

/* 0x800C633C  Inverse of a rigid transform (orthonormal rotation plus
 * translation): the rotation is transposed and the translation becomes
 * -(translation * transpose).  The translation of m is read after the
 * rotation of out is stored, and again after each element is stored.  Each element is
 * NMADD: -(m11 * m[r+2] + (m9 * m[r] + m10 * m[r+1])), the product with m10 first. */
void MatInverseRigid(const float *m, float *out)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    FX_DECL(fx);
    Mat3Transpose(m, out);
    for (int i = 0; i < 3; i++) {
        const uint32_t pc = 0x800C6364u + 0x28u * (uint32_t)i;
        float t = FX_MUL(fx, pc, m[10], m[3 * i + 1]);
        t = FX_MADD(fx, pc + 0x10u, m[9], m[3 * i], t);
        out[9 + i] = -FX_MADD(fx, pc + 0x14u, m[11], m[3 * i + 2], t);
    }
    FX_SYNC(fx);
}

/* 0x800C85C0  Transform a point by m and project it to integer screen
 * coordinates of the current view.  Points nearer than z = 1 are not divided.
 * The current view pointer is read again for y, after out_xy[0] is stored. */
void MatProjectPoint(const float *m, const float *point, int16_t *out_xy)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    float p[3];
    float w = 1.0f;
    const MBView *view;

    FX_DECL(fx);

    MatTransformPoint(point, p, m);
    if (!FX_LT(fx, 0x800C85F0u, p[2], 1.0f))
        w = FX_DIV(fx, 0x800C85F8u, 1.0f, p[2]);

    view = GPTR(const MBView, GVAR(gaddr, G_MB_CUR_VIEW));
    out_xy[0] = (int16_t)FX_TRUNC_W(fx, 0x800C8618u,
                                    FX_MADD(fx, 0x800C8614u, FX_MUL(fx, 0x800C8608u, p[0], w), view->xscale, view->xcenter));
    view = GPTR(const MBView, GVAR(gaddr, G_MB_CUR_VIEW));
    out_xy[1] = (int16_t)FX_TRUNC_W(fx, 0x800C863Cu,
                                    FX_MADD(fx, 0x800C8638u, FX_MUL(fx, 0x800C862Cu, p[1], w), view->yscale, view->ycenter));
    FX_SYNC(fx);
}
