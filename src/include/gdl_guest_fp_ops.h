/* Precise guest floating point for readable C (owner: modules core, camera, world, mb_psys).
 *
 * The original runs with FP traps enabled (FCR31 0x01000F01: V, Z, O and U).  An instruction whose cause is
 * enabled traps before it writes its result, and the game's FP exception handler (0x800F907C) emulates it.
 * So readable C that does FP arithmetic says, for every FP instruction of the original, which instruction it
 * is (its raw PC) and which IEEE causes it raised: gdl_guest_fp_instruction(causes, pc).  That keeps the
 * FCR31 cause and flag fields, and makes an enabled cause trap at the same instruction as the original.
 * This is the contract of src/libc/dtoa_guest.c and src/engine/mb_mesh_asm_clip.c, in single precision.
 *
 * Usage: x = gfp_mul(a, b, 0x800A6080u) is the MUL.S at 0x800A6080.  The operation is done on the host in
 * the guest rounding mode (the caller's MXCSR, which mirrors FCR31) with the SSE flags cleared before and
 * read after, so the causes are those of exactly this instruction (U and I included).  The order of the
 * calls is the order of the instructions; a store the original does before an FP instruction must be done
 * before its gfp_* call, so that memory at a trap is the original's.
 *
 * Rules taken from the verifier's MIPS model (tools/decomp_verify/mips_interp.c):
 *   ADD/SUB/MUL/DIV/SQRT/RECIP/RSQRT and MADD/MSUB/NMADD/NMSUB.S (and ADD.D): the host flags; the multiply-adds
 *   round the product first (not fused) and report the union of both steps once.  NaN operands depend on the mode
 *   (integrator3 L24, gdl_guest_fp_full_causes()):
 *     default rule (tests without fp_full_causes, and the native build): ANY NaN operand raises Invalid, as the
 *       interpreter's default NaN policy does (mips_interp.c, "!m->fp_full_causes" lines) and as pfp_* did;
 *     full IEEE causes (tests with fp_full_causes): a quiet NaN operand raises nothing, a signalling one Invalid.
 *   C.cond.S: Invalid when either operand is any NaN; the condition code is written only when it does not trap.
 *   CVT.D.S: Invalid for any NaN operand.  CVT.S.W: the host flags (Inexact).
 *   CVT.W.S / TRUNC.W.S etc: Invalid for a NaN or out of range (result 0x7FFFFFFF), Inexact when rounded.
 *   MOV/NEG/ABS.S raise no event (NEG/ABS of a NaN only add V to the accrued flags: gdl_guest_fp_accrue, gfp_neg).
 */
#ifndef GDL_GUEST_FP_OPS_H
#define GDL_GUEST_FP_OPS_H
#include <stdint.h>
#include <math.h>
#include <xmmintrin.h>
#include "gdl_fp.h"
#include "gdl_guest.h"

/* Canonical shared precise-FP helper (integrator2, 2026-11-18), from p4's guest_fp_ops.h (now a forwarder).
 * p5's src/game/precise_fp.h and p8's src/math/fp_precise_single.h migrate to it (their owners re-run the callers).
 * Every helper reports the causes of exactly its host operation at its raw PC.  The verifier drops U/I for tests
 * without fp_full_causes (p4 shared patch 001), so one header serves both kinds of test; GDL_FP_OPS_CAUSE_MASK
 * (default: all five causes) can still narrow the reported causes for one file. */
