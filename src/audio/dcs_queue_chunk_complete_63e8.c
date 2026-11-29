/* Queue completion continuation at 0x800D63E8. */
#include "audio/dcs_queue_chunk_complete_63e8.h"
#include "engine/gdl_engine.h"

#define W32(a) GVAR(uint32_t, (a))
#define H16(a) GVAR(uint16_t, (a))

enum {
    DCS63E8_TIMER = 0x8020E458u,
    DCS63E8_STATE = 0x8020FCF0u,
    DCS63E8_PORT_CTRL = 0xA4204000u,
    DCS63E8_TIMER_STOP = 0x800C9270u,
    DCS63E8_TIMER_START = 0x800C918Cu,
    DCS63E8_SERVICE_RECV = 0x800D6CD0u,
    DCS63E8_QUEUE_COMPLETE = 0x800D67D8u,
    DCS63E8_FIFO_CLEAR = 0x800D6680u,
    DCS63E8_QUEUE_INSTALL = 0x800D66D4u,
    DCS63E8_POP2 = 0x800D6EDCu,
    DCS63E8_ALLOC = 0x800D6BF8u,
    DCS63E8_PUSH_PARK = 0x800D6E58u,
    DCS63E8_SERVICE_SEND = 0x800D74E0u,
    DCS63E8_TIMER_RETRY = 0x800D6274u,
    DCS63E8_TIMER_STEP = 0x800D60ACu,
    DCS63E8_TIMEOUT = 0x800D6B24u,
    DCS63E8_FRAME_SIZE = 0x28u
};

static uint64_t dcs63e8_call1_seeded(uint32_t function, uint32_t a0,
                                    uint64_t full_a0,
                                    uint64_t entry_v0_64, uint32_t return_pc,
                                    gaddr sp, gdl_guest_regs *after)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = a0;
    regs.a64[0] = full_a0;
    regs.a64_mask = 1u;
    regs.capture_a64 = (after != 0) ? 1u : 0u;
    gdl_guest_call_at(function, &regs, entry_v0_64, return_pc, sp);
    if (after != 0) *after = regs;
    return regs.v0_64;
}

static uint64_t dcs63e8_call1(uint32_t function, uint32_t a0,
                              uint64_t entry_v0_64, uint32_t return_pc,
                              gaddr sp, gdl_guest_regs *after)
{
    return dcs63e8_call1_seeded(
        function, a0, (uint64_t)(int64_t)(int32_t)a0, entry_v0_64,
        return_pc, sp, after);
}

static uint64_t dcs63e8_call1_full(uint32_t function, uint64_t a0,
                                   uint64_t entry_v0_64, uint32_t return_pc,
                                   gaddr sp, gdl_guest_regs *after)
{
    return dcs63e8_call1_seeded(function, (uint32_t)a0, a0, entry_v0_64,
                                return_pc, sp, after);
}

static uint64_t dcs63e8_start_timer(uint32_t callback, uint32_t context,
                                    uint32_t period, gaddr sp)
{
    W32(DCS63E8_TIMER + 8u) = callback;
    W32(DCS63E8_TIMER + 0xCu) = context;
    W32(DCS63E8_TIMER + 0x10u) = period;
    return dcs63e8_call1(DCS63E8_TIMER_START, DCS63E8_TIMER, period,
                         0x800D6664u, sp, 0);
}

