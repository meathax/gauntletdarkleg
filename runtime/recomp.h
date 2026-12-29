/*
 * Gauntlet Dark Legacy little-endian MIPS runtime interface.
 * Derived in part from N64Recomp/include/recomp.h, MIT, Copyright (c) 2024 Wiseguy.
 * The complete upstream license is retained in runtime/LICENSE.N64Recomp.
 * Guest memory is byte-addressed little endian, never N64 word-swapped memory.
 */
#ifndef GDL_RECOMP_H
#define GDL_RECOMP_H
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <math.h>
#include <fenv.h>
#include <limits.h>
#include <stdbool.h>
#if defined(__x86_64__) && (defined(__clang__) || defined(__GNUC__))
#include <xmmintrin.h>
#include <emmintrin.h>
#define GDL_FAST_FP_X64 1
#else
#define GDL_FAST_FP_X64 0
#endif

#if defined(__clang__) || defined(__GNUC__)
#define RECOMP_FUNC __attribute__((noinline,weak))
#define GDL_NORETURN __attribute__((noreturn))
#else
#define RECOMP_FUNC __declspec(noinline)
#define GDL_NORETURN __declspec(noreturn)
#endif
#if defined(__clang__)
#define SET_FENV_ACCESS() _Pragma("STDC FENV_ACCESS ON")
#else
#define SET_FENV_ACCESS()
#endif

typedef uint64_t gpr;
typedef union {
    double d;
    struct { float fl, fh; };
    struct { uint32_t u32l, u32h; };
    uint64_t u64;
} fpr;

typedef struct {
    uint32_t page_mask, entry_hi, entry_lo[2];
} gdl_tlb_entry;

/* Proved event-free CPU-cycle credit, shared between the per-instruction hook
 * in the runtime and block-mode generated code. `armed` is only set by the
 * runtime after it has bounded `quiet` by every device event, interrupt,
 * Compare expiry, host poll and run limit. */
typedef struct gdl_quiet_state {
    uint64_t quiet, deferred;
    uint64_t fast_instructions, fast_blocks, fast_refusals, cold_accesses;
    bool armed;
} gdl_quiet_state;

typedef struct recomp_context {
    union {
        struct {
            gpr r0,r1,r2,r3,r4,r5,r6,r7,r8,r9,r10,r11,r12,r13,r14,r15;
            gpr r16,r17,r18,r19,r20,r21,r22,r23,r24,r25,r26,r27,r28,r29,r30,r31;
        };
        gpr regs[32];
    };
    union {
        struct {
            fpr f0,f1,f2,f3,f4,f5,f6,f7,f8,f9,f10,f11,f12,f13,f14,f15;
            fpr f16,f17,f18,f19,f20,f21,f22,f23,f24,f25,f26,f27,f28,f29,f30,f31;
        };
        fpr fregs[32];
    };
    uint64_t hi, lo;
    uint32_t *f_odd;
    uint32_t status_reg;
    uint8_t mips3_float_mode;
    uint8_t fcc[8];
    uint32_t fcr31, fcr0;
    uint64_t cp0[32];
    gdl_tlb_entry tlb[48];
    uint32_t pc, previous_pc, previous_instruction, branch_pc;
    uint32_t pc_bias; /* KSEG1 execution alias minus canonical KSEG0 labels. */
    uint8_t in_delay_slot, previous_was_branch, llbit, timer_irq;
    uint8_t compare_scheduled;
    uint32_t ll_address;
    uint8_t ll_size;
    uint64_t instructions, cycles, pending_cycles;
    uint64_t compare_deadline;
    uint64_t count_remainder, bus_remainder;
    void *runtime;
    gdl_quiet_state *quiet;
    /* Nonzero only while Machine::run executes with no instruction trace open
     * and at least 8 MiB of guest RAM. Generated code compiled with
     * GDL_INLINE_RAM then reaches aligned KSEG0/KSEG1 RAM below 8 MiB in
     * kernel mode (and with no LL bit, for stores) without the runtime call;
     * that is exactly the runtime's direct path (store_fixed/load_fixed).
     * Zero (the default) always takes the runtime call. */
    uint8_t ram_direct;
} recomp_context;

#ifdef __cplusplus
extern "C" {
#endif
typedef void (recomp_func_t)(uint8_t *, recomp_context *);
typedef void (recomp_func_ext_t)(uint8_t *, recomp_context *, uintptr_t);

/* The translator passes constant instruction words. Fold their invariant cost
 * and branch classification in the generated C translation unit instead of
 * decoding them again for every execution of an instruction (including NOPs).
 * Bits 0..7 are the existing MAME-interpreter cost; bit 8 marks a branch. */
#define GDL_METADATA_COST_MASK UINT32_C(0xff)
#define GDL_METADATA_BRANCH UINT32_C(0x100)
#define GDL_INSTRUCTION_COST(raw) \
    (((uint32_t)(raw) >> 26) == 0 ? \
        (((uint32_t)(raw) & 63) == 24 || ((uint32_t)(raw) & 63) == 25 ? 4u : \
         ((uint32_t)(raw) & 63) == 26 || ((uint32_t)(raw) & 63) == 27 ? 36u : \
         ((uint32_t)(raw) & 63) == 28 || ((uint32_t)(raw) & 63) == 29 ? 8u : \
         ((uint32_t)(raw) & 63) == 30 || ((uint32_t)(raw) & 63) == 31 ? 68u : 1u) : \
     ((uint32_t)(raw) >> 26) == 0x1c && ((uint32_t)(raw) & 31) <= 2 ? 4u : 1u)
#define GDL_INSTRUCTION_IS_BRANCH(raw) \
    (((uint32_t)(raw) >> 26) == 0 ? \
        (((uint32_t)(raw) & 63) == 8 || ((uint32_t)(raw) & 63) == 9) : \
     ((uint32_t)(raw) >> 26) == 1 ? \
        ((((uint32_t)(raw) >> 16) & 31) < 4 || \
         ((((uint32_t)(raw) >> 16) & 31) >= 16 && (((uint32_t)(raw) >> 16) & 31) <= 19)) : \
     ((uint32_t)(raw) >> 26) == 2 || ((uint32_t)(raw) >> 26) == 3 || \
     (((uint32_t)(raw) >> 26) >= 4 && ((uint32_t)(raw) >> 26) <= 7) || \
     (((uint32_t)(raw) >> 26) >= 20 && ((uint32_t)(raw) >> 26) <= 23) || \
     (((uint32_t)(raw) >> 26) == 17 && (((uint32_t)(raw) >> 21) & 31) == 8))
#define GDL_INSTRUCTION_METADATA(raw) \
    (GDL_INSTRUCTION_COST(raw) | (GDL_INSTRUCTION_IS_BRANCH(raw) ? GDL_METADATA_BRANCH : 0u))

void gdl_step(recomp_context *, uint32_t pc, uint32_t instruction);
void gdl_step_predecoded(recomp_context *, uint32_t pc, uint32_t instruction, uint32_t metadata);
/* Emitted only at verified GDL wait-loop entries. All other PCs use
 * gdl_step_predecoded without an idle-loop recognition check. */
void gdl_step_idle_loop(recomp_context *, uint32_t pc, uint32_t instruction, uint32_t metadata);
/* Called after the loop's first instruction hook and before its native effect.
 * True completes the loop with its final executed instruction still pending.
 * False leaves an accepted first instruction whose effect the caller executes. */
int gdl_run_accepted_idle_loop(recomp_context *ctx, uint32_t pc);
/* Admission follows the first ordinary hook. The generated, original arithmetic
 * body publishes exact progress on an enabled FP trap; normal commit leaves
 * its last word pending. */
int gdl_begin_accepted_arithmetic_prefix(recomp_context *ctx, uint32_t pc);
void gdl_commit_accepted_arithmetic_prefix(recomp_context *ctx, uint32_t pc);
/* Called only inside the admitted exact arithmetic prefix. Safe FP operations
 * keep their original separately rounded bodies; only intermediate flag
 * publication is combined. The final MUL retains its normal begin/end. */
int gdl_begin_accepted_arithmetic_fp_batch(recomp_context *ctx);
void gdl_flush_accepted_arithmetic_fp_batch(recomp_context *ctx);
/* Register-only matrix spans execute after their first ordinary hook. The
 * caller checkpoints every FPR word written by the speculative first N-1
 * operations. On false finish it restores those words and falls through to
 * the original already-accepted first body, without another instruction hook.
 * A true finish accepts the last instruction, whose normal FP body runs next. */
typedef struct { uint32_t fcsr,mxcsr; } gdl_matrix_fp_checkpoint;
int gdl_begin_accepted_matrix_fp_span(recomp_context *ctx,uint32_t pc,unsigned span,gdl_matrix_fp_checkpoint *saved);
int gdl_finish_accepted_matrix_fp_span(recomp_context *ctx,uint32_t pc,unsigned span,const gdl_matrix_fp_checkpoint *saved);
static inline void gdl_fp_prefix_noop_begin(recomp_context *ctx) { (void)ctx; }
static inline void gdl_fp_prefix_noop_end(recomp_context *ctx,uint32_t pc) { (void)ctx;(void)pc; }
void gdl_dispatch(uint8_t *, recomp_context *, uint32_t target);
GDL_NORETURN void gdl_fail(recomp_context *, const char *reason, uint32_t pc, uint32_t address);
GDL_NORETURN void gdl_invalid_entry(recomp_context *, uint32_t start, uint32_t end);
GDL_NORETURN void gdl_unsupported_instruction(recomp_context *, uint32_t pc, uint32_t instruction);
GDL_NORETURN void gdl_overflow(recomp_context *, uint32_t pc);
void gdl_halt(recomp_context *, const char *reason);

/* Block mode. gdl_cold_* run a non-RAM access from inside a fast block. When
 * `back` is nonzero they first give back the `refund` cycles and `back`
 * instructions prepaid for the rest of the block, leaving exactly the state
 * the per-instruction hook would have at `pc`, and set *bail so the caller
 * continues in the hooked companion function. */
/* Never inlined into generated code: fast functions declare `rdram` restrict
 * (guest RAM is only reached through it there, and never overlaps *ctx), and
 * these are the only callees of a fast function that touch guest RAM. As
 * opaque calls that receive both pointers they are assumed to read and write
 * anything. */
#if defined(__clang__) || defined(__GNUC__)
__attribute__((noinline))
#endif
uint64_t gdl_cold_load(recomp_context *, uint8_t *, uint32_t address, unsigned width,
                       uint32_t pc, uint32_t raw, uint32_t refund, uint32_t back, int *bail);
#if defined(__clang__) || defined(__GNUC__)
__attribute__((noinline))
#endif
void gdl_cold_store(recomp_context *, uint8_t *, uint32_t address, unsigned width, uint64_t value,
                    uint32_t pc, uint32_t raw, uint32_t refund, uint32_t back, int *bail);
/* The same two operations with the width in the name and a shorter argument
 * list (second-generation prelude, recomp_fast_begin.h): `pc_raw` is the
 * instruction word in the high half and the instruction address before
 * ctx->pc_bias in the low half; the bail answer is `back != 0`, which the
 * caller knows. Both pointers are still passed, for the reason above. */
#define GDL_COLD_ACCESS_W(w) \
    __attribute__((noinline)) uint64_t gdl_cold_load_w##w(recomp_context *, uint8_t *, uint32_t address, \
                                                           uint64_t pc_raw, uint32_t refund, uint32_t back); \
    __attribute__((noinline)) void gdl_cold_store_w##w(recomp_context *, uint8_t *, uint32_t address, uint64_t value, \
                                                        uint64_t pc_raw, uint32_t refund, uint32_t back);
