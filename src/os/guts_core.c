#include "guts_core.h"
#include "gdl_guest.h"
#ifdef GDL_NATIVE_SAVE_KERNEL
#include "native_save_kernel.h"
#endif

enum {
    GPR_AT = 1, GPR_V0 = 2, GPR_A0 = 4, GPR_A1 = 5, GPR_A2 = 6,
    GPR_T0 = 8, GPR_T1 = 9, GPR_T2 = 10, GPR_T3 = 11, GPR_T4 = 12, GPR_T5 = 13,
    GPR_T6 = 14, GPR_T7 = 15, GPR_T8 = 24, GPR_T9 = 25
};

typedef struct cache_geometry {
    uint32_t icache_size, dcache_size, icache_line, dcache_line;
    uint32_t scache_size, scache_line;
} cache_geometry;

static uint64_t sx32(uint32_t value) { return (uint64_t)(int64_t)(int32_t)value; }
static void publish_geometry(const cache_geometry *g) {
    gdl_guest_gpr_out_set(GPR_T2, sx32(g->icache_size));
    gdl_guest_gpr_out_set(GPR_T3, sx32(g->dcache_size));
    gdl_guest_gpr_out_set(GPR_T4, sx32(g->icache_line));
    gdl_guest_gpr_out_set(GPR_T5, sx32(g->dcache_line));
    gdl_guest_gpr_out_set(GPR_T6, sx32(g->scache_size));
    gdl_guest_gpr_out_set(GPR_T7, sx32(g->scache_line));
}
static cache_geometry read_geometry(void) {
    const uint32_t config = gdl_guest_cp0_read32(16u);
    cache_geometry g;
    gdl_guest_gpr_out_set(GPR_AT, sx32(0x80000000u));
    gdl_guest_gpr_out_set(GPR_T0, sx32(config));
    gdl_guest_gpr_out_set(GPR_T1, (config & 0x80000000u) ? sx32(0x80000000u) : (uint64_t)(config & 8u));
    g.icache_size = 0x1000u << ((config & 0x0E00u) >> 9);
    g.dcache_size = 0x1000u << ((config & 0x01C0u) >> 6);
    g.icache_line = (config & 0x20u) ? 0x20u : 0x10u;
    g.dcache_line = (config & 0x10u) ? 0x20u : 0x10u;
    g.scache_size = 0u;
    g.scache_line = 0u;
    if (!(config & 0x80000000u) && (config & 8u)) {
        g.scache_size = 0x40000u;
        g.scache_line = 0x20u;
    }
    publish_geometry(&g);
    return g;
}
static uint64_t return_to_caller(void) {
    const uint64_t ra = gdl_guest_gpr_read64(31u);
    gdl_guest_gpr_out_set(GPR_V0, ra);
    return ra;
}
static void publish_wrapper_gprs(uint32_t final_a0, uint32_t final_a1, uint32_t final_a2,
                                 uint32_t final_at, int saved_range_args,
                                 uint32_t original_a0, uint32_t original_a1) {
    gdl_guest_gpr_out_set(GPR_AT, final_at);
    gdl_guest_gpr_out_set(GPR_A0, sx32(final_a0));
    gdl_guest_gpr_out_set(GPR_A1, sx32(final_a1));
    gdl_guest_gpr_out_set(GPR_A2, sx32(final_a2));
    if (saved_range_args) {
        gdl_guest_gpr_out_set(GPR_T8, sx32(original_a0));
        gdl_guest_gpr_out_set(GPR_T9, sx32(original_a1));
    }
}
static uint32_t flush_cache(uint32_t op, uint32_t size, uint32_t line,
                            uint32_t sync_pc, uint32_t cache_pc) {
    uint32_t address = 0x9FC00000u;
    const uint32_t end = address + size;
    gdl_guest_sync(sync_pc);
    while (address < end) {
        gdl_guest_cache_op(op, address, cache_pc);
        address += line;
    }
    return address;
}
static uint32_t flush_range(uint32_t op, uint32_t start, uint32_t end,
                            uint32_t line, uint32_t sync_pc, uint32_t cache_pc) {
    uint32_t address = start;
    gdl_guest_sync(sync_pc);
    do {
        gdl_guest_cache_op(op, address, cache_pc);
        address += line;
    } while (address <= end);
    return address;
}