#ifndef GDL_FP_OPS_CAUSE_MASK
#define GDL_FP_OPS_CAUSE_MASK (GDL_FP_INVALID | GDL_FP_DIVZERO | GDL_FP_OVERFLOW | GDL_FP_UNDERFLOW | GDL_FP_INEXACT)
#endif
static inline void gfp_report(uint32_t causes, uint32_t pc) { gdl_guest_fp_instruction(causes & (GDL_FP_OPS_CAUSE_MASK), pc); }
static inline uint32_t gfp_causes_of(unsigned sse)
{
    return ((sse & 0x01u) ? GDL_FP_INVALID : 0u) | ((sse & 0x04u) ? GDL_FP_DIVZERO : 0u) |
           ((sse & 0x08u) ? GDL_FP_OVERFLOW : 0u) | ((sse & 0x10u) ? GDL_FP_UNDERFLOW : 0u) |
           ((sse & 0x20u) ? GDL_FP_INEXACT : 0u);
}
static inline uint32_t gfp_bits(float f) { uint32_t b; __builtin_memcpy(&b, &f, sizeof b); return b; }
static inline float gfp_float(uint32_t b) { float f; __builtin_memcpy(&f, &b, sizeof f); return f; }
static inline int gfp_isnan(float f) { return (gfp_bits(f) & 0x7FFFFFFFu) > 0x7F800000u; }

/* The host operations, out of line so that the SSE flags read after the call belong to this one operation
 * (an inline operation could be moved across the MXCSR accesses). */
__attribute__((noinline, unused)) static float gfp_h_add(float a, float b) { return a + b; }
__attribute__((noinline, unused)) static float gfp_h_sub(float a, float b) { return a - b; }
__attribute__((noinline, unused)) static float gfp_h_mul(float a, float b) { return a * b; }
__attribute__((noinline, unused)) static float gfp_h_div(float a, float b) { return a / b; }
__attribute__((noinline, unused)) static float gfp_h_sqrt(float a, float b) { (void)b; return sqrtf(a); }
__attribute__((noinline, unused)) static float gfp_h_rsqrt(float a, float b) { (void)b; return 1.0f / sqrtf(a); }
__attribute__((noinline, unused)) static float gfp_h_cvt(float a, float b) { (void)b; return a; }
static inline float gfp_host(float (*op)(float, float), float a, float b, uint32_t *causes)
{
    const unsigned before = _mm_getcsr();
    float r;
    _mm_setcsr(before & ~0x3Fu);
    r = op(a, b);
    *causes |= gfp_causes_of(_mm_getcsr() & 0x3Fu);
    _mm_setcsr(before);
    return r;
}
__attribute__((noinline, unused)) static float gfp_h_cvt_s_w(int32_t v, uint32_t *causes)
{
    const unsigned before = _mm_getcsr();
    volatile int32_t x = v;
    float r;
    _mm_setcsr(before & ~0x3Fu);
    r = (float)x;
    *causes |= gfp_causes_of(_mm_getcsr() & 0x3Fu);
    _mm_setcsr(before);
    return r;
}

/* Default NaN rule (see the header comment): Invalid for any NaN operand unless the test asked for full IEEE causes. */
static inline uint32_t gfp_nan_rule(int any_nan) { return (any_nan && !gdl_guest_fp_full_causes()) ? GDL_FP_INVALID : 0u; }
static inline float gfp_add(float a, float b, uint32_t pc) { uint32_t c = gfp_nan_rule(gfp_isnan(a) || gfp_isnan(b)); float r = gfp_host(gfp_h_add, a, b, &c); gfp_report(c, pc); return r; }
static inline float gfp_sub(float a, float b, uint32_t pc) { uint32_t c = gfp_nan_rule(gfp_isnan(a) || gfp_isnan(b)); float r = gfp_host(gfp_h_sub, a, b, &c); gfp_report(c, pc); return r; }
static inline float gfp_mul(float a, float b, uint32_t pc) { uint32_t c = gfp_nan_rule(gfp_isnan(a) || gfp_isnan(b)); float r = gfp_host(gfp_h_mul, a, b, &c); gfp_report(c, pc); return r; }
static inline float gfp_div(float a, float b, uint32_t pc) { uint32_t c = gfp_nan_rule(gfp_isnan(a) || gfp_isnan(b)); float r = gfp_host(gfp_h_div, a, b, &c); gfp_report(c, pc); return r; }
static inline float gfp_recip(float a, uint32_t pc) { return gfp_div(1.0f, a, pc); }
static inline float gfp_sqrt(float a, uint32_t pc) { uint32_t c = gfp_nan_rule(gfp_isnan(a)); float r = gfp_host(gfp_h_sqrt, a, 0.0f, &c); gfp_report(c, pc); return r; }
/* RSQRT.S: 1 / sqrt(a), two roundings, one event */
static inline float gfp_rsqrt(float a, uint32_t pc) { uint32_t c = gfp_nan_rule(gfp_isnan(a)); float r = gfp_host(gfp_h_rsqrt, a, 0.0f, &c); gfp_report(c, pc); return r; }
/* MADD.S fd = a * b + c (product rounded first, not fused), MSUB.S a * b - c, NMADD -(a*b + c), NMSUB -(a*b - c);
 * one event with the causes of both steps */
