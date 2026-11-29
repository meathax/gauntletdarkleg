/* Raw callback body at 0x800D60AC. */
#include "audio/dcs_queue_step_60ac.h"

#include "audio/dcs_core9.h"
#include "audio/dcs_fifo_clear.h"
#include "audio/dcs_pushpark.h"
#include "audio/dcs_queue_install.h"
#include "audio/dcs_service_send.h"
#include "gdl_guest.h"

#define W32(a) GVAR(uint32_t, (a))
#define H16(a) GVAR(uint16_t, (a))

enum {
    DCS60AC_TIMER = 0x8020E458u,
    DCS60AC_MODE = 0x8020FCF0u,
    DCS60AC_STATE = 0x8020FCF0u,
    DCS60AC_RETRY_CALLBACK = 0x800D5E98u,
    DCS60AC_QUEUE_COMPLETE = 0x800D67D8u,
    DCS60AC_TIMER_START = 0x800C918Cu,
    DCS60AC_TIMER_STOP = 0x800C9270u,
    DCS60AC_SERVICE_SEND = 0x800D74E0u,
    DCS60AC_TIMER_STOP_RA = 0x800D60D4u,
    DCS60AC_TIMER_START_MODE_RA = 0x800D610Cu,
    DCS60AC_QUEUE_INSTALL_RA = 0x800D6150u,
    DCS60AC_POP2_RA = 0x800D6158u,
    DCS60AC_FIFO_CLEAR_RA = 0x800D61A0u,
    DCS60AC_ALLOC_RA = 0x800D61B0u,
    DCS60AC_TIMER_START_RETRY_RA = 0x800D6184u,
    DCS60AC_QUEUE_COMPLETE_RA = 0x800D625Cu,
    DCS60AC_PUSH_PARK_RA = 0x800D6234u,
    DCS60AC_SERVICE_SEND_RA = 0x800D6248u,
    DCS60AC_FRAME_SIZE = 0x20u
};

static uint64_t dcs60ac_sx32(uint32_t value)
{
    return (uint64_t)(int64_t)(int32_t)value;
}

static void dcs60ac_set_a0(gdl_guest_regs *regs, uint64_t a0)
{
    regs->a[0] = (uint32_t)a0;
    regs->a64[0] = a0;
    regs->a64_mask = 1u;
}

typedef struct dcs60ac_call_state {
    uint64_t s0;
    uint64_t s1;
    uint64_t s2;
} dcs60ac_call_state;

