/*
 * Out-of-line support for block-mode generated code (see docs/cpu_block_mode_2.md).
 * Written in the common subset of C and C++; it only uses the public
 * interfaces in recomp.h and gdl_runtime.h, not runtime.cpp internals.
 *
 * Everything here is a cold path: the lookup behind the computed-transfer
 * cache, the exact FCSR publication when a fast block is left in the middle
 * of a floating-point run, enabled FP traps, and the diagnostic counters.
 */
#include "recomp.h"
#include "gdl_runtime.h"
#include <stdio.h>
#include <string.h>
#if GDL_FAST_FP_X64
#include <emmintrin.h>
#endif

#if defined(__clang__)
#pragma STDC FENV_ACCESS ON
#pragma STDC FP_CONTRACT OFF
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* ---- Computed transfers ---------------------------------------------------- */

/* Same mapping as Machine::find_function for ordinary translated code. The
 * installed exception vector and anything unknown stay with the dispatcher. */
/* Direct-mapped memo in front of the binary searches below. The translated
 * tables never change after start-up, and only successful lookups (never the
 * installed exception vector, which is rejected first) are stored, so a hit
 * returns exactly what the search would. Polymorphic call sites miss their
 * own slot constantly; this keeps them off the ~15-step search. */
#define GDL_LOOKUP_MEMO_BITS 13
#define GDL_LOOKUP_MEMO_INDEX(pc) ((((pc) >> 2) ^ ((pc) >> 15)) & ((1u << GDL_LOOKUP_MEMO_BITS) - 1u))
static struct { uint32_t pc; recomp_func_t *function; } gdl_chain_memo[1u << GDL_LOOKUP_MEMO_BITS];
recomp_func_t *gdl_chain_lookup(gdl_chain_entry *slot, uint32_t pc) {
    static int sorted = -1;
    uint32_t address = pc;
    size_t low = 0, high = gdl_function_count;
    ++gdl_fast_stat.chain_lookups;
    {
        const unsigned memo = GDL_LOOKUP_MEMO_INDEX(pc);
        if (gdl_chain_memo[memo].pc == pc && gdl_chain_memo[memo].function) {
            slot->pc = pc;
            slot->function = gdl_chain_memo[memo].function;
            return slot->function;
        }
    }
    if (sorted < 0) {
        size_t i;
        sorted = 1;
        for (i = 1; i < gdl_function_count; ++i)
            if (gdl_functions[i].start < gdl_functions[i - 1].start + gdl_functions[i - 1].size) sorted = 0;
    }
    if (!sorted) return 0;
    if (address >= UINT32_C(0xa0000000) && address < UINT32_C(0xc0000000)) address -= UINT32_C(0x20000000);
    if (address - UINT32_C(0x80000180) < 8u) return 0;
    while (low < high) {
        const size_t middle = low + (high - low) / 2;
        if (gdl_functions[middle].start <= address) low = middle + 1; else high = middle;
    }
    if (!low || address - gdl_functions[low - 1].start >= gdl_functions[low - 1].size) return 0;
    slot->pc = pc;
    slot->function = gdl_functions[low - 1].function;
    gdl_chain_memo[GDL_LOOKUP_MEMO_INDEX(pc)].pc = pc;
    gdl_chain_memo[GDL_LOOKUP_MEMO_INDEX(pc)].function = slot->function;
    return slot->function;
}

/* Threaded output: every chunk registers its sorted leader table from a
 * constructor; the first lookup merges them into one sorted array. */
