/* Polynomial kernels and small helpers of the game's math library. */
#include "gdl_fp.h"
#include "gdl_libm.h"
#include "math/gdl_fpx.h"
#include <string.h>

static float from_bits(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }

/* 0x80115ABC
 * Note the comparison: fabsf(+0.0) returns -0.0, because 0 < x is false. */
float gdl_fabsf(float x)
{
    FX_DECL(fx);
    if (FX_LT(fx, 0x80115AC0u, 0.0f, x))
        FX_RETURN(fx, x);
    FX_RETURN(fx, -x);
}

/* 0x80115F24 / 0x80115F38: +infinity (used as the overflow result). */
float gdl_infinity(void) { return from_bits(0x7F800000u); }
float gdl_infinityf(void) { return from_bits(0x7F800000u); }

/* 0x80115F6C / 0x80115F80: 2^23, the smallest float with no fraction bits. */
float gdl_two23(void) { return 8388608.0f; }
float gdl_two23f(void) { return 8388608.0f; }

/* sin(x) for |x| <= pi/2: x + x * (x^2 * P(x^2)), degree-15 odd polynomial.
 * Coefficients are close to -1/3!, 1/5!, -1/7!, ...  The two copies of the routine have the same layout; pc is the
 * address of the first instruction (the MUL.S of x^2). */
static float sin_kernel(float x, uint32_t pc)
{
    FX_DECL(fx);
    float x2 = FX_MUL(fx, pc, x, x);
    float p = FX_MADD(fx, pc + 0x1Cu, x2, from_bits(0x274407FBu), from_bits(0xAB572107u));
    p = FX_MADD(fx, pc + 0x44u, x2, p, from_bits(0x2F3091E3u)); /*  1.6059e-10  ~ 1/13! */
    p = FX_MADD(fx, pc + 0x48u, x2, p, from_bits(0xB2D7322Au)); /* -2.5052e-08  ~ -1/11! */
    p = FX_MADD(fx, pc + 0x4Cu, x2, p, from_bits(0x3638EF1Du)); /*  2.7557e-06  ~ 1/9! */
    p = FX_MADD(fx, pc + 0x74u, x2, p, from_bits(0xB9500D01u)); /* -1.9841e-04  ~ -1/7! */
    p = FX_MADD(fx, pc + 0x78u, x2, p, from_bits(0x3C088889u)); /*  8.3333e-03  ~ 1/5! */
    p = FX_MADD(fx, pc + 0x7Cu, x2, p, from_bits(0xBE2AAAABu)); /* -1.6667e-01  ~ -1/3! */
    p = FX_MUL(fx, pc + 0x80u, x2, p);
    FX_RETURN(fx, FX_MADD(fx, pc + 0x88u, x, p, x));
}
/* 0x801167EC */
float gdl_sin_kernel(float x) { return sin_kernel(x, 0x801167ECu); }
/* 0x80116A7C */
float gdl_sin_kernelf(float x) { return sin_kernel(x, 0x80116A7Cu); }

/* atan(x) for 0 <= x < tan(pi/8): x * P(x^2) / Q(x^2), a degree-4 over
 * degree-5 rational approximation.  pc: the first instruction of the copy (both copies have the same layout; the
 * original interleaves the last term of P with the start of Q). */
static float atan_kernel(float x, uint32_t pc)
{
    FX_DECL(fx);
    float x2 = FX_MUL(fx, pc, x, x);
    float p = FX_MADD(fx, pc + 0x34u, x2, from_bits(0x41813AA8u), from_bits(0x43863676u)); /* 268.42 + x2 * 16.154 */
    p = FX_MADD(fx, pc + 0x38u, p, x2, from_bits(0x449020F0u));                             /* 1153.03 */
    p = FX_MADD(fx, pc + 0x60u, p, x2, from_bits(0x44DE8D01u));                             /* 1780.41 */
    float q = FX_ADD(fx, pc + 0x64u, x2, from_bits(0x426BD3F0u));                           /* x2 + 58.957 */
    p = FX_MADD(fx, pc + 0x80u, p, x2, from_bits(0x4460324Du));                             /*  896.79 */
    q = FX_MADD(fx, pc + 0x84u, q, x2, from_bits(0x440610FCu));                             /*  536.27 */
    q = FX_MADD(fx, pc + 0x88u, q, x2, from_bits(0x44D05915u));                             /* 1666.78 */
    q = FX_MADD(fx, pc + 0x8Cu, q, x2, from_bits(0x4501F55Cu));                             /* 2079.33 */
    q = FX_MADD(fx, pc + 0x90u, q, x2, from_bits(0x4460324Du));                             /*  896.79 */
    const float r = FX_DIV(fx, pc + 0x94u, p, q);
    FX_RETURN(fx, FX_MUL(fx, pc + 0x9Cu, r, x));
}
/* 0x8011746C */
float gdl_atan_kernel(float x) { return atan_kernel(x, 0x8011746Cu); }
/* 0x8011552C */
float gdl_atan_kernelf(float x) { return atan_kernel(x, 0x8011552Cu); }

/* atan(x) for x >= 0, reducing the argument to the kernel's range:
 *   x <  tan(pi/8)        kernel(x)
 *   x >  tan(3pi/8)       pi/2 - kernel(1/x)
 *   otherwise             pi/4 + kernel((x-1)/(x+1)) */
#define TAN_PI_8 0x3ED413CDu  /* 0.41421357 */
#define TAN_3PI_8 0x401A827Au /* 2.4142137 */
#define PI_4 0x3F490FDBu
#define PI_2 0x3FC90FDBu

/* The two copies of the reduction (0x8011750C double-named, 0x801155CC single) have the same layout; pc is the
 * first instruction, kernel the matching kernel. */
static float atan_positive(float x, uint32_t pc, float (*kernel)(float))
{
    FX_DECL(fx);
    if (FX_LT(fx, pc + 0x10u, x, from_bits(TAN_PI_8))) {
        FX_SYNC(fx);
        return kernel(x);
    }
    if (FX_LT(fx, pc + 0x3Cu, from_bits(TAN_3PI_8), x)) {
        const float r = FX_DIV(fx, pc + 0x80u, 1.0f, x);
        FX_SYNC(fx);
        const float k = kernel(r);
        FX_RETURN(fx, FX_SUB(fx, pc + 0x90u, from_bits(PI_2), k));
    }
    const float num = FX_SUB(fx, pc + 0x50u, x, 1.0f);
    const float den = FX_ADD(fx, pc + 0x54u, x, 1.0f);
    const float r = FX_DIV(fx, pc + 0x5Cu, num, den);
    FX_SYNC(fx);
    const float k = kernel(r);
    FX_RETURN(fx, FX_ADD(fx, pc + 0x70u, k, from_bits(PI_4)));
}
/* 0x8011750C */
float gdl_atan_positive(float x) { return atan_positive(x, 0x8011750Cu, gdl_atan_kernel); }
/* 0x801155CC */
float gdl_atan_positivef(float x) { return atan_positive(x, 0x801155CCu, gdl_atan_kernelf); }

/* 0x8011566C  atanf(+0.0) and atanf(-0.0) both return -0.0 (0 < x is false,
 * so the negative branch is taken). */
float gdl_atanf(float x)
{
    FX_DECL(fx);
    if (FX_LT(fx, 0x80115670u, 0.0f, x)) {
        FX_SYNC(fx);
        return gdl_atan_positivef(x);
    }
    FX_SYNC(fx);
    return -gdl_atan_positivef(-x);
}
