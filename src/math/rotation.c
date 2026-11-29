/* Rotations: in-place axis rotations of a matrix, matrices from and to
 * angle triples, orthonormalisation, look-along. */
#include "gdl_fp.h"
#include "gdl_math.h"
#include "libm/gdl_libm.h"
#include "math/gdl_fpx.h"

#define HALF_PI gdl_bits_float(0x3FC90FDBu)
#define ANGLE_EPSILON 0.0001f /* 0x38D1B717 */

/* The compiler's inline square root: the sqrt.s instruction (at pc), the C.EQ.S of the result with itself (pc + 4) and
 * the library routine called only if the result is a NaN.  The operand is a sum of squares: a NaN result needs a NaN
 * operand, which traps at the sqrt.s unless the Invalid trap is masked. */
static inline float sqrt_inline(GdlFx *fx, float x, uint32_t pc)
{
    float r = FX_SQRT(*fx, pc, x);
    if (!FX_EQ(*fx, pc + 4u, r, r)) {
        FX_SYNC(*fx);
        r = gdl_sqrtf(x);
    }
    return r;
}

/* Rotate the element pairs (m[a], m[b]), stepping `stride` floats three
 * times: with stride 3 the pair is two columns, with stride 1 two rows.
 * Angles smaller than 0.0001 rad leave the matrix untouched.  All six routines have the same layout; fn is the
 * first instruction. */
static inline void rotate_pairs(float angle, float *m, int a, int b, int stride, uint32_t fn)
{
    FX_DECL(fx);
    float s, c;

    if (FX_LT(fx, fn + 0x24u, __builtin_fabsf(angle), ANGLE_EPSILON)) {
        FX_SYNC(fx);
        return;
    }
    FX_SYNC(fx);
    s = gdl_sinf(angle);
    c = gdl_cosf(angle);
    for (int i = 0; i < 3; i++) {
        float ma = m[a];
        float as = FX_MUL(fx, fn + 0x54u, ma, s);
        float mb = m[b];
        float bs = FX_MUL(fx, fn + 0x5Cu, mb, s);
        const float nb = FX_MADD(fx, fn + 0x68u, mb, c, as);
        const float na = FX_MSUB(fx, fn + 0x6Cu, ma, c, bs);
        m[b] = nb;
        m[a] = na;
        m += stride;
    }
    FX_SYNC(fx);
}

/* 0x800C6614  Rotate columns 0 and 2 (about Y, applied after the matrix). */
void MatRotateYPost(float angle, float *m) { GDL_SAVED_OWN(0x00010000u); rotate_pairs(angle, m, 0, 2, 3, 0x800C6614u); }
/* 0x800C66A8  Rotate columns 1 and 2 (about X, applied after the matrix). */
void MatRotateXPost(float angle, float *m) { GDL_SAVED_OWN(0x00010000u); rotate_pairs(angle, m, 1, 2, 3, 0x800C66A8u); }
/* 0x800C673C  Rotate columns 0 and 1 (about Z, applied after the matrix). */
void MatRotateZPost(float angle, float *m) { GDL_SAVED_OWN(0x00010000u); rotate_pairs(angle, m, 0, 1, 3, 0x800C673Cu); }
/* 0x800C67D0  Rotate rows 0 and 2 (about Y, applied before the matrix). */
void MatRotateY(float angle, float *m) { GDL_SAVED_OWN(0x00010000u); rotate_pairs(angle, m, 0, 6, 1, 0x800C67D0u); }
/* 0x800C6864  Rotate rows 1 and 2 (about X, applied before the matrix). */
void MatRotateX(float angle, float *m) { GDL_SAVED_OWN(0x00010000u); rotate_pairs(angle, m, 3, 6, 1, 0x800C6864u); }
/* 0x800C68F8  Rotate rows 0 and 1 (about Z, applied before the matrix). */
void MatRotateZ(float angle, float *m) { GDL_SAVED_OWN(0x00010000u); rotate_pairs(angle, m, 0, 3, 1, 0x800C68F8u); }

/* 0x800C6598  Apply the rotations angles[1] about Y, angles[0] about X and
 * angles[2] about Z, in that order, skipping angles that are exactly zero.
 * Each angle is read after the previous rotation was applied. */