static uint64_t dcs60ac_call_impl(uint32_t function, uint64_t a0,
                                  uint64_t a1, uint64_t entry_r2,
                                  uint32_t return_pc, gaddr call_sp,
                                  dcs60ac_call_state *state,
                                  uint64_t *post_a0, uint64_t *post_a1)
{
    gdl_guest_regs regs = { 0 };
    dcs60ac_set_a0(&regs, a0);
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

static uint64_t dcs60ac_call(uint32_t function, uint64_t a0, uint64_t a1,
                             uint64_t entry_r2, uint32_t return_pc,
                             gaddr call_sp, dcs60ac_call_state *state)
{
    return dcs60ac_call_impl(function, a0, a1, entry_r2, return_pc,
                             call_sp, state, 0, 0);
}

static uint64_t dcs60ac_call_capture_a01(uint32_t function, uint64_t a0,
                                         uint64_t a1, uint64_t entry_r2,
                                         uint32_t return_pc, gaddr call_sp,
                                         dcs60ac_call_state *state,
                                         uint64_t *post_a0,
                                         uint64_t *post_a1)
{
    return dcs60ac_call_impl(function, a0, a1, entry_r2, return_pc,
                             call_sp, state, post_a0, post_a1);
}

static void dcs60ac_save_frame(gaddr call_sp)
{
    W32(call_sp + 0x10u) = (uint32_t)gdl_guest_gpr_read64(16u);
    W32(call_sp + 0x14u) = (uint32_t)gdl_guest_gpr_read64(17u);
    W32(call_sp + 0x18u) = (uint32_t)gdl_guest_gpr_read64(18u);
    W32(call_sp + 0x1Cu) = (uint32_t)gdl_guest_gpr_read64(31u);
}

static uint64_t dcs60ac_finish(uint64_t result, gaddr call_sp)
{
    gdl_guest_gpr_out_set(16u, dcs60ac_sx32(W32(call_sp + 0x10u)));
    gdl_guest_gpr_out_set(17u, dcs60ac_sx32(W32(call_sp + 0x14u)));
    gdl_guest_gpr_out_set(18u, dcs60ac_sx32(W32(call_sp + 0x18u)));
    gdl_guest_gpr_out_set(31u, dcs60ac_sx32(W32(call_sp + 0x1Cu)));
    gdl_guest_frame_release();
    return result;
}

static uint64_t dcs60ac_timer_start(uint32_t period, uint64_t entry_r2,
                                    uint32_t return_pc, gaddr call_sp,
                                    dcs60ac_call_state *state)
{
    return dcs60ac_call(DCS60AC_TIMER_START,
                        dcs60ac_sx32(DCS60AC_TIMER),
                        gdl_guest_gpr_read64(5u), entry_r2,
                        return_pc, call_sp, state);
}

static uint64_t dcs60ac_queue_complete(uint32_t reason, uint64_t entry_r2,
                                      gaddr call_sp,
                                      dcs60ac_call_state *state)
{
    return dcs60ac_call(DCS60AC_QUEUE_COMPLETE, reason,
                        gdl_guest_gpr_read64(5u), entry_r2,
                        DCS60AC_QUEUE_COMPLETE_RA, call_sp, state);
}

uint64_t DcsQueueStep60AC(gaddr transaction)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    const gaddr call_sp = gdl_guest_frame(DCS60AC_FRAME_SIZE);
    dcs60ac_save_frame(call_sp);
    dcs60ac_call_state call_state = {
        dcs60ac_sx32(DCS60AC_TIMER), dcs60ac_sx32(transaction),
        gdl_guest_gpr_read64(18u)
    };
    (void)dcs60ac_call(DCS60AC_TIMER_STOP,
                       dcs60ac_sx32(DCS60AC_TIMER),
                       gdl_guest_gpr_read64(5u),
                       UINT64_C(0xFFFFFFFF80210000),
                       DCS60AC_TIMER_STOP_RA, call_sp, &call_state);

    if ((H16(DCS60AC_MODE) & 2u) != 0u) {
        W32(DCS60AC_TIMER + 8u) = 0x800D60ACu;
        W32(DCS60AC_TIMER + 0xCu) = transaction;
        W32(DCS60AC_TIMER + 0x10u) = 0x3D090u;
        const uint64_t result = dcs60ac_timer_start(
            0x3D090u, dcs60ac_sx32(0x800D60ACu),
            DCS60AC_TIMER_START_MODE_RA, call_sp, &call_state);
        return dcs60ac_finish(result, call_sp);
    }

    /* 0x800D60E4 is the delay slot of the branch above: it replaces a0 with
     * the mode block before the raw loads at 0x800D6114/0x800D6118. */
    const uint32_t start = H16(DCS60AC_MODE + 4u);
    const uint32_t end = H16(DCS60AC_MODE + 6u);
    const uint32_t remaining = end < start ? start - end : start;
    gaddr active = transaction;
    uint64_t active64 = dcs60ac_sx32(transaction);

    if (W32(active + 8u) == 0u) {
        const uint64_t install_result = dcs60ac_call(
            0x800D66D4u, dcs60ac_sx32(active),
            gdl_guest_gpr_read64(5u), 0u,
            DCS60AC_QUEUE_INSTALL_RA, call_sp, &call_state);
        active64 = dcs60ac_call(
            0x800D6EDCu, dcs60ac_sx32(DCS60AC_TIMER),
            gdl_guest_gpr_read64(5u), install_result,
            DCS60AC_POP2_RA, call_sp, &call_state);
        active = (gaddr)active64;
        call_state.s1 = active64;
        if (active == 0u) {
            W32(DCS60AC_TIMER + 8u) = DCS60AC_RETRY_CALLBACK;
            W32(DCS60AC_TIMER + 0xCu) = 0u;
            W32(DCS60AC_TIMER + 0x10u) = 0x2000u;
            call_state.s0 = 0u;
            call_state.s1 = 0u;
            const uint64_t result = dcs60ac_timer_start(
                0x2000u, 0x2000u,
                DCS60AC_TIMER_START_RETRY_RA, call_sp, &call_state);
            return dcs60ac_finish(result, call_sp);
        }

        if (W32(active + 8u) == 0u) {
            const uint64_t clear_result = dcs60ac_call(
                0x800D6680u, remaining & 0xFFFFu,
                gdl_guest_gpr_read64(5u), 0u,
                DCS60AC_FIFO_CLEAR_RA, call_sp, &call_state);
            call_state.s0 = 0u;
            const uint64_t result = dcs60ac_queue_complete(
                0u, clear_result, call_sp, &call_state);
            return dcs60ac_finish(result, call_sp);
        }
    }

    const uint32_t count = remaining & 0xFFFFu;
    call_state.s0 = (uint64_t)count;
    call_state.s1 = active64;
    const uint64_t node64 = dcs60ac_call(
        0x800D6BF8u, dcs60ac_sx32(DCS60AC_MODE),
        gdl_guest_gpr_read64(5u),
        dcs60ac_sx32(W32(active + 8u)), DCS60AC_ALLOC_RA, call_sp,
        &call_state);
    call_state.s2 = (uint64_t)count;
    const gaddr node = (gaddr)node64;
    if (node64 == 0u) {
        const uint64_t result = dcs60ac_queue_complete(
            0xE504u, node64, call_sp, &call_state);
        return dcs60ac_finish(result, call_sp);
    }

    uint32_t processed = count;
    if ((int32_t)W32(active + 8u) < (int32_t)count)
        processed = W32(active + 8u);

    W32(node + 0x4Cu) = processed;
    const uint32_t data = W32(active + 0x10u);
    const uint32_t base = W32(active + 0x0Cu);
    H16(node + 0x2Eu) = 5u;
    W32(node + 0x0Cu) = 0x800D63E8u;

    const gaddr state = DCS60AC_STATE;
    call_state.s0 = dcs60ac_sx32(state);
    call_state.s1 = dcs60ac_sx32(transaction);
    W32(node + 0x28u) = 0u;
    W32(node + 0x10u) = node;
    W32(node + 0x54u) = data + base;
    W32(node + 0x1Cu) = 0x800D6B24u;
    W32(node + 0x20u) = node;
    W32(node + 0x24u) = 0x7D00u;
    W32(node + 0x5Cu) = active;
    W32(node + 0x58u) = W32(state + 0x58u);
    uint64_t post_park_a0 = 0u, post_park_a1 = 0u;
    (void)dcs60ac_call_capture_a01(
        0x800D6E58u, node64, node64, 0x7D00u,
        DCS60AC_PUSH_PARK_RA, call_sp, &call_state,
        &post_park_a0, &post_park_a1);

    const uint32_t state_count = H16(state + 4u);
    uint64_t result = state_count;
    if (count != state_count)
        result = dcs60ac_call(DCS60AC_SERVICE_SEND,
                              post_park_a0, post_park_a1,
                              state_count,
                              DCS60AC_SERVICE_SEND_RA, call_sp, &call_state);

    return dcs60ac_finish(result, call_sp);
}