uint64_t guts_core_800c86f0(void) {
    const cache_geometry unused = read_geometry();
    (void)unused;
    return gdl_guest_gpr_read64(GPR_V0);
}

uint64_t guts_core_800c8864(void) {
    const cache_geometry g = read_geometry();
    uint32_t final_a0 = 0u, final_a1 = 0u;
    final_a0 = flush_cache(0u, g.icache_size, g.icache_line, 0x800C8880u, 0x800C8884u);
    final_a1 = 0x9FC00000u + g.icache_size;
    final_a0 = flush_cache(1u, g.dcache_size, g.dcache_line, 0x800C88A8u, 0x800C88ACu);
    final_a1 = 0x9FC00000u + g.dcache_size;
    if (g.scache_size) {
        final_a0 = flush_cache(3u, g.scache_size, g.scache_line, 0x800C88D0u, 0x800C88D4u);
        final_a1 = 0x9FC00000u + g.scache_size;
    }
    gdl_guest_sync(0x800C88ECu);
    publish_wrapper_gprs(final_a0, final_a1, (uint32_t)gdl_guest_gpr_read64(GPR_A2), 0u, 0, 0, 0);
    return return_to_caller();
}

uint64_t guts_core_800c88f0(void) {
    const cache_geometry g = read_geometry();
    uint32_t final_a0 = flush_cache(1u, g.dcache_size, g.dcache_line, 0x800C890Cu, 0x800C8910u);
    uint32_t final_a1 = 0x9FC00000u + g.dcache_size;
    if (g.scache_size) {
        final_a0 = flush_cache(3u, g.scache_size, g.scache_line, 0x800C8934u, 0x800C8938u);
        final_a1 = 0x9FC00000u + g.scache_size;
    }
    gdl_guest_sync(0x800C8950u);
    publish_wrapper_gprs(final_a0, final_a1, (uint32_t)gdl_guest_gpr_read64(GPR_A2), 0u, 0, 0, 0);
    return return_to_caller();
}

uint64_t guts_core_800c8a24(uint32_t address, uint32_t length) {
    const cache_geometry g = read_geometry();
    uint32_t final_a0 = address, final_a1 = length, final_a2 = 0u;
    if (g.icache_size) {
        const uint32_t mask = 0u - g.icache_line;
        const uint32_t sum = length + address;
        final_a0 = address & mask;
        final_a1 = (sum - 1u) & mask;
        final_a2 = 0u - g.icache_line;
        final_a0 = flush_range(0x10u, final_a0, final_a1, g.icache_line, 0x800C8A4Cu, 0x800C8A50u);
    }
    gdl_guest_sync(0x800C8A68u);
    publish_wrapper_gprs(final_a0, final_a1, final_a2, 1u, 0, 0, 0);
    return return_to_caller();
}

uint64_t guts_core_800c8a6c(uint32_t address, uint32_t length) {
    const cache_geometry g = read_geometry();
    const uint32_t mask = 0u - (g.scache_size ? g.scache_line : g.dcache_line);
    const uint32_t line = g.scache_size ? g.scache_line : g.dcache_line;
    const uint32_t sum = length + address;
    uint32_t final_a0 = address & mask;
    uint32_t final_a1 = (sum - 1u) & mask;
    const uint32_t op = g.scache_size ? 0x17u : 0x15u;
    final_a0 = flush_range(op, final_a0, final_a1, line,
                           g.scache_size ? 0x800C8A9Cu : 0x800C8AE0u,
                           g.scache_size ? 0x800C8AA0u : 0x800C8AE4u);
    gdl_guest_sync(0x800C8AFCu);
    publish_wrapper_gprs(final_a0, final_a1, 0u - line, 1u, 1, address, length);
    return return_to_caller();
}

uint64_t guts_core_800c8b00(uint32_t address, uint32_t length) {
    return guts_core_800c8a6c(address, length);
}

