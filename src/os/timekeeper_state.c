#include <stdint.h>
#include "gdl_guest.h"

#define G_TIMEKEEPER_STATE 0x80210068u

static int64_t sign_extend_word(uint32_t value)
{
    return (value & 0x80000000u) ? (int64_t)value - 0x100000000ll : (int64_t)value;
}

/* 0x800DD808: exchange a0 with the word at 0x802100D4; LW sign-extends r2. */
int64_t timekeeper_800dd808(uint32_t value)
{
    uint32_t old = GVAR(uint32_t, 0x802100D4u);
    GVAR(uint32_t, 0x802100D4u) = value;
    return sign_extend_word(old);
}

/* 0x800DD818: exchange a0 with the word at 0x802100DC; LW sign-extends r2. */
int64_t timekeeper_800dd818(uint32_t value)
{
    uint32_t old = GVAR(uint32_t, 0x802100DCu);
    GVAR(uint32_t, 0x802100DCu) = value;
    return sign_extend_word(old);
}

/* 0x800DD20C: exchange a0 with the word at state+0x18 (0x80210080); LW sign-extends r2. */
int64_t timekeeper_800dd20c(uint32_t value)
{
    uint32_t at = G_TIMEKEEPER_STATE + 0x18u;
    uint32_t old = GVAR(uint32_t, at);
    GVAR(uint32_t, at) = value;
    return sign_extend_word(old);
}
