#include <stdint.h>

#include "engine/gdl_engine.h"
#include "gdl_guest.h"
#include "os/timekeeper_rtc.h"

#define TIMEKEEPER_DB620_SET_STATUS 0x800111C8u
#define TIMEKEEPER_DB620_UNLOCK 0xA4206000u
#define TIMEKEEPER_DB620_RTC_BASE 0xA4600000u
#define TIMEKEEPER_DB620_CONTROL (TIMEKEEPER_DB620_RTC_BASE + 0x7FF8u)
#define TIMEKEEPER_DB620_SECONDS (TIMEKEEPER_DB620_RTC_BASE + 0x7FF9u)
#define TIMEKEEPER_DB620_YEAR (TIMEKEEPER_DB620_RTC_BASE + 0x7FFFu)
#define TIMEKEEPER_DB620_MONTH (TIMEKEEPER_DB620_RTC_BASE + 0x7FFEu)
#define TIMEKEEPER_DB620_DATE (TIMEKEEPER_DB620_RTC_BASE + 0x7FFDu)
#define TIMEKEEPER_DB620_WEEKDAY (TIMEKEEPER_DB620_RTC_BASE + 0x7FFCu)
#define TIMEKEEPER_DB620_HOUR (TIMEKEEPER_DB620_RTC_BASE + 0x7FFBu)
#define TIMEKEEPER_DB620_MINUTE (TIMEKEEPER_DB620_RTC_BASE + 0x7FFAu)
#define TIMEKEEPER_DB620_CENTURY (TIMEKEEPER_DB620_RTC_BASE + 0x7FF1u)

static uint64_t timekeeper_db620_set_status(uint64_t value)
{
    gdl_guest_regs regs = {0};
    regs.a[0] = (uint32_t)value;
    regs.a64[0] = value;
    regs.a64_mask = 0x01u;
    gdl_guest_call(TIMEKEEPER_DB620_SET_STATUS, &regs);
    return regs.v0_64;
}

static void timekeeper_db620_write(uint32_t address, uint8_t value)
{
    gdl_hw_write8(TIMEKEEPER_DB620_UNLOCK, 0u);
    gdl_hw_write8(address, value);
}

static int timekeeper_db620_bcd_byte(uint8_t value)
{
    return (value & 0x0Fu) < 10u;
}

static int timekeeper_db620_seconds_valid(uint8_t value)
{
    return timekeeper_db620_bcd_byte(value) && (value & 0xF0u) < 0x51u && value < 0x5Au;
}

static int timekeeper_db620_year_valid(uint8_t value)
{
    return timekeeper_db620_bcd_byte(value) && (value & 0xF0u) < 0x91u;
}

static int timekeeper_db620_month_valid(uint8_t value)
{
    return value != 0u && timekeeper_db620_bcd_byte(value) &&
           (value & 0xF0u) < 0x11u && value < 0x13u;
}

static int timekeeper_db620_date_valid(uint8_t value)
{
    return value != 0u && timekeeper_db620_bcd_byte(value) &&
           (value & 0xF0u) < 0x31u && value < 0x32u;
}

static int timekeeper_db620_weekday_valid(uint8_t value)
{
    return value != 0u && value < 8u;
}

static int timekeeper_db620_hour_valid(uint8_t value)
{
    return timekeeper_db620_bcd_byte(value) && (value & 0xF0u) < 0x21u && value < 0x24u;
}

static int timekeeper_db620_minute_valid(uint8_t value)
{
    return timekeeper_db620_bcd_byte(value) && (value & 0xF0u) < 0x51u && value < 0x5Au;
}

static int timekeeper_db620_century_valid(uint8_t value)
{
    return timekeeper_db620_bcd_byte(value) && (value & 0xF0u) < 0x91u;
}

/* 0x800DB620, raw extent [0x800DB620,0x800DB8F8). This follows only the
 * original ordered byte reads, BCD-range checks, per-write unlocks and status
 * calls; it makes no claim about physical RTC timing or silicon behavior. */
uint64_t timekeeper_800db620(void)
{
    (void)gdl_guest_frame(0x18u);
    const uint64_t saved_status = timekeeper_db620_set_status(0x7F00u);

    gdl_hw_write8(TIMEKEEPER_DB620_UNLOCK, 0u);
    gdl_hw_write8(TIMEKEEPER_DB620_CONTROL, 0x40u);

    uint8_t seconds = gdl_hw_read8(TIMEKEEPER_DB620_SECONDS);
    if ((seconds & 0x80u) != 0u) {
        seconds &= 0x7Fu;
        timekeeper_db620_write(TIMEKEEPER_DB620_SECONDS, seconds);
    }
    if (!timekeeper_db620_seconds_valid(seconds))
        timekeeper_db620_write(TIMEKEEPER_DB620_SECONDS, 0u);

    uint8_t year = gdl_hw_read8(TIMEKEEPER_DB620_YEAR);
    if (!timekeeper_db620_year_valid(year)) {
        year = 0x98u;
        timekeeper_db620_write(TIMEKEEPER_DB620_YEAR, year);
    }

    const uint8_t month = gdl_hw_read8(TIMEKEEPER_DB620_MONTH);
    if (!timekeeper_db620_month_valid(month))
        timekeeper_db620_write(TIMEKEEPER_DB620_MONTH, 1u);

    const uint8_t date = gdl_hw_read8(TIMEKEEPER_DB620_DATE);
    if (!timekeeper_db620_date_valid(date))
        timekeeper_db620_write(TIMEKEEPER_DB620_DATE, 1u);

    const uint8_t weekday = gdl_hw_read8(TIMEKEEPER_DB620_WEEKDAY);
    if (!timekeeper_db620_weekday_valid(weekday))
        timekeeper_db620_write(TIMEKEEPER_DB620_WEEKDAY, 1u);

    const uint8_t hour = gdl_hw_read8(TIMEKEEPER_DB620_HOUR);
    if (!timekeeper_db620_hour_valid(hour))
        timekeeper_db620_write(TIMEKEEPER_DB620_HOUR, 0u);

    const uint8_t minute = gdl_hw_read8(TIMEKEEPER_DB620_MINUTE);
    if (!timekeeper_db620_minute_valid(minute))
        timekeeper_db620_write(TIMEKEEPER_DB620_MINUTE, 0u);

    const uint8_t century = gdl_hw_read8(TIMEKEEPER_DB620_CENTURY);
    if (!timekeeper_db620_century_valid(century)) {
        const uint8_t current_year = gdl_hw_read8(TIMEKEEPER_DB620_YEAR);
        timekeeper_db620_write(TIMEKEEPER_DB620_CENTURY,
                               current_year < 0x98u ? 0x20u : 0x19u);
    }

    gdl_hw_write8(TIMEKEEPER_DB620_UNLOCK, 0u);
    gdl_hw_write8(TIMEKEEPER_DB620_CONTROL, 0u);
    const uint64_t restored_status = timekeeper_db620_set_status(saved_status);
    gdl_guest_frame_release();
    return restored_status;
}
