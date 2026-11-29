/* The rest of the game's math library: modf, floor, ceil, atan2, asin/acos,
 * exp, log, pow, sqrt, tan.
 *
 * As in trig.c, a routine that exists under a double name and a float name
 * is written once (a *_body template) and instantiated for both: the copies
 * differ only in the helpers they call, the name they report to MathError
 * and the address of their constant tables.
 *
 * Every polynomial is evaluated in the order of the original multiply-add
 * instructions; the constants are given as bit patterns.
 */
#include "libm_internal.h"
#include "math/gdl_fpx.h"

#define C(bits) libm_bits(bits##u)

#define HALF_PI C(0x3FC90FDB)
#define PI C(0x40490FDB)
#define SQRT_HALF C(0x3F3504F3)

/* names reported to MathError */
#define STR_ACOS 0x80150C00u
#define STR_ACOSF 0x80150C18u
#define STR_EXP 0x80150C60u
#define STR_EXPF 0x80150CA8u
#define STR_POW 0x80150CDCu
#define STR_POWF 0x80150CE0u
#define STR_SQRT 0x80150D00u
#define STR_SQRTF 0x80150D08u
#define STR_TANF 0x80150D10u
#define STR_COTANF 0x80150D18u
#define STR_LOG 0x80150D2Cu
#define STR_LOGF 0x80150D34u

/* constant data of the library (read from the game image, not copied here) */
#define G_ASIN_BASE 0x80150BF0u     /* float[2] { 0, pi/4 }       (double-name copy) */
#define G_ACOS_BASE 0x80150BF8u     /* float[2] { pi/2, pi/4 }    (double-name copy) */
#define G_ASINF_BASE 0x80150C08u    /* float[2] { 0, pi/4 } */
#define G_ACOSF_BASE 0x80150C10u    /* float[2] { pi/2, pi/4 } */
#define G_EXP_TABLE 0x80150C20u     /* float[16]: 2^(j/16)        (double-name copy) */
#define G_EXP_OVERFLOW 0x80150C64u  /* float: FLT_MAX, returned by exp on overflow */
#define G_EXPF_TABLE 0x80150C68u    /* float[16]: 2^(j/16) */
#define G_EXPF_OVERFLOW 0x80150CB0u /* float: FLT_MAX */
#define G_COTANF_OVERFLOW 0x80150D20u /* float: FLT_MAX, returned by cotanf(0) */
#define G_LOG_ERROR 0x80150D30u     /* float: FLT_MAX, returned by log of a non-positive number */
#define G_LOGF_ERROR 0x80150D3Cu    /* float: FLT_MAX */

typedef float (*const_fn)(void);
typedef float (*modf_fn)(float, float *);
typedef float (*frexp_fn)(gaddr, float, int32_t *);
typedef float (*ldexp_fn)(gaddr, float, int32_t);
typedef float (*unary_impl_fn)(gaddr, float);

/* ---- modf, floor, ceil ---- */

/* Split x into an integer part (stored through ip, with the sign of x) and
 * a fraction (returned, same sign).  The integer part of |x| is found by
 * adding and subtracting 2^23 and correcting the result downward, so it is
 * right in every rounding mode.  For x == 0 the stored integer part is -0.
 * Both copies have the same layout; pc is the first instruction.  For x < 0 the fraction is computed before the
 * integer part is stored. */