uint64_t DcsQueueChunkComplete63E8(gaddr transaction)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    const gaddr sp = gdl_guest_frame(DCS63E8_FRAME_SIZE);
    const uint64_t entry_s0 = gdl_guest_gpr_read64(16u);
    const uint64_t entry_s1 = gdl_guest_gpr_read64(17u);
    const uint64_t entry_s2 = gdl_guest_gpr_read64(18u);
    const uint64_t entry_s3 = gdl_guest_gpr_read64(19u);
    const uint64_t entry_ra = gdl_guest_gpr_read64(31u);

    W32(sp + 0x10u) = (uint32_t)entry_s0;
    W32(sp + 0x14u) = (uint32_t)entry_s1;
    W32(sp + 0x18u) = (uint32_t)entry_s2;
    W32(sp + 0x1Cu) = (uint32_t)entry_s3;
    W32(sp + 0x20u) = (uint32_t)entry_ra;

    const uint64_t stopped = dcs63e8_call1(
        DCS63E8_TIMER_STOP, transaction + 0x14u, gdl_guest_entry_r2(),
        0x800D640Cu, sp, 0);
    const uint16_t status = H16(transaction + 0x30u);
    const uint32_t queue_source = W32(transaction + 0x58u);
    const uint32_t queue_address = W32(transaction + 0x5Cu);
    uint32_t chunk_count = H16(transaction + 0x4Cu);
    uint64_t result = dcs63e8_call1(
        DCS63E8_SERVICE_RECV, transaction, stopped, 0x800D6428u, sp, 0);

    if (status != 1u) {
        /* 0x800D6428 loads v0=1; the error-completion call at 0x6434 keeps it. */
        result = dcs63e8_call1(DCS63E8_QUEUE_COMPLETE, 0xE506u, 1u,
                               0x800D643Cu, sp, 0);
    } else {
        gaddr active = queue_address;
        W32(active + 8u) -= chunk_count;
        W32(active + 0xCu) += chunk_count * 2u;

        const uint16_t total = H16(DCS63E8_STATE + 4u);
        const uint16_t cursor = (uint16_t)(H16(DCS63E8_STATE + 6u) + chunk_count);
        H16(DCS63E8_STATE + 6u) = cursor;
        chunk_count = cursor < total ? (uint32_t)(total - cursor) : total;
        if (cursor >= total)
            H16(DCS63E8_STATE + 6u) = 0u;

        const uint16_t mode = H16(DCS63E8_STATE);
        if ((mode & 1u) == 0u) {
            result = dcs63e8_call1(DCS63E8_FIFO_CLEAR, chunk_count, 0u,
                                   0x800D6538u, sp, 0);
        } else if ((mode & 2u) != 0u) {
            result = dcs63e8_start_timer(DCS63E8_TIMER_STEP,
                                         active, 0x3D090u, sp);
        } else {
            uint64_t allocation_a0 = (uint64_t)(int64_t)(int32_t)DCS63E8_STATE;
            if (W32(active + 8u) == 0u) {
                allocation_a0 = (uint64_t)(int64_t)(int32_t)queue_address;
                gdl_guest_regs installed_regs = { 0 };
                gdl_guest_regs popped_regs = { 0 };
                const uint64_t installed = dcs63e8_call1(
                    DCS63E8_QUEUE_INSTALL, active, 0u, 0x800D64F0u,
                    sp, &installed_regs);
                const uint64_t popped = dcs63e8_call1_full(
                    DCS63E8_POP2, installed_regs.a64[0],
                    installed, 0x800D64F8u, sp, &popped_regs);
                active = (gaddr)popped;
                if (active == 0u) {
                    result = dcs63e8_start_timer(
                        DCS63E8_TIMER_RETRY, 0u, 0x2000u, sp);
                    goto done;
                }
                if (W32(active + 8u) == 0u) {
                    const uint64_t cleared = dcs63e8_call1(
                        DCS63E8_FIFO_CLEAR, chunk_count, 0u,
                        0x800D6554u, sp, 0);
                    result = dcs63e8_call1(DCS63E8_QUEUE_COMPLETE,
                                           0u, cleared, 0x800D655Cu,
                                           sp, 0);
                    goto done;
                }
                allocation_a0 = popped_regs.a64[0];
            }

            const uint32_t active_length = W32(active + 8u);
            const uint64_t allocated = dcs63e8_call1_full(
                DCS63E8_ALLOC, allocation_a0,
                (uint64_t)(int64_t)(int32_t)active_length,
                0x800D656Cu, sp, 0);
            const gaddr node = (gaddr)allocated;
            if (node == 0u) {
                result = dcs63e8_call1(DCS63E8_QUEUE_COMPLETE,
                                       0xE507u, allocated, 0x800D6638u,
                                       sp, 0);
            } else {
                const int32_t signed_length = (int32_t)active_length;
                const uint32_t processed = signed_length < (int32_t)chunk_count
                                               ? active_length : chunk_count;
                W32(node + 0x4Cu) = processed;
                H16(node + 0x2Eu) = 5u;
                W32(node + 0x0Cu) = 0x800D63E8u;
                W32(node + 0x1Cu) = DCS63E8_TIMEOUT;
                W32(node + 0x28u) = 0u;
                W32(node + 0x10u) = node;
                W32(node + 0x58u) = queue_source;
                W32(node + 0x5Cu) = active;
                W32(node + 0x20u) = node;
                W32(node + 0x24u) = 0x7D00u;
                W32(node + 0x54u) = W32(active + 0x10u) +
                                     W32(active + 0x0Cu);
                (void)dcs63e8_call1(DCS63E8_PUSH_PARK, node, 0x7D00u,
                                    0x800D65E4u, sp, 0);

                const uint16_t state_count = H16(DCS63E8_STATE + 4u);
                if (chunk_count != state_count) {
                    const uint8_t port_control = gdl_hw_read8(DCS63E8_PORT_CTRL);
                    const uint8_t updated_control = (uint8_t)(port_control & 0xFDu);
                    gdl_hw_write8(DCS63E8_PORT_CTRL,
                                  updated_control);
                    result = dcs63e8_call1(DCS63E8_SERVICE_SEND,
                                           node, updated_control,
                                           0x800D6610u, sp, 0);
                } else {
                    const uint8_t port_control = gdl_hw_read8(DCS63E8_PORT_CTRL);
                    const uint8_t updated_control = (uint8_t)(port_control | 2u);
                    gdl_hw_write8(DCS63E8_PORT_CTRL,
                                  updated_control);
                    result = updated_control;
                }
            }
        }
    }

done:
    /* The original epilogue reloads these words with LW, sign-extending each. */
    gdl_guest_gpr_out_set(16u,
        (uint64_t)(int64_t)(int32_t)W32(sp + 0x10u));
    gdl_guest_gpr_out_set(17u,
        (uint64_t)(int64_t)(int32_t)W32(sp + 0x14u));
    gdl_guest_gpr_out_set(18u,
        (uint64_t)(int64_t)(int32_t)W32(sp + 0x18u));
    gdl_guest_gpr_out_set(19u,
        (uint64_t)(int64_t)(int32_t)W32(sp + 0x1Cu));
    gdl_guest_gpr_out_set(31u,
        (uint64_t)(int64_t)(int32_t)W32(sp + 0x20u));
    gdl_guest_frame_release();
    return result;
}

#undef H16
#undef W32
