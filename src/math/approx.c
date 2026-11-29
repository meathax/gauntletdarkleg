/* Fast approximations used by game logic and the renderer. */
#include "gdl_fp.h"
#include "gdl_math.h"
#include "libm/gdl_libm.h"
#include "math/gdl_fpx.h"
#include <string.h>

static float from_bits(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }

/* 0x800C7E90  Approximate sqrt(x*x + y*y) as big + k * small, where k is
 * chosen from eight bands of the ratio small/big (octagonal approximation
 * refined to 8 slopes).  Returns the other component unchanged when one of
 * them is below 0.0001.  Each band limit is a product big * f compared with small; the result is the
 * MADD small * k + big. */
float ApproxLength2D(float x, float y)
{
    FX_DECL(fx);
    float big, small;

    if (FX_LT(fx, 0x800C7E98u, x, 0.0f))
        x = -x;
    if (FX_LT(fx, 0x800C7EA4u, y, 0.0f))
        y = -y;
    if (FX_LT(fx, 0x800C7EBCu, x, 0.0001f))
        FX_RETURN(fx, y);
    if (FX_LT(fx, 0x800C7ED0u, y, 0.0001f))
        FX_RETURN(fx, x);
    if (FX_LE(fx, 0x800C7EDCu, y, x)) {
        big = x;
        small = y;
    } else {
        big = y;
        small = x;
    }

#define BELOW(pc, f) FX_LE(fx, (pc) + 4u, small, FX_MUL(fx, (pc), big, (f)))
#define LENGTH(pc, k) FX_RETURN(fx, FX_MADD(fx, (pc), small, from_bits(k), big))
    if (BELOW(0x800C7F00u, 0.5f)) {
        if (BELOW(0x800C7F18u, 0.25f)) {
            if (BELOW(0x800C7F30u, 0.125f))
                LENGTH(0x800C7F50u, 0x3D83126Fu); /* 0.064 */
            LENGTH(0x800C7F64u, 0x3DFDF3B6u);     /* 0.124 */
        }
        if (BELOW(0x800C7F70u, 0.375f))
            LENGTH(0x800C7F90u, 0x3E395810u);     /* 0.181 */
        LENGTH(0x800C7FA4u, 0x3E71A9FCu);         /* 0.236 */
    }
    if (BELOW(0x800C7FB0u, 0.75f)) {
        if (BELOW(0x800C7FC8u, 0.625f))
            LENGTH(0x800C7FE8u, 0x3E92F1AAu);     /* 0.287 */
        LENGTH(0x800C7FFCu, 0x3EAA7EFAu);         /* 0.333 */
    }
    if (BELOW(0x800C8008u, 0.875f))
        LENGTH(0x800C8028u, 0x3EC08312u);         /* 0.376 */
    LENGTH(0x800C8038u, 0x3ED3F7CFu);             /* 0.414 */
#undef BELOW
#undef LENGTH
}

/* 0x800C8044  Piecewise-linear sqrt(x) for 0 <= x <= 1, exact at 1/8, 1/4,
 * 1/2 and 1.  Inputs at or below 0.0001 return 0.  (x - 0.5 is computed in the delay slot of the 0.5 test, only
 * when x > 0.5.) */
float ApproxSqrt01(float x)
{
    FX_DECL(fx);
    if (FX_LE(fx, 0x800C8050u, x, 0.0001f))
        FX_RETURN(fx, 0.0f);
    if (FX_LE(fx, 0x800C806Cu, x, 0.5f)) {
        if (FX_LE(fx, 0x800C8080u, x, 0.25f)) {
            if (FX_LE(fx, 0x800C8094u, x, 0.125f))
                FX_RETURN(fx, FX_MUL(fx, 0x800C80B0u, x, from_bits(0x40350481u)));                   /* 2.8284 x */
            FX_RETURN(fx, FX_MADD(fx, 0x800C80D0u, x, from_bits(0x3F95F6FDu), from_bits(0x3E541206u))); /* 0.2071 + 1.1716 x */
        }
        FX_RETURN(fx, FX_MADD(fx, 0x800C80F0u, x, from_bits(0x3F541206u), from_bits(0x3E95F6FDu)));     /* 0.2929 + 0.8284 x */
    }
    const float d = FX_SUB(fx, 0x800C8074u, x, 0.5f);
    FX_RETURN(fx, FX_MADD(fx, 0x800C8110u, d, from_bits(0x3F15F6FDu), from_bits(0x3F350481u))); /* 0.7071 + 0.5858 (x - 0.5) */
}

/* 0x800C8114  sin(x) for small |x|: x + x * (x^2 * P(x^2)) with a degree-9
 * odd polynomial; the kernel of the engine's own fast sine (0x800C8160). */
float FastSinKernel(float x)
{
    FX_DECL(fx);
    float x2 = FX_MUL(fx, 0x800C8114u, x, x);
    float p = FX_MADD(fx, 0x800C8130u, x2, from_bits(0x3638EF1Du), from_bits(0xB9500D01u)); /* -1/7! + x2/9! */
    p = FX_MADD(fx, 0x800C814Cu, x2, p, from_bits(0x3C088889u));                            /*  1/5! */
    p = FX_MADD(fx, 0x800C8150u, x2, p, from_bits(0xBE2AAAABu));                            /* -1/3! */
    p = FX_MUL(fx, 0x800C8154u, x2, p);
    FX_RETURN(fx, FX_MADD(fx, 0x800C815Cu, x, p, x));
}

