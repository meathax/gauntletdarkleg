/* Entry points of the game's math library: frexp, ldexp, fmod, sin, cos and
 * their float-named twins.
 *
 * Each public routine is a thin wrapper that passes the C library's
 * re-entrancy pointer (the word at 0x8021D2B4) to an implementation routine;
 * the implementation takes its float arguments as raw bits in the integer
 * argument registers because the first argument is a pointer.
 *
 * Errors go to MathError (0x800C4A64). It formats the routine name and
 * argument for the error type, prints the diagnostic, and returns +0.0f.
 *
 * The library is linked twice (see gdl_libm.h).  The two copies of a routine
 * differ only in the helpers they call and in the name they report, so each
 * body is written once and instantiated for both.
 */
#include "libm_internal.h"
#include "libc/gdl_libc.h"
#include "math/gdl_fpx.h"

#define STR_FMOD 0x80150D24u
#define STR_FMODF 0x80150CB4u
#define STR_FREXP 0x80150CBCu
#define STR_FREXPF 0x80150CC4u
#define STR_LDEXPF 0x80150CCCu
#define STR_SIN 0x80150CE8u
#define STR_COS 0x80150CECu
#define STR_SINF 0x80150CF0u
#define STR_COSF 0x80150CF8u
#define G_LDEXP_OVERFLOW_NEG 0x80150CD4u /* float returned for an overflow with x < 0 */
#define G_LDEXP_OVERFLOW_POS 0x80150CD8u

#define TWO_PI 6.2831855f   /* 0x40C90FDB */
#define PI 3.1415927f       /* 0x40490FDB */
#define HALF_PI 1.5707964f  /* 0x3FC90FDB */
#define THREE_HALF_PI 4.712389f /* 0x4096CBE4 */

/* Split x into a mantissa in [0.5, 1) and a power of two.
 * A denormal x is doubled until it is normal.  Both copies have the same layout; pc is the first instruction
 * (the C.EQ.S with zero is at +0x50, the doubling ADD.S at +0x80). */
LIBM_INLINE float frexp_body(gaddr reent, float x, int32_t *exponent, gaddr name, uint32_t pc)
{
    FX_DECL(fx);
    uint32_t bits = gdl_fbits(x);
    int32_t e;

    if (libm_exponent_field(x) == 0xFF) {
        *exponent = 0;
        return libm_math_error(reent, name, x, 0.0f, MATH_DOMAIN, x);
    }
    if (FX_EQ(fx, pc + 0x50u, x, 0.0f)) {
        *exponent = 0;
        FX_RETURN(fx, x);
    }
    e = (int32_t)((bits >> 23) & 0xFF) - 0x7E;
    if (((bits >> 23) & 0xFF) == 0) {
        e = -0x7E;
        do {
            x = FX_ADD(fx, pc + 0x80u, x, x);
            bits = gdl_fbits(x);
            e--;
        } while (((bits >> 23) & 0xFF) == 0);
    }
    *exponent = e;
    FX_RETURN(fx, gdl_bits_float((bits & 0x807FFFFFu) | 0x3F000000u));
}
/* 0x80115D4C */
float gdl_frexp_impl(gaddr reent, float x, int32_t *exponent) { return frexp_body(reent, x, exponent, STR_FREXP, 0x80115D4Cu); }
/* 0x80115E38 */
float gdl_frexpf_impl(gaddr reent, float x, int32_t *exponent) { return frexp_body(reent, x, exponent, STR_FREXPF, 0x80115E38u); }

/* 0x80115FD8  x * 2^n by editing the exponent field.  On an overflow the sign of x is tested before n is converted
 * to float for the error report. */
