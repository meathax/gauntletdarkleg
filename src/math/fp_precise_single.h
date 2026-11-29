/* Precise single-precision FP for readable code (the contract of src/libc/dtoa_guest.c and
 * src/engine/mb_mesh_asm_clip.c, written once as small helpers).  Owner: dc_unlisted / p8_items; proposed for
 * src/include when other modules need it.
 *
 * Every FP instruction that can change FCR31 (ADD/SUB/MUL/DIV.S, MADD/MSUB.S, C.cond.S, CVT) is reported with
 * gdl_guest_fp_instruction at its raw PC with exactly the causes the host raised for that one operation (the guest
 * runs in the host's MXCSR rounding mode).  MADD.S rounds the product first and then adds (R5000, not fused); its
 * causes are those of both steps.  A compare raises Invalid when either operand is a NaN (quiet or signalling: the
 * verification interpreter's model of the R5000 unimplemented-operation case).
 *
 * An instruction whose cause is enabled in FCR31 traps before it writes its result.  The register lanes the original
 * holds at that point are kept in an FpBank as the C goes (only the lanes the function declares: the FPR and GPR
 * masks), and are published (gdl_guest_fpr_out_set / gdl_guest_gpr_out_set) just before such an instruction is
 * reported, so that the trap state is compared.  Lanes not yet written keep their entry values.  With Status.FR = 0
 * only even FPR lanes can be declared (an odd single is the high half of its even pair).  The bank costs
 * nothing visible: in a normal run nothing is published. */
#ifndef FP_PRECISE_SINGLE_H
#define FP_PRECISE_SINGLE_H
#include <stdint.h>
#include <xmmintrin.h>
#include "gdl_fp.h"
#include "gdl_guest.h"

typedef struct FpBank {
    uint32_t fmask, gmask; /* the lanes published at a trap */
    uint64_t f[32], g[32];
} FpBank;

static inline uint32_t fpb_bits(float v) { uint32_t b; __builtin_memcpy(&b, &v, 4); return b; }
static inline float fpb_float(uint32_t b) { float v; __builtin_memcpy(&v, &b, 4); return v; }

/* the entry lanes of the declared registers */
static inline void fpb_begin(FpBank *b, uint32_t fmask, uint32_t gmask)
{
    b->fmask = fmask; b->gmask = gmask;
    for (unsigned k = 0; k < 32u; ++k) {
        b->f[k] = (fmask >> k) & 1u ? gdl_guest_fpr_read64(k) : 0u;
        b->g[k] = k && ((gmask >> k) & 1u) ? gdl_guest_gpr_read64(k) : 0u;
    }
}
/* LWC1/MTC1/MOV.S/arithmetic result: the low word of lane k (the high word is kept) */
static inline void fpb_f(FpBank *b, unsigned k, float v) { b->f[k] = (b->f[k] & UINT64_C(0xFFFFFFFF00000000)) | fpb_bits(v); }
/* a GPR lane (the full 64-bit register) */
static inline void fpb_g(FpBank *b, unsigned k, uint64_t v) { b->g[k] = v; }
static inline void fpb_gw(FpBank *b, unsigned k, uint32_t v) { b->g[k] = (uint64_t)(int64_t)(int32_t)v; }