void MatRotateYXZ(const float *angles, float *m)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    FX_DECL(fx);
    float a;

    a = angles[1];
    if (!FX_EQ(fx, 0x800C65B8u, a, 0.0f)) {
        FX_SYNC(fx);
        MatRotateY(a, m);
    }
    a = angles[0];
    if (!FX_EQ(fx, 0x800C65D0u, a, 0.0f)) {
        FX_SYNC(fx);
        MatRotateX(a, m);
    }
    a = angles[2];
    if (!FX_EQ(fx, 0x800C65E8u, a, 0.0f)) {
        FX_SYNC(fx);
        MatRotateZ(a, m);
    }
    FX_SYNC(fx);
}

/* 0x800C64E4  Make the rotation orthonormal: normalise rows 0 and 2, then
 * row 1 = row 2 x row 0. */
void MatOrthonormalize(float *m)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    FX_DECL(fx);
    VecNormalize(m);
    VecNormalize(m + 6);
    const float a = FX_MUL(fx, 0x800C6508u, m[8], m[1]);
    const float b = FX_MUL(fx, 0x800C6518u, m[6], m[2]);
    const float c = FX_MUL(fx, 0x800C6528u, m[7], m[0]);
    const float m0 = m[0];
    m[3] = FX_MSUB(fx, 0x800C652Cu, m[7], m[2], a);
    m[4] = FX_MSUB(fx, 0x800C6544u, m[8], m0, b);
    m[5] = FX_MSUB(fx, 0x800C654Cu, m[6], m[1], c);
    FX_SYNC(fx);
}

/* 0x800C6564  MatOrthonormalize on the columns instead of the rows. */
void MatOrthonormalizeColumns(float *m)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    Mat3TransposeInPlace(m);
    MatOrthonormalize(m);
    Mat3TransposeInPlace(m);
}

/* 0x800C748C  Build a rotation whose third row points along dir.
 *  - dir shorter than about 0.03 (squared length below 0.001): identity;
 *  - no up vector: from pitch and yaw angles (the pitch angle is halved, as
 *    in the original);
 *  - otherwise row 1 = dir x up and row 0 = row 1 x row 2, both normalised.
 * m[6] is stored before dir[1] and dir[2] are read.  Each cross product element is MSUB(a * b - (c * d)); in the
 * second cross product the three products are formed before the first element is stored. */
void MatLookAlong(float *m, const float *dir, const float *up)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    FX_DECL(fx);
    float d0 = dir[0];
    float d2 = dir[2];
    float len_sq = FX_MUL(fx, 0x800C74ACu, dir[1], dir[1]);
    float angles[3];

    len_sq = FX_MADD(fx, 0x800C74C4u, d0, d0, len_sq);
    len_sq = FX_MADD(fx, 0x800C74C8u, d2, d2, len_sq);
    if (FX_LT(fx, 0x800C74CCu, len_sq, gdl_bits_float(0x3A83126Fu))) { /* 0.001 */
        FX_SYNC(fx);
        MatCopy3x3(GPTR(const float, G_MAT_IDENTITY3), m);
        return;
    }
    FX_SYNC(fx);
    if (up == 0) {
        const float horizontal = ApproxLength2D(d0, d2);
        const float pitch = gdl_atan2f(dir[1], horizontal);
        angles[0] = FX_MUL(fx, 0x800C7514u, pitch, 0.5f);
        FX_SYNC(fx);
        angles[1] = gdl_atan2f(dir[0], dir[2]);
        angles[2] = 0.0f;
        MatFromAngles(m, angles);
        return;
    }
    m[6] = d0;
    m[7] = dir[1];
    m[8] = dir[2];
    VecNormalize(m + 6);
    float t = FX_MUL(fx, 0x800C7564u, m[8], up[1]);
    const float m6 = m[6];
    m[3] = FX_MSUB(fx, 0x800C7570u, m[7], up[2], t);
    t = FX_MUL(fx, 0x800C7580u, m6, up[2]);
    const float m7 = m[7];
    m[4] = FX_MSUB(fx, 0x800C758Cu, m[8], up[0], t);
    t = FX_MUL(fx, 0x800C759Cu, m7, up[0]);
    m[5] = FX_MSUB(fx, 0x800C75ACu, m[6], up[1], t);
    FX_SYNC(fx);
    VecNormalize(m + 3);
    const float a = FX_MUL(fx, 0x800C75C0u, m[5], m[7]);
    const float b = FX_MUL(fx, 0x800C75D0u, m[3], m[8]);
    const float c = FX_MUL(fx, 0x800C75E0u, m[4], m[6]);
    const float m8 = m[8], m6b = m[6];
    m[0] = FX_MSUB(fx, 0x800C75E4u, m[4], m8, a);
    m[1] = FX_MSUB(fx, 0x800C75FCu, m[5], m6b, b);
    m[2] = FX_MSUB(fx, 0x800C7604u, m[3], m[7], c);
    FX_SYNC(fx);
}