LIBM_INLINE float modf_body(float x, float *ip, const_fn two23, uint32_t pc)
{
    FX_DECL(fx);
    float ax, whole, frac;

    ax = x;
    if (!FX_LT(fx, pc + 0x20u, 0.0f, x))
        ax = -x;
    FX_SYNC(fx);
    const float big = two23();
    if (FX_LE(fx, pc + 0x40u, big, ax)) {
        *ip = x;
        FX_RETURN(fx, 0.0f);
    }
    FX_SYNC(fx);
    const float add = two23();
    const float sub = two23();
    whole = FX_ADD(fx, pc + 0x60u, ax, add);
    whole = FX_SUB(fx, pc + 0x64u, whole, sub);
    if (FX_LT(fx, pc + 0x68u, ax, whole))
        whole = FX_SUB(fx, pc + 0x7Cu, whole, 1.0f);
    if (!FX_LT(fx, pc + 0x80u, 0.0f, whole))
        whole = -whole;
    if (FX_EQ(fx, pc + 0xA0u, FX_SUB(fx, pc + 0x94u, x, whole), 1.0f))
        whole = FX_ADD(fx, pc + 0xA8u, whole, 1.0f);
    if (FX_LE(fx, pc + 0xACu, 0.0f, x)) {
        *ip = whole;
        FX_RETURN(fx, FX_SUB(fx, pc + 0xC8u, x, whole));
    }
    frac = FX_ADD(fx, pc + 0xBCu, x, whole);
    *ip = -whole;
    FX_RETURN(fx, frac);
}
/* 0x8011612C */
float gdl_modf(float x, float *ip) { GDL_SAVED_OWN(0x00010000u); return modf_body(x, ip, gdl_two23, 0x8011612Cu); }
/* 0x80116218 */
float gdl_modff(float x, float *ip) { GDL_SAVED_OWN(0x00010000u); return modf_body(x, ip, gdl_two23f, 0x80116218u); }

/* floor(x) from modf: the integer part, minus one when the fraction is negative.  pc: first instruction of the
 * copy (C.LT.S at +0x14, SUB.S at +0x38). */
LIBM_INLINE float floor_body(float x, modf_fn modf, uint32_t pc)
{
    FX_DECL(fx);
    float whole;
    const float frac = modf(x, &whole);
    if (FX_LT(fx, pc + 0x14u, frac, 0.0f))
        FX_RETURN(fx, FX_SUB(fx, pc + 0x38u, whole, 1.0f));
    FX_RETURN(fx, whole);
}
/* 0x80115AFC */
float gdl_floor(float x) { return floor_body(x, gdl_modf, 0x80115AFCu); }
/* 0x80115B64 */
float gdl_floorf(float x) { return floor_body(x, gdl_modff, 0x80115B64u); }

/* 0x80115B44 */
float gdl_ceil(float x) { return -gdl_floor(-x); }
/* 0x80115BAC */
float gdl_ceilf(float x) { return -gdl_floorf(-x); }

/* ---- atan2 ---- */

/* atan2(y, x).  When x is so small that y + x == y (x == 0 included) the
 * result is +-pi/2; atan2(0, 0) is +pi/2.  Both copies have the same layout; pc is the first instruction. */
LIBM_INLINE float atan2_body(float y, float x, float (*atan_positive)(float), uint32_t pc)
{
    FX_DECL(fx);
    float q;

    if (FX_EQ(fx, pc + 0x04u, FX_ADD(fx, pc, y, x), y)) {
        if (FX_LE(fx, pc + 0x18u, 0.0f, y))
            FX_RETURN(fx, HALF_PI);
        if (FX_EQ(fx, pc + 0x38u, y, 0.0f))
            FX_RETURN(fx, 0.0f);
        FX_RETURN(fx, -HALF_PI);
    }
    if (FX_LT(fx, pc + 0x5Cu, x, 0.0f)) {
        if (FX_LE(fx, pc + 0x68u, 0.0f, y)) {
            q = FX_DIV(fx, pc + 0x7Cu, -y, x);
            FX_SYNC(fx);
            q = atan_positive(q);
            FX_RETURN(fx, FX_SUB(fx, pc + 0x90u, PI, q));
        }
        q = FX_DIV(fx, pc + 0x98u, y, x);
        FX_SYNC(fx);
        q = atan_positive(q);
        FX_RETURN(fx, FX_ADD(fx, pc + 0xACu, q, -PI));
    }
    if (FX_LT(fx, pc + 0xB0u, 0.0f, y)) {
        q = FX_DIV(fx, pc + 0xD4u, y, x);
        FX_SYNC(fx);
        return atan_positive(q);
    }
    q = FX_DIV(fx, pc + 0xC4u, -y, x);
    FX_SYNC(fx);
    return -atan_positive(q);
}
/* 0x80115364 */
float gdl_atan2(float y, float x) { return atan2_body(y, x, gdl_atan_positive, 0x80115364u); }
/* 0x80115448 */
float gdl_atan2f(float y, float x) { return atan2_body(y, x, gdl_atan_positivef, 0x80115448u); }

/* ---- asin / acos ---- */