static const gdl_block_entry **gdl_block_tables;
static size_t *gdl_block_table_sizes;
static size_t gdl_block_table_count, gdl_block_table_room, gdl_block_total;
static gdl_block_entry *gdl_block_sorted;
void gdl_register_blocks(const gdl_block_entry *table, size_t count) {
    if (gdl_block_table_count == gdl_block_table_room) {
        const size_t room = gdl_block_table_room ? gdl_block_table_room * 2 : 4096;
        const gdl_block_entry **tables = (const gdl_block_entry **)realloc((void *)gdl_block_tables, room * sizeof(*tables));
        size_t *sizes = (size_t *)realloc(gdl_block_table_sizes, room * sizeof(*sizes));
        if (!tables || !sizes) abort();
        gdl_block_tables = tables; gdl_block_table_sizes = sizes; gdl_block_table_room = room;
    }
    gdl_block_tables[gdl_block_table_count] = table;
    gdl_block_table_sizes[gdl_block_table_count++] = count;
    gdl_block_total += count;
}
static int gdl_block_compare(const void *a, const void *b) {
    const uint32_t x = ((const gdl_block_entry *)a)->pc, y = ((const gdl_block_entry *)b)->pc;
    return x < y ? -1 : x > y;
}
static struct { uint32_t pc; gdl_block_fn *function; } gdl_block_memo[1u << GDL_LOOKUP_MEMO_BITS];
gdl_block_fn *gdl_block_lookup(gdl_block_entry *slot, uint32_t pc) {
    uint32_t address = pc;
    size_t low = 0, high = gdl_block_total;
    ++gdl_fast_stat.chain_lookups;
    {
        const unsigned memo = GDL_LOOKUP_MEMO_INDEX(pc);
        if (gdl_block_memo[memo].pc == pc && gdl_block_memo[memo].function) {
            slot->pc = pc;
            slot->function = gdl_block_memo[memo].function;
            return slot->function;
        }
    }
    if (!gdl_block_sorted) {
        size_t t, at = 0;
        if (!gdl_block_total) return 0;
        gdl_block_sorted = (gdl_block_entry *)malloc(gdl_block_total * sizeof(gdl_block_entry));
        if (!gdl_block_sorted) abort();
        for (t = 0; t < gdl_block_table_count; ++t) {
            memcpy(gdl_block_sorted + at, gdl_block_tables[t], gdl_block_table_sizes[t] * sizeof(gdl_block_entry));
            at += gdl_block_table_sizes[t];
        }
        qsort(gdl_block_sorted, gdl_block_total, sizeof(gdl_block_entry), gdl_block_compare);
    }
    if (address >= UINT32_C(0xa0000000) && address < UINT32_C(0xc0000000)) address -= UINT32_C(0x20000000);
    if (address - UINT32_C(0x80000180) < 8u) return 0; /* installed exception vector */
    while (low < high) {
        const size_t middle = low + (high - low) / 2;
        if (gdl_block_sorted[middle].pc < address) low = middle + 1; else high = middle;
    }
    if (low == gdl_block_total || gdl_block_sorted[low].pc != address) return 0;
    slot->pc = pc;
    slot->function = gdl_block_sorted[low].function;
    gdl_block_memo[GDL_LOOKUP_MEMO_INDEX(pc)].pc = pc;
    gdl_block_memo[GDL_LOOKUP_MEMO_INDEX(pc)].function = slot->function;
    return slot->function;
}

/* ---- Floating point --------------------------------------------------------- */
#if GDL_FAST_FP_X64

/* Execute once more the operation the generated code remembered (instruction
 * word and operand bit patterns), purely for its host exception flags. The
 * expressions are the ones the translator emits for the same instruction. */
static void gdl_fp_recompute(uint32_t raw, uint64_t a, uint64_t b, uint64_t c) {
    const unsigned op = raw >> 26, rs = (raw >> 21) & 31, fn = raw & 63;
    volatile float fa, fb, fc, fr;
    volatile double da, db, dc, dr;
    const uint32_t a32 = (uint32_t)a, b32 = (uint32_t)b, c32 = (uint32_t)c;
    float f; double d;
    memcpy(&f, &a32, 4); fa = f; memcpy(&f, &b32, 4); fb = f; memcpy(&f, &c32, 4); fc = f;
    memcpy(&d, &a, 8); da = d; memcpy(&d, &b, 8); db = d; memcpy(&d, &c, 8); dc = d;
    if (op == 0x13) {
        if (fn < 0x20 || (fn & 7) > 1) return;
        if (fn & 1) { volatile double product = da * db; dr = (fn & 8) ? product - dc : product + dc; }
        else { volatile float product = fa * fb; fr = (fn & 8) ? product - fc : product + fc; }
        return;
    }
    if (op != 0x11) return;
    switch (fn) {
        case 0: if (rs == 17) dr = da + db; else fr = fa + fb; break;
        case 1: if (rs == 17) dr = da - db; else fr = fa - fb; break;
        case 2: if (rs == 17) dr = da * db; else fr = fa * fb; break;
        case 3: if (rs == 17) dr = da / db; else fr = fa / fb; break;
        case 0x15: if (rs == 17) dr = 1.0 / da; else fr = 1.0f / fa; break;
        case 0x0d: {
            volatile int32_t w;
            if (rs == 17) { const double x = da; w = _mm_cvttsd_si32(_mm_set_sd(x)); }
            else { const float x = fa; w = _mm_cvttss_si32(_mm_set_ss(x)); }
            (void)w; break;
        }
        case 0x20:
            if (rs == 17) fr = (float)da;
            else if (rs == 20) { volatile int32_t w = (int32_t)a32; fr = (float)w; }
            else if (rs == 21) { volatile int64_t l = (int64_t)a; fr = (float)l; }
            break;
        case 0x21:
            if (rs == 16) dr = (double)fa;
            else if (rs == 20) { volatile int32_t w = (int32_t)a32; dr = (double)w; }
            else if (rs == 21) { volatile int64_t l = (int64_t)a; dr = (double)l; }
            break;
        default: break; /* NEG, ABS: no flags. */
    }
    (void)fr; (void)dr;
}

void gdl_fp_republish(recomp_context *ctx, uint32_t raw, uint64_t a, uint64_t b, uint64_t c) {
    const uint32_t before = _mm_getcsr(), accumulated = before & 0x3du;
    uint32_t after, own;
    ++gdl_fast_stat.fp_republish;
    if (accumulated) _mm_setcsr(before & ~0x3du);
    gdl_fp_recompute(raw, a, b, c);
    after = _mm_getcsr(); own = after & 0x3du;
    ctx->fcr31 = (ctx->fcr31 & ~(UINT32_C(0x3f) << 12)) | (GDL_FP_GUEST(own) << 12) |
                 (GDL_FP_GUEST(accumulated | own) << 2);
    /* Everything set before is now published; leave it set (see GDL_FP_OPEN). */
    if (accumulated) _mm_setcsr(before);
}