float gdl_ldexpf_impl(gaddr reent, float x, int32_t n)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    FX_DECL(fx);
    uint32_t bits, e;

    if (n == 0)
        return x;
    if (FX_EQ(fx, 0x80115FF8u, x, 0.0f))
        FX_RETURN(fx, x);
    bits = gdl_fbits(x);
    e = (bits >> 23) & 0xFF;
    if (n > 0) {
        if (n + ((int32_t)e - 0x7F) < 0x81)
            FX_RETURN(fx, gdl_bits_float((bits & 0x807FFFFFu) | (((e + (uint32_t)n) & 0xFF) << 23)));
        const int negative = FX_LT(fx, 0x80116034u, x, 0.0f);
        const float fn = FX_CVT_S_W(fx, 0x8011603Cu, n);
        FX_SYNC(fx);
        return libm_math_error(reent, STR_LDEXPF, x, fn, MATH_OVERFLOW,
                               negative ? GVAR(float, G_LDEXP_OVERFLOW_NEG) : GVAR(float, G_LDEXP_OVERFLOW_POS));
    }
    if (n + ((int32_t)e - 0x7F) < -0x80) {
        const float fn = FX_CVT_S_W(fx, 0x801160CCu, n);
        FX_SYNC(fx);
        return libm_math_error(reent, STR_LDEXPF, x, fn, MATH_UNDERFLOW, 0.0f);
    }
    FX_SYNC(fx);
    return gdl_bits_float((bits & 0x807FFFFFu) | (((e - (uint32_t)gdl_abs(n)) & 0xFF) << 23));
}

/* 0x80115F90  The double-name ldexp only forwards to the float one (and so
 * reports errors as "ldexpf"). */
float gdl_ldexp_impl(gaddr reent, float x, int32_t n)
{
    return gdl_ldexpf_impl(reent, x, n);
}

/* fmod by repeated subtraction of y scaled to the exponent of the running
 * remainder.  When the scaled y is larger than the remainder, half of it is
 * subtracted instead (NMSUB: -(t * 0.5 - ax)).  The result takes the sign of x; fmodf(+0, y) is -0
 * because of how gdl_fabsf treats zero.  Both copies have the same layout; pc is the first instruction. */
LIBM_INLINE float fmod_body(gaddr reent, float x, float y, gaddr name, float (*infinity)(void),
                            float (*frexp_impl)(gaddr, float, int32_t *), float (*ldexp_impl)(gaddr, float, int32_t),
                            uint32_t pc)
{
    FX_DECL(fx);
    float ax, ay, t;
    int32_t ex, ey;

    if (FX_EQ(fx, pc + 0x20u, y, 0.0f)) {
        FX_SYNC(fx);
        return libm_math_error(reent, name, x, y, MATH_DOMAIN, x);
    }
    FX_SYNC(fx);
    if (libm_exponent_field(y) == 0xFF || libm_exponent_field(x) == 0xFF)
        return infinity();
    ax = gdl_fabsf(x);
    ay = gdl_fabsf(y);
    frexp_impl(reent, ay, &ey);
    if (FX_LE(fx, pc + 0xC8u, ay, ax)) {
        do {
            FX_SYNC(fx);
            frexp_impl(reent, ax, &ex);
            t = ldexp_impl(reent, ay, ex - ey);
            if (FX_LE(fx, pc + 0x100u, t, ax))
                ax = FX_SUB(fx, pc + 0x10Cu, ax, t);
            else
                ax = -FX_MSUB(fx, pc + 0x108u, t, 0.5f, ax);
        } while (FX_LE(fx, pc + 0x114u, ay, ax));
    }
    if (FX_LE(fx, pc + 0x124u, 0.0f, x))
        FX_RETURN(fx, ax);
    FX_RETURN(fx, -ax);
}
/* 0x801175E4 */
float gdl_fmod_impl(gaddr reent, float x, float y)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    return fmod_body(reent, x, y, STR_FMOD, gdl_infinity, gdl_frexp_impl, gdl_ldexp_impl, 0x801175E4u);
}
/* 0x80115BCC */
float gdl_fmodf_impl(gaddr reent, float x, float y)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    return fmod_body(reent, x, y, STR_FMODF, gdl_infinityf, gdl_frexpf_impl, gdl_ldexpf_impl, 0x80115BCCu);
}

