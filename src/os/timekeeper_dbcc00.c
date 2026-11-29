#include <stdint.h>

#include "engine/gdl_engine.h"
#include "gdl_guest.h"
#include "os/timekeeper_conversion.h"

#define TIMEKEEPER_DBCC00_SET_STATUS UINT32_C(0x800111C8)
#define TIMEKEEPER_DBCC00_PORT UINT32_C(0xA4206000)
#define TIMEKEEPER_DBCC00_CONTROL UINT32_C(0xA4607FF8)
#define TIMEKEEPER_DBCC00_CENTURY UINT32_C(0xA4607FF1)
#define TIMEKEEPER_DBCC00_YEAR UINT32_C(0xA4607FFF)
#define TIMEKEEPER_DBCC00_MONTH UINT32_C(0xA4607FFE)
#define TIMEKEEPER_DBCC00_MDAY UINT32_C(0xA4607FFD)
#define TIMEKEEPER_DBCC00_WDAY UINT32_C(0xA4607FFC)
#define TIMEKEEPER_DBCC00_HOUR UINT32_C(0xA4607FFB)
#define TIMEKEEPER_DBCC00_MINUTE UINT32_C(0xA4607FFA)
#define TIMEKEEPER_DBCC00_SECOND UINT32_C(0xA4607FF9)

static uint64_t timekeeper_dbcc00_set_status(uint64_t value)
{
    gdl_guest_regs regs = {0};
    regs.a[0] = (uint32_t)value;
    regs.a64[0] = value;
    regs.a64_mask = 0x01u;
    gdl_guest_call(TIMEKEEPER_DBCC00_SET_STATUS, &regs);
    return regs.v0_64;
}

static uint64_t timekeeper_dbcc00_sign_extend_word(int32_t value)
{
    return (uint64_t)(int64_t)value;
}

static void timekeeper_dbcc00_write_bcd(uint32_t address, int32_t value)
{
    const uint64_t bcd =
        timekeeper_800db95c(timekeeper_dbcc00_sign_extend_word(value));
    gdl_hw_write8(TIMEKEEPER_DBCC00_PORT, 0u);
    gdl_hw_write8(address, (uint8_t)bcd);
}

/* 0x800DBC00 writes the caller's signed tm fields to the RTC as byte stores.
 * The A420 latch clear precedes every A460 data byte. SetStatus brackets the
 * transaction; its first full r2 is retained for the restore call. */
uint64_t timekeeper_800dbc00(uint64_t tuple_address)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    (void)gdl_guest_frame(0x28u);
    const gaddr tuple = (gaddr)tuple_address;
    const uint64_t saved_status = timekeeper_dbcc00_set_status(0x7F00u);

    gdl_hw_write8(TIMEKEEPER_DBCC00_PORT, 0u);
    gdl_hw_write8(TIMEKEEPER_DBCC00_CONTROL, 0x80u);

    const int32_t year = GVAR(int32_t, tuple + 0x14u);
    const int32_t year_century = year / 100 + 0x13;
    const int32_t year_low = year - (year / 100) * 100;
    timekeeper_dbcc00_write_bcd(TIMEKEEPER_DBCC00_CENTURY, year_century);
    timekeeper_dbcc00_write_bcd(TIMEKEEPER_DBCC00_YEAR, year_low);

    const int32_t month =
        (int32_t)((uint32_t)GVAR(int32_t, tuple + 0x10u) + 1u);
    timekeeper_dbcc00_write_bcd(TIMEKEEPER_DBCC00_MONTH, month);
    timekeeper_dbcc00_write_bcd(TIMEKEEPER_DBCC00_MDAY,
                                 GVAR(int32_t, tuple + 0x0Cu));
    timekeeper_dbcc00_write_bcd(TIMEKEEPER_DBCC00_WDAY,
                                 (int32_t)((uint32_t)GVAR(int32_t, tuple + 0x18u) + 1u));
    timekeeper_dbcc00_write_bcd(TIMEKEEPER_DBCC00_HOUR,
                                 GVAR(int32_t, tuple + 0x08u));
    timekeeper_dbcc00_write_bcd(TIMEKEEPER_DBCC00_MINUTE,
                                 GVAR(int32_t, tuple + 0x04u));
    timekeeper_dbcc00_write_bcd(TIMEKEEPER_DBCC00_SECOND,
                                 GVAR(int32_t, tuple + 0x00u));

    gdl_hw_write8(TIMEKEEPER_DBCC00_PORT, 0u);
    gdl_hw_write8(TIMEKEEPER_DBCC00_CONTROL, 0u);
    (void)timekeeper_dbcc00_set_status(saved_status);
    gdl_guest_frame_release();
    return 0u;
}