void gdl_fp_final_slow(recomp_context *ctx, uint32_t pc, uint32_t raw, uint32_t refund, uint32_t back,
                       uint32_t before, uint64_t a, uint64_t b, uint64_t c) {
    const uint32_t now = _mm_getcsr();
    uint32_t own, fcsr, guest;
    ++gdl_fast_stat.fp_final_slow;
    if (!(before & 0x3du)) own = now & 0x3du; /* Nothing was set: every flag is this operation's. */
    else {
        _mm_setcsr(now & ~0x3du);
        gdl_fp_recompute(raw, a, b, c);
        own = _mm_getcsr() & 0x3du;
    }
    fcsr = (ctx->fcr31 & ~(UINT32_C(0x3f) << 12)) | (GDL_FP_GUEST(before) << 2);
    guest = GDL_FP_GUEST(own);
    if (guest & (fcsr >> 7) & 31u) {
        /* The host flags are exactly `own` here, as gdl_fp_end expects. */
        ctx->fcr31 = fcsr;
        gdl_fast_refund(ctx, pc, raw, refund, back);
        gdl_fp_fast_trap(ctx, pc);
    }
    ctx->fcr31 = fcsr | (guest << 12) | (guest << 2);
    if ((before & 0x3du)) _mm_setcsr(now);
}

void gdl_fp_final_store(recomp_context *ctx, uint32_t pc, uint32_t raw, uint32_t refund, uint32_t back,
                        uint32_t before, uint64_t a, uint64_t b, uint64_t c,
                        void *destination, uint64_t bits, unsigned size) {
    gdl_fp_final_slow(ctx, pc, raw, refund, back, before, a, b, c); /* Does not return on a trap. */
    memcpy(destination, &bits, size);
}

void gdl_fp_verify(recomp_context *ctx, uint32_t pc, uint32_t raw, uint64_t a, uint64_t b, uint64_t c, int inexact) {
    const uint32_t now = _mm_getcsr();
    uint32_t own;
    _mm_setcsr(now & ~0x3du);
    gdl_fp_recompute(raw, a, b, c);
    own = _mm_getcsr() & 0x3du;
    _mm_setcsr(now);
    ++gdl_fast_stat.site[16];
    if (own != (inexact ? 0x20u : 0u)) gdl_fail(ctx, "fast FP inexact predicate mismatch", pc, raw);
}

/* The host SSE flags hold exactly the trapping operation's flags. The
 * reference path clears stale x87 flags before every operation; do the same
 * before its capture so that only this operation's flags reach Cause. */
GDL_NORETURN void gdl_fp_fast_trap(recomp_context *ctx, uint32_t pc) {
    uint16_t x87;
    ++gdl_fast_stat.fp_traps;
    __asm__ __volatile__("fnstsw %0" : "=a"(x87) : : "memory");
    if (x87 & 0x80ffu) {
        const uint32_t mxcsr = _mm_getcsr();
        feclearexcept(FE_ALL_EXCEPT);
        _mm_setcsr(mxcsr);
    }
    gdl_fp_end(ctx, pc);
    gdl_fail(ctx, "fast FP trap was not raised", pc, ctx->fcr31);
}

int gdl_fp_end_will_trap(const recomp_context *ctx) {
    uint16_t x87;
    __asm__ __volatile__("fnstsw %0" : "=a"(x87) : : "memory");
    return (GDL_FP_GUEST(_mm_getcsr() | x87) & (ctx->fcr31 >> 7) & 31u) != 0;
}

GDL_NORETURN void gdl_fp_lazy_trap(recomp_context *ctx, uint32_t pc, uint32_t previous_mxcsr,
                                   uint32_t raw, uint64_t a, uint64_t b, uint64_t c) {
    /* Earlier operations of the run completed: their flags become sticky. */
    ctx->fcr31 |= GDL_FP_GUEST(previous_mxcsr & 0x3du) << 2;
    _mm_setcsr(_mm_getcsr() & ~0x3du);
    gdl_fp_recompute(raw, a, b, c);
    gdl_fp_fast_trap(ctx, pc);
}

#else