/* 0x800C767C  Heading and elevation of a direction:
 * *yaw = atan2(x, z), *pitch = atan2(y, horizontal length).  v is read again
 * after *yaw is stored. */
void VecToYawPitch(const float *v, float *yaw, float *pitch)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    *yaw = gdl_atan2f(v[0], v[2]);
    *pitch = gdl_atan2f(v[1], ApproxLength2D(v[0], v[2]));
}

/* 0x800C76E0  The same with the axes permuted: *a = atan2(y, z),
 * *b = atan2(x, length in the y-z plane). */
void VecToAnglesYZ(const float *v, float *a, float *b)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    *a = gdl_atan2f(v[1], v[2]);
    *b = gdl_atan2f(v[0], ApproxLength2D(v[1], v[2]));
}

/* The three matrix-from-angles routines read all three angles (cosine, then
 * sine of each) before they store anything, and use the engine's fast sine. */

/* 0x800C77F0  Rotation with third row (s1, s0 c1, c0 c1).  The products are in the order of the original, which
 * interleaves them with the stores (m[6], m[0], m[1], m[4], m[7], m[3], m[8], m[2], m[5]). */
void MatFromAngles2(float *m, const float *angles)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    FX_DECL(fx);
    float c0 = FastCos(angles[0]);
    float s0 = FastSin(angles[0]);
    float c1 = FastCos(angles[1]);
    float s1 = FastSin(angles[1]);
    float c2 = FastCos(angles[2]);
    float s2 = FastSin(angles[2]);
    float ns0 = -s0, ns1 = -s1, ns2 = -s2;

    float t = FX_MUL(fx, 0x800C7868u, ns0, ns1);
    float m4 = FX_MUL(fx, 0x800C786Cu, c0, c2);
    const float m0 = FX_MUL(fx, 0x800C7870u, c1, c2);
    const float c0ns2 = FX_MUL(fx, 0x800C7878u, c0, ns2);
    const float m7 = FX_MUL(fx, 0x800C787Cu, s0, c1);
    m4 = FX_MADD(fx, 0x800C7880u, t, ns2, m4);
    const float u = FX_MUL(fx, 0x800C7888u, c0, ns1);
    const float m3 = FX_MUL(fx, 0x800C7890u, -c1, ns2);
    float m2 = FX_MUL(fx, 0x800C7894u, ns0, ns2);
    m[6] = s1;
    const float m1 = FX_MADD(fx, 0x800C789Cu, -t, c2, c0ns2);
    m[0] = m0;
    float m5 = FX_MUL(fx, 0x800C78A4u, ns0, c2);
    m[1] = m1;
    m[4] = m4;
    m[7] = m7;
    const float m8 = FX_MUL(fx, 0x800C78B4u, c0, c1);
    m2 = FX_MADD(fx, 0x800C78B8u, u, c2, m2);
    m5 = FX_MADD(fx, 0x800C78BCu, u, s2, m5);
    m[3] = m3;
    m[8] = m8;
    m[2] = m2;
    m[5] = m5;
    FX_SYNC(fx);
}

/* 0x800C78F8  Rotation with third column (-s1, -s0 c1, c0 c1); undone by
 * MatToAngles3.  Order of the original as in MatFromAngles2. */
void MatFromAngles3(float *m, const float *angles)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    FX_DECL(fx);
    float c0 = FastCos(angles[0]);
    float ns0 = -FastSin(angles[0]);
    float c1 = FastCos(angles[1]);
    float ns1 = -FastSin(angles[1]);
    float c2 = FastCos(angles[2]);
    float s2 = FastSin(angles[2]);
    float nc2 = -c2, ns2 = -s2;

    const float t = FX_MUL(fx, 0x800C796Cu, nc2, ns1);
    const float m0 = FX_MUL(fx, 0x800C7970u, c2, c1);
    const float m1 = FX_MUL(fx, 0x800C7978u, ns2, c1);
    const float m5 = FX_MUL(fx, 0x800C797Cu, c1, ns0);
    const float m8 = FX_MUL(fx, 0x800C7980u, c1, c0);
    const float t_ns0 = FX_MUL(fx, 0x800C7984u, t, ns0);
    const float t_c0 = FX_MUL(fx, 0x800C7988u, t, c0);
    m[2] = ns1;
    const float u = FX_MUL(fx, 0x800C7990u, s2, ns1);
    m[0] = m0;
    m[1] = m1;
    m[5] = m5;
    const float u_ns0 = FX_MUL(fx, 0x800C79A0u, u, ns0);
    m[8] = m8;
    m[3] = FX_MADD(fx, 0x800C79A8u, s2, c0, t_ns0);
    const float u_c0 = FX_MUL(fx, 0x800C79B0u, u, c0);
    m[6] = FX_MADD(fx, 0x800C79B4u, ns2, ns0, t_c0);
    const float m4 = FX_MADD(fx, 0x800C79BCu, c2, c0, u_ns0);
    const float m7 = FX_MADD(fx, 0x800C79C0u, nc2, ns0, u_c0);
    m[4] = m4;
    m[7] = m7;
    FX_SYNC(fx);
}

