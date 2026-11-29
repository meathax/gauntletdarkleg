/* Vector and angle helpers. */
#include "gdl_fp.h"
#include "gdl_math.h"
#include "math/gdl_fpx.h"

#define PI_F 3.1415927f     /* 0x40490FDB */
#define TWO_PI_F 6.2831855f /* 0x40C90FDB */

/* 0x800C6184  Round half away from zero, then truncate.  Values outside the
 * int range raise the Invalid trap on the original (trunc.w.s at 0x800C61A8). */
int32_t RoundToInt(float x)
{
    FX_DECL(fx);
    if (FX_LE(fx, 0x800C6188u, 0.0f, x))
        x = FX_ADD(fx, 0x800C61A4u, x, 0.5f);
    else
        x = FX_ADD(fx, 0x800C6198u, x, -0.5f);
    FX_RETURN(fx, FX_TRUNC_W(fx, 0x800C61A8u, x));
}

/* 0x800C7400  out = v - 2 (v . n) n: reflects v about the plane with unit
 * normal n: k = -(v2 * n2 + (v0 * n0 + v1 * n1)), doubled, then out[i] = n[i] * k + v[i].
 * n[1], n[2], v[1] and v[2] are read again after out[0] and out[1] are stored. */
void VecReflect(const float *v, const float *n, float *out)
{
    FX_DECL(fx);
    const float v0 = v[0];
    float k = FX_MUL(fx, 0x800C740Cu, v[1], n[1]);
    k = FX_MADD(fx, 0x800C741Cu, v0, n[0], k);
    k = -FX_MADD(fx, 0x800C7420u, v[2], n[2], k);
    k = FX_ADD(fx, 0x800C7424u, k, k);
    out[0] = FX_MADD(fx, 0x800C7428u, n[0], k, v0);
    out[1] = FX_MADD(fx, 0x800C7438u, n[1], k, v[1]);
    out[2] = FX_MADD(fx, 0x800C7448u, n[2], k, v[2]);
    FX_SYNC(fx);
}

/* 0x800C7454  VecReflect restricted to the horizontal (x, z) plane; out[1]
 * is not written. */
void VecReflectXZ(const float *v, const float *n, float *out)
{
    FX_DECL(fx);
    const float v0 = v[0];
    float k = FX_MUL(fx, 0x800C745Cu, v[2], n[2]);
    k = -FX_MADD(fx, 0x800C7468u, v0, n[0], k);
    k = FX_ADD(fx, 0x800C746Cu, k, k);
    out[0] = FX_MADD(fx, 0x800C7470u, n[0], k, v0);
    out[2] = FX_MADD(fx, 0x800C7480u, n[2], k, v[2]);
    FX_SYNC(fx);
}

/* 0x800C7624  Scalar triple product a . (b x c), i.e. the determinant of
 * the 3x3 matrix with rows a, b, c:  d = (a0 b1) c2 + (a1 b2) c0, d = (a2 b0) c1 + d, then the three negative terms
 * are taken off with NMSUB: d = -((c0 b1) a2 - d) and so on. */
float VecTripleProduct(const float *a, const float *b, const float *c)
{
    FX_DECL(fx);
    const float a0 = a[0], a1 = a[1], a2 = a[2];
    const float b0 = b[0], b1 = b[1], b2 = b[2];
    const float c0 = c[0], c1 = c[1], c2 = c[2];

    const float a0b1 = FX_MUL(fx, 0x800C762Cu, a0, b1);
    float a1b2c0 = FX_MUL(fx, 0x800C7638u, a1, b2);
    const float a2b0 = FX_MUL(fx, 0x800C7644u, a2, b0);
    const float c1b2 = FX_MUL(fx, 0x800C764Cu, c1, b2);
    a1b2c0 = FX_MUL(fx, 0x800C7654u, a1b2c0, c0);
    const float c0b1 = FX_MUL(fx, 0x800C7658u, c0, b1);
    float d = FX_MADD(fx, 0x800C7660u, a0b1, c2, a1b2c0);
    const float c2b0 = FX_MUL(fx, 0x800C7664u, c2, b0);
    d = FX_MADD(fx, 0x800C7668u, a2b0, c1, d);
    d = -FX_MSUB(fx, 0x800C766Cu, c0b1, a2, d);
    d = -FX_MSUB(fx, 0x800C7670u, c1b2, a0, d);
    d = -FX_MSUB(fx, 0x800C7678u, c2b0, a1, d);
    FX_RETURN(fx, d);
}

/* 0x800C7744  Bring an angle in radians into (-pi, pi] by repeated
 * subtraction or addition of 2 pi.  (Loops forever on the original for
 * values so large that subtracting 2 pi does not change them.)  The first
 * subtraction is at 0x800C776C, the following ones in the delay slot of the
 * loop branch (0x800C7778); likewise the additions. */
float AngleWrap(float a)
{
    FX_DECL(fx);
    if (FX_LT(fx, 0x800C7754u, PI_F, a)) {
        a = FX_SUB(fx, 0x800C776Cu, a, TWO_PI_F);
        while (FX_LT(fx, 0x800C7770u, PI_F, a))
            a = FX_SUB(fx, 0x800C7778u, a, TWO_PI_F);
    }
    if (FX_LE(fx, 0x800C7788u, a, -PI_F)) {
        a = FX_ADD(fx, 0x800C77A0u, a, TWO_PI_F);
        while (FX_LE(fx, 0x800C77A4u, a, -PI_F))
            a = FX_ADD(fx, 0x800C77ACu, a, TWO_PI_F);
    }
    FX_RETURN(fx, a);
}

/* 0x800C77B8 */
float AngleDiff(float a, float b)
{
    FX_DECL(fx);
    const float d = FX_SUB(fx, 0x800C77C4u, a, b);
    FX_SYNC(fx);
    return AngleWrap(d);
}

/* 0x800C77D4 */
float AngleSum(float a, float b)
{
    FX_DECL(fx);
    const float d = FX_ADD(fx, 0x800C77E0u, a, b);
    FX_SYNC(fx);
    return AngleWrap(d);
}