void gdl_fp_republish(recomp_context *ctx, uint32_t raw, uint64_t a, uint64_t b, uint64_t c) {
    (void)ctx; (void)raw; (void)a; (void)b; (void)c;
}
void gdl_fp_final_slow(recomp_context *ctx, uint32_t pc, uint32_t raw, uint32_t refund, uint32_t back,
                       uint32_t before, uint64_t a, uint64_t b, uint64_t c) {
    (void)ctx; (void)pc; (void)raw; (void)refund; (void)back; (void)before; (void)a; (void)b; (void)c;
}
void gdl_fp_final_store(recomp_context *ctx, uint32_t pc, uint32_t raw, uint32_t refund, uint32_t back,
                        uint32_t before, uint64_t a, uint64_t b, uint64_t c,
                        void *destination, uint64_t bits, unsigned size) {
    (void)ctx; (void)pc; (void)raw; (void)refund; (void)back; (void)before; (void)a; (void)b; (void)c;
    memcpy(destination, &bits, size);
}
void gdl_fp_verify(recomp_context *ctx, uint32_t pc, uint32_t raw, uint64_t a, uint64_t b, uint64_t c, int inexact) {
    (void)ctx; (void)pc; (void)raw; (void)a; (void)b; (void)c; (void)inexact;
}
int gdl_fp_end_will_trap(const recomp_context *ctx) {
    const int flags = fetestexcept(FE_ALL_EXCEPT);
    const unsigned bits = ((flags & FE_INEXACT) ? 1u : 0u) | ((flags & FE_UNDERFLOW) ? 2u : 0u) |
                          ((flags & FE_OVERFLOW) ? 4u : 0u) | ((flags & FE_DIVBYZERO) ? 8u : 0u) |
                          ((flags & FE_INVALID) ? 16u : 0u);
    return (bits & (ctx->fcr31 >> 7) & 31u) != 0;
}
GDL_NORETURN void gdl_fp_fast_trap(recomp_context *ctx, uint32_t pc) {
    gdl_fail(ctx, "fast FP trap on a host without the fast FP path", pc, 0);
}
GDL_NORETURN void gdl_fp_lazy_trap(recomp_context *ctx, uint32_t pc, uint32_t previous_mxcsr,
                                   uint32_t raw, uint64_t a, uint64_t b, uint64_t c) {
    (void)previous_mxcsr; (void)raw; (void)a; (void)b; (void)c;
    gdl_fail(ctx, "fast FP trap on a host without the fast FP path", pc, 0);
}

#endif

/* ---- Configured PC events ---------------------------------------------------
 * Generated code calls gdl_pc_event at every address listed in
 * vegas_event_pcs of the recompiler configuration, after the instruction has
 * been accepted by its hook and before its effect. The handler may read all
 * guest state and RAM and must not change guest-visible state; the event
 * costs no guest time. With no handler registered nothing happens. */
/* Registration is additive: up to GDL_PC_EVENT_HANDLERS handler/user pairs,
 * called in registration order for every event. Registering a pair that is
 * already present does nothing; a null handler removes all of them. */
#define GDL_PC_EVENT_HANDLERS 8
static struct { void (*handler)(recomp_context *, uint8_t *, uint32_t, void *); void *user; } gdl_pc_event_handlers[GDL_PC_EVENT_HANDLERS];
static unsigned gdl_pc_event_handler_count;
void gdl_set_pc_event_handler(void (*handler)(recomp_context *, uint8_t *, uint32_t, void *), void *user) {
    unsigned i;
    if (!handler) { gdl_pc_event_handler_count = 0; return; }
    for (i = 0; i < gdl_pc_event_handler_count; ++i)
        if (gdl_pc_event_handlers[i].handler == handler && gdl_pc_event_handlers[i].user == user) return;
    if (gdl_pc_event_handler_count == GDL_PC_EVENT_HANDLERS) {
        fprintf(stderr, "gdl_set_pc_event_handler: more than %d handlers\n", GDL_PC_EVENT_HANDLERS);
        abort();
    }
    gdl_pc_event_handlers[gdl_pc_event_handler_count].handler = handler;
    gdl_pc_event_handlers[gdl_pc_event_handler_count].user = user;
    ++gdl_pc_event_handler_count;
}
void gdl_pc_event(recomp_context *ctx, uint8_t *rdram, uint32_t pc) {
    unsigned i;
    for (i = 0; i < gdl_pc_event_handler_count; ++i)
        gdl_pc_event_handlers[i].handler(ctx, rdram, pc, gdl_pc_event_handlers[i].user);
}

/* GDL_PC_EVENT_STATS=1: a counting handler, registered first; other handlers
 * can be added next to it. Per address: executions and the context pc seen; per ordered
 * pair of consecutive events: how often and the instruction distance. */
#define GDL_EVENT_STAT_PCS 16
static struct { uint32_t pc, context_pc, epc_low, epc_high, sp_low, sp_high, ra_low, ra_high, status_or, status_and;
                uint64_t count, in_exception; } gdl_event_stat[GDL_EVENT_STAT_PCS];