uint64_t guts_core_800c8b08(uint32_t address, uint32_t length) {
    const cache_geometry g = read_geometry();
    const uint32_t line = g.scache_size ? g.scache_line : g.dcache_line;
    const uint32_t mask = 0u - line;
    const uint32_t sum = length + address;
    uint32_t final_a0 = address & mask;
    uint32_t final_a1 = (sum - 1u) & mask;
    const uint32_t op = g.scache_size ? 0x13u : 0x11u;
    final_a0 = flush_range(op, final_a0, final_a1, line,
                           g.scache_size ? 0x800C8B38u : 0x800C8B7Cu,
                           g.scache_size ? 0x800C8B3Cu : 0x800C8B80u);
    gdl_guest_sync(0x800C8B98u);
    publish_wrapper_gprs(final_a0, final_a1, 0u - line, 1u, 1, address, length);
    return return_to_caller();
}

enum {
    GUTS_TIMER_HEAD = 0x80257FF0u,
    GUTS_TIMER_LAST_COUNT = 0x80258000u,
    GUTS_TIMER_LOCK = 0x800111C8u,
    GUTS_TIMER_COUNT = 0x80010FBCu,
    GUTS_TIMER_CALLBACK = 0x800DA7FCu
};

static uint64_t timer_call_at(uint32_t target, uint64_t a[4], uint64_t entry_r2,
                              uint32_t return_pc, gaddr call_sp, uint64_t s[6])
{
    gdl_guest_regs regs = { 0 };
    for (uint32_t i = 0u; i < 4u; ++i)
        regs.a64[i] = a[i];
    regs.a64_mask = 0x0Fu;
    regs.capture_a64 = 0x0Fu;
    regs.s0_64 = s[0]; regs.use_s0_64 = 1u;
    regs.s1_64 = s[1]; regs.use_s1_64 = 1u;
    regs.s2_64 = s[2]; regs.use_s2_64 = 1u;
    regs.s3_64 = s[3]; regs.use_s3_64 = 1u;
    regs.s4_64 = s[4]; regs.use_s4_64 = 1u;
    regs.s5_64 = s[5]; regs.use_s5_64 = 1u;
    gdl_guest_call_at(target, &regs, entry_r2, return_pc, call_sp);
    for (uint32_t i = 0u; i < 4u; ++i)
        a[i] = regs.a64[i];
    s[0] = regs.s0_64; s[1] = regs.s1_64; s[2] = regs.s2_64;
    s[3] = regs.s3_64; s[4] = regs.s4_64; s[5] = regs.s5_64;
    return regs.v0_64;
}

static gaddr timer_frame(uint32_t size, const uint32_t *saved, uint32_t count)
{
    gaddr frame = gdl_guest_frame(size);
    for (uint32_t i = 0u; i < count; ++i)
        GVAR(uint32_t, frame + 0x10u + 4u * i) = saved[i];
    return frame;
}

static void timer_restore_regs(const uint32_t *saved, const uint32_t *regs, uint32_t count)
{
    for (uint32_t i = 0u; i < count; ++i)
        gdl_guest_gpr_out_set(regs[i], sx32(saved[i]));
}

/* 0x800C918C: insert a timer into the delta-ordered OS timer list. */
uint64_t guts_core_800c918c(uint32_t timer)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
#ifdef GDL_NATIVE_SAVE_KERNEL
    if (gdl_native_services_enabled())
        return gdl_native_timer_start(timer);