/* asin(x) when is_acos is 0, acos(x) otherwise.  |x| <= 0.5 uses a rational
 * approximation of asin directly; larger |x| uses
 * asin(x) = pi/2 - 2 asin(sqrt((1 - |x|) / 2)).  The result is assembled
 * from a two-entry table of base angles added in two halves.  Both copies have the same layout; pc is the first
 * instruction.  The polynomials are evaluated in the interleaved order of the original. */
LIBM_INLINE float asincos_body(gaddr reent, float x, int32_t is_acos, gaddr name, const_fn infinity, ldexp_fn ldexp_impl,
                               unary_impl_fn sqrt_impl, gaddr asin_base, gaddr acos_base, uint32_t pc)
{
    FX_DECL(fx);
    float y, g, p, q, r, t;
    int32_t i;

    if (FX_LT(fx, pc + 0x2Cu, x, -1.0f) || FX_LT(fx, pc + 0x48u, 1.0f, x)) {
        FX_SYNC(fx);
        const float inf = infinity();
        return libm_math_error(reent, name, x, 0.0f, MATH_DOMAIN, inf);
    }
    FX_SYNC(fx);
    y = gdl_fabsf(x);
    i = is_acos;
    if (FX_LT(fx, pc + 0x9Cu, y, C(0x2F7CE33F))) {
        r = y;
    } else {
        if (FX_LT(fx, pc + 0xB8u, 0.5f, y)) {
            i = 1 - is_acos;
            if (FX_LT(fx, pc + 0xC4u, 1.0f, y)) { /* cannot happen: |x| <= 1 was checked above */
                FX_SYNC(fx);
                return libm_math_error(reent, name, x, 0.0f, MATH_DOMAIN, 0.0f);
            }
            const float h = FX_ADD(fx, pc + 0xFCu, FX_SUB(fx, pc + 0xF8u, 0.5f, y), 0.5f);
            FX_SYNC(fx);
            g = ldexp_impl(reent, h, -1);
            t = sqrt_impl(reent, g);
            y = -FX_ADD(fx, pc + 0x120u, t, t);
        } else {
            g = FX_MUL(fx, pc + 0x12Cu, y, y);
        }
        p = FX_MADD(fx, pc + 0x16Cu, g, C(0xBF325DEE), C(0x412270BB));
        p = FX_MADD(fx, pc + 0x17Cu, p, g, C(0xC21EC165));
        q = FX_ADD(fx, pc + 0x18Cu, g, C(0xC1BE9743));
        p = FX_MADD(fx, pc + 0x190u, p, g, C(0x4264D53A));
        p = FX_MADD(fx, pc + 0x194u, p, g, C(0xC1DAF2AD));
        p = FX_MUL(fx, pc + 0x198u, p, g);
        q = FX_MADD(fx, pc + 0x19Cu, q, g, C(0x4316F3E5));
        q = FX_MADD(fx, pc + 0x1C4u, q, g, C(0xC3BEEE78));
        q = FX_MADD(fx, pc + 0x1C8u, q, g, C(0x43D09279));
        q = FX_MADD(fx, pc + 0x1CCu, q, g, C(0xC3243602));
        r = FX_MADD(fx, pc + 0x1D4u, y, FX_DIV(fx, pc + 0x1D0u, p, q), y);
    }
    if (is_acos == 0) {
        t = GPTR(float, asin_base)[i];
        r = FX_ADD(fx, pc + 0x230u, t, r);
        const int negative = FX_LT(fx, pc + 0x238u, x, 0.0f);
        r = FX_ADD(fx, pc + 0x240u, r, t);
        if (negative)
            r = -r;
        FX_RETURN(fx, r);
    }
    if (FX_LT(fx, pc + 0x1E4u, x, 0.0f)) {
        t = GPTR(float, acos_base)[i];
        FX_RETURN(fx, FX_ADD(fx, pc + 0x204u, FX_ADD(fx, pc + 0x1FCu, t, r), t));
    }
    t = GPTR(float, asin_base)[i];
    FX_RETURN(fx, FX_ADD(fx, pc + 0x220u, FX_SUB(fx, pc + 0x218u, t, r), t));
}
/* 0x80114DDC */
float gdl_asincos_impl(gaddr reent, float x, int32_t is_acos, gaddr name)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    return asincos_body(reent, x, is_acos, name, gdl_infinity, gdl_ldexp_impl, gdl_sqrt_impl, G_ASIN_BASE, G_ACOS_BASE, 0x80114DDCu);
}
/* 0x801150A0 */
float gdl_asincosf_impl(gaddr reent, float x, int32_t is_acos, gaddr name)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    return asincos_body(reent, x, is_acos, name, gdl_infinityf, gdl_ldexpf_impl, gdl_sqrtf_impl, G_ASINF_BASE, G_ACOSF_BASE, 0x801150A0u);
}