static struct { uint64_t count, shortest, longest; } gdl_event_pair[GDL_EVENT_STAT_PCS][GDL_EVENT_STAT_PCS];
static int gdl_event_previous = -1;
static uint64_t gdl_event_previous_instructions;
static void gdl_pc_event_count(recomp_context *ctx, uint8_t *rdram, uint32_t pc, void *user) {
    int i;
    (void)rdram; (void)user;
    for (i = 0; i < GDL_EVENT_STAT_PCS; ++i) {
        if (!gdl_event_stat[i].count) { gdl_event_stat[i].pc = pc; gdl_event_stat[i].context_pc = ctx->pc; }
        if (gdl_event_stat[i].pc == pc) break;
    }
    if (i == GDL_EVENT_STAT_PCS) return;
    ++gdl_event_stat[i].count;
    if (gdl_event_stat[i].context_pc != ctx->pc) gdl_event_stat[i].context_pc = 0;
    {
        /* Which stack and caller the event runs on, and every Status value seen. */
        const uint32_t sp = (uint32_t)ctx->r29, ra = (uint32_t)ctx->r31, status = (uint32_t)ctx->cp0[12];
        const int first = gdl_event_stat[i].count == 1;
        if (first || sp < gdl_event_stat[i].sp_low) gdl_event_stat[i].sp_low = sp;
        if (first || sp > gdl_event_stat[i].sp_high) gdl_event_stat[i].sp_high = sp;
        if (first || ra < gdl_event_stat[i].ra_low) gdl_event_stat[i].ra_low = ra;
        if (first || ra > gdl_event_stat[i].ra_high) gdl_event_stat[i].ra_high = ra;
        gdl_event_stat[i].status_or |= status;
        gdl_event_stat[i].status_and = first ? status : gdl_event_stat[i].status_and & status;
    }
    if ((uint32_t)ctx->cp0[12] & 2u) {
        /* Status.EXL: inside an exception handler. EPC is the interrupted pc. */
        const uint32_t epc = (uint32_t)ctx->cp0[14];
        if (!gdl_event_stat[i].in_exception++ || epc < gdl_event_stat[i].epc_low) gdl_event_stat[i].epc_low = epc;
        if (epc > gdl_event_stat[i].epc_high) gdl_event_stat[i].epc_high = epc;
    }
    if (gdl_event_previous >= 0) {
        const uint64_t distance = ctx->instructions - gdl_event_previous_instructions;
        if (!gdl_event_pair[gdl_event_previous][i].count++ || distance < gdl_event_pair[gdl_event_previous][i].shortest)
            gdl_event_pair[gdl_event_previous][i].shortest = distance;
        if (distance > gdl_event_pair[gdl_event_previous][i].longest) gdl_event_pair[gdl_event_previous][i].longest = distance;
    }
    gdl_event_previous = i;
    gdl_event_previous_instructions = ctx->instructions;
}
static void gdl_pc_event_stats_print(void) {
    int i, j;
    for (i = 0; i < GDL_EVENT_STAT_PCS && gdl_event_stat[i].count; ++i)
        fprintf(stderr, "PC EVENT %08x: count=%llu ctx->pc=%08x in_exception=%llu EPC=%08x..%08x"
                        " sp=%08x..%08x ra=%08x..%08x Status or=%08x and=%08x\n", gdl_event_stat[i].pc,
                (unsigned long long)gdl_event_stat[i].count, gdl_event_stat[i].context_pc,
                (unsigned long long)gdl_event_stat[i].in_exception, gdl_event_stat[i].epc_low, gdl_event_stat[i].epc_high,
                gdl_event_stat[i].sp_low, gdl_event_stat[i].sp_high, gdl_event_stat[i].ra_low, gdl_event_stat[i].ra_high,
                gdl_event_stat[i].status_or, gdl_event_stat[i].status_and);
    for (i = 0; i < GDL_EVENT_STAT_PCS; ++i)
        for (j = 0; j < GDL_EVENT_STAT_PCS; ++j)
            if (gdl_event_pair[i][j].count)
                fprintf(stderr, "PC EVENT %08x -> %08x: count=%llu instructions between: min=%llu max=%llu\n",
                        gdl_event_stat[i].pc, gdl_event_stat[j].pc, (unsigned long long)gdl_event_pair[i][j].count,
                        (unsigned long long)gdl_event_pair[i][j].shortest, (unsigned long long)gdl_event_pair[i][j].longest);
}

/* ---- Diagnostics (GDL_FAST_STATS=1) ---------------------------------------- */

#define GDL_SITE_REGISTRY 512
static struct { uint32_t pc; const uint64_t *counter; } gdl_site_registry[GDL_SITE_REGISTRY];
static unsigned gdl_site_registered;
void gdl_site_register(uint32_t pc, const uint64_t *counter) {
    if (gdl_site_registered < GDL_SITE_REGISTRY) {
        gdl_site_registry[gdl_site_registered].pc = pc;
        gdl_site_registry[gdl_site_registered].counter = counter;
        ++gdl_site_registered;
    }
}

static void gdl_fast_stats_print(void) {
    static const char *const reason[7] = {"not_armed", "credit", "code_changed", "delay_slot_entry",
                                          "llbit", "not_kernel", "irq_pending"};
    const gdl_fast_stats *const s = &gdl_fast_stat;
    unsigned i;
    fprintf(stderr, "FAST refusals by reason:");
    for (i = 0; i < 7; ++i) fprintf(stderr, " %s=%llu", reason[i], (unsigned long long)s->refusal[i]);
    fprintf(stderr, "\nFAST fp_republish=%llu fp_final_slow=%llu fp_traps=%llu chain_lookups=%llu\n",
            (unsigned long long)s->fp_republish, (unsigned long long)s->fp_final_slow,
            (unsigned long long)s->fp_traps, (unsigned long long)s->chain_lookups);
    fprintf(stderr, "FAST sites:");
    for (i = 0; i < 32; ++i) fprintf(stderr, " %u=%llu", i, (unsigned long long)s->site[i]);
    fprintf(stderr, "\n");
    if (gdl_site_registered) {
        unsigned shown;
        fprintf(stderr, "FAST slow-only instructions by address (%u executed sites):", gdl_site_registered);
        for (shown = 0; shown < 16; ++shown) {
            unsigned best = GDL_SITE_REGISTRY;
            for (i = 0; i < gdl_site_registered; ++i)
                if (gdl_site_registry[i].counter &&
                    (best == GDL_SITE_REGISTRY || *gdl_site_registry[i].counter > *gdl_site_registry[best].counter)) best = i;
            if (best == GDL_SITE_REGISTRY) break;
            fprintf(stderr, " %08x=%llu", gdl_site_registry[best].pc, (unsigned long long)*gdl_site_registry[best].counter);
            gdl_site_registry[best].counter = 0;
        }
        fprintf(stderr, "\n");
    }
}

