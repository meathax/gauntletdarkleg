/* Precise guest FP events for readable single- and double-precision code.
 *
 * The game runs with the Invalid, Divide-by-zero and Overflow traps enabled (gdl_fp.h).  An FP instruction of the
 * original whose result raises one of these causes traps at that instruction, before it writes its result; with the
 * trap masked the cause is recorded and execution continues.  Readable C reproduces that by writing each FP
 * arithmetic, conversion and compare instruction of the original as one of the operations below, with the raw PC of
 * the instruction:
 *
 *     float d = FX_MUL(fx, 0x800C6E24u, v[0], m[0]);
 *
 * The operation computes the same value as the plain C expression, in the caller's rounding mode, and reports the
 * instruction to gdl_guest_fp_instruction() with the causes the original raises there.  Two rule sets, chosen per
 * routine at FX_DECL from gdl_guest_fp_full_causes() (integrator3 L24, as gdl_guest_fp_ops.h):
 * the default rule (the verification interpreter's default, the native build: V/Z/O):
 *   - Invalid for a NaN operand (every operand of an arithmetic, conversion or compare instruction), for an invalid
 *     operation (0 * inf, inf - inf, 0 / 0, sqrt of a negative number) and for a float -> integer conversion of a
 *     NaN or of a value outside the integer range;
 *   - Divide-by-zero and Overflow as raised by the host for exactly that operation (the host runs in the guest's
 *     rounding mode).
 * the full IEEE rule (a test with fp_full_causes, so also a caller of this code that has it): the host causes of the
 * operation, Underflow and Inexact included, and a quiet NaN operand of an arithmetic instruction raises nothing
 * (a signalling one Invalid); compares and CVT.D.S / CVT.S.D still raise Invalid for any NaN operand, CVT.S.W and the
 * float -> integer conversions add Inexact when they round.  Every operation takes the slow path then.
 * An enabled cause stops the routine at that instruction (the event is the trap).  Every FP arithmetic instruction
 * also replaces the FCR31 Cause field; an instruction without causes is reported lazily: the last one before a call
 * or a return clears the field (FX_SYNC / FX_RETURN).  The common case (finite operands and a result of magnitude
 * below FLT_MAX / DBL_MAX) raises none of the three causes and costs one test.
 *
 * Conventions: one `GdlFx fx` per routine (FX_DECL), FX_SYNC(fx) before every call to other code and FX_RETURN(fx, v)
 * (or FX_SYNC then return) on every return path.  MADD.S etc. round the product first (they are not fused).
 * Abs/neg/mov are not FP arithmetic instructions: plain C, or FX_ABS / FX_NEG where a NaN operand can reach them
 * (they then accrue Invalid in the Flags field). */
#ifndef GDL_FPX_H
#define GDL_FPX_H
#include <stdint.h>
#include <string.h>
#include <xmmintrin.h>
#include "gdl_fp.h"

typedef struct GdlFx {
    uint32_t pending_pc; /* last FP instruction whose zero Cause is not yet reported (0: none) */
    int full;            /* the full IEEE rule (gdl_guest_fp_full_causes() at entry) */
} GdlFx;

#define FX_DECL(fx) GdlFx fx = { 0u, gdl_guest_fp_full_causes() }

enum { GDL_FX_ADD, GDL_FX_SUB, GDL_FX_MUL, GDL_FX_DIV, GDL_FX_SQRT, GDL_FX_RECIP, GDL_FX_RSQRT };

