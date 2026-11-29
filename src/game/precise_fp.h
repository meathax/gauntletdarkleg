/* Precise single-precision FP for readable game code (the contract of src/include/gdl_fp.h).
 *
 * The game runs with the Invalid, Divide-by-zero and Overflow traps enabled.  A function whose inputs can make one of
 * its FP instructions raise such a cause is written with these helpers: each operation names the address of the
 * original instruction and reports its causes there through gdl_guest_fp_instruction (the harness compares the first
 * cause, its PC and the FCR31 that results, and stops the candidate where the original traps).  The causes follow the
 * verification interpreter in its default mode (tools/decomp_verify/mips_interp.c: V, Z and O are collected, not U
 * and I): a NaN operand of an arithmetic instruction or of any C.cond.S is Invalid, otherwise the host's IEEE flags of
 * exactly that operation give V / Z / O.  Every FP arithmetic instruction reports, also with no cause, because every
 * one rewrites the Cause field of FCR31.  ABS.S, NEG.S and MOV.S are not arithmetic: they raise no event.
 *
 * The operations run in the rounding mode of the caller (the host MXCSR mirrors FCR31), and are out of line so that
 * the flags belong to the one operation.  MADD.S rounds the product first (not fused) and reports the union of the
 * causes of its two steps at its one PC, as the R5000 instruction does. */
#ifndef GAME_PRECISE_FP_H
#define GAME_PRECISE_FP_H
#include <stdint.h>
#include <string.h>
#include <xmmintrin.h>
#include "gdl_fp.h"

__attribute__((noinline)) static float pfp_add_op(float a, float b) { return a + b; }
__attribute__((noinline)) static float pfp_sub_op(float a, float b) { return a - b; }
__attribute__((noinline)) static float pfp_mul_op(float a, float b) { return a * b; }
__attribute__((noinline)) static float pfp_div_op(float a, float b) { return a / b; }

static inline int pfp_is_nan(float x)
{
    uint32_t u;
    memcpy(&u, &x, sizeof u);
    return (u & 0x7FFFFFFFu) > 0x7F800000u;
}
/* MXCSR exception flags -> GDL_FP_* (Invalid 0x01, Divide-by-zero 0x04, Overflow 0x08) */
static inline uint32_t pfp_causes_of(unsigned mxcsr_flags)
{
    return ((mxcsr_flags & 0x01u) ? GDL_FP_INVALID : 0u) | ((mxcsr_flags & 0x04u) ? GDL_FP_DIVZERO : 0u) |
           ((mxcsr_flags & 0x08u) ? GDL_FP_OVERFLOW : 0u);
}
static inline float pfp_arith(float (*op)(float, float), float a, float b, uint32_t pc)
{
    const unsigned before = _mm_getcsr();
    float v;
    unsigned flags;

    _mm_setcsr(before & ~0x3Fu);
    v = op(a, b);
    flags = _mm_getcsr() & 0x3Fu;
    _mm_setcsr(before);
    gdl_guest_fp_instruction(pfp_causes_of(flags) | ((pfp_is_nan(a) || pfp_is_nan(b)) ? GDL_FP_INVALID : 0u), pc);
    return v;
}
static inline float pfp_add(float a, float b, uint32_t pc) { return pfp_arith(pfp_add_op, a, b, pc); }
static inline float pfp_sub(float a, float b, uint32_t pc) { return pfp_arith(pfp_sub_op, a, b, pc); }
static inline float pfp_mul(float a, float b, uint32_t pc) { return pfp_arith(pfp_mul_op, a, b, pc); }
static inline float pfp_div(float a, float b, uint32_t pc) { return pfp_arith(pfp_div_op, a, b, pc); }

/* MADD.S fd = fs * ft + fr: the product rounded, then the add; one event with the causes of both */
static inline float pfp_madd(float fs, float ft, float fr, uint32_t pc)
{
    const unsigned before = _mm_getcsr();
    float p, v;
    unsigned flags;

    _mm_setcsr(before & ~0x3Fu);
    p = pfp_mul_op(fs, ft);
    v = pfp_add_op(p, fr);
    flags = _mm_getcsr() & 0x3Fu;
    _mm_setcsr(before);
    gdl_guest_fp_instruction(pfp_causes_of(flags) |
                                 ((pfp_is_nan(fs) || pfp_is_nan(ft) || pfp_is_nan(fr)) ? GDL_FP_INVALID : 0u), pc);
    return v;
}

/* C.LT.S / C.LE.S / C.EQ.S: Invalid when either operand is a NaN (then the condition is not written: the trap comes
 * first); the result is the ordered comparison */
static inline void pfp_compare_event(float a, float b, uint32_t pc)
{
    gdl_guest_fp_instruction((pfp_is_nan(a) || pfp_is_nan(b)) ? GDL_FP_INVALID : 0u, pc);
}
static inline int pfp_lt(float a, float b, uint32_t pc) { pfp_compare_event(a, b, pc); return a < b; }
static inline int pfp_le(float a, float b, uint32_t pc) { pfp_compare_event(a, b, pc); return a <= b; }
static inline int pfp_eq(float a, float b, uint32_t pc) { pfp_compare_event(a, b, pc); return a == b; }
#endif