__attribute__((constructor)) static void gdl_fast_stats_register(void) {
    if (getenv("GDL_FAST_STATS")) atexit(gdl_fast_stats_print);
    if (getenv("GDL_PC_EVENT_STATS")) {
        gdl_set_pc_event_handler(gdl_pc_event_count, 0);
        atexit(gdl_pc_event_stats_print);
    }
}

/* ---- Self-test of the exact-inexact predicates ------------------------------
 * clang -O2 -ffp-contract=off -frounding-math -DGDL_FAST_FP_SELFTEST -I runtime
 *       -x c runtime/fast_support.cpp -o fast_fp_selftest.exe
 * Compares every GDL_INEX_* predicate with the host Inexact flag over random
 * and structured operands, and checks that evaluating a predicate with only
 * Inexact set raises no other host flag. Prints the mismatch count. */
#if defined(GDL_FAST_FP_SELFTEST) && GDL_FAST_FP_X64
#define GDL_FBITS(x) __extension__ ({ uint64_t gdl_fbits = 0; __builtin_memcpy(&gdl_fbits, &(x), sizeof(x)); gdl_fbits; })
const gdl_function_entry gdl_functions[1] = {{0, 0, 0, 0}};
const size_t gdl_function_count = 0;
uint8_t gdl_hardware_irq_lines(void) { return 0; }
void gdl_fp_end(recomp_context *c, uint32_t pc) { (void)c; (void)pc; }
void gdl_fail(recomp_context *c, const char *reason, uint32_t pc, uint32_t address) {
    (void)c; printf("gdl_fail %s %08x %08x\n", reason, pc, address); exit(3);
}
static uint64_t st_state = UINT64_C(0x9E3779B97F4A7C15);
static uint64_t st_next(void) {
    st_state ^= st_state << 13; st_state ^= st_state >> 7; st_state ^= st_state << 17; return st_state;
}
/* Single-precision operands: uniform bit patterns, values with close
 * exponents (cancellation, exact sums), small integers, subnormals, powers of
 * two and their neighbours, short and long significands. */
static float st_float(void) {
    const uint64_t r = st_next(); uint32_t bits; float f;
    switch ((unsigned)(r >> 60)) {
        case 0: case 1: case 2: case 3: bits = (uint32_t)r; break;
        case 4: case 5: case 6: bits = ((uint32_t)r & 0x807fffffu) | ((120u + (uint32_t)((r >> 32) % 16u)) << 23); break;
        case 7: case 8: f = (float)(int32_t)((uint32_t)(r >> 8) % 2001u) - 1000.0f; __builtin_memcpy(&bits, &f, 4); break;
        case 9: bits = (uint32_t)r & 0x807fffffu; break;
        case 10: bits = ((uint32_t)r & 0x80000000u) | ((uint32_t)((r >> 32) % 255u) << 23); break;
        case 11: bits = (((uint32_t)r & 0x80000000u) | ((uint32_t)((r >> 32) % 255u) << 23)) + (uint32_t)((r >> 40) % 3u) - 1u; break;
        case 12: bits = ((uint32_t)r & 0x8000ffffu) | ((100u + (uint32_t)((r >> 32) % 60u)) << 23); break;
        case 13: bits = ((uint32_t)r & 0x807f0000u) | ((100u + (uint32_t)((r >> 32) % 60u)) << 23); break;
        default: bits = ((uint32_t)r & 0x807fffffu) | ((uint32_t)((r >> 32) % 254u + 1u) << 23); break;
    }
    __builtin_memcpy(&f, &bits, 4); return f;
}
static double st_double(void) {
    const uint64_t r = st_next(); uint64_t bits; double d;
    switch ((unsigned)(r >> 60)) {
        case 0: case 1: case 2: bits = st_next(); break;
        case 3: case 4: case 5: case 6: bits = (st_next() & UINT64_C(0x800fffffffffffff)) | ((uint64_t)(1000u + (unsigned)(r % 60u)) << 52); break;
        case 7: case 8: d = (double)(int64_t)(st_next() % 2000001u) - 1000000.0; __builtin_memcpy(&bits, &d, 8); break;
        case 9: bits = st_next() & UINT64_C(0x800fffffffffffff); break;
        case 10: bits = (st_next() & UINT64_C(0x8000000000000000)) | ((uint64_t)(r % 2047u) << 52); break;
        case 11: bits = (st_next() & UINT64_C(0x80000000ffffffff)) | ((uint64_t)(1000u + (unsigned)(r % 40u)) << 52); break;
        default: d = (double)st_float(); __builtin_memcpy(&bits, &d, 8); break;
    }
    __builtin_memcpy(&d, &bits, 8); return d;
}
static unsigned long long st_checked, st_wrong, st_polluted, st_inexact;
static void st_judge(const char *name, uint32_t flags, int predicate, uint32_t after) {
    ++st_checked;
    if (flags & 0x20u) ++st_inexact;
    if ((after & 0x3du) != 0x20u) { if (st_polluted++ < 5) printf("%s: helper raised %02x\n", name, after & 0x3du); }
    if (!!predicate != !!(flags & 0x20u)) { if (st_wrong++ < 5) printf("%s: predicate %d, host flags %02x\n", name, predicate, flags); }
}
#define ST_RUN(NAME, T, SETUP, EXPR, PRED) do { SETUP; \
    const uint32_t base = _mm_getcsr() & ~0x3du; _mm_setcsr(base); \
    const volatile T vr = (EXPR); const T gdl_xr = vr; \
    const uint32_t flags = _mm_getcsr() & 0x3du; \
    if (!(flags & 0x1du)) { _mm_setcsr(base | 0x20u); const int predicate = (PRED); \
        st_judge(NAME, flags, predicate, _mm_getcsr()); } } while (0)