#endif
    /* ORACLE-ONLY: retained for decomp verification/hybrid lockstep. */
    const uint32_t saved[3] = {
        (uint32_t)gdl_guest_gpr_read64(16u),
        (uint32_t)gdl_guest_gpr_read64(17u),
        (uint32_t)gdl_guest_gpr_read64(31u)
    };
    const uint32_t regs[3] = { 16u, 17u, 31u };
    const gaddr frame = timer_frame(0x20u, saved, 3u);
    const uint64_t original_s2 = gdl_guest_gpr_read64(18u);
    const uint64_t original_s3 = gdl_guest_gpr_read64(19u);
    const uint64_t original_s4 = gdl_guest_gpr_read64(20u);
    const uint64_t original_s5 = gdl_guest_gpr_read64(21u);
    uint64_t a[4] = { sx32(0x7F00u), gdl_guest_gpr_read64(5u),
                      gdl_guest_gpr_read64(6u), gdl_guest_gpr_read64(7u) };
    uint64_t s[6] = { sx32(timer), gdl_guest_gpr_read64(17u), original_s2,
                      original_s3, original_s4, original_s5 };
    const uint64_t old_status = timer_call_at(GUTS_TIMER_LOCK, a,
        gdl_guest_entry_r2(), 0x800C91A8u, frame, s);
    s[1] = old_status;
    const uint64_t count_value = timer_call_at(GUTS_TIMER_COUNT, a, old_status,
                                                0x800C91B0u, frame, s);
    const uint32_t now = (uint32_t)count_value;
    a[1] = sx32(GUTS_TIMER_HEAD);
    a[3] = sx32(0x80250000u);
    const uint32_t previous_count = GVAR(uint32_t, GUTS_TIMER_LAST_COUNT);
    uint32_t distance = GVAR(uint32_t, timer + 0x10u) +
                        ((now - previous_count) / 0x4Bu);
    GVAR(uint32_t, timer + 0x10u) = distance;

    if (GVAR(uint32_t, timer + 4u) != 0u) {
        const uint64_t restore_r2 = sx32(distance);
        a[0] = old_status;
        a[2] = sx32(GUTS_TIMER_HEAD);
        (void)timer_call_at(GUTS_TIMER_LOCK, a, restore_r2,
                            0x800C91F4u, frame, s);
        timer_restore_regs(saved, regs, 3u);
        gdl_guest_frame_release();
        return UINT64_MAX;
    }

    uint32_t previous = GUTS_TIMER_HEAD;
    uint32_t next = GVAR(uint32_t, previous);
    while (next != 0u) {
        const uint32_t remaining = GVAR(uint32_t, next + 0x10u);
        if (distance < remaining) {
            GVAR(uint32_t, next + 0x10u) = remaining - distance;
            break;
        }
        distance -= remaining;
        previous = next;
        next = GVAR(uint32_t, next);
    }

    GVAR(uint32_t, timer + 0x10u) = distance;
    GVAR(uint32_t, timer) = next;
    GVAR(uint32_t, timer + 4u) = GUTS_TIMER_HEAD;
    GVAR(uint32_t, previous) = timer;
    a[0] = old_status;
    a[1] = sx32(next);
    a[2] = sx32(previous);
    (void)timer_call_at(GUTS_TIMER_LOCK, a, sx32(GUTS_TIMER_HEAD),
                        0x800C9258u, frame, s);

    timer_restore_regs(saved, regs, 3u);
    gdl_guest_frame_release();
    return 0u;
}

/* 0x800C9270: unlink an active timer and transfer its delta to its successor. */
uint64_t guts_core_800c9270(uint32_t timer)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
#ifdef GDL_NATIVE_SAVE_KERNEL
    if (gdl_native_services_enabled())
        return gdl_native_timer_cancel(timer);
