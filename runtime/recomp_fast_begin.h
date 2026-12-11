/* Block-mode fast function prelude (no include guard: used once per function).
 * Two generations: translator output that defines GDL_FAST_BLOCKS_V2 before
 * including this file gets block-level FP and direct transfers; older output
 * gets the first-generation prelude unchanged. */
#ifndef GDL_FAST_BLOCKS_V2
/* Block-mode fast function prelude (no include guard: used once per function).
 * Inside a fast function RAM accesses are inline; anything else goes through
 * gdl_cold_*, which first restores the exact per-instruction CPU state. */
#pragma push_macro("gdl_load8")
#pragma push_macro("gdl_load16")
#pragma push_macro("gdl_load32")
#pragma push_macro("gdl_load64")
#pragma push_macro("gdl_store8")
#pragma push_macro("gdl_store16")
#pragma push_macro("gdl_store32")
#pragma push_macro("gdl_store64")
#undef gdl_load8
#undef gdl_load16
#undef gdl_load32
#undef gdl_load64
#undef gdl_store8
#undef gdl_store16
#undef gdl_store32
#undef gdl_store64
#define GDL_FAST_RAM(e,w) ((((uint32_t)(e)) & (UINT32_C(0xDF800000) | (uint32_t)((w)-1))) == UINT32_C(0x80000000))
#define GDL_FAST_LOAD(T,e) __extension__ ({ const uint32_t gdl_le = (uint32_t)(e); T gdl_lv; \
    if (__builtin_expect(GDL_FAST_RAM(gdl_le, sizeof(T)), 1)) __builtin_memcpy(&gdl_lv, rdram + (gdl_le & UINT32_C(0x7FFFFF)), sizeof(T)); \
    else gdl_lv = (T)gdl_cold_load(ctx, rdram, gdl_le, (unsigned)sizeof(T), gdl_k_pc, gdl_k_raw, gdl_k_r, gdl_k_n, &gdl_bail); \
    gdl_lv; })
#define GDL_FAST_STORE(T,e,v) do { const uint32_t gdl_se = (uint32_t)(e); const T gdl_sv = (T)(v); \
    if (__builtin_expect(GDL_FAST_RAM(gdl_se, sizeof(T)), 1)) __builtin_memcpy(rdram + (gdl_se & UINT32_C(0x7FFFFF)), &gdl_sv, sizeof(T)); \
    else gdl_cold_store(ctx, rdram, gdl_se, (unsigned)sizeof(T), (uint64_t)gdl_sv, gdl_k_pc, gdl_k_raw, gdl_k_r, gdl_k_n, &gdl_bail); } while (0)
#define gdl_load8(c,r,a) GDL_FAST_LOAD(uint8_t,(a))
#define gdl_load16(c,r,a) GDL_FAST_LOAD(uint16_t,(a))
#define gdl_load32(c,r,a) GDL_FAST_LOAD(uint32_t,(a))
#define gdl_load64(c,r,a) GDL_FAST_LOAD(uint64_t,(a))
#define gdl_store8(c,r,a,v) GDL_FAST_STORE(uint8_t,(a),(v))
#define gdl_store16(c,r,a,v) GDL_FAST_STORE(uint16_t,(a),(v))
#define gdl_store32(c,r,a,v) GDL_FAST_STORE(uint32_t,(a),(v))
#define gdl_store64(c,r,a,v) GDL_FAST_STORE(uint64_t,(a),(v))
#else
/* Block-mode fast function prelude (no include guard: used once per function).
 * Inside a fast function RAM accesses are inline; anything else goes through
 * gdl_cold_*, which first restores the exact per-instruction CPU state. */
#pragma push_macro("gdl_load8")
#pragma push_macro("gdl_load16")
#pragma push_macro("gdl_load32")
#pragma push_macro("gdl_load64")
#pragma push_macro("gdl_store8")
#pragma push_macro("gdl_store16")
#pragma push_macro("gdl_store32")
#pragma push_macro("gdl_store64")
#undef gdl_load8
#undef gdl_load16
#undef gdl_load32
#undef gdl_load64
#undef gdl_store8
#undef gdl_store16
#undef gdl_store32
#undef gdl_store64
#pragma push_macro("GDL_FPR_S")
#pragma push_macro("GDL_FPR_D")
#pragma push_macro("GDL_FPR_U32")
#pragma push_macro("GDL_FPR_U64")
/* The fast FP sequences read MXCSR right after an operation, so the compiler
 * must treat every FP operation as reading and writing the FP environment:
 * no reordering across the MXCSR accesses, no folding, no speculation. */