/* 0x80115D20 */
float gdl_fmodf(float x, float y)
{
    return gdl_fmodf_impl(GVAR(gaddr, G_REENT), x, y);
}

/* Reduce to [0, 2 pi), fold into the first quadrant, evaluate the polynomial.  Both copies have the same layout; pc
 * is the first instruction. */
LIBM_INLINE float sin_body(gaddr reent, float x, gaddr name, float (*fmod_impl)(gaddr, float, float),
                           float (*kernel)(float), uint32_t pc)
{
    FX_DECL(fx);
    float k;

    if (libm_exponent_field(x) == 0xFF)
        return libm_math_error(reent, name, x, 0.0f, MATH_DOMAIN, x);
    if (FX_LT(fx, pc + 0x50u, x, 0.0f)) {
        FX_SYNC(fx);
        const float r = fmod_impl(reent, -x, TWO_PI);
        x = FX_SUB(fx, pc + 0x80u, TWO_PI, r);
    } else if (FX_LE(fx, pc + 0x90u, TWO_PI, x)) {
        FX_SYNC(fx);
        x = fmod_impl(reent, x, TWO_PI);
    }

    if (FX_LT(fx, pc + 0xBCu, x, HALF_PI)) {
        FX_SYNC(fx);
        return kernel(x);
    }
    if (FX_LT(fx, pc + 0xE4u, x, PI)) {
        const float r = FX_SUB(fx, pc + 0xF4u, PI, x);
        FX_SYNC(fx);
        return kernel(r);
    }
    if (FX_LT(fx, pc + 0x10Cu, x, THREE_HALF_PI))
        k = FX_SUB(fx, pc + 0x114u, x, PI);
    else
        k = FX_SUB(fx, pc + 0x124u, TWO_PI, x);
    FX_SYNC(fx);
    return -kernel(k);
}
/* 0x80116878  (Double-name copy of gdl_sinf_impl.) */
float gdl_sin_impl(gaddr reent, float x) { return sin_body(reent, x, STR_SIN, gdl_fmod_impl, gdl_sin_kernel, 0x80116878u); }
/* 0x80116B08 */
float gdl_sinf_impl(gaddr reent, float x) { return sin_body(reent, x, STR_SINF, gdl_fmodf_impl, gdl_sin_kernelf, 0x80116B08u); }

/* 0x801169BC */
float gdl_sin(float x)
{
    return gdl_sin_impl(GVAR(gaddr, G_REENT), x);
}
/* 0x80116C4C */
float gdl_sinf(float x)
{
    return gdl_sinf_impl(GVAR(gaddr, G_REENT), x);
}

/* 0x801169E4  cos(x) = sin(x + pi/2). */
float gdl_cos_impl(gaddr reent, float x)
{
    if (libm_exponent_field(x) == 0xFF)
        return libm_math_error(reent, STR_COS, x, 0.0f, MATH_DOMAIN, x);
    FX_DECL(fx);
    const float shifted = FX_ADD(fx, 0x80116A10u, x, HALF_PI);
    FX_SYNC(fx);
    return gdl_sin_impl(reent, shifted);
}
/* 0x80116C74 */
float gdl_cosf_impl(gaddr reent, float x)
{
    if (libm_exponent_field(x) == 0xFF)
        return libm_math_error(reent, STR_COSF, x, 0.0f, MATH_DOMAIN, x);
    FX_DECL(fx);
    const float shifted = FX_ADD(fx, 0x80116CA0u, x, HALF_PI);
    FX_SYNC(fx);
    return gdl_sinf_impl(reent, shifted);
}

/* 0x80116A54 */
float gdl_cos(float x)
{
    return gdl_cos_impl(GVAR(gaddr, G_REENT), x);
}
/* 0x80116CE4 */
float gdl_cosf(float x)
{
    return gdl_cosf_impl(GVAR(gaddr, G_REENT), x);
}
