#include <stdint.h>

#include "engine/gdl_engine.h"
#include "gdl_guest.h"
#include "os/timekeeper_conversion.h"

#define TIMEKEEPER_DBFAC_MONTH_TABLE UINT32_C(0x8014B2A8)

static uint64_t timekeeper_dbfac_sign_extend_word(int32_t value)
{
    return (uint64_t)(int64_t)value;
}

/* 0x800DBFAC reads the one-based month and packed-BCD year from the caller's
 * date object. Its 12-word month-length table is file-backed ELF data at
 * 0x8014B2A8 (file offset 0x14B34C), loaded as 31,28,31,30,31,30,31,31,30,
 * 31,30,31. */
uint64_t timekeeper_800dbfac(uint64_t date_address)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    (void)gdl_guest_frame(0x18u);
    const gaddr date = (gaddr)date_address;
    const int32_t month = GVAR(int32_t, date + 0x2Cu);
    const uint32_t month_index = (uint32_t)month - 1u;
    int32_t days = GVAR(int32_t,
                        TIMEKEEPER_DBFAC_MONTH_TABLE + month_index * 4u);

    if (month_index == 1u) {
        const int32_t packed_year = GVAR(int32_t, date + 0x7Cu);
        const uint32_t year = (uint32_t)timekeeper_800db8f8(
            timekeeper_dbfac_sign_extend_word(packed_year));
        if ((year & 3u) == 0u &&
            ((year % 100u) != 0u || (year % 400u) == 0u))
            days = (int32_t)((uint32_t)days + 1u);
    }

    gdl_guest_frame_release();
    return (uint64_t)(int64_t)days;
}
