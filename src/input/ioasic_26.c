#include "input/ioasic.h"
#include "engine/gdl_engine.h"

#define FN_IOASIC_39A4 0x800D39A4u
#define FN_IOASIC_3B08 0x800D3B08u
#define IA_STATUS 0x8020E2ACu
#define IA_SETUP_RESULT 0x80258040u
#define IA_TIMER 0x8021D294u
#define IA_KEEPALIVE 0xA4207000u

extern void gdl_guest_idle(void);

static uint64_t ioasic_26_call(uint32_t fn, uint64_t a0, int has_a0)
{
    gdl_guest_regs regs = { 0 };
    if (has_a0) {
        regs.a[0] = (uint32_t)a0;
        regs.a64[0] = a0;
        regs.a64_mask = 1u;
    }
    gdl_guest_call(fn, &regs);
    return regs.v0_64;
}

/* 0x800D2ECC: run IOASIC setup, then wait at most 0x1A4 guest ticks. */
uint64_t ioasic_800d2ecc(int64_t param)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    uint64_t result;
    uint32_t start;

    IA_U32(IA_STATUS) = 0x3FFu;
    result = ioasic_26_call(FN_IOASIC_39A4, 0u, 0);
    IA_U32(IA_SETUP_RESULT) = (uint32_t)result;
    if (result != 0u)
        return UINT64_MAX;
    /* param lives in s0 across the call; 0x800D39A4 saves and restores s0 with SW/LW, so only the
     * sign-extended low word reaches the test and 0x800D3B08 */
    param = (int64_t)(int32_t)param;

    result = ioasic_26_call(FN_IOASIC_3B08, (uint64_t)param, 1);
    if (param <= 0)
        return result == 0u ? 0x10000u : UINT64_MAX;
    if (result != 0u)
        return UINT64_MAX;

    start = IA_U32(IA_TIMER);
    gdl_guest_idle();
    if ((uint32_t)(IA_U32(IA_TIMER) - start) < 0x1A4u) {
        for (;;) {
            /* The original DV_IDLE is at 0x800D2F3C, before its status load. */
            gdl_guest_idle();
            if ((IA_U32(IA_STATUS) & 0x200u) == 0u)
                break;
            if ((IA_U32(IA_TIMER) & 0xFu) == 0u)
                gdl_hw_write8(IA_KEEPALIVE, 0u);
            if ((uint32_t)(IA_U32(IA_TIMER) - start) >= 0x1A4u)
                break;
        }
    }
    return (uint64_t)(int64_t)(int32_t)(IA_U32(IA_STATUS) | 0x10000u);
}