#if defined(__clang__)
#pragma float_control(push)
#pragma STDC FENV_ACCESS ON
#endif
#define GDL_FAST_RAM(e,w) ((((uint32_t)(e)) & (UINT32_C(0xDF800000) | (uint32_t)((w)-1))) == UINT32_C(0x80000000))
/* A cold access can raise a guest exception or continue on the hooked path,
 * both of which may read FCSR: publish an open FP run first. The runtime sets
 * its bail flag exactly when it gave instructions back (gdl_k_n != 0); the
 * flag here is a plain local set from that, so the compiler can send the cold
 * path straight to the exit and keep the hot path free of the test and of
 * reloads after the call. Current translator output redefines GDL_FP_COLD at
 * each place where the answer changes (nothing, or the exact operation). */
#if GDL_FAST_FP_X64
#define GDL_FP_COLD() do { if (__builtin_expect(gdl_fk != 0, 0)) gdl_fp_republish(ctx, gdl_fk, gdl_fa, gdl_fb, gdl_fc); } while (0)
#else
#define GDL_FP_COLD() do { } while (0)
#endif
/* The cold call names the width and packs the instruction word with its
 * address (gdl_k_pc carries ctx->pc_bias; taking it off again leaves the
 * translator's constant, and the runtime adds the bias back). */
#define GDL_COLD_BY_WIDTH(T,name) (sizeof(T) == 4 ? name##_w4 : sizeof(T) == 1 ? name##_w1 : sizeof(T) == 2 ? name##_w2 : name##_w8)
#define GDL_COLD_PC_RAW() (((uint64_t)gdl_k_raw << 32) | (uint64_t)(uint32_t)(gdl_k_pc - ctx->pc_bias))
#define GDL_FAST_LOAD(T,e) __extension__ ({ const uint32_t gdl_le = (uint32_t)(e); T gdl_lv; \
    if (__builtin_expect(GDL_FAST_RAM(gdl_le, sizeof(T)), 1)) __builtin_memcpy(&gdl_lv, rdram + (gdl_le & UINT32_C(0x7FFFFF)), sizeof(T)); \
    else { GDL_FP_COLD(); gdl_lv = (T)GDL_COLD_BY_WIDTH(T, gdl_cold_load)(ctx, rdram, gdl_le, GDL_COLD_PC_RAW(), gdl_k_r, gdl_k_n); \
           gdl_bail = (gdl_k_n != 0); } \
    gdl_lv; })
#define GDL_FAST_STORE(T,e,v) do { const uint32_t gdl_se = (uint32_t)(e); const T gdl_sv = (T)(v); \
    if (__builtin_expect(GDL_FAST_RAM(gdl_se, sizeof(T)), 1)) __builtin_memcpy(rdram + (gdl_se & UINT32_C(0x7FFFFF)), &gdl_sv, sizeof(T)); \
    else { GDL_FP_COLD(); GDL_COLD_BY_WIDTH(T, gdl_cold_store)(ctx, rdram, gdl_se, (uint64_t)gdl_sv, GDL_COLD_PC_RAW(), gdl_k_r, gdl_k_n); \
           gdl_bail = (gdl_k_n != 0); } } while (0)
#define gdl_load8(c,r,a) GDL_FAST_LOAD(uint8_t,(a))
#define gdl_load16(c,r,a) GDL_FAST_LOAD(uint16_t,(a))
#define gdl_load32(c,r,a) GDL_FAST_LOAD(uint32_t,(a))
#define gdl_load64(c,r,a) GDL_FAST_LOAD(uint64_t,(a))
#define gdl_store8(c,r,a,v) GDL_FAST_STORE(uint8_t,(a),(v))
#define gdl_store16(c,r,a,v) GDL_FAST_STORE(uint16_t,(a),(v))
#define gdl_store32(c,r,a,v) GDL_FAST_STORE(uint32_t,(a),(v))
#define gdl_store64(c,r,a,v) GDL_FAST_STORE(uint64_t,(a),(v))

/* FP register access with a constant register number: the same selection as
 * gdl_fpr_* in the runtime (FR=0 pairs odd singles with the high half of the
 * even register); the invalid odd-double case still reports through it. */
#undef GDL_FPR_S
#undef GDL_FPR_D
#undef GDL_FPR_U32
#undef GDL_FPR_U64
#define GDL_FPR_S(c,n) (*((((n) & 1) && !(c)->mips3_float_mode) ? &(c)->fregs[(n) & 30].fh : &(c)->fregs[(n)].fl))
#define GDL_FPR_U32(c,n) (*((((n) & 1) && !(c)->mips3_float_mode) ? &(c)->fregs[(n) & 30].u32h : &(c)->fregs[(n)].u32l))
#define GDL_FPR_D(c,n) (*((((n) & 1) && !(c)->mips3_float_mode) ? gdl_fpr_d((c),(n)) : &(c)->fregs[(n)].d))
#define GDL_FPR_U64(c,n) (*((((n) & 1) && !(c)->mips3_float_mode) ? gdl_fpr_u64((c),(n)) : &(c)->fregs[(n)].u64))