GDL_COLD_ACCESS_W(1) GDL_COLD_ACCESS_W(2) GDL_COLD_ACCESS_W(4) GDL_COLD_ACCESS_W(8)
#undef GDL_COLD_ACCESS_W
uint8_t gdl_load8(recomp_context *, uint8_t *, uint64_t address);
uint16_t gdl_load16(recomp_context *, uint8_t *, uint64_t address);
uint32_t gdl_load32(recomp_context *, uint8_t *, uint64_t address);
uint64_t gdl_load64(recomp_context *, uint8_t *, uint64_t address);
void gdl_store8(recomp_context *, uint8_t *, uint64_t address, uint64_t value);
void gdl_store16(recomp_context *, uint8_t *, uint64_t address, uint64_t value);
void gdl_store32(recomp_context *, uint8_t *, uint64_t address, uint64_t value);
void gdl_store64(recomp_context *, uint8_t *, uint64_t address, uint64_t value);
void gdl_swl(recomp_context *, uint8_t *, uint64_t address, uint64_t value);
void gdl_swr(recomp_context *, uint8_t *, uint64_t address, uint64_t value);
void gdl_sdl(recomp_context *, uint8_t *, uint64_t address, uint64_t value);
void gdl_sdr(recomp_context *, uint8_t *, uint64_t address, uint64_t value);
gpr gdl_ll32(recomp_context *, uint8_t *, uint64_t address);
gpr gdl_ll64(recomp_context *, uint8_t *, uint64_t address);
gpr gdl_sc32(recomp_context *, uint8_t *, uint64_t address, uint64_t value);
gpr gdl_sc64(recomp_context *, uint8_t *, uint64_t address, uint64_t value);
uint64_t gdl_cp0_read(recomp_context *, unsigned reg, unsigned sel);
void gdl_cp0_write(recomp_context *, unsigned reg, unsigned sel, uint64_t value);
void gdl_advance_cycles(recomp_context *, uint64_t cycles);
void gdl_tlb(recomp_context *, unsigned op, uint32_t pc);
/* Continue guest execution at target (decompiled terminal jump/spin): clears the delay-slot state and
 * unwinds to the dispatcher exactly like an exception redirect.  Never returns. */
#ifdef __cplusplus
[[noreturn]]
#else
_Noreturn
#endif
void gdl_transfer(recomp_context *, uint32_t target);
void gdl_eret(uint8_t *, recomp_context *, uint32_t pc);
void gdl_syscall(uint8_t *, recomp_context *, uint32_t pc);
void gdl_break(uint8_t *, recomp_context *, uint32_t pc);
void gdl_trap(recomp_context *, uint32_t pc, uint32_t code);
void gdl_cache(recomp_context *, unsigned op, uint64_t address, uint32_t pc);
void gdl_pref(recomp_context *, unsigned hint, uint64_t address, uint32_t pc);
void gdl_sync(recomp_context *, uint32_t pc);

uint8_t gdl_hardware_irq_lines(void);
/* Configured PC events (vegas_event_pcs in the recompiler configuration).
 * Generated code calls gdl_pc_event when execution reaches a listed
 * instruction: after the instruction has been accepted (ctx->pc is its
 * address, counters as the per-instruction hook leaves them) and before its
 * effect. The registered handler may read all guest state and RAM; it must
 * not change guest-visible state. No handler: nothing happens. Registration
 * is additive (up to 8 handler/user pairs, called in registration order); a
 * null handler removes all of them. */
void gdl_pc_event(recomp_context *ctx, uint8_t *rdram, uint32_t pc);
void gdl_set_pc_event_handler(void (*handler)(recomp_context *, uint8_t *, uint32_t, void *), void *user);
uint32_t gdl_fcr_read(recomp_context *, unsigned reg);
void gdl_fcr_write(recomp_context *, unsigned reg, uint32_t value);
void gdl_fp_begin(recomp_context *);
void gdl_fp_end(recomp_context *, uint32_t pc);
/* Explicit, already classified guest FP event; preserves the original PC. */
void gdl_fp_raise(recomp_context *, uint32_t causes, uint32_t pc);
/* Used only inside the admitted original 33-word arithmetic prefix. */
void gdl_fp_end_accepted_arithmetic_prefix(recomp_context *, uint32_t pc);
void gdl_fp_compare_s(recomp_context *, float a, float b, unsigned condition, unsigned cc, uint32_t pc);
void gdl_fp_compare_d(recomp_context *, double a, double b, unsigned condition, unsigned cc, uint32_t pc);
float *gdl_fpr_s(recomp_context *, unsigned reg);
double *gdl_fpr_d(recomp_context *, unsigned reg);
uint32_t *gdl_fpr_u32(recomp_context *, unsigned reg);
uint64_t *gdl_fpr_u64(recomp_context *, unsigned reg);
void gdl_check_fr(recomp_context *, unsigned reg);

void cop0_status_write(recomp_context *, gpr value);
gpr cop0_status_read(recomp_context *);
void switch_error(const char *func, uint32_t vram, uint32_t table);
void do_break(uint32_t vram);
recomp_func_t *get_function(int32_t vram);
void recomp_syscall_handler(uint8_t *, recomp_context *, int32_t pc);
void pause_self(uint8_t *);
extern int32_t *section_addresses;
#ifdef __cplusplus
}
#endif

#if defined(__clang__) || defined(__GNUC__)
#define GDL_SLOW_FUNC __attribute__((noinline))
/* Block-mode diagnostics. One shared instance (COMDAT); printed at exit by
 * runtime/fast_support.cpp when GDL_FAST_STATS is set in the environment.
 * refusal[]: 0 not armed, 1 quiet credit too small, 2 code word changed,
 * 3 entered at a delay slot, 4 LL bit set, 5 not plain kernel mode,
 * 6 interrupt pending after a dispatcher retirement. */