/* 0x800C79F4  Rotation from (pitch, yaw, roll): third row
 * (s1 c0, s0, c1 c0); undone by MatToAngles.  Order of the original as in MatFromAngles2. */
void MatFromAngles(float *m, const float *angles)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    FX_DECL(fx);
    float c0 = FastCos(angles[0]);
    float s0 = FastSin(angles[0]);
    float c1 = FastCos(angles[1]);
    float s1 = FastSin(angles[1]);
    float c2 = FastCos(angles[2]);
    float s2 = FastSin(angles[2]);
    float ns0 = -s0, ns1 = -s1, ns2 = -s2;

    const float t = FX_MUL(fx, 0x800C7A6Cu, ns1, ns0);
    const float m6 = FX_MUL(fx, 0x800C7A70u, s1, c0);
    const float m4 = FX_MUL(fx, 0x800C7A74u, c0, c2);
    const float t_ns2 = FX_MUL(fx, 0x800C7A7Cu, t, ns2);
    const float t_c2 = FX_MUL(fx, 0x800C7A80u, t, c2);
    const float m1 = FX_MUL(fx, 0x800C7A84u, c0, ns2);
    const float m8 = FX_MUL(fx, 0x800C7A88u, c1, c0);
    m[7] = s0;
    m[1] = m1;
    const float u = FX_MUL(fx, 0x800C7A94u, c1, ns0);
    m[6] = m6;
    m[4] = m4;
    const float m0 = FX_MSUB(fx, 0x800C7AA0u, c1, c2, t_ns2);
    const float u_ns2 = FX_MUL(fx, 0x800C7AA4u, u, ns2);
    const float m3 = FX_MSUB(fx, 0x800C7AACu, -c1, ns2, t_c2);
    m[0] = m0;
    const float u_c2 = FX_MUL(fx, 0x800C7AB4u, u, c2);
    m[8] = m8;
    m[3] = m3;
    m[2] = FX_MADD(fx, 0x800C7AC0u, ns1, c2, u_ns2);
    m[5] = FX_MADD(fx, 0x800C7AC4u, s1, ns2, u_c2);
    FX_SYNC(fx);
}

/* 0x800C7AF8  Angles of a matrix built by MatFromAngles3.  When m[2] is
 * within 0.0001 of +-1 the second angle is -+pi/2 and the third is 0. */
void MatToAngles3(const float *m, float *out)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    FX_DECL(fx);
    float a0, a1, a2, c, d;

    if (FX_LT(fx, 0x800C7B38u, __builtin_fabsf(FX_SUB(fx, 0x800C7B24u, 1.0f, __builtin_fabsf(m[2]))), ANGLE_EPSILON)) {
        a1 = HALF_PI;
        FX_SYNC(fx);
        a0 = gdl_atan2f(m[7], m[4]);
        if (FX_LT(fx, 0x800C7B68u, 0.0f, m[2]))
            a1 = -HALF_PI;
        a2 = 0.0f;
    } else {
        FX_SYNC(fx);
        a0 = gdl_atan2f(-m[5], m[8]);
        c = gdl_cosf(a0);
        if (FX_EQ(fx, 0x800C7BA8u, c, 0.0f)) {
            if (FX_LT(fx, 0x800C7BB4u, 0.0f, a0)) {
                FX_SYNC(fx);
                a1 = gdl_atan2f(-m[2], -m[5]);
                a2 = gdl_atan2f(-m[6], -m[7]);
            } else {
                FX_SYNC(fx);
                a1 = gdl_atan2f(-m[2], m[5]);
                a2 = gdl_atan2f(m[6], m[7]);
            }
        } else {
            d = FX_DIV(fx, 0x800C7C10u, m[8], c);
            FX_SYNC(fx);
            a1 = gdl_atan2f(-m[2], d);
            const float y = FX_DIV(fx, 0x800C7C2Cu, -m[1], d);
            const float x = FX_DIV(fx, 0x800C7C34u, m[0], d);
            FX_SYNC(fx);
            a2 = gdl_atan2f(y, x);
        }
    }
    FX_SYNC(fx);
    out[0] = a0;
    out[1] = a1;
    out[2] = a2;
}