/* ---- Block-level floating point -------------------------------------------
 * Reference semantics per operation: Cause := flags of this operation; an
 * enabled flag raises the guest exception before Flags changes; otherwise
 * Flags |= Cause. Here a run of operations lets the host flags accumulate:
 *   - each operation tests only "did an enabled flag appear" (none had before,
 *     so a hit belongs to this operation);
 *   - Flags |= accumulated flags is published once;
 *   - Cause must be the last operation's own flags, so the last operation of
 *     a run executes with clean host flags (FINAL), or the run ends in a
 *     compare / NEG / ABS whose Cause is known without the host.
 * gdl_fk/gdl_fa/gdl_fb/gdl_fc remember the last operation of an open run so
 * that a cold memory access or a trap can publish exactly (fast_support.cpp). */
#define GDL_FBITS(x) __extension__ ({ uint64_t gdl_fbits = 0; __builtin_memcpy(&gdl_fbits, &(x), sizeof(x)); gdl_fbits; })
#if GDL_FAST_FP_X64
/* TRUNC.W as one host conversion. The volatile result pins the conversion
 * before the MXCSR read that follows it (the intrinsic is otherwise a pure
 * call the optimiser may move). */
#define GDL_TRUNC_W_S(v) __extension__ ({ volatile int32_t gdl_tw = _mm_cvttss_si32(_mm_set_ss(v)); (uint32_t)gdl_tw; })
#define GDL_TRUNC_W_D(v) __extension__ ({ volatile int32_t gdl_tw = _mm_cvttsd_si32(_mm_set_sd(v)); (uint32_t)gdl_tw; })
/* Start a run. A host flag may stay set when its guest Flags bit is already
 * set and its trap is disabled: raising it again changes nothing, and leaving
 * it avoids the very slow first-raise of a cleared flag (Inexact in practice).
 * Every other flag (left by host code since the last run) is cleared. */
#define GDL_FP_OPEN() do { const uint32_t gdl_en = (ctx->fcr31 >> 7) & 31u, gdl_st = (ctx->fcr31 >> 2) & 31u; \
    gdl_fm = _mm_getcsr(); gdl_fe = GDL_FP_HOST(gdl_en); \
    const uint32_t gdl_bad = gdl_fm & 0x3du & ~GDL_FP_HOST(gdl_st & ~gdl_en); \
    if (__builtin_expect(gdl_bad != 0, 0)) { gdl_fm &= ~gdl_bad; _mm_setcsr(gdl_fm); } } while (0)
#ifdef GDL_FAST_FP_VERIFY
#define GDL_FP_VERIFY(PC, RAW, A, B, C, I) gdl_fp_verify(ctx, PC, RAW, A, B, C, (I))
#else
#define GDL_FP_VERIFY(PC, RAW, A, B, C, I) ((void)0)
#endif
#define GDL_FP_SIMPLE_LAZY(T, OUT, EXPR, A, B, C, PC, RAW, R, N, INEX) do { \
    gdl_fk = (RAW); gdl_fa = (A); gdl_fb = (B); gdl_fc = (C); \
    const T gdl_xr = (EXPR); \
    const uint32_t gdl_pm = gdl_fm; gdl_fm = _mm_getcsr(); \
    if (__builtin_expect(gdl_fm & gdl_fe, 0)) { gdl_fast_refund(ctx, PC, RAW, R, N); gdl_fp_lazy_trap(ctx, PC, gdl_pm, gdl_fk, gdl_fa, gdl_fb, gdl_fc); } \
    (OUT) = gdl_xr; } while (0)
#define GDL_FP_SIMPLE_OPEN_LAZY(T, OUT, EXPR, A, B, C, PC, RAW, R, N, INEX) do { GDL_FP_OPEN(); \
    GDL_FP_SIMPLE_LAZY(T, OUT, EXPR, A, B, C, PC, RAW, R, N, INEX); } while (0)
/* Same without remembering the operation in locals: the trap path takes the
 * operands from the still-unmodified sources, and the translator names the
 * last operation in GDL_FP_COLD where a cold access could need it. */