typedef struct gdl_fast_stats {
    uint64_t refusal[8];
    uint64_t fp_republish, fp_traps, chain_lookups, fp_final_slow;
    /* Only counted by a GDL_FAST_SITE_STATS=1 translation (diagnostic build). */
    uint64_t site[32];
} gdl_fast_stats;
#if defined(_WIN32)
#define GDL_SELECTANY __attribute__((selectany))
#else
#define GDL_SELECTANY __attribute__((weak))
#endif
GDL_SELECTANY gdl_fast_stats gdl_fast_stat = {{0}, 0, 0, 0, 0, {0}};
#define GDL_SITE_STAT(n) (++gdl_fast_stat.site[(n)])
/* Diagnostic translation: execution count of one delegated slow-only
 * instruction, listed by address at exit (most frequent first). */
#ifdef __cplusplus
extern "C" {
#endif
void gdl_site_register(uint32_t pc, const uint64_t *counter);
/* Cheats tab "Unlock all characters" (runtime/cheats.h); 0 = the original game. */
extern uint8_t gdl_cheat_unlock_characters;
/* Cheats "Code characters on the select screen" (runtime/code_characters.h); 0 = the original game. */
extern uint8_t gdl_code_characters;
extern uint8_t gdl_bestiary_active;
/* Split-screen co-op (runtime/splitscreen.h); 0 = the original game. */
extern uint8_t gdl_splitscreen;
extern uint8_t gdl_companion_camera;  /* local AI slots, latched on the simulation thread */
extern uint8_t gdl_companion_sight;   /* AI slots (low four bits) and first-person players (high four) whose surroundings count as in view (splitscreen.h); 0 = the original game */
extern uint8_t gdl_console_save_armed;  /* runtime/console_play.h */
extern uint8_t gdl_console_gold_health;
extern uint8_t gdl_console_hide_notifications;
extern uint8_t gdl_profile_hooks;       /* runtime/profile_play.h */
extern uint8_t gdl_profile_no_timers;
extern uint8_t gdl_enemy_contact;       /* runtime/enemy_contact.h */
#ifdef __cplusplus
}
#endif
/* Named heroes (runtime/profile_play.h): the blocks holding a hooked instruction. 1: with the hooks,
 * 2: with the time limits held. Folded to 0 for every other block. */
static inline __attribute__((always_inline)) int gdl_profile_block(uint32_t first_pc) {
    switch (first_pc & ~UINT32_C(0x20000000)) {
    case UINT32_C(0x8001E9F0): case UINT32_C(0x8001EBE4): case UINT32_C(0x8001FEAC):  /* save a PC-selected model */
    case UINT32_C(0x800873BC): case UINT32_C(0x800878F8):
    case UINT32_C(0x8006594C): case UINT32_C(0x80066048):                              /* initials / password entry */
    case UINT32_C(0x80048B3C): case UINT32_C(0x80048BA8): case UINT32_C(0x80048C80):   /* their voices */
    case UINT32_C(0x800201F0):                                                         /* PlayerDrawInitials */
    case UINT32_C(0x800171DC): case UINT32_C(0x800171F4):                              /* StatsDrawName */
    case UINT32_C(0x80020D9C): case UINT32_C(0x80020DA8):                              /* the entries' countdown numbers */
    case UINT32_C(0x80020F00): case UINT32_C(0x80020F0C):
        return 1;
    case UINT32_C(0x800838F0): case UINT32_C(0x80083C2C):                              /* select count-down */
    case UINT32_C(0x80021030): case UINT32_C(0x80021044):                              /* in-game join's seconds */
    case UINT32_C(0x800853A4): case UINT32_C(0x8008573C): case UINT32_C(0x80085A54):   /* realm map */
        return 2;
    default:
        return 0;
    }
}
#define GDL_SITE_PC(pc) do { static uint64_t gdl_site_count; if (!gdl_site_count++) gdl_site_register((pc), &gdl_site_count); } while (0)
static __attribute__((noinline, cold)) void gdl_block_refused(const recomp_context *ctx, uint64_t total,
        int changed, int delay) {
    const gdl_quiet_state *const q = ctx->quiet;
    const uint32_t status = (uint32_t)ctx->cp0[12];
    const unsigned reason = !q->armed ? 0u : total > q->quiet ? 1u : changed ? 2u : delay ? 3u :
        ctx->llbit ? 4u : (status & 0x18u) ? 5u : 6u;
    ++gdl_fast_stat.refusal[reason];
}
/* First-generation admission, kept unchanged for translator output that
 * predates GDL_FAST_BLOCKS_V2. */
/* Account for a whole basic block in one step. Equivalent to `count`
 * consecutive accepted quiet per-instruction hooks: `prefix` is the cost of
 * every instruction but the last, which stays pending as the hook leaves it.
 * Refuses (and changes nothing) unless the runtime has proved the interval
 * event-free, the first word is the translated one, and plain kernel-mode RAM
 * addressing applies. After a dispatcher retirement (pending 0) the reference
 * hook would sample interrupts, so a pending enabled interrupt also refuses. */
static inline __attribute__((always_inline)) int gdl_block_enter(recomp_context *ctx, const uint8_t *rdram,
        uint32_t first_pc, uint32_t first_raw, uint32_t count, uint32_t prefix,
        uint32_t last_cost, uint32_t last_pc, uint32_t last_raw) {
    gdl_quiet_state *const q = ctx->quiet;
    const uint64_t pending = ctx->pending_cycles, total = pending + prefix;
    const uint32_t status = (uint32_t)ctx->cp0[12];
    uint32_t live;
    __builtin_memcpy(&live, rdram + (first_pc & UINT32_C(0x7FFFFF)), 4);
    if (__builtin_expect(!q->armed || total > q->quiet || live != first_raw || ctx->previous_was_branch ||
                         ctx->llbit || (status & 0x18u) ||
                         (!pending && (status & 7u) == 1u && ((uint32_t)ctx->cp0[13] & status & 0xff00u)), 0)) {
        ++q->fast_refusals;
        return 0;
    }
    ctx->cycles += total; q->quiet -= total; q->deferred += total;
    ctx->pending_cycles = last_cost; ctx->instructions += count;
    ctx->pc = last_pc; ctx->previous_pc = last_pc; ctx->previous_instruction = last_raw;
    ctx->in_delay_slot = 0; ctx->r0 = 0;
    q->fast_instructions += count; ++q->fast_blocks;
    return 1;
}
/* Second-generation admission (translator output marked GDL_FAST_BLOCKS_V2).
 * Account for a whole basic block in one step. Equivalent to `count`
 * consecutive accepted quiet per-instruction hooks: `prefix` is the cost of
 * every instruction but the last, which stays pending as the hook leaves it.
 * Refuses (and changes nothing) unless the runtime has proved the interval
 * event-free, the first word is the translated one, and plain kernel-mode RAM
 * addressing applies. After a dispatcher retirement (pending 0) the reference
 * hook would sample interrupts, so a pending enabled interrupt also refuses.
 * previous_was_branch only matters to the next hook when that hook is the
 * branch's own delay slot (pc == previous_pc + 4); after a not-taken
 * branch-likely the flag is set but the next instruction is pc + 8, which the
 * hook treats exactly like an ordinary instruction and then clears the flag. */
static inline __attribute__((always_inline)) int gdl_block_enter_checked_state(recomp_context *ctx, const uint8_t *rdram,
        uint32_t first_pc, uint32_t first_raw, uint32_t count, uint32_t prefix,
        uint32_t last_cost, uint32_t last_pc, uint32_t last_raw) {
    gdl_quiet_state *const q = ctx->quiet;
    const uint64_t pending = ctx->pending_cycles, total = pending + prefix;
    const uint32_t status = (uint32_t)ctx->cp0[12];
    uint32_t live;
    __builtin_memcpy(&live, rdram + (first_pc & UINT32_C(0x7FFFFF)), 4);
    const int delay = ctx->previous_was_branch && first_pc + ctx->pc_bias == ctx->previous_pc + 4u;
    if (__builtin_expect(!q->armed || total > q->quiet || live != first_raw || delay ||
                         ctx->llbit || (status & 0x18u) ||
                         (!pending && (status & 7u) == 1u && ((uint32_t)ctx->cp0[13] & status & 0xff00u)), 0)) {
        ++q->fast_refusals;
        gdl_block_refused(ctx, total, live != first_raw, delay);
        return 0;
    }
    ctx->cycles += total; q->quiet -= total; q->deferred += total;
    ctx->pending_cycles = last_cost; ctx->instructions += count;
    ctx->pc = last_pc; ctx->previous_pc = last_pc; ctx->previous_instruction = last_raw;
    ctx->previous_was_branch = 0; ctx->in_delay_slot = 0; ctx->r0 = 0;
    q->fast_instructions += count; ++q->fast_blocks;
    return 1;
}
/* Same admission and the same effects as gdl_block_enter2, arranged for the
 * common case: with an instruction pending and none of the rarely set state
 * (previous_was_branch, LL bit, non-kernel mode) the decision is four
 * compare-and-branch pairs; everything else, including every refusal, is
 * decided by the shared state check out of line. The four state bytes
 * in_delay_slot, previous_was_branch, llbit, timer_irq are adjacent, so the
 * middle two are tested with one load. */
