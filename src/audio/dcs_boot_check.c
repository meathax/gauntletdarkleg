#include "audio/dcs_boot_check.h"
#include "audio/dcs_core9.h"
#include "engine/gdl_engine.h"

#define FN_DCS_TIMER_START 0x800D2ECCu
#define FN_DCS_STATUS      0x800D3060u
#define FN_BOOT_CHECK      0x800D39A4u
#define FN_DCS_INIT        0x800D3B08u
#define FN_DCS_MON_SEND    0x800D4168u
#define DCS_BOOT_STATE     0x8020E24Cu
#define DCS_BOOT_TICKS     0x8021D294u
#define G32(a) GVAR(uint32_t, (a))
#define G16(a) GVAR(uint16_t, (a))

static uint64_t dcs_boot_guest_call(uint32_t fn, const uint64_t args[4], uint32_t a64_mask)
{
    gdl_guest_regs regs = { 0 };
    for (uint32_t i = 0u; i < 4u; ++i) {
        regs.a[i] = (uint32_t)args[i];
        if ((a64_mask & (1u << i)) != 0u)
            regs.a64[i] = args[i];
    }
    regs.a64_mask = a64_mask;
    gdl_guest_call(fn, &regs);
    return regs.v0_64;
}

static uint64_t dcs_boot_body(uint64_t action, gaddr frame)
{
    const uint64_t no_args[4] = { 0u, 0u, 0u, 0u };
    uint64_t send_args[4];
    uint64_t check_args[4] = { 0u, 0u, 0u, 0u };

    if (action == 1u) {
        const uint32_t state = G32(DCS_BOOT_STATE);
        if (state != 3u) {
            (void)dcs_boot_guest_call(FN_DCS_TIMER_START, no_args, 0u);
            const uint32_t start = GVAR(volatile uint32_t, DCS_BOOT_TICKS);
            for (;;) {
                const uint32_t now = GVAR(volatile uint32_t, DCS_BOOT_TICKS);
                if ((uint32_t)(now - start) >= 0x1A4u)
                    break;
                if (dcs_boot_guest_call(FN_DCS_STATUS, no_args, 0u) == 1u)
                    break;
            }
        }

        else {
            check_args[0] = action;
        }

        if (dcs_boot_guest_call(FN_BOOT_CHECK, check_args, 0u) != 0u)
            return UINT64_MAX;

        G16(frame + 0x38u) = 0x00BAu;
        G32(frame + 0x2Cu) = 0u;
        send_args[0] = frame + 0x38u;
        send_args[1] = 1u;
        send_args[2] = frame + 0x10u;
        send_args[3] = 0u;
        (void)dcs_boot_guest_call(FN_DCS_MON_SEND, send_args, 0u);

        /* the reply status is written by the DCS interrupt: let guest time pass at every arrival at the loop
         * head 0x800D8CFC (gdl_guest_idle; without it the linked build spins for ever, r1_lockstep 002) */
        uint32_t result_status;
        for (;;) {
            gdl_guest_idle();
            if ((result_status = GVAR(volatile uint32_t, frame + 0x24u)) != 0u)
                break;
        }
        if (result_status != 1u)
            return UINT64_MAX;
        return G16(frame + 0x28u) == 0xCC05u ? 0u : UINT64_MAX;
    }

    G16(frame + 0x38u) = 0x00CAu;
    G32(frame + 0x2Cu) = 0u;
    send_args[0] = frame + 0x38u;
    send_args[1] = 1u;
    send_args[2] = frame + 0x10u;
    send_args[3] = 0u;
    (void)dcs_boot_guest_call(FN_DCS_MON_SEND, send_args, 0u);

    /* the same wait at the loop head 0x800D8D48 */
    uint32_t result_status;
    for (;;) {
        gdl_guest_idle();
        if ((result_status = GVAR(volatile uint32_t, frame + 0x24u)) != 0u)
            break;
    }
    if (result_status != 1u || G16(frame + 0x28u) != 0xCC06u)
        return UINT64_MAX;
    return dcs_boot_guest_call(FN_DCS_INIT, no_args, 0u);
}

int64_t DcsBootCheck(int64_t action)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x50u);
    const uint64_t result = dcs_boot_body((uint64_t)action, frame);
    gdl_guest_frame_release();
    return (int64_t)result;
}