#define GDL_FP_SIMPLE_LAZY2(T, OUT, EXPR, A, B, C, PC, RAW, R, N, INEX) do { \
    const T gdl_xr = (EXPR); \
    const uint32_t gdl_pm = gdl_fm; gdl_fm = _mm_getcsr(); \
    if (__builtin_expect(gdl_fm & gdl_fe, 0)) { gdl_fast_refund(ctx, PC, RAW, R, N); gdl_fp_lazy_trap(ctx, PC, gdl_pm, RAW, A, B, C); } \
    (OUT) = gdl_xr; } while (0)
#define GDL_FP_SIMPLE_OPEN_LAZY2(T, OUT, EXPR, A, B, C, PC, RAW, R, N, INEX) do { GDL_FP_OPEN(); \
    GDL_FP_SIMPLE_LAZY2(T, OUT, EXPR, A, B, C, PC, RAW, R, N, INEX); } while (0)
#define GDL_FP_ZERO_LAZY2(T, OUT, EXPR, RAW) do { const T gdl_xr = (EXPR); (OUT) = gdl_xr; } while (0)
/* Last operation of a run: Cause must be its own flags. gdl_fm holds the host
 * flags before it (earlier operations of the run plus the kept ones). In the
 * steady state only Inexact is set before and nothing new appears: Inexact of
 * this operation is then decided by INEX (an exact predicate, or -1 when the
 * operation has none) with no change to the host flags at all. Everything
 * else is settled out of line. */
#define GDL_FP_SIMPLE_FINAL_OPEN(T, OUT, EXPR, A, B, C, PC, RAW, R, N, INEX) do { \
    const uint32_t gdl_ap = gdl_fm & 0x3du; \
    const T gdl_xr = (EXPR); \
    const uint32_t gdl_m2 = _mm_getcsr(); \
    int gdl_ix; \
    if (__builtin_expect(gdl_ap == 0x20u && !(gdl_m2 & 0x1du) && (gdl_ix = (INEX)) >= 0, 1)) { \
        GDL_FP_VERIFY(PC, RAW, A, B, C, gdl_ix); \
        ctx->fcr31 = (ctx->fcr31 & ~(UINT32_C(0x3f) << 12)) | UINT32_C(4) | (gdl_ix ? UINT32_C(0x1000) : 0u); \
        (OUT) = gdl_xr; \
    } else gdl_fp_final_store(ctx, PC, RAW, R, N, gdl_ap, A, B, C, &(OUT), GDL_FBITS(gdl_xr), (unsigned)sizeof(T)); \
    gdl_fk = 0; } while (0)
#define GDL_FP_SIMPLE_FINAL_CLOSED(T, OUT, EXPR, A, B, C, PC, RAW, R, N, INEX) do { GDL_FP_OPEN(); \
    GDL_FP_SIMPLE_FINAL_OPEN(T, OUT, EXPR, A, B, C, PC, RAW, R, N, INEX); } while (0)
#define GDL_FP_ZERO_DIRECT(T, OUT, EXPR, RAW) do { const T gdl_xr = (EXPR); ctx->fcr31 &= ~(UINT32_C(0x3f) << 12); (OUT) = gdl_xr; } while (0)
#define GDL_FP_ZERO_LAZY(T, OUT, EXPR, RAW) do { const T gdl_xr = (EXPR); gdl_fk = (RAW); gdl_fa = 0; gdl_fb = 0; gdl_fc = 0; (OUT) = gdl_xr; } while (0)
#define GDL_FP_ZERO_CLOSE(T, OUT, EXPR, RAW) do { const T gdl_xr = (EXPR); \
    ctx->fcr31 = (ctx->fcr31 & ~(UINT32_C(0x3f) << 12)) | (GDL_FP_GUEST(gdl_fm & 0x3du) << 2); gdl_fk = 0; (OUT) = gdl_xr; } while (0)
/* OPEN: an FP run precedes the compare; its sticky flags are published here
 * and Cause becomes the compare's own (0 unless Invalid, which takes the
 * runtime's exact path, after restoring the hook state if it will trap). */