static __attribute__((noinline, cold)) int gdl_block_enter_rare(recomp_context *ctx, const uint8_t *rdram,
        uint32_t first_pc, uint32_t first_raw, uint32_t count, uint32_t prefix,
        uint32_t last_cost, uint32_t last_pc, uint32_t last_raw) {
    return gdl_block_enter_checked_state(ctx, rdram, first_pc, first_raw, count, prefix, last_cost, last_pc, last_raw);
}
#ifdef __cplusplus
static_assert(offsetof(recomp_context, previous_was_branch) == offsetof(recomp_context, in_delay_slot) + 1 &&
              offsetof(recomp_context, llbit) == offsetof(recomp_context, in_delay_slot) + 2,
              "gdl_block_enter3 tests previous_was_branch and llbit with one load");
#else
_Static_assert(offsetof(recomp_context, previous_was_branch) == offsetof(recomp_context, in_delay_slot) + 1 &&
               offsetof(recomp_context, llbit) == offsetof(recomp_context, in_delay_slot) + 2,
               "gdl_block_enter3 tests previous_was_branch and llbit with one load");
#endif
/* Blocks that hold an instruction the runtime's per-instruction hook changes
 * (enhancements, cheats, console play, gold rules, named heroes) while the
 * feature is on: such a block only runs hooked. Constant-folded away for
 * every other block. */
static inline __attribute__((always_inline)) int gdl_camera_block(uint32_t first_pc) {
    // Shared companions and split screen both filter CameraUpdateAll, PlayerScreenEdgeLimit
    // and the direct player-state tests in PlayerCameraTargetIndex and CameraGameplayFollow.
    // A leader that falls into a hooked leader has its instructions in its own block too: list both.
    const uint32_t camera_pc=first_pc&~UINT32_C(0x20000000);
    if((gdl_splitscreen||gdl_companion_camera)&&
       (camera_pc-UINT32_C(0x80060DC8)<UINT32_C(0x36C)
        ||camera_pc-UINT32_C(0x8005D7F8)<=UINT32_C(0x3C)
        ||camera_pc==UINT32_C(0x8001F550) || camera_pc-UINT32_C(0x8001F568)<=4u
        ||camera_pc==UINT32_C(0x8005F5F4) || camera_pc-UINT32_C(0x8005F614)<=4u))return 1;
    // Companion joins and departures, plus the shared edge test and CameraProbeFit.
    if(gdl_companion_camera&&(camera_pc-UINT32_C(0x8005E2F4)<=UINT32_C(0x2C)
                              ||camera_pc==UINT32_C(0x8005E688)||camera_pc-UINT32_C(0x8005E694)<=4u
                              ||camera_pc==UINT32_C(0x8005692C)||camera_pc==UINT32_C(0x80056A40)))return 1;
    // Companion sight: the view answers of EnemyFrameUpdate, and EnemyIsOnScreen's for items and generators in EnemyUpdateAll.
    if(gdl_companion_sight&&(camera_pc==UINT32_C(0x800288D0)||camera_pc==UINT32_C(0x800288E8)
                             ||camera_pc==UINT32_C(0x8003EBBC)||camera_pc==UINT32_C(0x8003F1B8)))return 1;
    // A first-person player hears AudioPan from the eye, with or without split screen.
    if((gdl_companion_sight>>4)&&camera_pc-UINT32_C(0x80045AC4)<=UINT32_C(0x74))return 1;
    return gdl_splitscreen&&(camera_pc==UINT32_C(0x800551C8)
                     ||camera_pc==UINT32_C(0x80033D14)
                     ||camera_pc-UINT32_C(0x800A48F0)<=UINT32_C(0x44)
                     ||camera_pc-UINT32_C(0x8003D6D4)<=UINT32_C(0x70)
                     ||camera_pc-UINT32_C(0x8003F87C)<=UINT32_C(0x14)
                     // ambient sound posts: their 40-unit camera distance test at 0x8003F4E4
                     ||camera_pc-UINT32_C(0x8003F4D8)<=UINT32_C(0xC)
                     // sound: world-emitter distance (0x80040370) and AudioPan 0x80045AC4..its `jr ra`
                     ||camera_pc-UINT32_C(0x80040368)<=UINT32_C(0x8)
                     ||camera_pc-UINT32_C(0x80045AC4)<=UINT32_C(0x74));
}
static inline __attribute__((always_inline)) int gdl_enemy_contact_block(uint32_t first_pc) {
    switch (first_pc & ~UINT32_C(0x20000000)) {
    case UINT32_C(0x800320D0): case UINT32_C(0x80032124): /* CreatureSegmentBlock radius + inside test */
    case UINT32_C(0x80034E2C): case UINT32_C(0x80034F18): /* pa_hit_creatures stop -> tangential slide */
    case UINT32_C(0x80034F50): case UINT32_C(0x80034F60): /* pa_collide critter stop -> core/slide */
        return 1;
    default: return 0;
    }
}
static inline __attribute__((always_inline)) int gdl_block_hooked(uint32_t first_pc) {
    /* PlayerSegmentBlock radius sums for movement contact (runtime.cpp). */
    if ((first_pc & ~UINT32_C(0x20000000)) == UINT32_C(0x800323B8) ||
        (first_pc & ~UINT32_C(0x20000000)) == UINT32_C(0x800324BC)) return 1;
    /* Forgiving enemy/critter movement hitboxes and tangential sliding (runtime/enemy_contact.h). */
    if (gdl_enemy_contact_block(first_pc) && gdl_enemy_contact) return 1;
    // Accepted-instruction enhancement hooks: input decode (once per frame)
    // and PlayerActionAnimate entry.
    if(first_pc==UINT32_C(0x80019A74)||first_pc==UINT32_C(0x8006F820)||
       (first_pc&~UINT32_C(0x20000000))==UINT32_C(0x800312DC) || // directional turbo
       (first_pc&~UINT32_C(0x20000000))==UINT32_C(0x800352E0) || // PlayerTargetFront result
       (first_pc&~UINT32_C(0x20000000))==UINT32_C(0x800340CC) || // standing attacks fall into the next block
       (first_pc&~UINT32_C(0x20000000))==UINT32_C(0x800340D4))return 1;
    if(gdl_camera_block(first_pc))return 1;
    // Cheats tab: the select screen's two PassportClassLevel return sites run their
    // hooked companion only while "Unlock all characters" is on (runtime/cheats.h).
    // Also the Turbo tests at 0x8008418C / 0x8008425C (Turbo toggles the twin): every block starting
    // in 0x80084170..0x8008427F holds one of the four hooked instructions.
    if(gdl_cheat_unlock_characters&&((first_pc&~UINT32_C(0x20000000))-UINT32_C(0x80084170))<UINT32_C(0x110))return 1;
    // Code characters (runtime/code_characters.h): choice through the companion character store, and PlayerLoad 0x8001D6E4 up to its
    // model load `lw a3, 0xD0(s2)` at 0x8001D7E0.
    if(gdl_code_characters&&(((first_pc&~UINT32_C(0x20000000))-UINT32_C(0x80084170))<UINT32_C(0x140)
                             ||((first_pc&~UINT32_C(0x20000000))-UINT32_C(0x8001D6E4))<UINT32_C(0x100)
                             // HudPanelSet 0x80021FE0 case 1/2 BTMBK_%s lookup (code_characters.h kHudBtmbkSprintf)
                             ||((first_pc&~UINT32_C(0x20000000))-UINT32_C(0x80022524))<UINT32_C(0x58)))return 1;
    // Select panel's character name (both cursor-picked and passport-entered code characters):
    // CsPlayerStatsShow 0x80082FE4 .. its return 0x80083340 and DrawStringText 0x8004C710 .. TextDraw 0x8004C834.
    if(((first_pc&~UINT32_C(0x20000000))-UINT32_C(0x80082FE4))<UINT32_C(0x360)
       ||((first_pc&~UINT32_C(0x20000000))-UINT32_C(0x8004C710))<UINT32_C(0x128))return 1;
    // Console play (runtime/console_play.h): PlayerUpdate's entry while a save is asked for or running,
    // and the two in-game credit return sites while health costs gold.
    if((first_pc&~UINT32_C(0x20000000))==UINT32_C(0x80020280)&&gdl_console_save_armed)return 1;
    // Offline Bestiary. PlayerUpdate, PlayerUnload and the passport class reads.
    if(gdl_bestiary_active) {
        const uint32_t pc=first_pc&~UINT32_C(0x20000000);
        if(pc==UINT32_C(0x80020280)||pc==UINT32_C(0x8001E5D8)||
           pc==UINT32_C(0x8008C1A4)||pc==UINT32_C(0x8008D538)||pc==UINT32_C(0x80027220)||
           pc==UINT32_C(0x8008C2B4)||pc==UINT32_C(0x8008C2C0)||pc==UINT32_C(0x8008C754)||
           (pc-UINT32_C(0x8008C71C))<=UINT32_C(0x1C)||
           (pc-UINT32_C(0x800640EC))<=UINT32_C(0x5D8) ||
           (pc-UINT32_C(0x8006684C))<=UINT32_C(0x7C))return 1;
    }
    if((first_pc==UINT32_C(0x8001841C)||first_pc==UINT32_C(0x8002115C))&&gdl_console_gold_health)return 1;
    // On-screen notifications off: HelpMessageDraw's text test 0x8008A98C (block 0x8008A988) and HelpMessageShow's
    // pause store 0x8008B570 (its own block), with a little margin for the blocks around them.
    if(gdl_console_hide_notifications&&(((first_pc&~UINT32_C(0x20000000))-UINT32_C(0x8008A984))<=UINT32_C(0x8)
                                        ||((first_pc&~UINT32_C(0x20000000))-UINT32_C(0x8008B568))<=UINT32_C(0x8)))return 1;
    /* Named heroes (runtime/profile_play.h): entry fill, names, time limits. */
    {
        const int profile_block = gdl_profile_block(first_pc);
        if (profile_block == 1 && gdl_profile_hooks) return 1;
        if (profile_block == 2 && gdl_profile_no_timers) return 1;
    }
    return 0;
}
/* Older translations call enter2 directly. They need the same instruction
 * hooks as enter3 even when the entire block fits in a quiet interval. */
