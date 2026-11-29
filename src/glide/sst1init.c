#include "glide_hw.h"

/* 0x800FB46C */
uint32_t sst1init_800fb46c(void)
{
    GVAR(uint32_t, 0x80214680u) = 0;
    return 1;
}

/* 0x800FB47C
 * The guest only promises an F0 result; v0 is not written by the original.
 */
float sst1init_800fb47c(void)
{
    return 0.0f;
}

/* 0x800FB488 */
float sst1init_800fb488(uint64_t mode)
{
    GVAR(float, 0x8021467Cu) = sst1init_800fb47c();
    if (mode == 0)
        GVAR(float, 0x80214678u) = GVAR(float, 0x8021467Cu);
    return GVAR(float, 0x8021467Cu) - GVAR(float, 0x80214678u);
}

/* Leaf status callbacks in the original helper table. */
uint64_t grSstWinOpen_helper_b8dc(void) { return (uint64_t)0; }
uint64_t grSstWinClose_helper_b8e4(void) { return UINT64_C(0); }
uint64_t return_1_sst1init_b8ec(void) { return 1u; }
uint64_t sst1init_800fb8f4(void) { return 0ULL; }
uint64_t sst1init_800fb8fc(void) { return (uint64_t)0u; }
uint64_t return_minus1_sst1init_b904(void) { return (uint64_t)-1; }

/* 0x800FD8C4
 * The original body is a prologue, a load of a0 into v0, empty jump blocks,
 * and an epilogue. Preserve its observable v0 value.
 */
uint32_t sst1init_800fd8c4(uint32_t return_value)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    return return_value;
}

/* 0x800FB4E0: uppercase ASCII lowercase bytes in a guest string. */
uint32_t sst1init_800fb4e0(gaddr text_address)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    uint8_t *text = GPTR(uint8_t, text_address);
    uint32_t length = 0;
    uint32_t index;

    while (text[length] != 0u)
        ++length;
    for (index = 0; index < length; ++index) {
        uint8_t ch = text[index];
        if (ch >= (uint8_t)'a' && ch <= (uint8_t)'z')
            text[index] = (uint8_t)(ch - 0x20u);
    }
    return 0u;
}


