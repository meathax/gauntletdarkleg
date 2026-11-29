#include <stdint.h>
#include "os/timekeeper_conversion.h"

/* 0x800DB8F8 converts the eight low-word nibbles as packed decimal. The raw
 * entry tests the full 64-bit a0 before entering its loop, while each word
 * shift/mask consumes only the low 32 bits. Dirty upper halves can therefore
 * force one otherwise-empty iteration but do not contribute to the value. */
uint64_t timekeeper_800db8f8(uint64_t packed)
{
    if (packed == 0u)
        return 0u;

    const uint32_t word = (uint32_t)packed;
    uint32_t result = 0u;
    uint32_t power = 10000000u;
    for (int shift = 28; shift >= 0; shift -= 4) {
        const uint32_t nibble = (word >> (unsigned)shift) & 0x0Fu;
        if (nibble != 0u)
            result += power * nibble;
        power /= 10u;
    }
    return result;
}

/* 0x800DB95C packs an unsigned value below 10,000,000 into eight BCD
 * nibbles. The raw sltu compares all 64 bits and returns signed-word
 * 0x99999999 for every input at or above that limit. */
uint64_t timekeeper_800db95c(uint64_t value)
{
    if (value >= UINT64_C(10000000))
        return (uint64_t)(int64_t)(int32_t)UINT32_C(0x99999999);
    if (value == 0u)
        return 0u;

    static const uint32_t divisors[8] = {
        10000000u, 1000000u, 100000u, 10000u,
        1000u, 100u, 10u, 1u
    };
    uint32_t remaining = (uint32_t)value;
    uint32_t bcd = 0u;
    for (uint32_t i = 0; i < 8u; ++i) {
        const uint32_t shift = 28u - 4u * i;
        const uint32_t digit = remaining / divisors[i];
        remaining -= digit * divisors[i];
        bcd |= digit << shift;
    }
    return bcd;
}

