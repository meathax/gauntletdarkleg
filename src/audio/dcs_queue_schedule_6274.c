/* Raw queue callback body at 0x800D6274. */
#include "audio/dcs_queue_schedule_6274.h"

#include "gdl_guest.h"

#define W32(a) GVAR(uint32_t, (a))
#define H16(a) GVAR(uint16_t, (a))

enum {
    DCS6274_TIMER = 0x8020E458u,
    DCS6274_STATE = 0x8020FCF0u,
    DCS6274_RETRY_CALLBACK = 0x800D6274u,
    DCS6274_TIMER_START = 0x800C918Cu,
    DCS6274_TIMER_STOP = 0x800C9270u,
    DCS6274_POP2 = 0x800D6EDCu,
    DCS6274_FIFO_CLEAR = 0x800D6680u,
    DCS6274_ALLOC = 0x800D6BF8u,
    DCS6274_QUEUE_COMPLETE = 0x800D67D8u,
    DCS6274_PUSH_PARK = 0x800D6E58u,
    DCS6274_SERVICE_SEND = 0x800D74E0u,
    DCS6274_TIMER_STOP_RA = 0x800D6298u,
    DCS6274_POP2_RA = 0x800D62A0u,
    DCS6274_TIMER_START_RA = 0x800D62CCu,
    DCS6274_FIFO_CLEAR_RA = 0x800D6314u,
    DCS6274_ALLOC_RA = 0x800D6324u,
    DCS6274_PUSH_PARK_RA = 0x800D63A8u,
    DCS6274_SERVICE_SEND_RA = 0x800D63BCu,
    DCS6274_QUEUE_COMPLETE_RA = 0x800D63D0u,
    DCS6274_FRAME_SIZE = 0x20u
};

static uint64_t dcs6274_sx32(uint32_t value)
{
    return (uint64_t)(int64_t)(int32_t)value;
}

typedef struct dcs6274_call_state {
    uint64_t s0;
    uint64_t s1;
    uint64_t s2;
} dcs6274_call_state;

static uint64_t dcs6274_call_impl(uint32_t function, uint64_t a0,
                                 uint64_t a1, uint64_t entry_r2,
                                 uint32_t return_pc, gaddr call_sp,
                                 dcs6274_call_state *state,
                                 uint64_t *post_a0, uint64_t *post_a1)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = (uint32_t)a0;
    regs.a64[0] = a0;
    regs.a[1] = (uint32_t)a1;
    regs.a64[1] = a1;
    regs.a[2] = (uint32_t)gdl_guest_gpr_read64(6u);
    regs.a64[2] = gdl_guest_gpr_read64(6u);
    regs.a[3] = (uint32_t)gdl_guest_gpr_read64(7u);
    regs.a64[3] = gdl_guest_gpr_read64(7u);
    regs.a64_mask = 0x0Fu;
    regs.capture_a64 = (post_a0 != 0 || post_a1 != 0) ? 1u : 0u;
    regs.use_s0_64 = 1u;
    regs.s0_64 = state->s0;
    regs.use_s1_64 = 1u;
    regs.s1_64 = state->s1;
    regs.use_s2_64 = 1u;
    regs.s2_64 = state->s2;
    gdl_guest_call_at(function, &regs, entry_r2, return_pc, call_sp);
    state->s0 = regs.s0_64;
    state->s1 = regs.s1_64;
    state->s2 = regs.s2_64;
    if (post_a0) *post_a0 = regs.a64[0];
    if (post_a1) *post_a1 = regs.a64[1];
    return regs.v0_64;
}

static uint64_t dcs6274_call(uint32_t function, uint64_t a0, uint64_t a1,
                             uint64_t entry_r2, uint32_t return_pc,
                             gaddr call_sp, dcs6274_call_state *state)
{
    return dcs6274_call_impl(function, a0, a1, entry_r2, return_pc,
                             call_sp, state, 0, 0);
}

static uint64_t dcs6274_call_capture_a01(uint32_t function, uint64_t a0,
                                         uint64_t a1, uint64_t entry_r2,
                                         uint32_t return_pc, gaddr call_sp,
                                         dcs6274_call_state *state,
                                         uint64_t *post_a0,
                                         uint64_t *post_a1)
{
    return dcs6274_call_impl(function, a0, a1, entry_r2, return_pc,
                             call_sp, state, post_a0, post_a1);
}

static void dcs6274_save_frame(gaddr call_sp)
{
    W32(call_sp + 0x10u) = (uint32_t)gdl_guest_gpr_read64(16u);
    W32(call_sp + 0x14u) = (uint32_t)gdl_guest_gpr_read64(17u);
    W32(call_sp + 0x18u) = (uint32_t)gdl_guest_gpr_read64(18u);
    W32(call_sp + 0x1Cu) = (uint32_t)gdl_guest_gpr_read64(31u);
}

static uint64_t dcs6274_finish(uint64_t result, gaddr call_sp)
{
    gdl_guest_gpr_out_set(16u, dcs6274_sx32(W32(call_sp + 0x10u)));
    gdl_guest_gpr_out_set(17u, dcs6274_sx32(W32(call_sp + 0x14u)));
    gdl_guest_gpr_out_set(18u, dcs6274_sx32(W32(call_sp + 0x18u)));
    gdl_guest_gpr_out_set(31u, dcs6274_sx32(W32(call_sp + 0x1Cu)));
    gdl_guest_frame_release();
    return result;
}