static inline float gfp_madd(float a, float b, float c, uint32_t pc)
{
    uint32_t k = gfp_nan_rule(gfp_isnan(a) || gfp_isnan(b) || gfp_isnan(c)); float p = gfp_host(gfp_h_mul, a, b, &k), r = gfp_host(gfp_h_add, p, c, &k);
    gfp_report(k, pc);
    return r;
}
static inline float gfp_msub(float a, float b, float c, uint32_t pc)
{
    uint32_t k = gfp_nan_rule(gfp_isnan(a) || gfp_isnan(b) || gfp_isnan(c)); float p = gfp_host(gfp_h_mul, a, b, &k), r = gfp_host(gfp_h_sub, p, c, &k);
    gfp_report(k, pc);
    return r;
}
static inline float gfp_nmadd(float a, float b, float c, uint32_t pc) { return gfp_float(gfp_bits(gfp_madd(a, b, c, pc)) ^ 0x80000000u); }
static inline float gfp_nmsub(float a, float b, float c, uint32_t pc) { return gfp_float(gfp_bits(gfp_msub(a, b, c, pc)) ^ 0x80000000u); }

/* C.cond.S into condition code cc: Invalid for any NaN operand (the condition code is then not written when the
 * Invalid trap is enabled: the report does not return).  ordered: the condition for ordered operands;
 * unordered: its value when an operand is a NaN.  Returns the condition. */
static inline int gfp_cmp(int ordered, int unordered, float a, float b, unsigned cc, uint32_t pc)
{
    const int nan = gfp_isnan(a) || gfp_isnan(b);
    const int v = nan ? unordered : ordered;
    gfp_report(nan ? GDL_FP_INVALID : 0u, pc);
    gdl_guest_fcc_write(cc, (uint32_t)(v != 0));
    return v;
}
/* the usual conditions (fcc0) */
static inline int gfp_lt(float a, float b, uint32_t pc) { return gfp_cmp(a < b, 0, a, b, 0u, pc); }    /* C.LT.S / C.OLT.S */
static inline int gfp_le(float a, float b, uint32_t pc) { return gfp_cmp(a <= b, 0, a, b, 0u, pc); }   /* C.LE.S / C.OLE.S */
static inline int gfp_eq(float a, float b, uint32_t pc) { return gfp_cmp(a == b, 0, a, b, 0u, pc); }   /* C.EQ.S */
static inline int gfp_ult(float a, float b, uint32_t pc) { return gfp_cmp(a < b, 1, a, b, 0u, pc); }   /* C.ULT.S / C.NGE.S */
static inline int gfp_ule(float a, float b, uint32_t pc) { return gfp_cmp(a <= b, 1, a, b, 0u, pc); }  /* C.ULE.S / C.NGT.S */
static inline int gfp_ueq(float a, float b, uint32_t pc) { return gfp_cmp(a == b, 1, a, b, 0u, pc); }  /* C.UEQ.S */

