/* Precise single-precision FP events for the animation module (the gdl_fp.h contract, as in
 * src/engine/mb_mesh_asm_clip.c and src/libc/dtoa_guest.c).
 *
 * Every FP instruction of the original that can set a cause (ADD/SUB/MUL/DIV/MADD, CVT, TRUNC and the C.cond compares) is reported at
 * its raw PC with the causes it raises, through gdl_guest_fp_instruction: the guest FCR31 Cause field is written for
 * every instruction (also with no cause), and an enabled cause traps at that PC, before the instruction writes its
 * result, so the stores that follow it in the original are not made either.  The host operation runs in the guest's
 * rounding mode (the MXCSR mirror) and out of line, so the host exception flags belong to exactly that operation.
 *
 * Without the per-test full-cause opt-in the guest records Invalid, Divide-by-zero and Overflow (the verifier's
 * interpreter, tools/decomp_verify/mips_interp.c): Invalid also for any NaN operand of an arithmetic or compare
 * instruction (quiet compares included, the NaN policy of the interpreter), and for MADD.S of a NaN in any of its
 * three operands.  MADD.S rounds the product first and then adds (R5000, not fused); its causes are those of both
 * steps. */
#ifndef GDL_ANIM_FP_EVENTS_H
#define GDL_ANIM_FP_EVENTS_H
#include <stdint.h>
#include <xmmintrin.h>
#include "gdl_fp.h"

static inline int anim_fp_isnan(float x) { return x != x; }

/* MXCSR exception flags (IE 0x01, ZE 0x04, OE 0x08) as GDL_FP_* causes */
static inline uint32_t anim_fp_host_causes(unsigned flags)
{
    return ((flags & 0x01u) ? GDL_FP_INVALID : 0u) | ((flags & 0x04u) ? GDL_FP_DIVZERO : 0u) |
           ((flags & 0x08u) ? GDL_FP_OVERFLOW : 0u);
}

__attribute__((noinline)) static float anim_fp_host_add(float a, float b) { return a + b; }
__attribute__((noinline)) static float anim_fp_host_sub(float a, float b) { return a - b; }
__attribute__((noinline)) static float anim_fp_host_mul(float a, float b) { return a * b; }

/* ADD.S / SUB.S / MUL.S fd = a op b at pc */
static inline float anim_fp_arith(float (*op)(float, float), float a, float b, uint32_t pc)
{
    const unsigned before = _mm_getcsr();
    unsigned flags;
    float v;

    _mm_setcsr(before & ~0x3Fu);
    v = op(a, b);
    flags = _mm_getcsr() & 0x3Fu;
    _mm_setcsr(before);
    gdl_guest_fp_instruction(anim_fp_host_causes(flags) | ((anim_fp_isnan(a) || anim_fp_isnan(b)) ? GDL_FP_INVALID : 0u), pc);
    return v;
}
static inline float anim_fp_add(float a, float b, uint32_t pc) { return anim_fp_arith(anim_fp_host_add, a, b, pc); }
static inline float anim_fp_sub(float a, float b, uint32_t pc) { return anim_fp_arith(anim_fp_host_sub, a, b, pc); }
static inline float anim_fp_mul(float a, float b, uint32_t pc) { return anim_fp_arith(anim_fp_host_mul, a, b, pc); }

/* MADD.S fd = fs * ft + fr at pc (product rounded first) */
static inline float anim_fp_madd(float fs, float ft, float fr, uint32_t pc)
{
    const unsigned before = _mm_getcsr();
    unsigned flags;
    float v;

    _mm_setcsr(before & ~0x3Fu);
    v = anim_fp_host_add(anim_fp_host_mul(fs, ft), fr);
    flags = _mm_getcsr() & 0x3Fu;
    _mm_setcsr(before);
    gdl_guest_fp_instruction(anim_fp_host_causes(flags) |
                             ((anim_fp_isnan(fs) || anim_fp_isnan(ft) || anim_fp_isnan(fr)) ? GDL_FP_INVALID : 0u), pc);
    return v;
}

__attribute__((noinline)) static float anim_fp_host_div(float a, float b) { return a / b; }
static inline float anim_fp_div(float a, float b, uint32_t pc) { return anim_fp_arith(anim_fp_host_div, a, b, pc); }

/* CVT.S.W at pc: no cause without the full-cause opt-in (only Inexact), so it clears the Cause field */
static inline float anim_fp_cvt_s_w(int32_t v, uint32_t pc)
{
    const float x = (float)v;
    gdl_guest_fp_instruction(0u, pc);
    return x;
}

/* TRUNC.W.S at pc: Invalid for a NaN or a value outside the int32 range (result 0x7FFFFFFF when not trapping) */
static inline int32_t anim_fp_trunc_w_s(float v, uint32_t pc)
{
    if (anim_fp_isnan(v) || !(v < 2147483648.0f) || v < -2147483648.0f) {
        gdl_guest_fp_instruction(GDL_FP_INVALID, pc);
        return 0x7FFFFFFF;
    }
    gdl_guest_fp_instruction(0u, pc);
    return (int32_t)v;
}

/* C.cond.S of a and b at pc: Invalid when either operand is a NaN; the caller evaluates the condition after it */
static inline void anim_fp_compare(float a, float b, uint32_t pc)
{
    gdl_guest_fp_instruction((anim_fp_isnan(a) || anim_fp_isnan(b)) ? GDL_FP_INVALID : 0u, pc);
}

#endif