static inline uint32_t fpb_enabled(void)
{
    const uint32_t e = gdl_guest_fcr31_read32();
    return (((e >> 11) & 1u) ? GDL_FP_INVALID : 0u) | (((e >> 10) & 1u) ? GDL_FP_DIVZERO : 0u) |
           (((e >> 9) & 1u) ? GDL_FP_OVERFLOW : 0u) | (((e >> 8) & 1u) ? GDL_FP_UNDERFLOW : 0u) |
           (((e >> 7) & 1u) ? GDL_FP_INEXACT : 0u);
}
/* report one instruction; publish the bank first when it traps */
static inline void fpb_report(const FpBank *b, uint32_t causes, uint32_t pc)
{
    if (causes & fpb_enabled()) {
        for (unsigned k = 1; k < 32u; ++k)
            if ((b->gmask >> k) & 1u) gdl_guest_gpr_out_set(k, b->g[k]);
        for (unsigned k = 0; k < 32u; ++k)
            if ((b->fmask >> k) & 1u) gdl_guest_fpr_out_set(k, b->f[k]);
    }
    gdl_guest_fp_instruction(causes, pc);
}
static inline uint32_t fpb_host_causes(unsigned flags)
{
    return ((flags & 0x01u) ? GDL_FP_INVALID : 0u) | ((flags & 0x04u) ? GDL_FP_DIVZERO : 0u) |
           ((flags & 0x08u) ? GDL_FP_OVERFLOW : 0u) | ((flags & 0x10u) ? GDL_FP_UNDERFLOW : 0u) |
           ((flags & 0x20u) ? GDL_FP_INEXACT : 0u);
}
/* the host operations, out of line so that the flags belong to exactly this instruction */
__attribute__((noinline)) static float fpb_s_add(float a, float c) { return a + c; }
__attribute__((noinline)) static float fpb_s_sub(float a, float c) { return a - c; }
__attribute__((noinline)) static float fpb_s_mul(float a, float c) { return a * c; }
__attribute__((noinline)) static float fpb_s_div(float a, float c) { return a / c; }

enum { FPB_ADD, FPB_SUB, FPB_MUL, FPB_DIV, FPB_MADD, FPB_MSUB };
static inline float fpb_op(FpBank *b, unsigned fd, int kind, float x, float y, float z, uint32_t pc)
{
    const unsigned before = _mm_getcsr();
    float v;
    _mm_setcsr(before & ~0x3Fu);
    switch (kind) {
    case FPB_ADD: v = fpb_s_add(x, y); break;
    case FPB_SUB: v = fpb_s_sub(x, y); break;
    case FPB_MUL: v = fpb_s_mul(x, y); break;
    case FPB_DIV: v = fpb_s_div(x, y); break;
    case FPB_MADD: v = fpb_s_add(fpb_s_mul(x, y), z); break;  /* x * y + z */
    default: v = fpb_s_sub(fpb_s_mul(x, y), z); break;        /* x * y - z */
    }
    const unsigned flags = _mm_getcsr() & 0x3Fu;
    _mm_setcsr(before);
    fpb_report(b, fpb_host_causes(flags), pc);
    fpb_f(b, fd, v);
    return v;
}
/* fd = x + y, x - y, x * y, x / y; fd = x * y + z, x * y - z (MADD.S fd, z, x, y) */
static inline float fpb_add(FpBank *b, unsigned fd, float x, float y, uint32_t pc) { return fpb_op(b, fd, FPB_ADD, x, y, 0.0f, pc); }
static inline float fpb_sub(FpBank *b, unsigned fd, float x, float y, uint32_t pc) { return fpb_op(b, fd, FPB_SUB, x, y, 0.0f, pc); }
static inline float fpb_mul(FpBank *b, unsigned fd, float x, float y, uint32_t pc) { return fpb_op(b, fd, FPB_MUL, x, y, 0.0f, pc); }
static inline float fpb_div(FpBank *b, unsigned fd, float x, float y, uint32_t pc) { return fpb_op(b, fd, FPB_DIV, x, y, 0.0f, pc); }
static inline float fpb_madd(FpBank *b, unsigned fd, float x, float y, float z, uint32_t pc) { return fpb_op(b, fd, FPB_MADD, x, y, z, pc); }
static inline float fpb_msub(FpBank *b, unsigned fd, float x, float y, float z, uint32_t pc) { return fpb_op(b, fd, FPB_MSUB, x, y, z, pc); }
/* C.EQ.S / C.LT.S / C.LE.S: Invalid when either operand is a NaN; the condition is false then */
static inline int fpb_cmp_report(const FpBank *b, float x, float y, uint32_t pc)
{
    const int nan = x != x || y != y;
    fpb_report(b, nan ? GDL_FP_INVALID : 0u, pc);
    return !nan;
}
static inline int fpb_c_eq(const FpBank *b, float x, float y, uint32_t pc) { return fpb_cmp_report(b, x, y, pc) && x == y; }
static inline int fpb_c_lt(const FpBank *b, float x, float y, uint32_t pc) { return fpb_cmp_report(b, x, y, pc) && x < y; }
static inline int fpb_c_le(const FpBank *b, float x, float y, uint32_t pc) { return fpb_cmp_report(b, x, y, pc) && x <= y; }
#endif