/* 0x800C8488  1/sqrt(x) from the table built by InvSqrtTableInit.  Five
 * bands with steps 0.05, 1, 20, 500 and 10000; x >= 2,000,000 uses the last
 * entry.  The index is truncated, not rounded, and x below 0.05 reads the
 * entry before the first band value (index 0 holds 1/sqrt(0.05)).  The address is table + 4 * index in 32 bits
 * (an unrepresentable index, 0x7FFFFFFF with the Invalid trap masked, reads the word before the table). */
float InvSqrtLookup(float x)
{
    FX_DECL(fx);
    int32_t index;

    if (FX_LE(fx, 0x800C8498u, 2000000.0f, x))
        index = 1000;
    else if (FX_LE(fx, 0x800C84B8u, 100000.0f, x))
        index = FX_TRUNC_W(fx, 0x800C84D4u, FX_MUL(fx, 0x800C84D0u, x, 0.0001f)) + 800;
    else if (FX_LE(fx, 0x800C84ECu, 4000.0f, x))
        index = FX_TRUNC_W(fx, 0x800C8508u, FX_MUL(fx, 0x800C8504u, x, from_bits(0x3B03126Fu))) + 600; /* x * 0.002 */
    else if (FX_LE(fx, 0x800C8520u, 200.0f, x))
        index = FX_TRUNC_W(fx, 0x800C853Cu, FX_MUL(fx, 0x800C8538u, x, from_bits(0x3D4CCCCDu))) + 400; /* x * 0.05 */
    else if (FX_LE(fx, 0x800C8554u, 10.0f, x))
        index = FX_TRUNC_W(fx, 0x800C8560u, x) + 200;
    else
        index = FX_TRUNC_W(fx, 0x800C857Cu, FX_MUL(fx, 0x800C8578u, x, 20.0f));
    FX_RETURN(fx, GVAR(float, G_INV_SQRT_TABLE + 4u * (uint32_t)index));
}

#define FN_DEBUG_PRINTF 0x800C4784u    /* DebugPrintf(format, ...) */
#define STR_SIN_BAD_INPUT 0x80135F24u  /* "sin bad input: %f" */

#define TWO_PI from_bits(0x40C90FDBu)
#define PI from_bits(0x40490FDBu)
#define HALF_PI from_bits(0x3FC90FDBu)
#define THREE_HALF_PI from_bits(0x4096CBE4u)

/* 0x800C8160  The engine's own sine: reduce to [0, 2 pi) by repeated addition
 * or subtraction of 2 pi, fold into the first quadrant, evaluate
 * FastSinKernel.  An infinity or NaN is reported and gives 0.  (Like
 * AngleWrap, the reduction does not end for values so large that 2 pi is
 * lost in rounding.) */
float FastSin(float x)
{
    FX_DECL(fx);
    float k;

    if (((gdl_fbits(x) >> 23) & 0xFF) == 0xFF) {
        gdl_guest_regs r = { { STR_SIN_BAD_INPUT, gdl_fbits(x), gdl_fbits(x) } };
        gdl_guest_call(FN_DEBUG_PRINTF, &r);
        return 0.0f;
    }
    if (FX_LT(fx, 0x800C81A4u, x, 0.0f)) {
        x = FX_ADD(fx, 0x800C81BCu, x, TWO_PI);
        while (FX_LT(fx, 0x800C81C0u, x, 0.0f))
            x = FX_ADD(fx, 0x800C81C8u, x, TWO_PI);
    }
    while (FX_LE(fx, 0x800C81E4u, TWO_PI, x))
        x = FX_SUB(fx, 0x800C81ECu, x, TWO_PI);

    if (FX_LT(fx, 0x800C81FCu, x, HALF_PI)) {
        FX_SYNC(fx);
        return FastSinKernel(x);
    }
    if (FX_LT(fx, 0x800C8224u, x, PI)) {
        k = FX_SUB(fx, 0x800C8234u, PI, x);
        FX_SYNC(fx);
        return FastSinKernel(k);
    }
    if (FX_LT(fx, 0x800C824Cu, x, THREE_HALF_PI))
        k = FX_SUB(fx, 0x800C8254u, x, PI);
    else
        k = FX_SUB(fx, 0x800C8264u, TWO_PI, x);
    FX_SYNC(fx);
    return -FastSinKernel(k);
}

/* 0x800C8280 */
float FastCos(float x)
{
    FX_DECL(fx);
    const float shifted = FX_ADD(fx, 0x800C8298u, x, HALF_PI);
    FX_SYNC(fx);
    return FastSin(shifted);
}

/* One band of the 1/sqrt table: 200 entries 1/sqrt(i * step), i = 1..200
 * (the band with step 1 does not multiply).  The square root is the sqrt.s
 * instruction; the library fallback for a NaN result is never taken (the
 * operand is positive). */
static inline float *inv_sqrt_band(float *entry, float step, int scaled)
{
    for (int32_t i = 1; i < 201; i++) {
        float x = scaled ? (float)i * step : (float)i;
        float root = __builtin_sqrtf(x);
        if (root != root)
            root = gdl_sqrtf(x);
        *entry++ = 1.0f / root;
    }
    return entry;
}

/* 0x800C82A8  Fill the table read by InvSqrtLookup: bands with steps 0.05,
 * 1, 20, 500 and 10000, then one final value (1e-5) for everything from
 * 2,000,000 up. */
void InvSqrtTableInit(void)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    float *entry = GPTR(float, G_INV_SQRT_TABLE);

    entry = inv_sqrt_band(entry, from_bits(0x3D4CCCCDu), 1); /* 0.05 */
    entry = inv_sqrt_band(entry, 1.0f, 0);
    entry = inv_sqrt_band(entry, 20.0f, 1);
    entry = inv_sqrt_band(entry, 500.0f, 1);
    entry = inv_sqrt_band(entry, 10000.0f, 1);
    *entry = from_bits(0x3727C5ACu); /* 1e-5 */
}