static inline __attribute__((always_inline)) int gdl_block_enter2(recomp_context *ctx, const uint8_t *rdram,
        uint32_t first_pc, uint32_t first_raw, uint32_t count, uint32_t prefix,
        uint32_t last_cost, uint32_t last_pc, uint32_t last_raw) {
    if (gdl_block_hooked(first_pc)) return 0;
    return gdl_block_enter_checked_state(ctx, rdram, first_pc, first_raw, count, prefix, last_cost, last_pc, last_raw);
}
static inline __attribute__((always_inline)) int gdl_block_enter3(recomp_context *ctx, const uint8_t *rdram,
        uint32_t first_pc, uint32_t first_raw, uint32_t count, uint32_t prefix,
        uint32_t last_cost, uint32_t last_pc, uint32_t last_raw) {
    if (gdl_block_hooked(first_pc)) return 0;
    gdl_quiet_state *const q = ctx->quiet;
    const uint64_t pending = ctx->pending_cycles, total = pending + prefix;
    uint32_t live, state;
    __builtin_memcpy(&live, rdram + (first_pc & UINT32_C(0x7FFFFF)), 4);
    __builtin_memcpy(&state, &ctx->in_delay_slot, 4);
    if (__builtin_expect(!q->armed, 0)) goto rare;
    if (__builtin_expect(total > q->quiet, 0)) goto rare;
    if (__builtin_expect(live != first_raw, 0)) goto rare;
    if (__builtin_expect((state & UINT32_C(0x00ffff00)) != 0, 0)) goto rare;
    if (__builtin_expect(pending == 0, 0)) goto rare;
    if (__builtin_expect(((uint32_t)ctx->cp0[12] & 0x18u) != 0, 0)) goto rare;
    ctx->cycles += total; q->quiet -= total; q->deferred += total;
    ctx->pending_cycles = last_cost; ctx->instructions += count;
    ctx->pc = last_pc; ctx->previous_pc = last_pc; ctx->previous_instruction = last_raw;
    ctx->previous_was_branch = 0; ctx->in_delay_slot = 0; ctx->r0 = 0;
    q->fast_instructions += count; ++q->fast_blocks;
    return 1;
rare:
    return gdl_block_enter_rare(ctx, rdram, first_pc, first_raw, count, prefix, last_cost, last_pc, last_raw);
}
/* Continuation after a cold access (translator output that emits it).
 * gdl_cold_load/store with back != 0 gave back the prepayment of every
 * instruction after the access and left exactly the per-instruction hook
 * state at the access (it is pending, previous_was_branch clear). The rest of
 * the block, `count` instructions starting at first_pc, is then an ordinary
 * block whose first instruction is about to be hooked: the hooked companion
 * would run it from first_pc with one hook per instruction, and admitting it
 * here applies the same decision and the same effects as gdl_block_enter2
 * (no refusal statistics: a refusal continues in the companion exactly as
 * before). `words` are the translated words of the whole remainder; all of
 * them must still be in RAM, since the access may have run device code that
 * wrote guest memory. `block_pc` is the leader whose admission ran, for the
 * hooked-instruction test. */
static __attribute__((noinline)) int gdl_block_resume_admit(recomp_context *ctx, const uint8_t *rdram,
        const uint32_t *words, uint32_t first_pc, uint32_t count, uint32_t prefix,
        uint32_t last_cost, uint32_t last_pc, uint32_t last_raw) {
    gdl_quiet_state *const q = ctx->quiet;
    const uint64_t pending = ctx->pending_cycles, total = pending + prefix;
    const uint32_t status = (uint32_t)ctx->cp0[12];
    const int delay = ctx->previous_was_branch && first_pc + ctx->pc_bias == ctx->previous_pc + 4u;
    if (!q->armed || total > q->quiet || delay || ctx->llbit || (status & 0x18u) ||
        (!pending && (status & 7u) == 1u && ((uint32_t)ctx->cp0[13] & status & 0xff00u)))
        return 0;
    /* All `count` words equal: the differences are gathered without an early
     * exit, so the compiler compares several words per step. Nothing is
     * written before the answer, and every word read lies in the block. */
    const uint8_t *src = rdram + (first_pc & UINT32_C(0x7FFFFF));
    uint32_t changed = 0;
#if defined(__clang__)
#pragma clang loop vectorize_width(4) interleave_count(1)   /* remainders are short: four words per step from four up */
#endif
    for (uint32_t k = 0; k < count; ++k) {
        uint32_t live;
        __builtin_memcpy(&live, src + (size_t)k * 4u, 4);
        changed |= live ^ words[k];
    }
    if (changed) return 0;
    ctx->cycles += total; q->quiet -= total; q->deferred += total;
    ctx->pending_cycles = last_cost; ctx->instructions += count;
    ctx->pc = last_pc; ctx->previous_pc = last_pc; ctx->previous_instruction = last_raw;
    ctx->previous_was_branch = 0; ctx->in_delay_slot = 0; ctx->r0 = 0;
    q->fast_instructions += count; ++q->fast_blocks;
    return 1;
}
static inline __attribute__((always_inline)) int gdl_block_resume(recomp_context *ctx, const uint8_t *rdram,
        uint32_t block_pc, const uint32_t *words, uint32_t first_pc, uint32_t count, uint32_t prefix,
        uint32_t last_cost, uint32_t last_pc, uint32_t last_raw) {
    if (gdl_block_hooked(block_pc)) return 0;
    return gdl_block_resume_admit(ctx, rdram, words, first_pc, count, prefix, last_cost, last_pc, last_raw);
}
/* A branch-likely inside a fast block was not taken. The block prepaid for the
 * taken path (branch, then its delay slot as the pending last instruction).
 * Give the delay slot back: this leaves exactly the state the per-instruction
 * hook has after accepting the branch itself, which is then pending. */
static inline __attribute__((always_inline)) void gdl_likely_skip(recomp_context *ctx, uint32_t pc, uint32_t raw) {
    gdl_quiet_state *const q = ctx->quiet;
    const uint32_t cost = GDL_INSTRUCTION_COST(raw);
    ctx->cycles -= cost; q->quiet += cost; q->deferred -= cost;
    ctx->instructions -= 1; q->fast_instructions -= 1;
    ctx->pending_cycles = cost;
    ctx->pc = pc; ctx->previous_pc = pc; ctx->previous_instruction = raw;
    ctx->previous_was_branch = 1;
}
/* Give back the part of a block prepayment that belongs to the instructions
 * after `pc` (the same undo as the cold memory path), so that a synchronous
 * guest exception raised at `pc` sees the per-instruction hook state. */
static inline __attribute__((always_inline)) void gdl_fast_refund(recomp_context *ctx, uint32_t pc, uint32_t raw,
        uint32_t refund, uint32_t back) {
    gdl_quiet_state *const q = ctx->quiet;
    if (!back) return;
    ctx->cycles -= refund; q->quiet += refund; q->deferred -= refund;
    ctx->instructions -= back; q->fast_instructions -= back;
    ctx->pending_cycles = GDL_INSTRUCTION_COST(raw);
    ctx->pc = pc; ctx->previous_pc = pc; ctx->previous_instruction = raw;
    ctx->previous_was_branch = 0; ctx->in_delay_slot = 0;
}