#endif
    /* ORACLE-ONLY: retained for decomp verification/hybrid lockstep. */
    const uint32_t saved[4] = {
        (uint32_t)gdl_guest_gpr_read64(16u),
        (uint32_t)gdl_guest_gpr_read64(17u),
        (uint32_t)gdl_guest_gpr_read64(18u),
        (uint32_t)gdl_guest_gpr_read64(31u)
    };
    const uint32_t regs[4] = { 16u, 17u, 18u, 31u };
    const gaddr frame = timer_frame(0x20u, saved, 4u);
    const uint64_t original_s3 = gdl_guest_gpr_read64(19u);
    const uint64_t original_s4 = gdl_guest_gpr_read64(20u);
    const uint64_t original_s5 = gdl_guest_gpr_read64(21u);
    uint64_t s[6] = { sx32(GUTS_TIMER_HEAD), sx32(timer),
        sx32(0x80250000u), original_s3, original_s4, original_s5 };
    uint64_t a[4] = { sx32(0x7F00u), gdl_guest_gpr_read64(5u),
                      gdl_guest_gpr_read64(6u), gdl_guest_gpr_read64(7u) };
    const uint64_t old_status = timer_call_at(GUTS_TIMER_LOCK, a,
        gdl_guest_entry_r2(), 0x800C9298u, frame, s);

    if (GVAR(uint32_t, timer + 4u) != GUTS_TIMER_HEAD) {
        a[0] = old_status;
        (void)timer_call_at(GUTS_TIMER_LOCK, a, old_status,
                            0x800C92F8u, frame, s);
        timer_restore_regs(saved, regs, 4u);
        gdl_guest_frame_release();
        return UINT64_MAX;
    }

    uint32_t previous = GUTS_TIMER_HEAD;
    uint32_t current = GVAR(uint32_t, previous);
    while (current != 0u && current != timer) {
        previous = current;
        current = GVAR(uint32_t, current);
    }
    if (current == 0u) {
        a[0] = old_status; a[1] = 0u;
        s[0] = sx32(previous);
        (void)timer_call_at(GUTS_TIMER_LOCK, a, old_status,
                            0x800C92F8u, frame, s);
        timer_restore_regs(saved, regs, 4u);
        gdl_guest_frame_release();
        return UINT64_MAX;
    }

    const uint32_t successor = GVAR(uint32_t, timer);
    GVAR(uint32_t, previous) = successor;
    if (successor != 0u)
        GVAR(uint32_t, successor + 0x10u) += GVAR(uint32_t, timer + 0x10u);
    GVAR(uint32_t, timer + 4u) = 0u;
    const uint64_t restore_r2 = successor != 0u
        ? sx32(GVAR(uint32_t, successor + 0x10u))
        : old_status;
    a[0] = old_status; a[1] = sx32(successor);
    s[0] = sx32(previous);
    (void)timer_call_at(GUTS_TIMER_LOCK, a, restore_r2,
                        0x800C92DCu, frame, s);

    timer_restore_regs(saved, regs, 4u);
    gdl_guest_frame_release();
    return 0u;
}

/* 0x800C90E0: advance the delta timer queue and post expired records to the AST queue. */
uint64_t guts_core_800c90e0(uint32_t elapsed)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
#ifdef GDL_NATIVE_SAVE_KERNEL
    if (gdl_native_services_enabled())
        return gdl_native_timer_advance(elapsed);
#endif
    /* ORACLE-ONLY: retained for decomp verification/hybrid lockstep. */
    const uint32_t saved[5] = {
        (uint32_t)gdl_guest_gpr_read64(16u),
        (uint32_t)gdl_guest_gpr_read64(17u),
        (uint32_t)gdl_guest_gpr_read64(18u),
        (uint32_t)gdl_guest_gpr_read64(19u),
        (uint32_t)gdl_guest_gpr_read64(31u)
    };
    const uint32_t regs[5] = { 16u, 17u, 18u, 19u, 31u };
    const gaddr frame = timer_frame(0x28u, saved, 5u);
    const uint64_t original_s2 = gdl_guest_gpr_read64(18u);
    const uint64_t original_s3 = gdl_guest_gpr_read64(19u);
    const uint64_t original_s4 = gdl_guest_gpr_read64(20u);
    const uint64_t original_s5 = gdl_guest_gpr_read64(21u);

    uint32_t remaining_budget = 0u;
    uint64_t s[6] = { sx32(elapsed), 0u, original_s2, original_s3,
                      original_s4, original_s5 };
    uint64_t a[4] = { sx32(0x7F00u), gdl_guest_gpr_read64(5u),
                      gdl_guest_gpr_read64(6u), gdl_guest_gpr_read64(7u) };
    const uint64_t old_status = timer_call_at(GUTS_TIMER_LOCK, a,
        gdl_guest_entry_r2(), 0x800C9108u, frame, s);
    s[3] = old_status;
    const uint64_t count_value = timer_call_at(GUTS_TIMER_COUNT, a, old_status,
                                                0x800C9110u, frame, s);
    const uint32_t now = (uint32_t)count_value;
    uint64_t live_r2 = count_value;
    a[1] = sx32(0x80250000u);
    uint32_t timer = GVAR(uint32_t, GUTS_TIMER_HEAD);
    GVAR(uint32_t, GUTS_TIMER_LAST_COUNT) = now;
    if (timer != 0u)
        s[2] = sx32(0x80250000u);

    while (timer != 0u) {
        const uint32_t remaining = GVAR(uint32_t, timer + 0x10u);
        live_r2 = sx32(remaining - elapsed);
        if (elapsed < remaining) {
            GVAR(uint32_t, timer + 0x10u) = remaining - elapsed;
            break;
        }

        if (elapsed != 0u)
            remaining_budget = elapsed - remaining;
        const uint32_t next = GVAR(uint32_t, timer);
        GVAR(uint32_t, timer + 0x10u) = remaining_budget;
        GVAR(uint32_t, GUTS_TIMER_HEAD) = next;
        GVAR(uint32_t, timer + 4u) = 0u;
        live_r2 = sx32(next);
        s[1] = sx32(remaining_budget);
        a[0] = sx32(timer);
        live_r2 = timer_call_at(GUTS_TIMER_CALLBACK, a, live_r2,
                                0x800C915Cu, frame, s);
        timer = next;
        elapsed = remaining_budget;
        s[0] = sx32(elapsed); /* raw 0x800C9164: move s1, s0 */
    }

    a[0] = old_status;
    const uint64_t restored_status = timer_call_at(GUTS_TIMER_LOCK, a, live_r2,
                                                   0x800C9170u, frame, s);
    timer_restore_regs(saved, regs, 5u);
    gdl_guest_frame_release();
    return (uint64_t)(int64_t)(int32_t)restored_status;
}