/* CVT.S.W: int to float in the current rounding mode */
static inline float gfp_cvt_s_w(int32_t v, uint32_t pc) { uint32_t c = 0; float r = gfp_h_cvt_s_w(v, &c); gfp_report(c, pc); return r; }
/* CVT.D.S */
static inline double gfp_cvt_d_s(float a, uint32_t pc)
{
    gfp_report(gfp_isnan(a) ? GDL_FP_INVALID : 0u, pc);
    return (double)a;
}
/* ---- double precision (the few D instructions of the game code) ---- */
__attribute__((noinline, unused)) static double gfp_h_add_d(double a, double b) { return a + b; }
__attribute__((noinline, unused)) static float gfp_h_cvt_s_d(double a) { return (float)a; }
static inline int gfp_isnan_d(double d) { uint64_t b; __builtin_memcpy(&b, &d, sizeof b); return (b & 0x7FFFFFFFFFFFFFFFull) > 0x7FF0000000000000ull; }
/* CVT.D.W: exact, no cause (the Cause field is cleared) */
static inline double gfp_cvt_d_w(int32_t v, uint32_t pc) { gfp_report(0u, pc); return (double)v; }
/* ADD.D */
static inline double gfp_add_d(double a, double b, uint32_t pc)
{
    const unsigned before = _mm_getcsr();
    double r;
    uint32_t c;
    _mm_setcsr(before & ~0x3Fu);
    r = gfp_h_add_d(a, b);
    c = gfp_causes_of(_mm_getcsr() & 0x3Fu) | gfp_nan_rule(gfp_isnan_d(a) || gfp_isnan_d(b));
    _mm_setcsr(before);
    gfp_report(c, pc);
    return r;
}
/* CVT.S.D: the host causes (Overflow, Underflow, Inexact), and Invalid for any NaN operand */
static inline float gfp_cvt_s_d(double a, uint32_t pc)
{
    const unsigned before = _mm_getcsr();
    float r;
    uint32_t c;
    _mm_setcsr(before & ~0x3Fu);
    r = gfp_h_cvt_s_d(a);
    c = gfp_causes_of(_mm_getcsr() & 0x3Fu);
    _mm_setcsr(before);
    if (gfp_isnan_d(a)) c |= GDL_FP_INVALID;
    gfp_report(c, pc);
    return r;
}

/* float to int32: mode 0 nearest even (ROUND.W), 1 toward zero (TRUNC.W), 2 up (CEIL.W), 3 down (FLOOR.W),
 * 4 the current mode (CVT.W.S).  NaN or out of range: Invalid and 0x7FFFFFFF; rounded: Inexact (also a NaN
 * operand is Invalid). */
static inline int32_t gfp_to_w(float a, int mode, uint32_t pc)
{
    const double x = (double)a;
    double r;
    uint32_t c = 0u;
    int32_t v;

    if (x != x) {
        gfp_report(GDL_FP_INVALID, pc);
        return 0x7FFFFFFF;
    }
    switch (mode) {
    case 0: { double f = floor(x), d = x - f; if (d > 0.5 || (d == 0.5 && fmod(f, 2.0) != 0.0)) f += 1.0; r = f; break; }
    case 1: r = trunc(x); break;
    case 2: r = ceil(x); break;
    case 3: r = floor(x); break;
    default: r = nearbyint(x); break;
    }
    if (r >= 2147483648.0 || r < -2147483648.0) {
        gfp_report(GDL_FP_INVALID, pc);
        return 0x7FFFFFFF;
    }
    if (r != x) c |= GDL_FP_INEXACT;
    v = (int32_t)r;
    gfp_report(c, pc);
    return v;
}
static inline int32_t gfp_trunc_w(float a, uint32_t pc) { return gfp_to_w(a, 1, pc); }
static inline int32_t gfp_cvt_w_s(float a, uint32_t pc) { return gfp_to_w(a, 4, pc); }

/* NEG.S / ABS.S: no event and no rounding (sign bit only); a NaN operand adds Invalid to the accrued flags only. */
static inline float gfp_neg(float a) { if (gfp_isnan(a)) gdl_guest_fp_accrue(GDL_FP_INVALID); return gfp_float(gfp_bits(a) ^ 0x80000000u); }
static inline float gfp_abs(float a) { if (gfp_isnan(a)) gdl_guest_fp_accrue(GDL_FP_INVALID); return gfp_float(gfp_bits(a) & 0x7FFFFFFFu); }

#endif