/* Direct transfers between translated functions without returning to
 * gdl_dispatch. Between two chunks the dispatcher retires the pending
 * instruction, refreshes the interrupt lines and lets the next hook sample
 * interrupts. Inside a proved quiet interval (armed) with the Cause interrupt
 * bits already equal to the live lines and no enabled interrupt pending, all
 * of that is a no-op, and entering the target with the instruction still
 * pending is the same accounting the hooks perform inside one chunk. In every
 * other case the transfer returns to the dispatcher exactly as before. */
static inline __attribute__((always_inline)) int gdl_chain_ok(const recomp_context *ctx) {
    const uint32_t status = (uint32_t)ctx->cp0[12], cause = (uint32_t)ctx->cp0[13];
    const uint32_t lines = (((uint32_t)gdl_hardware_irq_lines() & 63u) << 10) | (ctx->timer_irq ? 0x8000u : 0u);
    return ctx->quiet->armed && ctx->pending_cycles && (cause & 0xfc00u) == lines &&
           !((status & 7u) == 1u && (cause & status & 0xff00u));
}
/* MTC0 Status inside a fast block. The runtime's write publishes the clocks
 * and ends the quiet interval so that the next hook samples interrupts. When
 * the write only changes IE/IM, the Cause interrupt bits equal the live lines
 * and no interrupt becomes deliverable, that next hook does nothing, so the
 * register can simply be stored. Anything else takes the runtime's path. */
static inline __attribute__((always_inline)) int gdl_fast_status_ok(const recomp_context *ctx, uint32_t value) {
    const uint32_t status = (uint32_t)ctx->cp0[12], cause = (uint32_t)ctx->cp0[13];
    const uint32_t lines = (((uint32_t)gdl_hardware_irq_lines() & 63u) << 10) | (ctx->timer_irq ? 0x8000u : 0u);
    return !((value ^ status) & ~UINT32_C(0xff01)) && (cause & 0xfc00u) == lines &&
           !((value & 7u) == 1u && (cause & value & 0xff00u));
}
#define GDL_CHAIN(fn) do { if (__builtin_expect(gdl_chain_ok(ctx), 1)) { __attribute__((musttail)) return fn(rdram, ctx); } return; } while (0)
/* Computed transfers (jr/jalr): a direct-mapped cache of pc -> function. The
 * mapping is a constant of the build, so entries never go stale. A target
 * the table cannot resolve, an unaligned target or a KSEG0/KSEG1 alias change
 * goes back to the dispatcher. */
typedef struct { uint32_t pc; recomp_func_t *function; } gdl_chain_entry;
#define GDL_CHAIN_SLOTS 4096u
GDL_SELECTANY gdl_chain_entry gdl_chain_cache[GDL_CHAIN_SLOTS];
#ifdef __cplusplus
extern "C" {
#endif
recomp_func_t *gdl_chain_lookup(gdl_chain_entry *slot, uint32_t pc);
#ifdef __cplusplus
}
#endif
static inline __attribute__((always_inline)) recomp_func_t *gdl_chain_target(const recomp_context *ctx, uint32_t pc) {
    gdl_chain_entry *const slot = &gdl_chain_cache[(pc >> 2) & (GDL_CHAIN_SLOTS - 1u)];
    const uint32_t bias = (pc >= UINT32_C(0xa0000000) && pc < UINT32_C(0xc0000000)) ? UINT32_C(0x20000000) : 0u;
    if (__builtin_expect((pc & 3u) || bias != ctx->pc_bias || !gdl_chain_ok(ctx), 0)) return 0;
    if (__builtin_expect(slot->pc == pc && slot->function != 0, 1)) return slot->function;
    return gdl_chain_lookup(slot, pc);
}
#define GDL_CHAIN_DYNAMIC(target) do { recomp_func_t *const gdl_next = gdl_chain_target(ctx, (target)); \
    if (__builtin_expect(gdl_next != 0, 1)) { __attribute__((musttail)) return gdl_next(rdram, ctx); } return; } while (0)

/* ---- Threaded output (third generation) -------------------------------------
 * Every fast block is its own function `blk_<address>`; blocks, the per-chunk
 * entry switch `<chunk>_enter` and the hooked companion move to each other by
 * guaranteed tail calls. They use a calling convention in which the callee
 * preserves nothing, so a block has no register saves in its prologue (the
 * runtime's ordinary functions still preserve the registers that hold rdram
 * and ctx across cold calls). The ordinary `<chunk>` function that the
 * dispatcher calls saves everything once and calls `<chunk>_enter`.
 * Accounting is unchanged: a transfer inside a chunk is unconditional (it was
 * a goto), a transfer to another chunk needs gdl_chain_ok. */
#if defined(__clang__) && defined(__x86_64__) && defined(__has_attribute)
#if __has_attribute(preserve_none)
#define GDL_BLOCK_CC __attribute__((preserve_none))
#endif
#endif
#ifndef GDL_BLOCK_CC
#define GDL_BLOCK_CC
#endif
typedef GDL_BLOCK_CC void gdl_block_fn(uint8_t *, recomp_context *);
#define GDL_BLOCK_FUNC GDL_BLOCK_CC __attribute__((noinline))
#define GDL_BLOCK_SLOW GDL_BLOCK_CC __attribute__((noinline))
#define GDL_BLOCK_GO(name) do { extern GDL_BLOCK_CC void name(uint8_t *, recomp_context *); \
    __attribute__((musttail)) return name(rdram, ctx); } while (0)
#define GDL_CHAIN_BLOCK(name) do { if (__builtin_expect(gdl_chain_ok(ctx), 1)) GDL_BLOCK_GO(name); return; } while (0)
/* pc -> block for computed transfers: each chunk registers its leader table
 * at start-up; a direct-mapped cache in front. Unknown, unaligned or
 * alias-changing targets go back to the dispatcher. */
typedef struct { uint32_t pc; gdl_block_fn *function; } gdl_block_entry;
GDL_SELECTANY gdl_block_entry gdl_block_cache[GDL_CHAIN_SLOTS];
#ifdef __cplusplus
extern "C" {
#endif
void gdl_register_blocks(const gdl_block_entry *table, size_t count);
gdl_block_fn *gdl_block_lookup(gdl_block_entry *slot, uint32_t pc);
#ifdef __cplusplus
}
#endif
static inline __attribute__((always_inline)) gdl_block_fn *gdl_block_target(const recomp_context *ctx, uint32_t pc) {
    gdl_block_entry *const slot = &gdl_block_cache[(pc >> 2) & (GDL_CHAIN_SLOTS - 1u)];
    const uint32_t bias = (pc >= UINT32_C(0xa0000000) && pc < UINT32_C(0xc0000000)) ? UINT32_C(0x20000000) : 0u;
    if (__builtin_expect((pc & 3u) || bias != ctx->pc_bias || !gdl_chain_ok(ctx), 0)) return 0;
    if (__builtin_expect(slot->pc == pc && slot->function != 0, 1)) return slot->function;
    return gdl_block_lookup(slot, pc);
}
#define GDL_CHAIN_DYNAMIC_BLOCK(target) do { gdl_block_fn *const gdl_next = gdl_block_target(ctx, (target)); \
    if (__builtin_expect(gdl_next != 0, 1)) { __attribute__((musttail)) return gdl_next(rdram, ctx); } return; } while (0)

/* Block-level floating point (see recomp_fast_begin.h). Host MXCSR flag bits
 * IE,ZE,OE,UE,PE (0x3d) <-> guest V,Z,O,U,I (bit 4..0). */
#define GDL_FP_GUEST(h) ((((uint32_t)(h) & 0x01u) << 4) | (((uint32_t)(h) & 0x04u) << 1) | (((uint32_t)(h) & 0x08u) >> 1) | \
                         (((uint32_t)(h) & 0x10u) >> 3) | (((uint32_t)(h) & 0x20u) >> 5))
#define GDL_FP_HOST(g) ((((uint32_t)(g) & 0x10u) >> 4) | (((uint32_t)(g) & 0x08u) >> 1) | (((uint32_t)(g) & 0x04u) << 1) | \
                        (((uint32_t)(g) & 0x02u) << 3) | (((uint32_t)(g) & 0x01u) << 5))
/* Exact "was this single operation inexact" predicates that do not depend on
 * the host Inexact flag. They are only evaluated when the operation raised no
 * Invalid, DivideByZero, Overflow or Underflow (those were clear before and
 * are still clear), so the result is either exact, or correctly rounded
 * without overflow or underflow; helper arithmetic then cannot raise anything
 * except Inexact, which is already set. Verified against the host flag by
 * the GDL_FAST_FP_SELFTEST program at the end of runtime/fast_support.cpp.
 *   MUL  the product of two single values is exact in double.
 *   DIV  quotient*divisor is exact in double; exact division reproduces the dividend.
 *   ADD  r is exact iff r-a == b and r-b == a: a rounding error is a nonzero
 *        multiple of the smaller operand's ulp, which the wider (or equal)
 *        subtraction can never round back to that operand.
 *   INT  an integer converts exactly iff it has at most `p` significant bits. */
