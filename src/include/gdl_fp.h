/* Floating-point rules for readable game source.
 *
 * After start-up the game runs with FCR31 = 0x01000F01: ROUND TOWARD ZERO,
 * flush-to-zero, and the Invalid / Divide-by-zero / Overflow / Underflow traps
 * enabled.  (At boot the value is 0x01000E00, round to nearest; every port
 * snapshot taken during the replay shows rounding mode 1.  This was found by
 * cross-checking the verification interpreter against the port.)  Readable
 * code never sets the rounding mode: it runs in the mode of its caller, and
 * the harness tests it in both modes.  Arithmetic is single
 * precision almost everywhere.  The R5000 multiply-add instructions
 * (MADD.S, MSUB.S, NMADD.S, NMSUB.S) round the product to single precision
 * first and then add: they are NOT fused.  So in this source tree
 *
 *     a * b + c          means   round(round(a*b) + c)
 *     -(a * b + c)       is NMADD (sign flipped after the add)
 *     -(a * b - c)       is NMSUB; it is not the same as c - a*b when the
 *                        result is zero (the sign of zero differs)
 *
 * and the compiler must not contract or reassociate.  Every source file with
 * floating-point code includes this header; the build must also use
 * -ffp-contract=off -fno-fast-math and SSE scalar arithmetic (x86-64 default).
 * The order of operands and of additions in each expression is the order of
 * the original instructions; do not "tidy" it.
 */
#ifndef GDL_FP_H
#define GDL_FP_H
#include <stdint.h>
#pragma STDC FP_CONTRACT OFF
/* Explicit guest FP event at the original instruction that caused it. */
enum {
    GDL_FP_INVALID = 1u,
    GDL_FP_DIVZERO = 2u,
    GDL_FP_OVERFLOW = 4u,
    GDL_FP_UNDERFLOW = 8u,
    GDL_FP_INEXACT = 16u
};
#ifdef __cplusplus
extern "C" {
#endif
void gdl_guest_fp_raise(uint32_t causes, uint32_t guest_pc);
/* Report one precise FP instruction. Unlike _raise(0), a zero cause clears FCR31 Cause bits. */
void gdl_guest_fp_instruction(uint32_t causes, uint32_t guest_pc);
/* A non-arithmetic FP instruction (NEG.S, ABS.S) of a NaN: the causes join the accrued flags only (no FP event,
 * the FCR31 Cause and Flag fields unchanged, no trap), as the verifier's MIPS model does. */
void gdl_guest_fp_accrue(uint32_t causes);
/* NaN-operand rule of the current context (integrator3 L24): 1 = full IEEE causes (a test with fp_full_causes: a quiet
 * NaN operand of an arithmetic FP instruction raises nothing), 0 = the default rule (any NaN operand raises Invalid; the
 * interpreter default and the native build).  Verifier: dv_main.c; native: src/include/gdl_guest_fp_mode.c. */
int gdl_guest_fp_full_causes(void);
#ifdef __cplusplus
}
#endif
#endif