/* 0x800C7C6C  Angles (pitch, yaw, roll) of a matrix built by MatFromAngles.
 * When m[7] is within 0.0001 of +-1 the pitch is +-pi/2 and the roll is 0.
 * This routine calls the double-name atan2 and cos. */
void MatToAngles(const float *m, float *out)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    FX_DECL(fx);
    float a0, a1, a2, c, d;

    if (FX_LT(fx, 0x800C7CACu, __builtin_fabsf(FX_SUB(fx, 0x800C7C98u, 1.0f, __builtin_fabsf(m[7]))), ANGLE_EPSILON)) {
        FX_SYNC(fx);
        a1 = gdl_atan2(-m[2], m[0]);
        a0 = -HALF_PI;
        a2 = 0.0f;
        if (FX_LT(fx, 0x800C7CDCu, 0.0f, m[7]))
            a0 = HALF_PI;
    } else {
        FX_SYNC(fx);
        a2 = gdl_atan2(-m[1], m[4]);
        c = gdl_cos(a2);
        if (FX_EQ(fx, 0x800C7D1Cu, c, 0.0f)) {
            if (FX_LT(fx, 0x800C7D28u, 0.0f, a2)) {
                FX_SYNC(fx);
                a0 = gdl_atan2(m[7], -m[1]);
                a1 = gdl_atan2(m[5], -m[3]);
            } else {
                FX_SYNC(fx);
                a0 = gdl_atan2(m[7], m[1]);
                a1 = gdl_atan2(-m[5], m[3]);
            }
        } else {
            d = FX_DIV(fx, 0x800C7D7Cu, m[4], c);
            FX_SYNC(fx);
            a0 = gdl_atan2(m[7], d);
            const float y = FX_DIV(fx, 0x800C7D90u, m[6], d);
            const float x = FX_DIV(fx, 0x800C7D98u, m[8], d);
            FX_SYNC(fx);
            a1 = gdl_atan2(y, x);
        }
    }
    FX_SYNC(fx);
    out[0] = a0;
    out[1] = a1;
    out[2] = a2;
}

/* 0x800C6C1C  Lengths of the three columns of the rotation part: sqrt(m[6+i]^2 + (m[i]^2 + m[3+i]^2)), the product
 * with m[3+i] first.  Each column is read after the previous length was stored. */
void MatColumnLengths(const float *m, float *out)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    static const uint32_t pc[3] = { 0x800C6C34u, 0x800C6C68u, 0x800C6C9Cu }; /* MUL.S; MADD.S +0xC, +0x10; SQRT.S +0x14 */
    FX_DECL(fx);
    for (int i = 0; i < 3; i++) {
        float t = FX_MUL(fx, pc[i], m[3 + i], m[3 + i]);
        t = FX_MADD(fx, pc[i] + 0x0Cu, m[i], m[i], t);
        t = FX_MADD(fx, pc[i] + 0x10u, m[6 + i], m[6 + i], t);
        out[i] = sqrt_inline(&fx, t, pc[i] + 0x14u);
    }
    FX_SYNC(fx);
}

/* Normalise in place: inv = 1 / len unless len <= 0 (C.LE.S at cmp, DIV.S at cmp + 0x14), then the components are
 * multiplied (MUL.S at mul, mul + 8, mul + 0x10; xz: the two at mul and mul + 8) and stored. */
static float normalize3(GdlFx *fx, float *v, float len, uint32_t cmp, uint32_t mul)
{
    float inv = 1.0f;
    if (!FX_LE(*fx, cmp, len, 0.0f))
        inv = FX_DIV(*fx, cmp + 0x14u, 1.0f, len);
    const float x = FX_MUL(*fx, mul, v[0], inv);
    const float y = FX_MUL(*fx, mul + 8u, v[1], inv);
    const float z = FX_MUL(*fx, mul + 0x10u, v[2], inv);
    v[0] = x;
    v[1] = y;
    v[2] = z;
    FX_SYNC(*fx);
    return len;
}
static float normalize_xz(GdlFx *fx, float *v, float len, uint32_t cmp, uint32_t mul)
{
    float inv = 1.0f;
    if (!FX_LE(*fx, cmp, len, 0.0f))
        inv = FX_DIV(*fx, cmp + 0x14u, 1.0f, len);
    const float x = FX_MUL(*fx, mul, v[0], inv);
    const float z = FX_MUL(*fx, mul + 8u, v[2], inv);
    v[1] = 0.0f;
    v[0] = x;
    v[2] = z;
    FX_SYNC(*fx);
    return len;
}