#define GDL_FP_COMPARE(T, U, ABS, INF, QUIET, FN, AV, BV, COND, CC, OPEN, PC, RAW, R, N) do { \
    const T gdl_xa = (AV), gdl_xb = (BV); U gdl_ba, gdl_bb; \
    __builtin_memcpy(&gdl_ba, &gdl_xa, sizeof(U)); __builtin_memcpy(&gdl_bb, &gdl_xb, sizeof(U)); \
    const int gdl_an = (gdl_ba & (ABS)) > (INF), gdl_bn = (gdl_bb & (ABS)) > (INF), gdl_un = gdl_an || gdl_bn; \
    const int gdl_iv = (gdl_an && (gdl_ba & (QUIET))) || (gdl_bn && (gdl_bb & (QUIET))) || (gdl_un && ((COND) & 8)); \
    ctx->fcr31 = (ctx->fcr31 & ~(UINT32_C(0x3f) << 12)) | ((OPEN) ? GDL_FP_GUEST(gdl_fm & 0x3du) << 2 : 0u); gdl_fk = 0; \
    if (__builtin_expect(gdl_iv, 0)) { if (ctx->fcr31 & UINT32_C(0x800)) gdl_fast_refund(ctx, PC, RAW, R, N); \
        FN(ctx, gdl_xa, gdl_xb, (COND), (CC), PC); } \
    else ctx->fcc[(CC)] = (uint8_t)((((COND) & 1) && gdl_un) || \
        (!gdl_un && ((((COND) & 2) && gdl_xa == gdl_xb) || (((COND) & 4) && gdl_xa < gdl_xb)))); } while (0)
#define GDL_FP_COMPARE_S(AV, BV, COND, CC, OPEN, PC, RAW, R, N) \
    GDL_FP_COMPARE(float, uint32_t, UINT32_C(0x7fffffff), UINT32_C(0x7f800000), UINT32_C(0x00400000), gdl_fp_compare_s, AV, BV, COND, CC, OPEN, PC, RAW, R, N)
#define GDL_FP_COMPARE_D(AV, BV, COND, CC, OPEN, PC, RAW, R, N) \
    GDL_FP_COMPARE(double, uint64_t, UINT64_C(0x7fffffffffffffff), UINT64_C(0x7ff0000000000000), UINT64_C(0x0008000000000000), gdl_fp_compare_d, AV, BV, COND, CC, OPEN, PC, RAW, R, N)
#else
/* Other hosts keep the per-operation environment enter/leave. */
#define GDL_TRUNC_W_S(v) ((uint32_t)TRUNC_W_S(v))
#define GDL_TRUNC_W_D(v) ((uint32_t)TRUNC_W_D(v))
#define GDL_FP_PORTABLE(T, OUT, EXPR, PC) do { gdl_fp_begin(ctx); volatile T gdl_xr = (EXPR); gdl_fp_end(ctx, PC); (OUT) = gdl_xr; } while (0)
#define GDL_FP_SIMPLE_LAZY(T, OUT, EXPR, A, B, C, PC, RAW, R, N, INEX) GDL_FP_PORTABLE(T, OUT, EXPR, PC)
#define GDL_FP_SIMPLE_OPEN_LAZY(T, OUT, EXPR, A, B, C, PC, RAW, R, N, INEX) GDL_FP_PORTABLE(T, OUT, EXPR, PC)
#define GDL_FP_SIMPLE_LAZY2(T, OUT, EXPR, A, B, C, PC, RAW, R, N, INEX) GDL_FP_PORTABLE(T, OUT, EXPR, PC)
#define GDL_FP_SIMPLE_OPEN_LAZY2(T, OUT, EXPR, A, B, C, PC, RAW, R, N, INEX) GDL_FP_PORTABLE(T, OUT, EXPR, PC)
#define GDL_FP_ZERO_LAZY2(T, OUT, EXPR, RAW) GDL_FP_PORTABLE(T, OUT, EXPR, ctx->pc)
#define GDL_FP_SIMPLE_FINAL_OPEN(T, OUT, EXPR, A, B, C, PC, RAW, R, N, INEX) GDL_FP_PORTABLE(T, OUT, EXPR, PC)
#define GDL_FP_SIMPLE_FINAL_CLOSED(T, OUT, EXPR, A, B, C, PC, RAW, R, N, INEX) GDL_FP_PORTABLE(T, OUT, EXPR, PC)
#define GDL_FP_ZERO_DIRECT(T, OUT, EXPR, RAW) GDL_FP_PORTABLE(T, OUT, EXPR, ctx->pc)
#define GDL_FP_ZERO_LAZY(T, OUT, EXPR, RAW) GDL_FP_PORTABLE(T, OUT, EXPR, ctx->pc)
#define GDL_FP_ZERO_CLOSE(T, OUT, EXPR, RAW) GDL_FP_PORTABLE(T, OUT, EXPR, ctx->pc)
#define GDL_FP_COMPARE_S(AV, BV, COND, CC, OPEN, PC, RAW, R, N) gdl_fp_compare_s(ctx, (AV), (BV), (COND), (CC), PC)
#define GDL_FP_COMPARE_D(AV, BV, COND, CC, OPEN, PC, RAW, R, N) gdl_fp_compare_d(ctx, (AV), (BV), (COND), (CC), PC)
#endif
#endif
