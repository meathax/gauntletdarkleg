#include <stdint.h>
#include "gdl_guest.h"

#define TIMEKEEPER_LOOKUP_HELPER 0x800CA394u
#define TIMEKEEPER_STATE_BASE 0x80210068u

static int64_t timekeeper_sign_extend_word(uint32_t value)
{
    return (int64_t)(int32_t)value;
}

/* 0x800DD18C. The caller saves a1 in s0, then calls StHookFind with a1=0.
 * StHookFind saves/restores s0 with SW/LW, so the null fallback is the
 * sign-extended low word of a1. A hit loads result+4 with LW. */
uint64_t timekeeper_800dd18c(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    (void)gdl_guest_frame(0x18u);

    gdl_guest_regs regs = {0};
    regs.a[0] = (uint32_t)a0;
    regs.a64[0] = a0;
    regs.a[1] = 0u;
    regs.a64[1] = 0u;
    regs.a[2] = (uint32_t)a2;
    regs.a64[2] = a2;
    regs.a[3] = (uint32_t)a3;
    regs.a64[3] = a3;
    regs.a64_mask = 0x0Fu;
    gdl_guest_call(TIMEKEEPER_LOOKUP_HELPER, &regs);

    const uint64_t fallback = (uint64_t)timekeeper_sign_extend_word((uint32_t)a1);
    if (regs.v0_64 == 0u) {
        gdl_guest_frame_release();
        return fallback;
    }

    uint32_t value = GVAR(uint32_t, (gaddr)regs.v0_64 + 4u);
    gdl_guest_frame_release();
    return (uint64_t)timekeeper_sign_extend_word(value);
}

/* 0x800DD200: lui 0x8021; addiu +0x68. MIPS64 sign-extends this word result. */
int64_t timekeeper_800dd200(void)
{
    return timekeeper_sign_extend_word(TIMEKEEPER_STATE_BASE);
}