/* 0x800C726C  Normalise v in place and return its former length.  A zero
 * vector is left unchanged. */
float VecNormalize(float *v)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    FX_DECL(fx);
    float t = FX_MUL(fx, 0x800C7280u, v[1], v[1]);
    t = FX_MADD(fx, 0x800C728Cu, v[0], v[0], t);
    t = FX_MADD(fx, 0x800C7290u, v[2], v[2], t);
    const float len = sqrt_inline(&fx, t, 0x800C7294u);
    return normalize3(&fx, v, len, 0x800C72B8u, 0x800C72D4u);
}

/* 0x800C7374  Drop the y component and normalise what is left. */
float VecNormalizeXZ(float *v)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    FX_DECL(fx);
    float t = FX_MUL(fx, 0x800C7388u, v[2], v[2]);
    t = FX_MADD(fx, 0x800C7390u, v[0], v[0], t);
    const float len = sqrt_inline(&fx, t, 0x800C7394u);
    return normalize_xz(&fx, v, len, 0x800C73B8u, 0x800C73D4u);
}

/* 0x800C71EC  VecNormalize with the length estimated by ApproxLength2D
 * (horizontal length first, then combined with y). */
float VecNormalizeApprox(float *v)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    FX_DECL(fx);
    const float len = ApproxLength2D(ApproxLength2D(v[0], v[2]), v[1]);
    return normalize3(&fx, v, len, 0x800C721Cu, 0x800C7238u);
}

/* 0x800C7308  VecNormalizeXZ with the estimated length. */
float VecNormalizeXZApprox(float *v)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    FX_DECL(fx);
    const float len = ApproxLength2D(v[0], v[2]);
    return normalize_xz(&fx, v, len, 0x800C732Cu, 0x800C7348u);
}

/* 0x800C6F74  Rotate v about the Y axis.  v[1] is read after out[0] is
 * stored. */
void VecRotateY(const float *v, float *out, float angle)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    float v0 = v[0];
    float v2 = v[2];
    float c = gdl_cosf(angle);
    float s = gdl_sinf(angle);
    FX_DECL(fx);
    float v2s = FX_MUL(fx, 0x800C6FB8u, v2, s);
    float v0s = FX_MUL(fx, 0x800C6FBCu, v0, s);
    float v1;

    out[0] = FX_MSUB(fx, 0x800C6FC0u, v0, c, v2s);
    v1 = v[1];
    out[2] = FX_MADD(fx, 0x800C6FCCu, v2, c, v0s);
    out[1] = v1;
    FX_SYNC(fx);
}

/* 0x800C6FF8  out = v cos(angle) + (v x (v x up)) sin(angle) with up = +Y:
 * tilts a unit vector toward the vertical axis within its own vertical
 * plane. */
void VecTilt(const float *v, float *out, float angle)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    float v0 = v[0];
    float v1 = v[1];
    float v2 = v[2];
    float c = gdl_cosf(angle);
    float s = gdl_sinf(angle);
    FX_DECL(fx);
    const float v0v1 = FX_MUL(fx, 0x800C703Cu, v0, v1);
    const float v0c = FX_MUL(fx, 0x800C7040u, v0, c);
    const float v2v2 = FX_MUL(fx, 0x800C7044u, v2, v2);
    const float v1c = FX_MUL(fx, 0x800C7048u, v1, c);
    const float v1v2 = FX_MUL(fx, 0x800C704Cu, v1, v2);
    const float v2c = FX_MUL(fx, 0x800C7050u, v2, c);
    float x = FX_MADD(fx, 0x800C7054u, v0v1, s, v0c);
    float y = -FX_MADD(fx, 0x800C7058u, v0, v0, v2v2);
    y = FX_MADD(fx, 0x800C705Cu, y, s, v1c);
    float z = FX_MADD(fx, 0x800C7060u, v1v2, s, v2c);
    FX_SYNC(fx);

    out[0] = x;
    out[1] = y;
    out[2] = z;
}