#define GDL_FIN_S(x) ((GDL_FBITS(x) & UINT64_C(0x7f800000)) != UINT64_C(0x7f800000))
#define GDL_FIN_D(x) ((GDL_FBITS(x) & UINT64_C(0x7ff0000000000000)) != UINT64_C(0x7ff0000000000000))
#define GDL_INEX_MUL_S(a, b, r) (GDL_FIN_S(r) && ((double)(a) * (double)(b) != (double)(r)))
#define GDL_INEX_DIV_S(a, b, r) (GDL_FIN_S(r) && GDL_FIN_S(b) && ((double)(r) * (double)(b) != (double)(a)))
#define GDL_INEX_ADD_S(a, b, r) (GDL_FIN_S(r) && !(((double)(r) - (double)(a) == (double)(b)) && ((double)(r) - (double)(b) == (double)(a))))
#define GDL_INEX_ADD_D(a, b, r) (GDL_FIN_D(r) && !(((r) - (a) == (b)) && ((r) - (b) == (a))))
#define GDL_INEX_NARROW(a, r) (GDL_FIN_S(r) && ((double)(r) != (a)))
#define GDL_INEX_MADD_S(a, b, c, s) __extension__ ({ const float gdl_tp = (a) * (b), gdl_tc = (c), gdl_ts = (s); \
    GDL_INEX_MUL_S((a), (b), gdl_tp) || GDL_INEX_ADD_S(gdl_tp, gdl_tc, gdl_ts); })
#define GDL_INT_MAG(x) ((int64_t)(x) < 0 ? UINT64_C(0) - (uint64_t)(int64_t)(x) : (uint64_t)(int64_t)(x))
#define GDL_INEX_INT(mag, p) __extension__ ({ const uint64_t gdl_tm = (mag); \
    (gdl_tm >> (p)) != 0 && (gdl_tm & ((UINT64_C(1) << (64 - __builtin_clzll(gdl_tm) - (p))) - 1)) != 0; })
#ifdef __cplusplus
extern "C" {
#endif
/* The unpublished run of fast FP operations ended with instruction `raw`
 * (operand bit patterns a,b,c). Publish its exact Cause and the run's sticky
 * flags before a cold memory access leaves the block. */
void gdl_fp_republish(recomp_context *ctx, uint32_t raw, uint64_t a, uint64_t b, uint64_t c);
/* An enabled guest FP exception inside a fast block; the caller has already
 * restored the per-instruction CPU state. Neither returns. */
/* True when gdl_fp_end would raise an enabled exception for the host flags
 * as they are now (same capture as the runtime: SSE and x87 status). */
int gdl_fp_end_will_trap(const recomp_context *ctx);
GDL_NORETURN void gdl_fp_fast_trap(recomp_context *ctx, uint32_t pc);
GDL_NORETURN void gdl_fp_lazy_trap(recomp_context *ctx, uint32_t pc, uint32_t previous_mxcsr,
                                   uint32_t raw, uint64_t a, uint64_t b, uint64_t c);
/* Last operation of a run when its flags cannot be told apart inline:
 * `before` are the host flags present before it ran. Publishes Cause/Flags
 * exactly (re-executing the operation with clean host flags when needed) or
 * raises the enabled exception after restoring the hook state. */
void gdl_fp_final_slow(recomp_context *ctx, uint32_t pc, uint32_t raw, uint32_t refund, uint32_t back,
                       uint32_t before, uint64_t a, uint64_t b, uint64_t c);
/* Same, and stores the result (`bits`, `size` bytes) to `destination` when no
 * exception is raised, so the caller keeps nothing live across the call. */
void gdl_fp_final_store(recomp_context *ctx, uint32_t pc, uint32_t raw, uint32_t refund, uint32_t back,
                        uint32_t before, uint64_t a, uint64_t b, uint64_t c,
                        void *destination, uint64_t bits, unsigned size);
/* Diagnostic translation only (GDL_FAST_FP_VERIFY): re-execute and compare. */
void gdl_fp_verify(recomp_context *ctx, uint32_t pc, uint32_t raw, uint64_t a, uint64_t b, uint64_t c, int inexact);
#ifdef __cplusplus
}
#endif
#endif
#define GDL_FPR_S(c,n) (*gdl_fpr_s((c),(n)))
#define GDL_PC(c,base) ((uint32_t)(base)+(c)->pc_bias)
#define GDL_FPR_D(c,n) (*gdl_fpr_d((c),(n)))
#define GDL_FPR_U32(c,n) (*gdl_fpr_u32((c),(n)))
#define GDL_FPR_U64(c,n) (*gdl_fpr_u64((c),(n)))
#define CHECK_FR(c,n) gdl_check_fr((c),(n))
#define SIGNED(v) ((int64_t)(v))
#define S32(v) ((int32_t)(v))
#define U32(v) ((uint32_t)(v))
#define S64(v) ((int64_t)(v))
#define U64(v) ((uint64_t)(v))
#define ADD32(a,b) ((gpr)(int64_t)(int32_t)((uint32_t)(a)+(uint32_t)(b)))
#define SUB32(a,b) ((gpr)(int64_t)(int32_t)((uint32_t)(a)-(uint32_t)(b)))
#define GDL_EA(a,b) ((uint32_t)((gpr)(a)+(gpr)(b)))
#define MEM_W(a,b) ((int32_t)gdl_load32(ctx,rdram,GDL_EA((a),(b))))
#define MEM_WU(a,b) gdl_load32(ctx,rdram,GDL_EA((a),(b)))
#define MEM_H(a,b) ((int16_t)gdl_load16(ctx,rdram,GDL_EA((a),(b))))
#define MEM_B(a,b) ((int8_t)gdl_load8(ctx,rdram,GDL_EA((a),(b))))
#define MEM_HU(a,b) gdl_load16(ctx,rdram,GDL_EA((a),(b)))
#define MEM_BU(a,b) gdl_load8(ctx,rdram,GDL_EA((a),(b)))
#define SD(v,a,b) gdl_store64(ctx,rdram,GDL_EA((a),(b)),(v))
#define LD(a,b) gdl_load64(ctx,rdram,GDL_EA((a),(b)))
#define LOOKUP_FUNC(v) get_function((int32_t)(v))
#define LO16(x) ((x)&0xffff)
#define HI16(x) (((x)>>16)+(((x)>>15)&1))
#define RELOC_HI16(i,o) HI16(section_addresses[i]+(o))
#define RELOC_LO16(i,o) LO16(section_addresses[i]+(o))

#if defined(__SIZEOF_INT128__)
static inline void DMULT(int64_t a,int64_t b,int64_t *lo,int64_t *hi) {
    __int128 v=(__int128)a*(__int128)b; *lo=(int64_t)v; *hi=(int64_t)(v>>64);
}
static inline void DMULTU(uint64_t a,uint64_t b,uint64_t *lo,uint64_t *hi) {
    unsigned __int128 v=(unsigned __int128)a*b; *lo=(uint64_t)v; *hi=(uint64_t)(v>>64);
}
#else
#include <intrin.h>
static inline void DMULT(int64_t a,int64_t b,int64_t *lo,int64_t *hi) { *lo=_mul128(a,b,hi); }
static inline void DMULTU(uint64_t a,uint64_t b,uint64_t *lo,uint64_t *hi) { *lo=_umul128(a,b,hi); }
#endif
static inline void DDIV(int64_t a,int64_t b,int64_t *q,int64_t *r) {
    if(!b) { *q=a<0?1:-1; *r=a; }
    else if(a==INT64_MIN && b==-1) { *q=a; *r=0; }
    else { *q=a/b; *r=a%b; }
}
static inline void DDIVU(uint64_t a,uint64_t b,uint64_t *q,uint64_t *r) {
    if(!b) { *q=UINT64_MAX; *r=a; } else { *q=a/b; *r=a%b; }
}

