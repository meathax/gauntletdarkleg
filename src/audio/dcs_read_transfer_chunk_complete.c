/* Callback installed by FUN_800D57A0 after a successful read-transfer post. */
#include "audio/dcs_read_transfer_chunk_complete.h"
#include "engine/gdl_engine.h"

#define W32(a) GVAR(uint32_t, (a))
#define H16(a) GVAR(uint16_t, (a))

enum {
    DTRC_ALLOC = 0x800D6BF8u,
    DTRC_POST = 0x800D6D44u,
    DTRC_ASYNC_ERROR = 0x800D50F8u,
    DTRC_NEXT_CALLBACK = 0x800D5A48u,
    DTRC_TIMEOUT_CALLBACK = 0x800D6B24u,
    DTRC_STATE = 0x8020E24Cu,
    DTRC_TIMER_STATE = 0x8020E250u,
    DTRC_FORMAT = 0x8020E26Cu,
    DTRC_CHECKSUM = 0x8020E28Cu,
    DTRC_ERROR_STATUS = 0xEB05u,
    DTRC_ERROR_ALLOC = 0xEF0Eu
};

static uint64_t dtrc_call0(uint32_t function)
{
    gdl_guest_regs regs = { 0 };
    gdl_guest_call(function, &regs);
    return regs.v0_64;
}

static uint64_t dtrc_call1(uint32_t function, uint64_t a0)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = (uint32_t)a0;
    regs.a64[0] = a0;
    regs.a64_mask = 1u;
    gdl_guest_call(function, &regs);
    return regs.v0_64;
}

static uint64_t dtrc_call3(uint32_t function, uint64_t a0,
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

static uint64_t dtrc_async_error(uint64_t source, uint32_t error)
{
    return dtrc_call3(DTRC_ASYNC_ERROR, source, 2u, error);
}

static void dtrc_set_timer_state(void)
{
    W32(DTRC_STATE) = W32(DTRC_TIMER_STATE);
}

static uint64_t dtrc_body(uint64_t source64)
{
    const gaddr source = (gaddr)source64;

    if ((uint8_t)W32(source + 0x14u) != 0u) {
        dtrc_set_timer_state();
        return dtrc_async_error(source64, DTRC_ERROR_STATUS);
    }

    const uint64_t allocation64 = dtrc_call0(DTRC_ALLOC);
    if (allocation64 == 0u) {
        dtrc_set_timer_state();
        return dtrc_async_error(source64, DTRC_ERROR_ALLOC);
    }

    const gaddr entry = (gaddr)allocation64;
    const uint32_t length = W32(source + 0x18u);
    const gaddr descriptor = W32(source + 0x20u);
    const int32_t count = (int32_t)length / 2;
    const uint32_t mode = W32(DTRC_FORMAT);
    uint32_t cursor = W32(descriptor + 0x10u);

    if (mode == 0u) {
        for (int32_t i = 0; i < count; ++i) {
            const uint16_t value = H16(cursor);
            const uint16_t converted = (uint16_t)((value >> 8) | (value << 8));
            H16(cursor) = converted;
            H16(DTRC_CHECKSUM) = (uint16_t)(H16(DTRC_CHECKSUM) + converted);
            cursor += 2u;
        }
    } else {
        for (int32_t i = 0; i < count; ++i) {
            H16(DTRC_CHECKSUM) = (uint16_t)(H16(DTRC_CHECKSUM) + H16(cursor));
            cursor += 2u;
        }
    }

    /* Raw reloads the byte length after the in-place halfword loop. */
    const uint32_t cursor_length = W32(source + 0x18u);
    const uint32_t new_cursor = W32(descriptor + 8u) + cursor_length;
    const uint32_t total = W32(descriptor + 4u);
    W32(descriptor + 0x0Cu) = 0u;
    W32(descriptor + 8u) = new_cursor;
    if ((int32_t)new_cursor < (int32_t)total) {
        W32(entry + 0x28u) = 0u;
    } else {
        W32(entry + 0x28u) = 1u;
        H16(entry + 0x2Eu) = 3u;
    }

    const uint32_t reply_or_source = W32(source + 0x24u);
    W32(entry + 0x0Cu) = DTRC_NEXT_CALLBACK;
    W32(entry + 0x10u) = (uint32_t)allocation64;
    W32(entry + 0x5Cu) = (uint32_t)source64;
    W32(entry + 0x1Cu) = DTRC_TIMEOUT_CALLBACK;
    W32(entry + 0x20u) = (uint32_t)allocation64;
    W32(entry + 0x24u) = 0x2EE00u;
    W32(entry + 0x4Cu) = (uint32_t)count;
    W32(entry + 0x58u) = reply_or_source;

    /* Raw stores this reloaded descriptor pointer in the Post JAL delay slot. */
    W32(entry + 0x54u) = W32(descriptor + 0x10u);
    return dtrc_call1(DTRC_POST, allocation64);
}

uint64_t DcsReadTransferChunkComplete(uint64_t source)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    (void)gdl_guest_frame(0x18u);
    const uint64_t result = dtrc_body(source);
    gdl_guest_frame_release();
    return result;
}