/* 0x8011504C */
float gdl_acos_r(gaddr reent, float x) { return gdl_asincos_impl(reent, x, 1, STR_ACOS); }
/* 0x80115070 */
float gdl_acos(float x) { return gdl_asincos_impl(GVAR(gaddr, G_REENT), x, 1, STR_ACOS); }
/* 0x80115310 */
float gdl_acosf_r(gaddr reent, float x) { return gdl_asincosf_impl(reent, x, 1, STR_ACOSF); }
/* 0x80115334 */
float gdl_acosf(float x) { return gdl_asincosf_impl(GVAR(gaddr, G_REENT), x, 1, STR_ACOSF); }

/* ---- exp ---- */

/* e^x = 2^n * 2^(j/16) * e^r: x / ln 2 is split into the integer n, the
 * sixteenth j (table) and a remainder evaluated with a (2,2) rational
 * approximation.  For negative x the table is indexed backward and
 * divided.  Both copies have the same layout; pc is the first instruction.  n is converted before the second modf,
 * j after the sign test of x. */
LIBM_INLINE float exp_body(gaddr reent, float x, gaddr name, gaddr overflow_value, gaddr table, modf_fn modf,
                           ldexp_fn ldexp_impl, uint32_t pc)
{
    FX_DECL(fx);
    float whole, frac, z, scale, a, b;
    int32_t n, j;

    if (libm_exponent_field(x) == 0xFF)
        return libm_math_error(reent, name, x, 0.0f, MATH_DOMAIN, x);
    if (FX_LT(fx, pc + 0x64u, C(0x439A209B), x)) { /* 308.25 */
        FX_SYNC(fx);
        return libm_math_error(reent, name, x, 0.0f, MATH_OVERFLOW, GVAR(float, overflow_value));
    }
    if (FX_LT(fx, pc + 0xACu, x, C(0xC39A2C76))) { /* -308.35 */
        FX_SYNC(fx);
        return libm_math_error(reent, name, x, 0.0f, MATH_UNDERFLOW, 0.0f);
    }

    z = FX_MUL(fx, pc + 0xECu, x, C(0x3FB8AA3B)); /* x / ln 2 */
    FX_SYNC(fx);
    frac = modf(z, &whole);
    z = FX_MUL(fx, pc + 0x104u, frac, 16.0f);
    n = FX_TRUNC_W(fx, pc + 0x110u, whole);
    FX_SYNC(fx);
    frac = modf(z, &whole);
    const int negative = FX_LT(fx, pc + 0x130u, x, 0.0f);
    j = FX_TRUNC_W(fx, pc + 0x134u, whole);
    z = FX_MUL(fx, pc + 0x140u, frac, 0.0625f);
    if (negative)
        scale = FX_DIV(fx, pc + 0x164u, 1.0f, GVAR(float, table - 4u * (uint32_t)j));
    else
        scale = GVAR(float, table + 4u * (uint32_t)j);

    a = FX_MUL(fx, pc + 0x184u, z, C(0x3D6C96F1));
    a = FX_MADD(fx, pc + 0x194u, a, z, C(0x40E6D505));
    a = FX_MUL(fx, pc + 0x198u, z, a);
    b = FX_MADD(fx, pc + 0x1A8u, z, z, C(0x41A6829A));
    const float num = FX_ADD(fx, pc + 0x1ACu, b, a);
    const float den = FX_SUB(fx, pc + 0x1B0u, b, a);
    const float e = FX_MUL(fx, pc + 0x1B8u, FX_DIV(fx, pc + 0x1B4u, num, den), scale);
    FX_SYNC(fx);
    return ldexp_impl(reent, e, n);
}
/* 0x801156A4 */
float gdl_exp_impl(gaddr reent, float x)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    return exp_body(reent, x, STR_EXP, G_EXP_OVERFLOW, G_EXP_TABLE, gdl_modf, gdl_ldexp_impl, 0x801156A4u);
}
/* 0x801158B0 */
float gdl_expf_impl(gaddr reent, float x)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    return exp_body(reent, x, STR_EXPF, G_EXPF_OVERFLOW, G_EXPF_TABLE, gdl_modff, gdl_ldexpf_impl, 0x801158B0u);
}
/* 0x80115888 */
float gdl_exp(float x) { return gdl_exp_impl(GVAR(gaddr, G_REENT), x); }

