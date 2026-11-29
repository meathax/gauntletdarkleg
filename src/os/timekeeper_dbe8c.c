#include <stdint.h>

#include "gdl_guest.h"
#include "os/timekeeper_conversion.h"

#define TIMEKEEPER_DBE8C_BCD UINT32_C(0x800DB8F8)
#define TIMEKEEPER_DBE8C_TO_SECONDS UINT32_C(0x800DB9EC)
#define TIMEKEEPER_DBE8C_CALENDAR UINT32_C(0x8011A1C8)
#define TIMEKEEPER_DBE8C_RENDER UINT32_C(0x800DF8A8)
#define TIMEKEEPER_DBE8C_TEXT UINT32_C(0x800DF4D4)
#define TIMEKEEPER_DBE8C_MONTH_TABLE UINT32_C(0x8014B270)
#define TIMEKEEPER_DBE8C_FALLBACK_TEXT UINT32_C(0x8014B454)

static gdl_guest_regs timekeeper_dbe8c_call4(gaddr fn,
                                              uint32_t a0,
                                              uint32_t a1,
                                              uint32_t a2,
                                              uint32_t a3,
                                              uint32_t a64_mask,
                                              uint64_t a2_64,
                                              uint64_t a3_64)
{
    gdl_guest_regs regs = {0};
    regs.a[0] = a0;
    regs.a[1] = a1;
    regs.a[2] = a2;
    regs.a[3] = a3;
    regs.a64[0] = (uint64_t)(int64_t)(int32_t)a0;
    regs.a64[1] = (uint64_t)(int64_t)(int32_t)a1;
    regs.a64[2] = a2_64;
    regs.a64[3] = a3_64;
    regs.a64_mask = a64_mask;
    regs.capture_a64 = 1u;
    gdl_guest_call(fn, &regs);
    return regs;
}

static uint32_t timekeeper_dbe8c_bcd_word(uint32_t word)
{
    gdl_guest_regs regs = timekeeper_dbe8c_call4(
        TIMEKEEPER_DBE8C_BCD, word, 0u, 0u, 0u, 0u, 0u, 0u);
    return regs.v0;
}

/* 0x800DBE8C [0x800DBE8C,0x800DBFAC): converts the six editable date/time
 * fields into a calendar record, then routes the copied tm_wday at frame+0x28
 * through the original seven-entry text table and callback. */
uint64_t timekeeper_800dbe8c(uint64_t output_address,
                             uint64_t unused_a1,
                             uint64_t state_address,
                             uint64_t unused_a3)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    (void)unused_a1;
    (void)unused_a3;
    const gaddr frame = gdl_guest_frame(0x50u);
    const gaddr output = (gaddr)output_address;
    const gaddr state = (gaddr)state_address;

    uint32_t value = timekeeper_dbe8c_bcd_word(
        GVAR(uint32_t, state + 0x7Cu));
    GVAR(uint32_t, frame + 0x24u) = value - UINT32_C(0x76C);
    GVAR(uint32_t, frame + 0x20u) =
        GVAR(uint32_t, state + 0x2Cu) - 1u;
    GVAR(uint32_t, frame + 0x1Cu) =
        timekeeper_dbe8c_bcd_word(GVAR(uint32_t, state + 0x54u));
    GVAR(uint32_t, frame + 0x18u) =
        timekeeper_dbe8c_bcd_word(GVAR(uint32_t, state + 0xA4u));
    GVAR(uint32_t, frame + 0x14u) =
        timekeeper_dbe8c_bcd_word(GVAR(uint32_t, state + 0xCCu));
    GVAR(uint32_t, frame + 0x10u) =
        timekeeper_dbe8c_bcd_word(GVAR(uint32_t, state + 0xF4u));

    gdl_guest_regs regs = timekeeper_dbe8c_call4(
        TIMEKEEPER_DBE8C_TO_SECONDS, frame + 0x10u, 0u, 0u, 0u,
        0u, 0u, 0u);
    GVAR(uint32_t, frame + 0x38u) = regs.v0;

    regs = timekeeper_dbe8c_call4(
        TIMEKEEPER_DBE8C_CALENDAR, frame + 0x38u, 0u, 0u, 0u,
        0u, 0u, 0u);
    const gaddr calendar = regs.v0;
    for (uint32_t offset = 0u; offset < 0x24u; offset += 4u)
        GVAR(uint32_t, frame + 0x10u + offset) =
            GVAR(uint32_t, calendar + offset);

    const uint32_t state_a0 = (uint32_t)(int32_t)(int16_t)
        GVAR(uint16_t, state + 8u);
    const uint32_t state_a1 = (uint32_t)(int32_t)(int16_t)
        GVAR(uint16_t, state + 0xAu);
    const uint32_t state_a2 = GVAR(uint32_t, state);
    regs = timekeeper_dbe8c_call4(
        TIMEKEEPER_DBE8C_RENDER, state_a0, state_a1, state_a2, 0u,
        0u, 0u, 0u);

    const uint32_t selected = GVAR(uint32_t, frame + 0x28u);
    const int32_t scaled = (int32_t)(selected << 2);
    if (scaled < (int32_t)0x1Cu) {
        const uint32_t table = GVAR(uint32_t, TIMEKEEPER_DBE8C_MONTH_TABLE);
        const uint32_t text = table + (selected << 2);
        (void)timekeeper_dbe8c_call4(
            TIMEKEEPER_DBE8C_TEXT, text, 0u, regs.a[2], regs.a[3],
            UINT32_C(0xC), regs.a64[2], regs.a64[3]);
        const int64_t result = (int64_t)(int32_t)selected + 1;
        GVAR(uint32_t, output + 4u) = (uint32_t)result;
        gdl_guest_frame_release();
        return (uint64_t)result;
    }

    regs = timekeeper_dbe8c_call4(
        TIMEKEEPER_DBE8C_TEXT, TIMEKEEPER_DBE8C_FALLBACK_TEXT,
        UINT32_C(0x1000), regs.a[2], regs.a[3], UINT32_C(0xC),
        regs.a64[2], regs.a64[3]);
    gdl_guest_frame_release();
    return regs.v0_64;
}
