#include <stdint.h>

#include "engine/gdl_engine.h"
#include "gdl_guest.h"
#include "os/timekeeper_watchdog.h"
#ifdef GDL_NATIVE_SAVE_KERNEL
#include "native_save_kernel.h"
#endif

#define TIMEKEEPER_DB430_SET_STATUS 0x800111C8u
#define TIMEKEEPER_DB430_PORT_START 0xA4206000u
#define TIMEKEEPER_DB430_PORT_FINISH 0xA4207000u
#define TIMEKEEPER_DB430_RTC 0xA4607FF7u

static int64_t timekeeper_db430_signed(uint64_t bits)
{
    if ((bits & UINT64_C(0x8000000000000000)) == 0u)
        return (int64_t)bits;
    return -1 - (int64_t)~bits;
}

static uint64_t timekeeper_db430_set_status(uint64_t value)
{
    gdl_guest_regs regs = {0};
    regs.a[0] = (uint32_t)value;
    regs.a64[0] = value;
    regs.a64_mask = 1u;
    gdl_guest_call(TIMEKEEPER_DB430_SET_STATUS, &regs);
    return regs.v0_64;
}

static uint8_t timekeeper_db430_interval_byte(uint64_t interval)
{
    const int64_t signed_input = timekeeper_db430_signed(interval);
    if (signed_input == 0)
        return 0x80u;

    int64_t bounded = signed_input;
    if (bounded < 125)
        bounded = 125;
    if (bounded > 124000)
        bounded = 124000;

    uint32_t unit_code;
    uint32_t count;
    if (bounded < 1800) {
        unit_code = 0u;
        count = (uint32_t)((bounded + 61) / 62);
    } else if (bounded < 7000) {
        unit_code = 1u;
        count = (uint32_t)((bounded + 249) / 250);
    } else if (bounded < 31000) {
        unit_code = 2u;
        count = (uint32_t)((bounded + 999) / 1000);
    } else {
        unit_code = 3u;
        count = (uint32_t)((bounded + 3999) / 4000);
    }

    if (count >= 32u)
        count = 31u;
    if (count == 0u)
        count = 1u;
    return (uint8_t)(0x80u | (count << 2) | unit_code);
}

/*
 * 0x800DB430, raw extent [0x800DB430,0x800DB5B8): the signed 64-bit entry
 * value is clamped, converted to a tier/count byte using MIPS word arithmetic,
 * then written through the exact seven-byte hardware sequence. The status
 * helper is delegated with its 0x7F00 and returned-status arguments; this
 * recovery proves the caller boundary and CP0 model used by the verifier, not
 * the helper's complete live/native callback behavior.
 */
uint64_t timekeeper_800db430(uint64_t interval)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
#ifdef GDL_NATIVE_SAVE_KERNEL
    if (gdl_native_services_enabled()) {
        const uint8_t byte = timekeeper_db430_interval_byte(interval);
        const uint64_t old = gdl_native_interrupt_mask_swap(0x7f00u);
        const int ok =
            gdl_native_bus_write(TIMEKEEPER_DB430_PORT_START, 1u, 0u) &&
            gdl_native_bus_write(TIMEKEEPER_DB430_RTC + 1u, 1u, 0u) &&
            gdl_native_bus_write(TIMEKEEPER_DB430_PORT_START, 1u, 0u) &&
            gdl_native_bus_write(TIMEKEEPER_DB430_RTC + 2u, 1u, 0x7fu) &&
            gdl_native_bus_write(TIMEKEEPER_DB430_PORT_START, 1u, 0u) &&
            gdl_native_bus_write(TIMEKEEPER_DB430_RTC, 1u, byte);
        (void)gdl_native_interrupt_mask_swap(old);
        (void)gdl_native_bus_write(TIMEKEEPER_DB430_PORT_FINISH, 1u, 0u);
        return ok ? 0u : UINT64_MAX;
    }
#endif
    /* ORACLE-ONLY: raw helper calls are retained solely for lockstep proof. */
    const gaddr frame = gdl_guest_frame(0x20u);
    (void)frame;

    const uint8_t interval_byte = timekeeper_db430_interval_byte(interval);
    const uint64_t old_status = timekeeper_db430_set_status(0x7F00u);

    gdl_hw_write8(TIMEKEEPER_DB430_PORT_START, 0u);
    gdl_hw_write8(TIMEKEEPER_DB430_RTC + 1u, 0u);
    gdl_hw_write8(TIMEKEEPER_DB430_PORT_START, 0u);
    gdl_hw_write8(TIMEKEEPER_DB430_RTC + 2u, 0x7Fu);
    gdl_hw_write8(TIMEKEEPER_DB430_PORT_START, 0u);
    gdl_hw_write8(TIMEKEEPER_DB430_RTC, interval_byte);

    (void)timekeeper_db430_set_status(old_status);
    gdl_hw_write8(TIMEKEEPER_DB430_PORT_FINISH, 0u);

    gdl_guest_frame_release();
    return 0u;
}