/* ---- log ---- */

/* ln x = e ln 2 + ln m with m in [sqrt(1/2), sqrt(2)); ln m from a rational
 * approximation in z = (m - 1) / (m + 1) (computed in halves).  ln 2 is
 * added in two parts (0.693359375 and -2.1219e-4).  Both copies have the same layout; pc is the first instruction. */
LIBM_INLINE float log_body(gaddr reent, float x, gaddr name, gaddr error_value, frexp_fn frexp_impl, uint32_t pc)
{
    FX_DECL(fx);
    float m, z, d, w, p, q, n;
    int32_t e;

    if (libm_exponent_field(x) == 0xFF)
        return libm_math_error(reent, name, x, 0.0f, MATH_DOMAIN, x);
    if (FX_LE(fx, pc + 0x4Cu, x, 0.0f)) {
        const uint32_t type = FX_LT(fx, pc + 0x5Cu, x, 0.0f) ? MATH_DOMAIN : MATH_OVERFLOW;
        FX_SYNC(fx);
        return libm_math_error(reent, name, x, 0.0f, type, GVAR(float, error_value));
    }
    FX_SYNC(fx);
    m = frexp_impl(reent, x, &e);
    if (FX_LT(fx, pc + 0xB8u, SQRT_HALF, m)) {
        z = FX_SUB(fx, pc + 0xCCu, m, 0.5f);
        d = FX_MADD(fx, pc + 0xD0u, m, 0.5f, 0.5f);
        z = FX_SUB(fx, pc + 0xD8u, z, 0.5f);
    } else {
        z = FX_SUB(fx, pc + 0xE8u, m, 0.5f);
        e = e - 1;
        d = FX_MADD(fx, pc + 0xF4u, z, 0.5f, 0.5f);
    }
    z = FX_DIV(fx, pc + 0xF8u, z, d);
    w = FX_MUL(fx, pc + 0xFCu, z, z);
    p = FX_MADD(fx, pc + 0x124u, w, C(0xBF4A20AE), C(0x41831251));
    p = FX_MADD(fx, pc + 0x134u, p, w, C(0xC2803FF9));
    p = FX_MUL(fx, pc + 0x138u, w, p);
    q = FX_ADD(fx, pc + 0x13Cu, w, C(0xC20EAC02));
    q = FX_MADD(fx, pc + 0x158u, q, w, C(0x439C0420));
    q = FX_MADD(fx, pc + 0x15Cu, q, w, C(0xC4405FF5));
    z = FX_MADD(fx, pc + 0x17Cu, z, FX_DIV(fx, pc + 0x160u, p, q), z);
    n = FX_CVT_S_W(fx, pc + 0x184u, e);
    const float low = FX_MADD(fx, pc + 0x188u, n, C(0xB95E8083), z);
    FX_RETURN(fx, FX_MADD(fx, pc + 0x18Cu, n, C(0x3F318000), low));
}
/* 0x80117764 */
float gdl_log_impl(gaddr reent, float x) { return log_body(reent, x, STR_LOG, G_LOG_ERROR, gdl_frexp_impl, 0x80117764u); }
/* 0x80117928 */
float gdl_logf_impl(gaddr reent, float x) { return log_body(reent, x, STR_LOGF, G_LOGF_ERROR, gdl_frexpf_impl, 0x80117928u); }

/* ---- pow ---- */

/* x^y.  An integer y that fits an int uses repeated squaring (and a
 * reciprocal for negative y); everything else is exp(y ln x).  A negative x
 * with a non-integer y therefore ends in log's DOMAIN error.  A negative x with an integer y too large for an int
 * (sign from the parity of y, found with floor) is reached only with the Invalid trap masked: the conversion of y
 * gives 0x7FFFFFFF there.  Both copies call the double-name floor.  Both copies have the same layout; pc is the
 * first instruction. */