/* MIPS little-endian unaligned merge instructions, with no width-sized shifts. */
static inline gpr gdl_do_lwl(recomp_context *c,uint8_t *m,gpr initial,gpr off,gpr reg) {
    uint32_t a=GDL_EA(off,reg), shift=(3-(a&3))*8;
    uint32_t v=gdl_load32(c,m,a&~3u), keep=shift?((1u<<shift)-1u):0;
    return (gpr)(int64_t)(int32_t)(((uint32_t)initial&keep)|(v<<shift));
}
static inline gpr gdl_do_lwr(recomp_context *c,uint8_t *m,gpr initial,gpr off,gpr reg) {
    uint32_t a=GDL_EA(off,reg), shift=(a&3)*8;
    uint32_t v=gdl_load32(c,m,a&~3u), keep=shift?(UINT32_MAX<<(32-shift)):0;
    return (gpr)(int64_t)(int32_t)(((uint32_t)initial&keep)|(v>>shift));
}
static inline void gdl_do_swl(recomp_context *c,uint8_t *m,gpr off,gpr reg,gpr val) {
    uint32_t a=GDL_EA(off,reg), n=a&3;
    for(uint32_t i=0;i<=n;i++) gdl_store8(c,m,(a&~3u)+i,val>>((3-n+i)*8));
}
static inline void gdl_do_swr(recomp_context *c,uint8_t *m,gpr off,gpr reg,gpr val) {
    uint32_t a=GDL_EA(off,reg), n=a&3;
    for(uint32_t i=n;i<4;i++) gdl_store8(c,m,(a&~3u)+i,val>>((i-n)*8));
}
static inline gpr gdl_do_ldl(recomp_context *c,uint8_t *m,gpr initial,gpr off,gpr reg) {
    uint32_t a=GDL_EA(off,reg), shift=(7-(a&7))*8;
    uint64_t v=gdl_load64(c,m,a&~7u), keep=shift?((UINT64_C(1)<<shift)-1):0;
    return (initial&keep)|(v<<shift);
}
static inline gpr gdl_do_ldr(recomp_context *c,uint8_t *m,gpr initial,gpr off,gpr reg) {
    uint32_t a=GDL_EA(off,reg), shift=(a&7)*8;
    uint64_t v=gdl_load64(c,m,a&~7u), keep=shift?(UINT64_MAX<<(64-shift)):0;
    return (initial&keep)|(v>>shift);
}
static inline void gdl_do_sdl(recomp_context *c,uint8_t *m,gpr off,gpr reg,gpr val) {
    uint32_t a=GDL_EA(off,reg), n=a&7;
    for(uint32_t i=0;i<=n;i++) gdl_store8(c,m,(a&~7u)+i,val>>((7-n+i)*8));
}
static inline void gdl_do_sdr(recomp_context *c,uint8_t *m,gpr off,gpr reg,gpr val) {
    uint32_t a=GDL_EA(off,reg), n=a&7;
    for(uint32_t i=n;i<8;i++) gdl_store8(c,m,(a&~7u)+i,val>>((i-n)*8));
}
#define do_lwl(m,v,o,r) gdl_do_lwl(ctx,m,v,o,r)
#define do_lwr(m,v,o,r) gdl_do_lwr(ctx,m,v,o,r)
#define do_swl(m,o,r,v) gdl_do_swl(ctx,m,o,r,v)
#define do_swr(m,o,r,v) gdl_do_swr(ctx,m,o,r,v)
#define do_ldl(m,v,o,r) gdl_do_ldl(ctx,m,v,o,r)
#define do_ldr(m,v,o,r) gdl_do_ldr(ctx,m,v,o,r)
#define do_sdl(m,o,r,v) gdl_do_sdl(ctx,m,o,r,v)
#define do_sdr(m,o,r,v) gdl_do_sdr(ctx,m,o,r,v)
#define load_doubleword(m,r,o) gdl_load64(ctx,m,GDL_EA(r,o))

/* Inline guest RAM accesses for translator output that defines GDL_INLINE_RAM
 * (hooked companions and per-instruction code; fast blocks have their own
 * GDL_FAST_* path). The test is a subset of the runtime's direct path
 * (direct_ram_address + store_fixed in runtime.cpp): KSEG0/KSEG1, aligned,
 * physical address below 8 MiB, kernel mode or EXL/ERL, ctx->ram_direct (no
 * trace open, so no translated-code-write event is owed, and RAM >= 8 MiB)
 * and, for stores, no LL bit (the runtime clears it on a store to the LL
 * line). Everything else calls the runtime, which decides exactly as before.
 * The memory helpers above (do_swl etc.) keep the runtime calls. */
#if defined(GDL_INLINE_RAM) && GDL_INLINE_RAM
static inline __attribute__((always_inline)) int gdl_ram_direct(const recomp_context *c, uint32_t e, uint32_t align) {
    const uint32_t gdl_st = (uint32_t)c->cp0[12];
    return ((e & (UINT32_C(0xDF800000) | align)) == UINT32_C(0x80000000)) & (c->ram_direct != 0) &
           (((gdl_st & 6u) != 0) | ((gdl_st & 0x18u) == 0));
}
#define GDL_RAM_INLINE_LOAD(N, T) \
static inline __attribute__((always_inline)) T gdl_ram_load##N(recomp_context *c, uint8_t *r, uint64_t a) { \
    const uint32_t e = (uint32_t)a; T v; \
    if (__builtin_expect(gdl_ram_direct(c, e, sizeof(T) - 1), 1)) __builtin_memcpy(&v, r + (e & UINT32_C(0x7FFFFF)), sizeof(T)); \
    else v = gdl_load##N(c, r, a); \
    return v; }
#define GDL_RAM_INLINE_STORE(N, T) \
static inline __attribute__((always_inline)) void gdl_ram_store##N(recomp_context *c, uint8_t *r, uint64_t a, uint64_t v) { \
    const uint32_t e = (uint32_t)a; \
    if (__builtin_expect(gdl_ram_direct(c, e, sizeof(T) - 1) & (c->llbit == 0), 1)) { const T x = (T)v; __builtin_memcpy(r + (e & UINT32_C(0x7FFFFF)), &x, sizeof(T)); } \
    else gdl_store##N(c, r, a, v); }
GDL_RAM_INLINE_LOAD(8, uint8_t)
GDL_RAM_INLINE_LOAD(16, uint16_t)
GDL_RAM_INLINE_LOAD(32, uint32_t)
GDL_RAM_INLINE_LOAD(64, uint64_t)
GDL_RAM_INLINE_STORE(8, uint8_t)
GDL_RAM_INLINE_STORE(16, uint16_t)
GDL_RAM_INLINE_STORE(32, uint32_t)
GDL_RAM_INLINE_STORE(64, uint64_t)
#undef GDL_RAM_INLINE_LOAD
#undef GDL_RAM_INLINE_STORE
#define gdl_load8(c,r,a) gdl_ram_load8((c),(r),(a))
#define gdl_load16(c,r,a) gdl_ram_load16((c),(r),(a))
#define gdl_load32(c,r,a) gdl_ram_load32((c),(r),(a))
#define gdl_load64(c,r,a) gdl_ram_load64((c),(r),(a))
#define gdl_store8(c,r,a,v) gdl_ram_store8((c),(r),(a),(v))
#define gdl_store16(c,r,a,v) gdl_ram_store16((c),(r),(a),(v))
#define gdl_store32(c,r,a,v) gdl_ram_store32((c),(r),(a),(v))
#define gdl_store64(c,r,a,v) gdl_ram_store64((c),(r),(a),(v))
#endif

#define MUL_S(a,b) ((a)*(b))
#define MUL_D(a,b) ((a)*(b))
#define DIV_S(a,b) ((a)/(b))
#define DIV_D(a,b) ((a)/(b))
#define CVT_S_W(v) ((float)(int32_t)(v))
#define CVT_D_W(v) ((double)(int32_t)(v))
#define CVT_D_L(v) ((double)(int64_t)(v))
#define CVT_S_L(v) ((float)(int64_t)(v))
#define CVT_D_S(v) ((double)(v))
#define CVT_S_D(v) ((float)(v))
/* Out-of-range conversions return the architectural indefinite value and raise
 * host FE_INVALID for gdl_fp_end; no undefined C float-to-integer conversion. */
static inline int32_t gdl_trunc_w(double v) {
    if(!isfinite(v)||v<(-2147483648.0)||v>=2147483648.0) { feraiseexcept(FE_INVALID); return INT32_MIN; }
    if(trunc(v)!=v) feraiseexcept(FE_INEXACT);
    return (int32_t)v;
}
static inline int64_t gdl_trunc_l(double v) {
    if(!isfinite(v)||v<(-9223372036854775808.0)||v>=9223372036854775808.0) { feraiseexcept(FE_INVALID); return INT64_MIN; }
    if(trunc(v)!=v) feraiseexcept(FE_INEXACT);
    return (int64_t)v;
}
#define TRUNC_W_S(v) gdl_trunc_w(v)
#define TRUNC_W_D(v) gdl_trunc_w(v)
#define TRUNC_L_S(v) gdl_trunc_l(v)
#define TRUNC_L_D(v) gdl_trunc_l(v)
#define CVT_W_S(v) gdl_trunc_w(rint((double)(v)))
#define CVT_W_D(v) gdl_trunc_w(rint(v))
#define CVT_L_S(v) gdl_trunc_l(rint((double)(v)))
#define CVT_L_D(v) gdl_trunc_l(rint(v))
#define DEFAULT_ROUNDING_MODE 0
#define get_cop1_cs() gdl_fcr_read(ctx,31)
#define set_cop1_cs(v) gdl_fcr_write(ctx,31,v)
#define NAN_CHECK(v) ((void)0) /* Valid guest NaNs are handled by FCR exceptions. */
#endif