int main(void) {
    unsigned long long i;
    const unsigned long long rounds = 20000000ull;
    for (i = 0; i < rounds; ++i) {
        ST_RUN("add.s", float, const float gdl_xa = st_float(); const float gdl_xb = st_float(), gdl_xa + gdl_xb, GDL_INEX_ADD_S(gdl_xa, gdl_xb, gdl_xr));
        ST_RUN("sub.s", float, const float gdl_xa = st_float(); const float gdl_xb = st_float(), gdl_xa - gdl_xb, GDL_INEX_ADD_S(gdl_xa, -gdl_xb, gdl_xr));
        ST_RUN("mul.s", float, const float gdl_xa = st_float(); const float gdl_xb = st_float(), gdl_xa * gdl_xb, GDL_INEX_MUL_S(gdl_xa, gdl_xb, gdl_xr));
        ST_RUN("div.s", float, const float gdl_xa = st_float(); const float gdl_xb = st_float(), gdl_xa / gdl_xb, GDL_INEX_DIV_S(gdl_xa, gdl_xb, gdl_xr));
        ST_RUN("recip.s", float, const float gdl_xa = st_float(), 1.0f / gdl_xa, GDL_INEX_DIV_S(1.0f, gdl_xa, gdl_xr));
        ST_RUN("madd.s", float, const float gdl_xa = st_float(); const float gdl_xb = st_float(); const float gdl_xc = st_float(),
               (gdl_xa * gdl_xb) + gdl_xc, GDL_INEX_MADD_S(gdl_xa, gdl_xb, gdl_xc, gdl_xr));
        ST_RUN("msub.s", float, const float gdl_xa = st_float(); const float gdl_xb = st_float(); const float gdl_xc = st_float(),
               (gdl_xa * gdl_xb) - gdl_xc, GDL_INEX_MADD_S(gdl_xa, gdl_xb, -gdl_xc, gdl_xr));
        ST_RUN("nmadd.s", float, const float gdl_xa = st_float(); const float gdl_xb = st_float(); const float gdl_xc = st_float(),
               -((gdl_xa * gdl_xb) + gdl_xc), GDL_INEX_MADD_S(gdl_xa, gdl_xb, gdl_xc, -gdl_xr));
        ST_RUN("nmsub.s", float, const float gdl_xa = st_float(); const float gdl_xb = st_float(); const float gdl_xc = st_float(),
               -((gdl_xa * gdl_xb) - gdl_xc), GDL_INEX_MADD_S(gdl_xa, gdl_xb, -gdl_xc, -gdl_xr));
        ST_RUN("add.d", double, const double gdl_xa = st_double(); const double gdl_xb = st_double(), gdl_xa + gdl_xb, GDL_INEX_ADD_D(gdl_xa, gdl_xb, gdl_xr));
        ST_RUN("sub.d", double, const double gdl_xa = st_double(); const double gdl_xb = st_double(), gdl_xa - gdl_xb, GDL_INEX_ADD_D(gdl_xa, -gdl_xb, gdl_xr));
        ST_RUN("cvt.s.d", float, const double gdl_xa = st_double(), CVT_S_D(gdl_xa), GDL_INEX_NARROW(gdl_xa, gdl_xr));
        ST_RUN("cvt.d.s", double, const float gdl_xa = st_float(), CVT_D_S(gdl_xa), 0);
        ST_RUN("cvt.s.w", float, const uint32_t gdl_xa = (uint32_t)st_next() >> (st_next() % 32u), CVT_S_W(gdl_xa), GDL_INEX_INT(GDL_INT_MAG((int32_t)gdl_xa), 24));
        ST_RUN("cvt.s.w-", float, const uint32_t gdl_xa = 0u - ((uint32_t)st_next() >> (st_next() % 32u)), CVT_S_W(gdl_xa), GDL_INEX_INT(GDL_INT_MAG((int32_t)gdl_xa), 24));
        ST_RUN("cvt.d.w", double, const uint32_t gdl_xa = (uint32_t)st_next(), CVT_D_W(gdl_xa), 0);
        ST_RUN("cvt.s.l", float, const uint64_t gdl_xa = st_next() >> (st_next() % 64u), CVT_S_L(gdl_xa), GDL_INEX_INT(GDL_INT_MAG((int64_t)gdl_xa), 24));
        ST_RUN("cvt.s.l-", float, const uint64_t gdl_xa = UINT64_C(0) - (st_next() >> (st_next() % 64u)), CVT_S_L(gdl_xa), GDL_INEX_INT(GDL_INT_MAG((int64_t)gdl_xa), 24));
        ST_RUN("cvt.d.l", double, const uint64_t gdl_xa = st_next() >> (st_next() % 64u), CVT_D_L(gdl_xa), GDL_INEX_INT(GDL_INT_MAG((int64_t)gdl_xa), 53));
        ST_RUN("cvt.d.l-", double, const uint64_t gdl_xa = UINT64_C(0) - (st_next() >> (st_next() % 64u)), CVT_D_L(gdl_xa), GDL_INEX_INT(GDL_INT_MAG((int64_t)gdl_xa), 53));
    }
    {   /* TRUNC.W: one host conversion against the helper of the per-operation
         * form, comparing the result and the guest flag bits (SSE and x87). */
        unsigned long long checked = 0, wrong = 0;
        for (i = 0; i < rounds; ++i) {
            const int wide = (int)(i & 1);
            const float fv = st_float(); const double dv = wide ? ((i & 2) ? st_double() : (double)fv * 3.0) : (double)fv;
            uint16_t x87; uint32_t flags_new, flags_old, m; int32_t r_new, r_old;
            feclearexcept(FE_ALL_EXCEPT); m = _mm_getcsr() & ~0x3du; _mm_setcsr(m);
            { volatile int32_t w = wide ? _mm_cvttsd_si32(_mm_set_sd(dv)) : _mm_cvttss_si32(_mm_set_ss(fv)); r_new = w; }
            flags_new = GDL_FP_GUEST(_mm_getcsr());
            feclearexcept(FE_ALL_EXCEPT); _mm_setcsr(m);
            { volatile int32_t w = wide ? TRUNC_W_D(dv) : TRUNC_W_S(fv); r_old = w; }
            __asm__ __volatile__("fnstsw %0" : "=a"(x87) : : "memory");
            flags_old = GDL_FP_GUEST(_mm_getcsr() | x87);
            ++checked;
            if (r_new != r_old || flags_new != flags_old) {
                if (wrong++ < 5) printf("trunc.w %s %a: new %d/%02x old %d/%02x\n", wide ? "d" : "s", dv, r_new, flags_new, r_old, flags_old);
            } else if (!(flags_new & 0x1eu)) {
                /* The inexact predicate used for the last operation of a run. */
                const int predicate = wide ? ((double)r_new != dv) : ((double)r_new != (double)fv);
                if (predicate != (int)(flags_new & 1u)) { if (wrong++ < 5) printf("trunc.w predicate %a\n", dv); }
            }
        }
        feclearexcept(FE_ALL_EXCEPT);
        printf("trunc.w: checked=%llu wrong=%llu\n", checked, wrong);
        st_wrong += wrong;
    }
    {   /* Boundary integers. */
        static const uint64_t edge[] = {0, 1, UINT64_C(0x7fffffff), UINT64_C(0x80000000), UINT64_C(0xffffffff),
            UINT64_C(0x1000000), UINT64_C(0x1000001), UINT64_C(0x1fffffe), UINT64_C(0x1ffffff),
            UINT64_C(0x8000000000000000), UINT64_C(0x7fffffffffffffff), UINT64_C(0x20000000000000),
            UINT64_C(0x20000000000001), UINT64_C(0xffffffffffffffff), UINT64_C(0x8000000000000001)};
        unsigned k;
        for (k = 0; k < sizeof(edge) / sizeof(edge[0]); ++k) {
            ST_RUN("edge cvt.s.w", float, const uint32_t gdl_xa = (uint32_t)edge[k], CVT_S_W(gdl_xa), GDL_INEX_INT(GDL_INT_MAG((int32_t)gdl_xa), 24));
            ST_RUN("edge cvt.s.l", float, const uint64_t gdl_xa = edge[k], CVT_S_L(gdl_xa), GDL_INEX_INT(GDL_INT_MAG((int64_t)gdl_xa), 24));
            ST_RUN("edge cvt.d.l", double, const uint64_t gdl_xa = edge[k], CVT_D_L(gdl_xa), GDL_INEX_INT(GDL_INT_MAG((int64_t)gdl_xa), 53));
        }
    }
    printf("fast FP predicate self-test: checked=%llu inexact=%llu wrong=%llu helper_flag_pollution=%llu\n",
           st_checked, st_inexact, st_wrong, st_polluted);
    return st_wrong || st_polluted ? 1 : 0;
}
#endif

#ifdef __cplusplus
}
#endif