LIBM_INLINE float pow_body(gaddr reent, float x, float y, gaddr name, modf_fn modf, unary_impl_fn log_impl,
                           unary_impl_fn exp_impl, uint32_t pc)
{
    FX_DECL(fx);
    float whole, r, half;
    int32_t n;
    uint32_t count; /* |y|, never negative for an exponent that fits an int */
    int negate = 0;

    if (FX_EQ(fx, pc + 0x28u, x, 0.0f)) {
        if (FX_EQ(fx, pc + 0x38u, y, 0.0f))
            FX_RETURN(fx, 1.0f);
        if (FX_LE(fx, pc + 0x44u, y, 0.0f)) {
            FX_SYNC(fx);
            return libm_math_error(reent, name, x, y, MATH_DOMAIN, 0.0f);
        }
        FX_RETURN(fx, 0.0f);
    }
    FX_SYNC(fx);
    if (libm_exponent_field(x) == 0xFF)
        return libm_math_error(reent, name, x, y, MATH_DOMAIN, x);
    if (libm_exponent_field(y) == 0xFF)
        return libm_math_error(reent, name, x, y, MATH_DOMAIN, y);
    if (FX_EQ(fx, pc + 0x100u, y, 0.0f))
        FX_RETURN(fx, 1.0f);
    if (FX_EQ(fx, pc + 0x124u, y, 1.0f))
        FX_RETURN(fx, x);

    FX_SYNC(fx);
    if (FX_EQ(fx, pc + 0x13Cu, modf(y, &whole), 0.0f)) {
        n = FX_TRUNC_W(fx, pc + 0x14Cu, whole);
        if (FX_EQ(fx, pc + 0x15Cu, FX_CVT_S_W(fx, pc + 0x158u, n), whole)) {
            count = (uint32_t)n;
            if (FX_LT(fx, pc + 0x168u, whole, 0.0f))
                count = (uint32_t)FX_TRUNC_W(fx, pc + 0x178u, -whole);
            r = 1.0f;
            while (count != 0) {
                if (count & 1)
                    r = FX_MUL(fx, pc + 0x198u, r, x);
                count = (uint32_t)((int32_t)count >> 1);
                x = FX_MUL(fx, pc + 0x1A4u, x, x);
            }
            if (FX_LT(fx, pc + 0x1B0u, whole, 0.0f))
                r = FX_DIV(fx, pc + 0x1C4u, 1.0f, r);
            FX_RETURN(fx, r);
        }
        if (FX_LT(fx, pc + 0x1D0u, x, 0.0f)) {
            x = -x;
            const float h = FX_MUL(fx, pc + 0x1E4u, y, 0.5f);
            FX_SYNC(fx);
            half = gdl_floor(h);
            negate = FX_EQ(fx, pc + 0x1F4u, FX_ADD(fx, pc + 0x1F0u, half, half), y) ? 0 : 1;
        }
    }
    FX_SYNC(fx);
    const float l = log_impl(reent, x);
    const float t = FX_MUL(fx, pc + 0x210u, y, l);
    FX_SYNC(fx);
    r = exp_impl(reent, t);
    if (negate)
        r = -r;
    return r;
}
/* 0x80116304  (no caller in the game: pow and powf both use the float copy) */
float gdl_pow_impl(gaddr reent, float x, float y)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    return pow_body(reent, x, y, STR_POW, gdl_modf, gdl_log_impl, gdl_exp_impl, 0x80116304u);
}
/* 0x80116578 */
float gdl_powf_impl(gaddr reent, float x, float y)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    return pow_body(reent, x, y, STR_POWF, gdl_modff, gdl_logf_impl, gdl_expf_impl, 0x80116578u);
}
/* 0x8011654C  Calls the float implementation, so errors are reported as "powf". */
float gdl_pow(float x, float y) { return gdl_powf_impl(GVAR(gaddr, G_REENT), x, y); }
/* 0x801167C0 */
float gdl_powf(float x, float y) { return gdl_powf_impl(GVAR(gaddr, G_REENT), x, y); }

