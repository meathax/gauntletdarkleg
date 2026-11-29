/* Continuation callback installed by FUN_800d5680 at 0x800D57A0. */
#include "audio/dcs_read_transfer_continue.h"
#include "engine/gdl_engine.h"

#define W32(a) GVAR(uint32_t, (a))
#define H16(a) GVAR(uint16_t, (a))

enum {
    DTRN_TIMER_STOP = 0x800C9270u,
    DTRN_FREE = 0x800D6CD0u,
    DTRN_ALLOC = 0x800D6BF8u,
    DTRN_ASYNC_ERROR = 0x800D50F8u,
    DTRN_POST = 0x800D6D44u,
    DTRN_NEXT_CALLBACK = 0x800D5A48u,
    DTRN_TIMEOUT_CALLBACK = 0x800D6B24u,
    DTRN_ERROR_STATUS = 0xF1F0u,
    DTRN_ERROR_ALLOC = 0xEF0Eu,
    DTRN_LAST_TIMER = 0x8020E24Cu,
    DTRN_TIMER_STATE = 0x8020E250u,
    DTRN_FORMAT = 0x8020E26Cu,
    DTRN_CHECKSUM = 0x8020E28Cu,
    DTRN_LENGTH_A = 0x8020E2A0u,
    DTRN_LENGTH_B = 0x8020E2A8u,
    DTRN_POST_STATE = 0x8020E264u
};

static uint64_t dtrn_sx32(uint32_t value)
{
    return (uint64_t)(int64_t)(int32_t)value;
}

static uint64_t dtrn_addiu32(uint64_t value, uint32_t immediate)
{
    return dtrn_sx32((uint32_t)value + immediate);
}

static uint64_t dtrn_addw(uint64_t left, uint64_t right)
{
    return dtrn_sx32((uint32_t)left + (uint32_t)right);
}

static uint32_t dtrn_sra32(uint32_t value, unsigned shift)
{
    return (uint32_t)((int32_t)value >> shift);
}

static uint64_t dtrn_call0(uint32_t function)
{
    gdl_guest_regs regs = { 0 };
    gdl_guest_call(function, &regs);
    return regs.v0_64;
}

static uint64_t dtrn_call1(uint32_t function, uint64_t a0)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = (uint32_t)a0;
    regs.a64[0] = a0;
    regs.a64_mask = 1u;
    gdl_guest_call(function, &regs);
    return regs.v0_64;
}

static uint64_t dtrn_call3(uint32_t function, uint64_t a0,
                           uint32_t a1, uint32_t a2)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = (uint32_t)a0;
    regs.a64[0] = a0;
    regs.a[1] = a1;
    regs.a64[1] = a1;
    regs.a[2] = a2;
    regs.a64[2] = a2;
    regs.a64_mask = 7u;
    gdl_guest_call(function, &regs);
    return regs.v0_64;
}

static uint64_t dtrn_error(uint64_t previous, uint32_t status, uint32_t code)
{
    return dtrn_call3(DTRN_ASYNC_ERROR, previous, status, code);
}

