#include <stdint.h>
#include "gdl_guest.h"
#include "os/timekeeper_conversion.h"

static uint32_t timekeeper_db9ec_mulhi_u32(uint32_t lhs, uint32_t rhs)
{
    return (uint32_t)(((uint64_t)lhs * (uint64_t)rhs) >> 32);
}

/* 0x800DB9EC converts a six-word tm-like tuple to signed-word epoch seconds.
 * The raw code uses word arithmetic throughout; every intermediate wraps at
 * 32 bits, while LW sign extension matters for the signed month branch. */
uint64_t timekeeper_800db9ec(uint64_t tuple_address)
{
    const gaddr base = (gaddr)tuple_address;
    const uint32_t second = GVAR(uint32_t, base + 0u);
    const uint32_t minute = GVAR(uint32_t, base + 4u);
    const uint32_t hour = GVAR(uint32_t, base + 8u);
    const uint32_t day = GVAR(uint32_t, base + 12u);
    const uint32_t month = GVAR(uint32_t, base + 16u);
    const uint32_t year = GVAR(uint32_t, base + 20u);

    const uint32_t month_minus_one = month - 1u;
    const uint32_t month_positive =
        (month_minus_one != 0u &&
         (month_minus_one & UINT32_C(0x80000000)) == 0u);
    uint32_t adjusted_month;
    uint32_t adjusted_year;
    if (month_positive) {
        adjusted_month = month_minus_one;
        adjusted_year = year + UINT32_C(0x76C);
    } else {
        adjusted_month = month + 11u;
        adjusted_year = year + UINT32_C(0x76B);
    }

    const uint32_t year_magic_hi =
        timekeeper_db9ec_mulhi_u32(adjusted_year, UINT32_C(0x51EB851F));
    const uint32_t month_times_367 = adjusted_month * 367u;
    const uint32_t month_magic_hi =
        timekeeper_db9ec_mulhi_u32(month_times_367, UINT32_C(0xAAAAAAAB));

    uint32_t days = adjusted_year >> 2;
    days -= year_magic_hi >> 5;
    days += year_magic_hi >> 7;
    days += month_magic_hi >> 3;
    days += day;
    days += adjusted_year * 365u;
    days += UINT32_C(0xFFF50575);

    uint32_t total_hours = days * 24u + hour;
    uint32_t total_minutes = total_hours * 60u + minute;
    uint32_t total_seconds = total_minutes * 60u + second;
    return (total_seconds & UINT32_C(0x80000000))
        ? (UINT64_C(0xFFFFFFFF00000000) | total_seconds)
        : (uint64_t)total_seconds;
}