static inline uint32_t gdl_fx_f2u(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
static inline uint64_t gdl_fx_d2u(double d) { uint64_t u; memcpy(&u, &d, 8); return u; }
static inline int gdl_fx_finf(float f) { return (gdl_fx_f2u(f) & 0x7F800000u) != 0x7F800000u; }
static inline int gdl_fx_find(double d) { return (gdl_fx_d2u(d) & UINT64_C(0x7FF0000000000000)) != UINT64_C(0x7FF0000000000000); }
static inline int gdl_fx_nanf(float f) { return (gdl_fx_f2u(f) & 0x7FFFFFFFu) > 0x7F800000u; }
static inline int gdl_fx_nand(double d) { return (gdl_fx_d2u(d) & UINT64_C(0x7FFFFFFFFFFFFFFF)) > UINT64_C(0x7FF0000000000000); }
static inline int gdl_fx_smallf(float r) { return (gdl_fx_f2u(r) & 0x7FFFFFFFu) < 0x7F7FFFFFu; } /* |r| < FLT_MAX, not NaN */
static inline int gdl_fx_smalld(double r) { return (gdl_fx_d2u(r) & UINT64_C(0x7FFFFFFFFFFFFFFF)) < UINT64_C(0x7FEFFFFFFFFFFFFF); }

/* report one instruction now (causes != 0, or a pending zero to flush) */
void gdl_fx_report(GdlFx *fx, uint32_t causes, uint32_t pc);
/* the full computations, with the host exception flags of exactly that operation */
float gdl_fx_slow_s(GdlFx *fx, int op, float a, float b, uint32_t pc);
double gdl_fx_slow_d(GdlFx *fx, int op, double a, double b, uint32_t pc);
float gdl_fx_slow_madd_s(GdlFx *fx, float a, float b, float c, int sub, uint32_t pc);
int32_t gdl_fx_cvt_w(GdlFx *fx, double x, int mode, uint32_t pc); /* mode 0 nearest, 1 trunc, 2 ceil, 3 floor, 4 current */
float gdl_fx_cvt_s_d(GdlFx *fx, double x, uint32_t pc);

static inline void gdl_fx_ok(GdlFx *fx, uint32_t pc) { fx->pending_pc = pc; }

static inline float gdl_fx_s(GdlFx *fx, int op, float a, float b, uint32_t pc)
{
    float r;
    switch (op) {
    case GDL_FX_ADD: r = a + b; break;
    case GDL_FX_SUB: r = a - b; break;
    case GDL_FX_MUL: r = a * b; break;
    case GDL_FX_DIV: r = a / b; break;
    case GDL_FX_SQRT: r = __builtin_sqrtf(a); b = 1.0f; break;
    case GDL_FX_RECIP: r = 1.0f / a; b = 1.0f; break;
    default: r = 1.0f / __builtin_sqrtf(a); b = 1.0f; break;
    }
    if (__builtin_expect((fx->full == 0) & gdl_fx_finf(a) & gdl_fx_finf(b) & gdl_fx_smallf(r), 1)) {
        gdl_fx_ok(fx, pc);
        return r;
    }
    return gdl_fx_slow_s(fx, op, a, b, pc);
}
static inline double gdl_fx_d(GdlFx *fx, int op, double a, double b, uint32_t pc)
{
    double r;
    switch (op) {
    case GDL_FX_ADD: r = a + b; break;
    case GDL_FX_SUB: r = a - b; break;
    case GDL_FX_MUL: r = a * b; break;
    case GDL_FX_DIV: r = a / b; break;
    case GDL_FX_SQRT: r = __builtin_sqrt(a); b = 1.0; break;
    case GDL_FX_RECIP: r = 1.0 / a; b = 1.0; break;
    default: r = 1.0 / __builtin_sqrt(a); b = 1.0; break;
    }
    if (__builtin_expect((fx->full == 0) & gdl_fx_find(a) & gdl_fx_find(b) & gdl_fx_smalld(r), 1)) {
        gdl_fx_ok(fx, pc);
        return r;
    }
    return gdl_fx_slow_d(fx, op, a, b, pc);
}
/* MADD.S / MSUB.S: round(a * b) +/- c; NMADD.S / NMSUB.S are the negation of these (written -FX_MADD(...)). */
static inline float gdl_fx_madd_s(GdlFx *fx, float a, float b, float c, int sub, uint32_t pc)
{
    float p = a * b;
    float r = sub ? p - c : p + c;
    if (__builtin_expect((fx->full == 0) & gdl_fx_finf(a) & gdl_fx_finf(b) & gdl_fx_finf(c) & gdl_fx_smallf(p) &
                         gdl_fx_smallf(r), 1)) {
        gdl_fx_ok(fx, pc);
        return r;
    }
    return gdl_fx_slow_madd_s(fx, a, b, c, sub, pc);
}
/* C.cond.S / C.cond.D: Invalid for a NaN operand; returns the ordered relation (false for a NaN operand: the game
 * uses only conditions without the unordered bit; write `!FX_LT(...)` etc. for the others explicitly). */
static inline int gdl_fx_cmp_nan(GdlFx *fx, int nan, uint32_t pc)
{
    if (__builtin_expect(nan, 0)) { gdl_fx_report(fx, GDL_FP_INVALID, pc); return 1; }
    gdl_fx_ok(fx, pc);
    return 0;
}
static inline int gdl_fx_lt_s(GdlFx *fx, float a, float b, uint32_t pc) { return !gdl_fx_cmp_nan(fx, gdl_fx_nanf(a) | gdl_fx_nanf(b), pc) && a < b; }
static inline int gdl_fx_le_s(GdlFx *fx, float a, float b, uint32_t pc) { return !gdl_fx_cmp_nan(fx, gdl_fx_nanf(a) | gdl_fx_nanf(b), pc) && a <= b; }
static inline int gdl_fx_eq_s(GdlFx *fx, float a, float b, uint32_t pc) { return !gdl_fx_cmp_nan(fx, gdl_fx_nanf(a) | gdl_fx_nanf(b), pc) && a == b; }
static inline int gdl_fx_lt_d(GdlFx *fx, double a, double b, uint32_t pc) { return !gdl_fx_cmp_nan(fx, gdl_fx_nand(a) | gdl_fx_nand(b), pc) && a < b; }
static inline int gdl_fx_le_d(GdlFx *fx, double a, double b, uint32_t pc) { return !gdl_fx_cmp_nan(fx, gdl_fx_nand(a) | gdl_fx_nand(b), pc) && a <= b; }
static inline int gdl_fx_eq_d(GdlFx *fx, double a, double b, uint32_t pc) { return !gdl_fx_cmp_nan(fx, gdl_fx_nand(a) | gdl_fx_nand(b), pc) && a == b; }
/* conversions that cannot raise V/Z/O: CVT.S.W (Inexact under the full rule), CVT.D.W, CVT.D.S (Invalid for a NaN
 * operand only) */
float gdl_fx_cvt_s_w_full(GdlFx *fx, int32_t v, uint32_t pc);
static inline float gdl_fx_cvt_s_w(GdlFx *fx, int32_t v, uint32_t pc)
{
    if (__builtin_expect(fx->full, 0)) return gdl_fx_cvt_s_w_full(fx, v, pc);
    gdl_fx_ok(fx, pc);
    return (float)v;
}
static inline double gdl_fx_cvt_d_w(GdlFx *fx, int32_t v, uint32_t pc) { gdl_fx_ok(fx, pc); return (double)v; }
static inline double gdl_fx_cvt_d_s(GdlFx *fx, float v, uint32_t pc)
{
    if (__builtin_expect(gdl_fx_nanf(v), 0)) gdl_fx_report(fx, GDL_FP_INVALID, pc); else gdl_fx_ok(fx, pc);
    return (double)v;
}
/* ABS.S / NEG.S are not arithmetic instructions: no event and no Cause, but a NaN operand adds Invalid to the
 * accrued Flags (the interpreter's rule; gdl_guest_fp_accrue). */
static inline float gdl_fx_abs_s(float a)
{
    if (__builtin_expect(gdl_fx_nanf(a), 0)) gdl_guest_fp_accrue(GDL_FP_INVALID);
    uint32_t u = gdl_fx_f2u(a) & 0x7FFFFFFFu;
    memcpy(&a, &u, 4);
    return a;
}
static inline float gdl_fx_neg_s(float a)
{
    if (__builtin_expect(gdl_fx_nanf(a), 0)) gdl_guest_fp_accrue(GDL_FP_INVALID);
    uint32_t u = gdl_fx_f2u(a) ^ 0x80000000u;
    memcpy(&a, &u, 4);
    return a;
}
/* clear the Cause field for the last instruction without causes (before a call and on return) */
static inline void gdl_fx_sync(GdlFx *fx)
{
    if (fx->pending_pc) gdl_fx_report(fx, 0u, fx->pending_pc);
}

#define FX_ADD(fx, pc, a, b) gdl_fx_s(&(fx), GDL_FX_ADD, (a), (b), (pc))
#define FX_SUB(fx, pc, a, b) gdl_fx_s(&(fx), GDL_FX_SUB, (a), (b), (pc))
#define FX_MUL(fx, pc, a, b) gdl_fx_s(&(fx), GDL_FX_MUL, (a), (b), (pc))
#define FX_DIV(fx, pc, a, b) gdl_fx_s(&(fx), GDL_FX_DIV, (a), (b), (pc))
#define FX_SQRT(fx, pc, a) gdl_fx_s(&(fx), GDL_FX_SQRT, (a), 1.0f, (pc))
#define FX_RECIP(fx, pc, a) gdl_fx_s(&(fx), GDL_FX_RECIP, (a), 1.0f, (pc))
#define FX_RSQRT(fx, pc, a) gdl_fx_s(&(fx), GDL_FX_RSQRT, (a), 1.0f, (pc))
#define FX_MADD(fx, pc, a, b, c) gdl_fx_madd_s(&(fx), (a), (b), (c), 0, (pc)) /* a * b + c */
#define FX_MSUB(fx, pc, a, b, c) gdl_fx_madd_s(&(fx), (a), (b), (c), 1, (pc)) /* a * b - c */
#define FX_LT(fx, pc, a, b) gdl_fx_lt_s(&(fx), (a), (b), (pc))
#define FX_LE(fx, pc, a, b) gdl_fx_le_s(&(fx), (a), (b), (pc))
#define FX_EQ(fx, pc, a, b) gdl_fx_eq_s(&(fx), (a), (b), (pc))
#define FX_TRUNC_W(fx, pc, x) gdl_fx_cvt_w(&(fx), (double)(x), 1, (pc))
#define FX_FLOOR_W(fx, pc, x) gdl_fx_cvt_w(&(fx), (double)(x), 3, (pc))
#define FX_CEIL_W(fx, pc, x) gdl_fx_cvt_w(&(fx), (double)(x), 2, (pc))
#define FX_ROUND_W(fx, pc, x) gdl_fx_cvt_w(&(fx), (double)(x), 0, (pc))
#define FX_CVT_W(fx, pc, x) gdl_fx_cvt_w(&(fx), (double)(x), 4, (pc))
#define FX_CVT_S_W(fx, pc, v) gdl_fx_cvt_s_w(&(fx), (v), (pc))
#define FX_CVT_D_S(fx, pc, v) gdl_fx_cvt_d_s(&(fx), (v), (pc))
#define FX_CVT_S_D(fx, pc, v) gdl_fx_cvt_s_d(&(fx), (v), (pc))
#define FX_DADD(fx, pc, a, b) gdl_fx_d(&(fx), GDL_FX_ADD, (a), (b), (pc))
#define FX_DSUB(fx, pc, a, b) gdl_fx_d(&(fx), GDL_FX_SUB, (a), (b), (pc))
#define FX_DMUL(fx, pc, a, b) gdl_fx_d(&(fx), GDL_FX_MUL, (a), (b), (pc))
#define FX_DDIV(fx, pc, a, b) gdl_fx_d(&(fx), GDL_FX_DIV, (a), (b), (pc))
#define FX_DSQRT(fx, pc, a) gdl_fx_d(&(fx), GDL_FX_SQRT, (a), 1.0, (pc))
#define FX_DLT(fx, pc, a, b) gdl_fx_lt_d(&(fx), (a), (b), (pc))
#define FX_DLE(fx, pc, a, b) gdl_fx_le_d(&(fx), (a), (b), (pc))
#define FX_DEQ(fx, pc, a, b) gdl_fx_eq_d(&(fx), (a), (b), (pc))
#define FX_ABS(a) gdl_fx_abs_s(a)
#define FX_NEG(a) gdl_fx_neg_s(a)
#define FX_SYNC(fx) gdl_fx_sync(&(fx))
#define FX_RETURN(fx, v) do { __typeof__(v) fx_ret_ = (v); gdl_fx_sync(&(fx)); return fx_ret_; } while (0)

#endif