static uint64_t dtrn_body(uint64_t transaction64)
{
    const gaddr transaction = (gaddr)transaction64;

    /* ADDIU uses the low word and sign-extends the wrapped sum. */
    (void)dtrn_call1(DTRN_TIMER_STOP, dtrn_addiu32(transaction64, 0x14u));

    const uint16_t initial_status = H16(transaction + 0x30u);
    const uint64_t previous64 = dtrn_sx32(W32(transaction + 0x5Cu));
    if (initial_status != 1u) {
        const uint32_t timer_state = W32(DTRN_TIMER_STATE);
        const uint16_t error_status = H16(transaction + 0x30u);
        W32(DTRN_LAST_TIMER) = timer_state;
        (void)dtrn_call1(DTRN_FREE, transaction64);
        return dtrn_error(previous64, error_status, DTRN_ERROR_STATUS);
    }

    (void)dtrn_call1(DTRN_FREE, transaction64);
    const gaddr previous = (gaddr)previous64;
    const uint64_t request64 = dtrn_sx32(W32(previous + 0x20u));
    const gaddr request = (gaddr)request64;
    const uint64_t allocation64 = dtrn_call0(DTRN_ALLOC);
    if (allocation64 == 0u) {
        W32(DTRN_LAST_TIMER) = W32(DTRN_TIMER_STATE);
        return dtrn_error(previous64, 2u, DTRN_ERROR_ALLOC);
    }

    const gaddr entry = (gaddr)allocation64;
    uint32_t source_mode = 0u;
    const uint32_t initial_length = W32(request + 0x0Cu);
    if (initial_length == 0u) {
        W32(entry + 0x28u) = 0u;
        W32(entry + 0x24u) = 0x7D00u;
        W32(request + 0x08u) = 0u;
    } else {
        source_mode = W32(DTRN_FORMAT);
        uint64_t source64;
        if (source_mode != 0u) {
            source64 = dtrn_sx32(W32(request + 0x10u));
        } else {
            const int32_t index = (int16_t)H16(request + 0x02u);
            const uint32_t shifted = (uint32_t)index << 2;
            const uint64_t offset = dtrn_addiu32(dtrn_sx32(shifted), 0x86u);
            source64 = dtrn_addw(dtrn_sx32(W32(request + 0x10u)), offset);
        }

        const int32_t signed_length = (int32_t)W32(request + 0x0Cu);
        const int32_t boundary = (int32_t)W32(request + 0x04u);
        if (signed_length < boundary) {
            W32(entry + 0x28u) = 0u;
        } else {
            W32(entry + 0x28u) = 1u;
            H16(entry + 0x2Eu) = 3u;
        }
        W32(entry + 0x24u) = 0x2EE00u;

        const uint32_t count_length = W32(request + 0x0Cu);
        W32(entry + 0x54u) = (uint32_t)source64;
        W32(entry + 0x4Cu) = count_length >> 1;
        const uint32_t saved_length = W32(request + 0x0Cu);
        const uint32_t checksum_mode = W32(DTRN_FORMAT);
        W32(request + 0x0Cu) = 0u;
        W32(request + 0x08u) = saved_length;

        H16(DTRN_CHECKSUM) = 0u;
        const int32_t count = (int32_t)W32(entry + 0x4Cu);
        uint64_t cursor64 = source64;
        if (count > 0 && checksum_mode == 0u) {
            for (int32_t i = 0; i < count; ++i) {
                const uint16_t value = H16((gaddr)cursor64);
                const uint16_t swapped = (uint16_t)((value >> 8) | (value << 8));
                H16((gaddr)cursor64) = swapped;
                const uint16_t sum = H16(DTRN_CHECKSUM);
                H16(DTRN_CHECKSUM) = (uint16_t)(sum + swapped);
                cursor64 = dtrn_addiu32(cursor64, 2u);
            }
        } else if (count > 0) {
            for (int32_t i = 0; i < count; ++i) {
                const uint16_t sum = H16(DTRN_CHECKSUM);
                const uint16_t value = H16((gaddr)cursor64);
                H16(DTRN_CHECKSUM) = (uint16_t)(sum + value);
                cursor64 = dtrn_addiu32(cursor64, 2u);
            }
        }
    }

    W32(entry + 0x0Cu) = DTRN_NEXT_CALLBACK;
    W32(entry + 0x10u) = (uint32_t)allocation64;
    const uint32_t previous_reply = W32(previous + 0x24u);
    const uint32_t size_mode = W32(DTRN_FORMAT);
    W32(entry + 0x5Cu) = (uint32_t)previous64;
    W32(entry + 0x1Cu) = DTRN_TIMEOUT_CALLBACK;
    W32(entry + 0x20u) = (uint32_t)allocation64;
    W32(entry + 0x58u) = previous_reply;

    uint32_t half_length;
    if (size_mode == 0u) {
        half_length = W32(DTRN_LENGTH_A) >> 1;
    } else {
        half_length = (W32(DTRN_LENGTH_B) - W32(request + 0x04u)) >> 1;
    }

    const uint32_t request_end = W32(request + 0x04u);
    const uint32_t rounded_input = request_end + (request_end >> 31);
    const uint32_t rounded_half = dtrn_sra32(rounded_input, 1u);
    const uint32_t end = half_length + rounded_half - 1u;
    W32(entry + 0x38u) = 5u;
    W32(entry + 0x3Cu) = 0u;
    H16(entry + 0x42u) = (uint16_t)(half_length >> 16);
    H16(entry + 0x44u) = (uint16_t)half_length;
    H16(entry + 0x40u) = (uint16_t)W32(DTRN_POST_STATE);
    H16(entry + 0x46u) = (uint16_t)(end >> 16);
    /* The raw SH at 0x800D5A44 is the DcsPost JAL delay slot. */
    H16(entry + 0x48u) = (uint16_t)end;
    return dtrn_call1(DTRN_POST, allocation64);
}

uint64_t DcsReadTransferNextCallback(uint64_t transaction)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    (void)gdl_guest_frame(0x20u);
    const uint64_t result = dtrn_body(transaction);
    gdl_guest_frame_release();
    return result;
}