uint64_t guts_core_800c8e18(uint32_t address, uint32_t length)
{
    const uint32_t old_status = gdl_guest_cp0_read32(12u);
    const uint32_t old_entryhi = gdl_guest_cp0_read32(10u);
    const uint32_t start = address;
    const uint32_t end = start + length;
    uint32_t a0 = start, a1 = end, at = 0u, v1 = old_status & ~1u;
    uint32_t v0 = UINT32_MAX;

    gdl_guest_gpr_out_set(GPR_T0, sx32(old_status));
    gdl_guest_gpr_out_set(GPR_T1, sx32(old_entryhi));
    gdl_guest_cp0_write32(12u, v1);

    at = end < start;
    if (at != 0u)
        goto done;
    v0 = 0u;
    v1 = 0x80000000u;
    at = start < v1;
    if (at != 0u)
        goto probe;

    v1 = 0x81FFFFFFu;
    at = v1 < end;
    if (at == 0u)
        goto done;
    v1 = 0xA0000000u;
    at = start < v1;
    if (at != 0u)
        goto probe;

    v1 = 0xA1FFFFFFu;
    at = v1 < end;
    if (at == 0u)
        goto done;
    v1 = 0xA1000000u;
    at = start < v1;
    if (at != 0u)
        goto probe;

    v1 = 0xAFFFFFFFu;
    at = v1 < end;
    if (at == 0u)
        goto done;
    v1 = 0xBFA00000u;
    at = start < v1;
    if (at != 0u)
        goto probe;

    v1 = 0xBFC7FFFFu;
    at = v1 < end;
    if (at == 0u)
        goto done;
    v0 = UINT32_MAX;

probe:
    at = 0xFFFFE000u;
    a0 &= 0xFFFFE000u;
    gdl_guest_cp0_write32(10u, a0);
    for (;;) {
        gdl_guest_tlb_probe();
        v0 = gdl_guest_cp0_read32(0u);
        if ((v0 & 0x80000000u) != 0u)
            break;
        if (!gdl_guest_tlb_read())
            break; /* Invalid TLBR indexes are outside the generated inputs. */
        v1 = gdl_guest_cp0_read32(5u) + 0x2000u;
        a0 = gdl_guest_cp0_read32(10u) + v1;
        at = a0 < a1;
        if (at == 0u)
            break;
        gdl_guest_cp0_write32(10u, a0);
    }

done:
    gdl_guest_cp0_write32(10u, old_entryhi);
    gdl_guest_cp0_write32(12u, old_status);
    gdl_guest_gpr_out_set(GPR_AT, sx32(at));
    gdl_guest_gpr_out_set(GPR_V0, sx32(v0));
    gdl_guest_gpr_out_set(3u, sx32(v1));
    gdl_guest_gpr_out_set(GPR_A0, sx32(a0));
    gdl_guest_gpr_out_set(GPR_A1, sx32(a1));
    return sx32(v0);
}