/* ---- sqrt ---- */

/* Square root without the FPU instruction: a linear-rational first guess on
 * the mantissa, two Newton steps there, the exponent halved (with a factor
 * sqrt(1/2) for an odd exponent), then three Newton steps on x itself.
 * The result is not correctly rounded.  (Game code uses the sqrt.s
 * instruction inline and calls this only when that returned a NaN.)  Both copies have the same layout; pc is the
 * first instruction. */
LIBM_INLINE float sqrt_body(gaddr reent, float x, gaddr name, const_fn infinity, frexp_fn frexp_impl, ldexp_fn ldexp_impl,
                            uint32_t pc)
{
    FX_DECL(fx);
    float m, y, t, r;
    int32_t e;

    if (libm_exponent_field(x) == 0xFF) {
        const float inf = infinity();
        if (FX_EQ(fx, pc + 0x44u, x, inf))
            FX_RETURN(fx, x);
        FX_SYNC(fx);
        return libm_math_error(reent, name, x, 0.0f, MATH_DOMAIN, x);
    }
    if (FX_EQ(fx, pc + 0x80u, x, 0.0f))
        FX_RETURN(fx, x);
    if (FX_LT(fx, pc + 0x8Cu, x, 0.0f)) {
        FX_SYNC(fx);
        const float inf = infinity();
        return libm_math_error(reent, name, x, 0.0f, MATH_DOMAIN, inf);
    }

    FX_SYNC(fx);
    m = frexp_impl(reent, x, &e);
    t = FX_DIV(fx, pc + 0xF8u, C(0x3F195B90), FX_ADD(fx, pc + 0xE8u, m, SQRT_HALF));
    y = FX_SUB(fx, pc + 0x118u, FX_MADD(fx, pc + 0x114u, m, C(0x3E971567), C(0x3F8725F8)), t);
    y = FX_ADD(fx, pc + 0x120u, y, FX_DIV(fx, pc + 0x11Cu, m, y));
    FX_SYNC(fx);
    t = ldexp_impl(reent, y, -2);
    y = FX_ADD(fx, pc + 0x138u, t, FX_DIV(fx, pc + 0x134u, m, y));
    y = FX_ADD(fx, pc + 0x140u, y, FX_DIV(fx, pc + 0x13Cu, m, y));
    FX_SYNC(fx);
    y = ldexp_impl(reent, y, -1);
    if (e & 1) {
        e = e + 1;
        y = FX_MUL(fx, pc + 0x16Cu, y, SQRT_HALF);
    }
    FX_SYNC(fx);
    r = ldexp_impl(reent, y, e / 2);
    t = FX_MUL(fx, pc + 0x19Cu, FX_ADD(fx, pc + 0x190u, FX_DIV(fx, pc + 0x18Cu, x, r), r), 0.5f);
    t = FX_MUL(fx, pc + 0x1A8u, FX_ADD(fx, pc + 0x1A4u, t, FX_DIV(fx, pc + 0x1A0u, x, t)), 0.5f);
    FX_RETURN(fx, FX_MUL(fx, pc + 0x1B4u, FX_ADD(fx, pc + 0x1B0u, t, FX_DIV(fx, pc + 0x1ACu, x, t)), 0.5f));
}
/* 0x80116D0C */
float gdl_sqrt_impl(gaddr reent, float x)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    return sqrt_body(reent, x, STR_SQRT, gdl_infinity, gdl_frexp_impl, gdl_ldexp_impl, 0x80116D0Cu);
}
/* 0x80116F0C */
float gdl_sqrtf_impl(gaddr reent, float x)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    return sqrt_body(reent, x, STR_SQRTF, gdl_infinityf, gdl_frexpf_impl, gdl_ldexpf_impl, 0x80116F0Cu);
}
/* 0x80116EE4 */
float gdl_sqrt(float x) { return gdl_sqrt_impl(GVAR(gaddr, G_REENT), x); }
/* 0x801170E4 */
float gdl_sqrtf(float x) { return gdl_sqrtf_impl(GVAR(gaddr, G_REENT), x); }

/* ---- tan / cotan ---- */

