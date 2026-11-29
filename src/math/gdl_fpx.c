/* Slow paths of math/gdl_fpx.h: the operation once more with the host exception flags of exactly that operation. */
#include "math/gdl_fpx.h"

void gdl_fx_report(GdlFx *fx, uint32_t causes, uint32_t pc)
{
    fx->pending_pc = 0u;
    gdl_guest_fp_instruction(causes, pc); /* does not return when an enabled cause traps */
}

/* out of line, so that the flags read after the call belong to this operation alone */
__attribute__((noinline)) static float fx_s_add(float a, float b) { return a + b; }
__attribute__((noinline)) static float fx_s_sub(float a, float b) { return a - b; }
__attribute__((noinline)) static float fx_s_mul(float a, float b) { return a * b; }
__attribute__((noinline)) static float fx_s_div(float a, float b) { return a / b; }
__attribute__((noinline)) static float fx_s_sqrt(float a) { return __builtin_sqrtf(a); }
__attribute__((noinline)) static double fx_d_add(double a, double b) { return a + b; }
__attribute__((noinline)) static double fx_d_sub(double a, double b) { return a - b; }
__attribute__((noinline)) static double fx_d_mul(double a, double b) { return a * b; }
__attribute__((noinline)) static double fx_d_div(double a, double b) { return a / b; }
__attribute__((noinline)) static double fx_d_sqrt(double a) { return __builtin_sqrt(a); }
__attribute__((noinline)) static float fx_s_from_d(double a) { return (float)a; }

static unsigned fx_flags_begin(void)
{
    const unsigned before = _mm_getcsr();
    _mm_setcsr(before & ~0x3Fu);
    return before;
}
/* host Invalid / Divide-by-zero / Overflow (and Underflow / Inexact under the full rule) of the operation since
 * fx_flags_begin, as GDL_FP_* causes */
static uint32_t fx_flags_end(const GdlFx *fx, unsigned before)
{
    const unsigned flags = _mm_getcsr() & 0x3Fu;
    uint32_t causes = 0u;
    _mm_setcsr(before | flags);
    if (flags & 0x01u) causes |= GDL_FP_INVALID;
    if (flags & 0x04u) causes |= GDL_FP_DIVZERO;
    if (flags & 0x08u) causes |= GDL_FP_OVERFLOW;
    if (fx->full) {
        if (flags & 0x10u) causes |= GDL_FP_UNDERFLOW;
        if (flags & 0x20u) causes |= GDL_FP_INEXACT;
    }
    return causes;
}
static void fx_finish(GdlFx *fx, uint32_t causes, uint32_t pc)
{
    if (causes) gdl_fx_report(fx, causes, pc);
    else fx->pending_pc = pc;
}

float gdl_fx_slow_s(GdlFx *fx, int op, float a, float b, uint32_t pc)
{
    /* default rule: a NaN operand is Invalid; the second operand counts for ADD/SUB/MUL/DIV only */
    uint32_t causes = (!fx->full && (gdl_fx_nanf(a) || (op <= GDL_FX_DIV && gdl_fx_nanf(b)))) ? GDL_FP_INVALID : 0u;
    const unsigned before = fx_flags_begin();
    float r;
    switch (op) {
    case GDL_FX_ADD: r = fx_s_add(a, b); break;
    case GDL_FX_SUB: r = fx_s_sub(a, b); break;
    case GDL_FX_MUL: r = fx_s_mul(a, b); break;
    case GDL_FX_DIV: r = fx_s_div(a, b); break;
    case GDL_FX_SQRT: r = fx_s_sqrt(a); break;
    case GDL_FX_RECIP: r = fx_s_div(1.0f, a); break;
    default: r = fx_s_div(1.0f, fx_s_sqrt(a)); break;
    }
    causes |= fx_flags_end(fx, before);
    fx_finish(fx, causes, pc);
    return r;
}
double gdl_fx_slow_d(GdlFx *fx, int op, double a, double b, uint32_t pc)
{
    uint32_t causes = (!fx->full && (gdl_fx_nand(a) || (op <= GDL_FX_DIV && gdl_fx_nand(b)))) ? GDL_FP_INVALID : 0u;
    const unsigned before = fx_flags_begin();
    double r;
    switch (op) {
    case GDL_FX_ADD: r = fx_d_add(a, b); break;
    case GDL_FX_SUB: r = fx_d_sub(a, b); break;
    case GDL_FX_MUL: r = fx_d_mul(a, b); break;
    case GDL_FX_DIV: r = fx_d_div(a, b); break;
    case GDL_FX_SQRT: r = fx_d_sqrt(a); break;
    case GDL_FX_RECIP: r = fx_d_div(1.0, a); break;
    default: r = fx_d_div(1.0, fx_d_sqrt(a)); break;
    }
    causes |= fx_flags_end(fx, before);
    fx_finish(fx, causes, pc);
    return r;
}
float gdl_fx_slow_madd_s(GdlFx *fx, float a, float b, float c, int sub, uint32_t pc)
{
    uint32_t causes = (!fx->full && (gdl_fx_nanf(a) || gdl_fx_nanf(b) || gdl_fx_nanf(c))) ? GDL_FP_INVALID : 0u;
    const unsigned before = fx_flags_begin();
    const float p = fx_s_mul(a, b);
    const float r = sub ? fx_s_sub(p, c) : fx_s_add(p, c);
    causes |= fx_flags_end(fx, before);
    fx_finish(fx, causes, pc);
    return r;
}
/* float/double -> 32-bit integer with the MIPS result for an unrepresentable value (0x7FFFFFFF, Invalid) */
int32_t gdl_fx_cvt_w(GdlFx *fx, double x, int mode, uint32_t pc)
{
    double r;
    if (x != x) {
        fx_finish(fx, GDL_FP_INVALID, pc);
        return 0x7FFFFFFF;
    }
    switch (mode) {
    case 0: { /* nearest, ties to even, whatever the current mode */
        const double f = __builtin_floor(x), d = x - f;
        r = (d > 0.5 || (d == 0.5 && __builtin_fmod(f, 2.0) != 0.0)) ? f + 1.0 : f;
        break; }
    case 1: r = __builtin_trunc(x); break;
    case 2: r = __builtin_ceil(x); break;
    case 3: r = __builtin_floor(x); break;
    default: r = __builtin_nearbyint(x); break;
    }
    if (r >= 2147483648.0 || r < -2147483648.0) {
        fx_finish(fx, GDL_FP_INVALID, pc);
        return 0x7FFFFFFF;
    }
    fx_finish(fx, (fx->full && r != x) ? GDL_FP_INEXACT : 0u, pc); /* rounded: Inexact under the full rule */
    return (int32_t)r;
}
/* CVT.S.W under the full rule: Inexact when the integer is not representable */
float gdl_fx_cvt_s_w_full(GdlFx *fx, int32_t v, uint32_t pc)
{
    const float r = (float)v;
    fx_finish(fx, (double)r != (double)v ? GDL_FP_INEXACT : 0u, pc);
    return r;
}
float gdl_fx_cvt_s_d(GdlFx *fx, double x, uint32_t pc)
{
    uint32_t causes = gdl_fx_nand(x) ? GDL_FP_INVALID : 0u;
    const unsigned before = fx_flags_begin();
    const float r = fx_s_from_d(x);
    causes |= fx_flags_end(fx, before);
    fx_finish(fx, causes, pc);
    return r;
}
