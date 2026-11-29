#include <stdint.h>

#include "engine/gdl_engine.h"
#include "gdl_guest.h"
#include "os/timekeeper_conversion.h"

#define TIMEKEEPER_DC05C_MONTH_NAMES UINT32_C(0x8014B2A4)

static uint64_t timekeeper_dc05c_sign_extend_word(int32_t value)
{
    return (uint64_t)(int64_t)value;
}

static uint64_t timekeeper_dc05c_date_limit(gaddr date)
{
    const int32_t word = GVAR(int32_t, date + 0x54u);
    return timekeeper_dc05c_sign_extend_word(word);
}

static void timekeeper_dc05c_set_day_warning(gaddr date, int enabled)
{
    uint16_t status = GVAR(uint16_t, date + 0x5Cu);
    if (enabled)
        status = (uint16_t)(status | UINT16_C(0x1000));
    else
        status = (uint16_t)(status & UINT16_C(0xEFFF));
    GVAR(uint16_t, date + 0x5Cu) = status;
}

/* 0x800DC05C validates one selected date/time field in the caller's state
 * block. The selector is normalized by the original ADDIU word operation;
 * its high input half does not survive that instruction. */
uint64_t timekeeper_800dc05c(uint64_t state_address, uint64_t command,
                             uint64_t date_address)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    (void)gdl_guest_frame(0x28u);
    const gaddr state = (gaddr)state_address;
    const gaddr date = (gaddr)date_address;
    uint64_t value = GVAR(uint8_t, state + 4u);
    const int32_t selector = (int32_t)((uint32_t)command - 1u);
    uint64_t result = 0u;

    if ((uint64_t)(int64_t)selector < 6u) {
        switch ((uint32_t)selector) {
        case 0u: {
            if (value == 0u)
                value = 12u;
            else if (value >= 13u)
                value = 1u;

            const uint64_t decimal_month = timekeeper_800db8f8(
                timekeeper_dc05c_sign_extend_word((int32_t)value));
            const uint32_t names = GVAR(uint32_t,
                                         TIMEKEEPER_DC05C_MONTH_NAMES);
            const uint32_t name_address = names +
                ((uint32_t)decimal_month - 1u) * 4u;
            GVAR(uint32_t, state + 4u) = (uint32_t)value;
            GVAR(uint32_t, state + 0x10u) = name_address;

            const uint64_t days = timekeeper_800dbfac(date_address);
            const uint64_t limit = timekeeper_dc05c_date_limit(date);
            if (days < limit) {
                timekeeper_dc05c_set_day_warning(date, 1);
                result = 1u;
            } else {
                timekeeper_dc05c_set_day_warning(date, 0);
            }
            break;
        }
        case 1u: {
            const uint64_t days = timekeeper_800dbfac(date_address);
            if (value == 0u)
                value = days;
            else if (days < value)
                value = 1u;
            break;
        }
        case 2u: {
            const uint64_t days = timekeeper_800dbfac(date_address);
            const uint64_t limit = timekeeper_dc05c_date_limit(date);
            timekeeper_dc05c_set_day_warning(date, days < limit);
            gdl_guest_frame_release();
            return 1u;
        }
        case 3u:
            if (value >= 37u)
                value = 35u;
            else if (value >= 36u)
                value = 0u;
            break;
        case 4u:
        case 5u:
            if (value >= 97u)
                value = 89u;
            else if (value >= 90u)
                value = 0u;
            break;
        default:
            break;
        }
    }

    GVAR(uint32_t, state + 4u) = (uint32_t)(value & UINT64_C(0xFF));
    gdl_guest_frame_release();
    return result;
}