/* 0x8011710C  tan or cotan of x; ax is |x| as the caller computed it.
 * n = x / (pi/2) rounded to nearest, g = x - n pi/2 (pi/2 in two parts),
 * then tan g = p / q from a rational approximation.  mode bit 1 selects the
 * cotangent; bit 0 is set here when n is odd:
 *   0  p / q      1  q / -p      2  q / p      3  -p / q
 * Any other mode returns 0. */
float gdl_tanf_impl(gaddr reent, float x, float ax, int32_t mode)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    FX_DECL(fx);
    float n, whole, frac, t, g, w, p, q;

    if (FX_LT(fx, 0x8011712Cu, C(0x4FC90FDD), ax)) {
        FX_SYNC(fx);
        return libm_math_error(reent, STR_TANF, x, ax, MATH_OVERFLOW, 0.0f);
    }
    t = FX_MUL(fx, 0x80117170u, x, C(0x3F22F983)); /* x * 2/pi */
    FX_SYNC(fx);
    frac = gdl_modff(t, &n);
    if (FX_LE(fx, 0x8011718Cu, 0.5f, gdl_fabsf(frac))) {
        if (FX_LT(fx, 0x8011719Cu, x, 0.0f))
            n = FX_ADD(fx, 0x801171B8u, n, -1.0f);
        else
            n = FX_ADD(fx, 0x801171C8u, n, 1.0f);
    }
    FX_SYNC(fx);
    frac = gdl_modff(x, &whole);
    t = -FX_MSUB(fx, 0x801171F0u, n, C(0x3FC91000), whole);
    t = FX_ADD(fx, 0x801171F4u, t, frac);
    g = -FX_MSUB(fx, 0x80117204u, n, C(0xB695777A), t);
    FX_SYNC(fx);
    if (FX_LT(fx, 0x8011721Cu, gdl_fabsf(g), C(0x2F8017D6))) {
        p = g;
        q = 1.0f;
    } else {
        w = FX_MUL(fx, 0x80117238u, g, g);
        p = FX_MADD(fx, 0x80117278u, w, C(0xB795D5B9), C(0x3B607415));
        p = FX_MADD(fx, 0x8011727Cu, p, w, C(0xBE0895AF));
        q = FX_MADD(fx, 0x80117280u, w, C(0x3505BBA8), C(0xB9A37B25));
        p = FX_MUL(fx, 0x801172A4u, p, w);
        q = FX_MADD(fx, 0x801172ACu, q, w, C(0x3CD23CF5));
        q = FX_MADD(fx, 0x801172B0u, q, w, C(0xBEEEF582));
        q = FX_MADD(fx, 0x801172B4u, q, w, 1.0f);
        p = FX_MADD(fx, 0x801172B8u, p, g, g);
    }
    mode |= FX_TRUNC_W(fx, 0x801172C0u, n) & 1;
    switch (mode) {
    case 0: FX_RETURN(fx, FX_DIV(fx, 0x801172E8u, p, q));
    case 1: FX_RETURN(fx, FX_DIV(fx, 0x80117314u, q, -p));
    case 2: FX_RETURN(fx, FX_DIV(fx, 0x80117314u, q, p));
    case 3: FX_RETURN(fx, FX_DIV(fx, 0x8011731Cu, -p, q));
    default: FX_RETURN(fx, 0.0f);
    }
}

/* 0x80117338  cotan with the re-entrancy pointer.  cotan(0) is an overflow
 * error returning FLT_MAX. */
float gdl_cotanf_impl(gaddr reent, float x)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    FX_DECL(fx);
    float ax = gdl_fabsf(x);
    if (FX_LT(fx, 0x80117360u, ax, C(0x00800000))) { /* smallest normal float */
        FX_SYNC(fx);
        return libm_math_error(reent, STR_COTANF, x, 0.0f, MATH_OVERFLOW, GVAR(float, G_COTANF_OVERFLOW));
    }
    FX_SYNC(fx);
    return gdl_tanf_impl(reent, x, ax, 2);
}

/* 0x801173E8 */
float gdl_tanf_r(gaddr reent, float x)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    return gdl_tanf_impl(reent, x, gdl_fabsf(x), 0);
}

/* 0x80117430 */
float gdl_tanf(float x)
{
    float ax = gdl_fabsf(x);
    return gdl_tanf_impl(GVAR(gaddr, G_REENT), x, ax, 0);
}