uint64_t DcsQueueSchedule6274(void)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    const gaddr call_sp = gdl_guest_frame(DCS6274_FRAME_SIZE);
    dcs6274_save_frame(call_sp);
    dcs6274_call_state call_state = {
        dcs6274_sx32(DCS6274_TIMER),
        gdl_guest_gpr_read64(17u), gdl_guest_gpr_read64(18u)
    };

    /* The LUI at 0x800D6278 is still live as r2 at the timer-stop call. */
    const uint64_t stop_v0 = dcs6274_call(
        DCS6274_TIMER_STOP, dcs6274_sx32(DCS6274_TIMER),
        gdl_guest_gpr_read64(5u),
        UINT64_C(0xFFFFFFFF80210000), DCS6274_TIMER_STOP_RA, call_sp,
        &call_state);
    const uint64_t popped64 = dcs6274_call(
        DCS6274_POP2, dcs6274_sx32(DCS6274_TIMER),
        gdl_guest_gpr_read64(5u), stop_v0,
        DCS6274_POP2_RA, call_sp, &call_state);

    if (popped64 == 0u) {
        W32(DCS6274_TIMER + 8u) = DCS6274_RETRY_CALLBACK;
        W32(DCS6274_TIMER + 0xCu) = 0u;
        W32(DCS6274_TIMER + 0x10u) = 0x2000u;
        call_state.s1 = 0u;
        const uint64_t result = dcs6274_call(
            DCS6274_TIMER_START, dcs6274_sx32(DCS6274_TIMER),
            gdl_guest_gpr_read64(5u), 0x2000u,
            DCS6274_TIMER_START_RA, call_sp, &call_state);
        return dcs6274_finish(result, call_sp);
    }

    const gaddr active = (gaddr)popped64;
    call_state.s1 = popped64;
    const uint32_t start = H16(DCS6274_STATE + 4u);
    const uint32_t end = H16(DCS6274_STATE + 6u);
    const uint32_t remaining = end < start ? start - end : start;
    const uint32_t count = remaining & 0xFFFFu;
    const uint32_t active_length = W32(active + 8u);

    if (active_length == 0u) {
        call_state.s0 = 0u;
        /* Raw 0x800D6308 supplies r2=0 to DcsFifoClear. */
        const uint64_t clear_v0 = dcs6274_call(
            DCS6274_FIFO_CLEAR, count, gdl_guest_gpr_read64(5u), 0u,
            DCS6274_FIFO_CLEAR_RA,
            call_sp, &call_state);
        const uint64_t result = dcs6274_call(
            DCS6274_QUEUE_COMPLETE, 0u, gdl_guest_gpr_read64(5u), clear_v0,
            DCS6274_QUEUE_COMPLETE_RA, call_sp, &call_state);
        return dcs6274_finish(result, call_sp);
    }

    call_state.s0 = (uint64_t)count;
    const uint64_t node64 = dcs6274_call(
        DCS6274_ALLOC, dcs6274_sx32(DCS6274_STATE),
        gdl_guest_gpr_read64(5u),
        dcs6274_sx32(active_length), DCS6274_ALLOC_RA, call_sp,
        &call_state);
    call_state.s2 = (uint64_t)count;
    if (node64 == 0u) {
        const uint64_t result = dcs6274_call(
            DCS6274_QUEUE_COMPLETE, 0xE505u, gdl_guest_gpr_read64(5u),
            node64,
            DCS6274_QUEUE_COMPLETE_RA, call_sp, &call_state);
        return dcs6274_finish(result, call_sp);
    }

    const gaddr node = (gaddr)node64;
    const int32_t signed_length = (int32_t)active_length;
    const uint32_t processed = signed_length < (int32_t)count
        ? (uint32_t)signed_length : count;
    W32(node + 0x4Cu) = processed;
    const uint32_t data = W32(active + 0x10u);
    const uint32_t base = W32(active + 0x0Cu);
    H16(node + 0x2Eu) = 5u;
    W32(node + 0x0Cu) = 0x800D63E8u;
    W32(node + 0x28u) = 0u;
    W32(node + 0x10u) = node;
    W32(node + 0x54u) = data + base;
    const uint32_t state_cookie = W32(DCS6274_STATE + 0x58u);
    W32(node + 0x1Cu) = 0x800D6B24u;
    W32(node + 0x5Cu) = active;
    W32(node + 0x20u) = node;
    W32(node + 0x24u) = 0x7D00u;
    W32(node + 0x58u) = state_cookie;
    call_state.s0 = dcs6274_sx32(DCS6274_STATE);
    uint64_t post_park_a0 = 0u, post_park_a1 = 0u;
    (void)dcs6274_call_capture_a01(
        DCS6274_PUSH_PARK, node64, node64, 0x7D00u,
        DCS6274_PUSH_PARK_RA, call_sp, &call_state,
        &post_park_a0, &post_park_a1);

    const uint32_t state_count = H16(DCS6274_STATE + 4u);
    uint64_t result = state_count;
    if (count != state_count)
        result = dcs6274_call(DCS6274_SERVICE_SEND,
                              post_park_a0, post_park_a1,
                              state_count,
                              DCS6274_SERVICE_SEND_RA, call_sp, &call_state);

    return dcs6274_finish(result, call_sp);
}

#undef H16
#undef W32
