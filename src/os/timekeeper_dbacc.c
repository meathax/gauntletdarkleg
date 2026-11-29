#include <stdint.h>

#include "engine/gdl_engine.h"
#include "gdl_guest.h"
#include "os/timekeeper_conversion.h"
#include "os/timekeeper_rtc.h"

#define TIMEKEEPER_DBACC_SET_STATUS 0x800111C8u
#define TIMEKEEPER_DBACC_RTC_BASE 0xA4600000u
#define TIMEKEEPER_DBACC_PORT 0xA4206000u
#define TIMEKEEPER_DBACC_CONTROL (TIMEKEEPER_DBACC_RTC_BASE + 0x7FF8u)
#define TIMEKEEPER_DBACC_SECONDS (TIMEKEEPER_DBACC_RTC_BASE + 0x7FF9u)
#define TIMEKEEPER_DBACC_MINUTE (TIMEKEEPER_DBACC_RTC_BASE + 0x7FFAu)
#define TIMEKEEPER_DBACC_HOUR (TIMEKEEPER_DBACC_RTC_BASE + 0x7FFBu)
#define TIMEKEEPER_DBACC_WEEKDAY (TIMEKEEPER_DBACC_RTC_BASE + 0x7FFCu)
#define TIMEKEEPER_DBACC_DATE (TIMEKEEPER_DBACC_RTC_BASE + 0x7FFDu)
#define TIMEKEEPER_DBACC_MONTH (TIMEKEEPER_DBACC_RTC_BASE + 0x7FFEu)
#define TIMEKEEPER_DBACC_YEAR (TIMEKEEPER_DBACC_RTC_BASE + 0x7FFFu)
#define TIMEKEEPER_DBACC_CENTURY (TIMEKEEPER_DBACC_RTC_BASE + 0x7FF1u)

static uint64_t timekeeper_dbacc_set_status(uint64_t value)
{
    gdl_guest_regs regs = {0};
    regs.a[0] = (uint32_t)value;
    regs.a64[0] = value;
    regs.a64_mask = 0x01u;
    gdl_guest_call(TIMEKEEPER_DBACC_SET_STATUS, &regs);
    return regs.v0_64;
}

static uint32_t timekeeper_dbacc_read_bcd(uint32_t address)
{
    return (uint32_t)timekeeper_800db8f8(gdl_hw_read8(address));
}

/* 0x800DBACC, raw extent [0x800DBACC,0x800DBC00). The two catalogue callers
 * pass live stack tuples (DBDCC+0x78 and DC1E8+0x10). This models that valid
 * guest-RAM pointer domain, calls the recovered DB620/DB8F8 children, preserves
 * the original MMIO read order and delay-slot field-store order, and returns
 * the status-helper result only on the raw null-tuple path. */
uint64_t timekeeper_800dbacc(uint64_t tuple_address)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    (void)gdl_guest_frame(0x28u);
    if (tuple_address == 0u) {
        gdl_guest_frame_release();
        return 1u;
    }

    const gaddr tuple = (gaddr)tuple_address;
    (void)timekeeper_800db620();
    const uint64_t saved_status = timekeeper_dbacc_set_status(0x7F00u);

    gdl_hw_write8(TIMEKEEPER_DBACC_PORT, 0u);
    gdl_hw_write8(TIMEKEEPER_DBACC_CONTROL, 0x40u);
    const uint8_t century = gdl_hw_read8(TIMEKEEPER_DBACC_CENTURY);
    const uint8_t year = gdl_hw_read8(TIMEKEEPER_DBACC_YEAR);
    const uint32_t full_year = (uint32_t)timekeeper_800db8f8(
        ((uint64_t)century << 8) | year);
    GVAR(uint32_t, tuple + 0x14u) = full_year - 1900u;

    const uint32_t month = timekeeper_dbacc_read_bcd(TIMEKEEPER_DBACC_MONTH);
    GVAR(uint32_t, tuple + 0x10u) = month - 1u;

    const uint32_t date = timekeeper_dbacc_read_bcd(TIMEKEEPER_DBACC_DATE);
    GVAR(uint32_t, tuple + 0x0Cu) = date;

    const uint8_t weekday = gdl_hw_read8(TIMEKEEPER_DBACC_WEEKDAY);
    const uint32_t hour = timekeeper_dbacc_read_bcd(TIMEKEEPER_DBACC_HOUR);
    GVAR(uint32_t, tuple + 0x18u) = (uint32_t)weekday - 1u;
    GVAR(uint32_t, tuple + 0x08u) = hour;

    const uint32_t minute = timekeeper_dbacc_read_bcd(TIMEKEEPER_DBACC_MINUTE);
    GVAR(uint32_t, tuple + 0x04u) = minute;

    const uint32_t seconds = timekeeper_dbacc_read_bcd(TIMEKEEPER_DBACC_SECONDS);
    GVAR(uint32_t, tuple + 0x00u) = seconds;
    GVAR(uint32_t, tuple + 0x20u) = 0u;
    GVAR(uint32_t, tuple + 0x1Cu) = 0u;

    gdl_hw_write8(TIMEKEEPER_DBACC_PORT, 0u);
    gdl_hw_write8(TIMEKEEPER_DBACC_CONTROL, 0u);
    (void)timekeeper_dbacc_set_status(saved_status);
    gdl_guest_frame_release();
    return 0u;
}
