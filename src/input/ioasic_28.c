#include <stdint.h>
#include "input/ioasic.h"
#include "engine/gdl_engine.h"

#define IOASIC28_DELAY    0x80010F40u
#define IOASIC28_DCS_SEND 0x800D4168u
#define IOASIC28_CONTROL  0xA4A00012u
#define IOASIC28_STATUS   0xA4A00018u
#define IOASIC28_DATA     0xA4A01000u

extern void gdl_guest_idle(void);

static void ioasic28_guest_call(uint32_t fn, const uint64_t args[4])
{
    gdl_guest_regs regs = { 0 };
    for (uint32_t k = 0u; k < 4u; ++k)
        regs.a[k] = (uint32_t)args[k];
    regs.a64_mask = 0u;
    gdl_guest_call(fn, &regs);
}

static uint32_t ioasic28_wait_reply(gaddr status_address)
{
    volatile uint32_t *status = (volatile uint32_t *)gdl_host(status_address);
    for (;;) {
        /* Mirrors the raw DV_IDLE hook before each load at 0x800D4038 / 0x800D40C0. */
        gdl_guest_idle();
        const uint32_t observed = *status;
        if (observed != 0u)
            return observed;
    }
}

static uint16_t ioasic28_next_pattern(uint16_t value)
{
    const uint16_t high = value & 0xFF00u;
    const uint16_t low = (value + 1u) & 0x00FFu;
    return (uint16_t)((high - 0x0100u) | low);
}

/* 0x800D3EE8: qualify the DCS test port, exercise three data patterns, then check 1,024 monitor replies. */
uint32_t ioasic_800d3ee8(void)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    const uint64_t delay_args[4] = { 1000u, 0u, 0u, 0u };
    uint32_t result = 1u;
    uint16_t value;
    gaddr frame = gdl_guest_frame(0x80u);

    value = gdl_hw_read16(IOASIC28_CONTROL);
    gdl_hw_write16(IOASIC28_CONTROL, (uint16_t)(value | 0x000Au));
    value = gdl_hw_read16(IOASIC28_CONTROL);
    gdl_hw_write16(IOASIC28_CONTROL, (uint16_t)(value & 0xFFFBu));
    ioasic28_guest_call(IOASIC28_DELAY, delay_args);
    value = gdl_hw_read16(IOASIC28_CONTROL);
    gdl_hw_write16(IOASIC28_CONTROL, (uint16_t)(value | 0x0004u));

    value = gdl_hw_read16(IOASIC28_STATUS);
    if ((value & 0x0038u) != 0x0008u)
        goto done;

    gdl_hw_write16(IOASIC28_DATA, 1u);
    value = gdl_hw_read16(IOASIC28_STATUS);
    if ((value & 0x0038u) != 0u) {
        result = 2u;
        goto done;
    }

    for (uint32_t k = 0u; k < 0x100u; ++k)
        gdl_hw_write16(IOASIC28_DATA, (uint16_t)(k + 2u));
    value = gdl_hw_read16(IOASIC28_STATUS);
    if ((value & 0x0038u) != 0x0010u) {
        result = 3u;
        goto done;
    }

    for (uint32_t data = 0x0102u; data <= 0x0200u; ++data)
        gdl_hw_write16(IOASIC28_DATA, (uint16_t)data);
    value = gdl_hw_read16(IOASIC28_STATUS);
    if ((value & 0x0038u) != 0x0030u) {
        result = 4u;
        goto done;
    }

    for (uint32_t k = 0u; k < 0x200u; ++k) {
        const uint64_t args[4] = { frame + 0x60u, 1u, frame + 0x10u, 0u };
        IA_U16(frame + 0x60u) = 0x00EAu;
        IA_U32(frame + 0x2Cu) = 0u;
        ioasic28_guest_call(IOASIC28_DCS_SEND, args);
        if (ioasic28_wait_reply(frame + 0x24u) != 1u) {
            result = 5u;
            goto done;
        }
    }

    {
        uint16_t pattern = 0u;
        for (uint32_t k = 0u; k < 0x200u; ++k) {
            gdl_hw_write16(IOASIC28_DATA, pattern);
            pattern = ioasic28_next_pattern(pattern);
        }
    }

    {
        uint16_t expected = 0u;
        for (uint32_t k = 0u; k < 0x200u; ++k) {
            const uint64_t args[4] = { frame + 0x62u, 1u, frame + 0x38u, 0u };
            uint16_t received;
            uint16_t expected_high;
            uint16_t expected_low;
            IA_U16(frame + 0x62u) = 0x00EAu;
            IA_U32(frame + 0x54u) = 0u;
            ioasic28_guest_call(IOASIC28_DCS_SEND, args);
            if (ioasic28_wait_reply(frame + 0x4Cu) != 1u) {
                result = 5u;
                goto done;
            }
            received = IA_U16(frame + 0x50u);
            expected_high = expected & 0xFF00u;
            expected_low = expected & 0x00FFu;
            if ((received & 0xFF00u) != expected_high &&
                (received & 0x00FFu) != expected_low) {
                result = 6u;
                goto done;
            }
            if ((received & 0xFF00u) != expected_high) {
                result = 7u;
                goto done;
            }
            if ((received & 0x00FFu) != expected_low) {
                result = 8u;
                goto done;
            }
            expected = ioasic28_next_pattern(expected);
        }
    }

    result = 0u;
done:
    gdl_guest_frame_release();
    return result;
}
