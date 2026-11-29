#include <stdint.h>
#include "engine/gdl_engine.h"
#include "gdl_guest.h"

#define TIMEKEEPER_DD260_SET_STATUS 0x800111C8u
#define TIMEKEEPER_DD260_PORT0 0xA4200000u
#define TIMEKEEPER_DD260_PORT1 0xA4201000u

static uint64_t timekeeper_800dd260_set_status(uint64_t value, int full_width)
{
    gdl_guest_regs regs = {0};
    regs.a[0] = (uint32_t)value;
    if (full_width) {
        regs.a64[0] = value;
        regs.a64_mask = 1u;
    }
    gdl_guest_call(TIMEKEEPER_DD260_SET_STATUS, &regs);
    return regs.v0_64;
}

/* 0x800DD260: bracket the three port updates with the interrupt-mask helper. */
uint64_t timekeeper_800dd260(void)
{
    (void)gdl_guest_frame(0x18u);
    const uint64_t old_status = timekeeper_800dd260_set_status(0x7F00u, 0);

    const uint8_t first = gdl_hw_read8(TIMEKEEPER_DD260_PORT0);
    gdl_hw_write8(TIMEKEEPER_DD260_PORT0, (uint8_t)(first & 0xF7u));
    const uint8_t second = gdl_hw_read8(TIMEKEEPER_DD260_PORT0);
    gdl_hw_write8(TIMEKEEPER_DD260_PORT0, (uint8_t)(second | 0x08u));
    const uint8_t other = gdl_hw_read8(TIMEKEEPER_DD260_PORT1);
    gdl_hw_write8(TIMEKEEPER_DD260_PORT1, (uint8_t)(other | 0x20u));

    const uint64_t restored_status = timekeeper_800dd260_set_status(old_status, 1);
    gdl_guest_frame_release();
    return restored_status;
}

#define TIMEKEEPER_DD62C_STATUS 0xA4202000u
#define TIMEKEEPER_DD62C_CONTROL 0xA4201000u
#define TIMEKEEPER_DD62C_TIMER 0x802100B8u
#define TIMEKEEPER_DD62C_TIMER_CALLBACK 0x800DD260u
#define TIMEKEEPER_DD62C_TIMER_START 0x800C918Cu
#define TIMEKEEPER_DD62C_UPDATE 0x800DD3C4u
#define TIMEKEEPER_DD62C_CONTROL_ARG 0xA4201000u

static uint64_t timekeeper_dd62c_call(uint32_t target, uint32_t a0, gdl_guest_regs *regs)
{
    regs->a[0] = a0;
    regs->a64[0] = (uint64_t)(int64_t)(int32_t)a0;
    regs->a64_mask |= 1u;
    gdl_guest_call(target, regs);
    return regs->v0_64;
}

/* 0x800DD62C: start the 0xFA0 timer when the hardware status bit is set,
 * then run one timekeeper update when the signed update counter is nonpositive. */
uint64_t timekeeper_800dd62c(void)
{
    (void)gdl_guest_frame(0x18u);

    uint64_t result = 0u;
    const uint8_t status = gdl_hw_read8(TIMEKEEPER_DD62C_STATUS);
    if ((status & 0x20u) != 0u) {
        GVAR(gaddr, TIMEKEEPER_DD62C_TIMER + 8u) = TIMEKEEPER_DD62C_TIMER_CALLBACK;

        const uint8_t control = gdl_hw_read8(TIMEKEEPER_DD62C_CONTROL);
        GVAR(uint32_t, TIMEKEEPER_DD62C_TIMER + 0x10u) = 0xFA0u;
        gdl_hw_write8(TIMEKEEPER_DD62C_CONTROL, (uint8_t)(control & 0xDFu));
        gdl_guest_regs regs = {0};
        regs.a[1] = TIMEKEEPER_DD62C_CONTROL_ARG;
        regs.a64[1] = (uint64_t)(int64_t)(int32_t)TIMEKEEPER_DD62C_CONTROL_ARG;
        regs.a64_mask = 2u;
        (void)timekeeper_dd62c_call(TIMEKEEPER_DD62C_TIMER_START,
                                    TIMEKEEPER_DD62C_TIMER, &regs);

        const int32_t update_state = (int32_t)GVAR(uint32_t, 0x80210098u);
        if (update_state > 0)
            result = (uint64_t)(int64_t)update_state;
        else {
            /* C918C may clobber volatile a1 while walking the timer queue and
             * calling its status hook. DD3C4 consumes only a0, so do not carry
             * the entry-time MMIO pointer across that call or claim its value. */
            gdl_guest_regs update_regs = {0};
            result = timekeeper_dd62c_call(TIMEKEEPER_DD62C_UPDATE, 1u,
                                            &update_regs);
        }
    }

    gdl_guest_frame_release();
    return result;
}

/* Shared DD944 body for callers that must retain callback-mutated live arguments. */
uint64_t timekeeper_800dd944_state(gdl_guest_regs *regs, uint64_t entry_r2,
                                   uint64_t saved_s0, uint64_t saved_s1,
                                   uint64_t saved_s2, uint64_t entry_ra)
{
    /* DD968 loads the callback target into V0 immediately before JALR, so the
     * callback sees that sign-extended pointer in R2 (or zero at DD828). */
    (void)entry_r2;
    const gaddr frame = gdl_guest_frame(0x20u);
    GVAR(uint32_t, frame + 0x10u) = (uint32_t)saved_s0;
    GVAR(uint32_t, frame + 0x14u) = (uint32_t)saved_s1;
    GVAR(uint32_t, frame + 0x18u) = (uint32_t)saved_s2;
    GVAR(uint32_t, frame + 0x1Cu) = (uint32_t)entry_ra;
    regs->a64_mask = 15u;
    regs->capture_a64 = 1u;
    uint64_t remaining = regs->a64[0];
    for (;;) {
        const gaddr callback = GVAR(gaddr, 0x8021D32Cu);
        gdl_hw_write8(0xA4207000u, 0u);
        regs->use_s0_64 = 1u;
        regs->s0_64 = remaining;
        regs->use_s1_64 = 1u;
        regs->s1_64 = (uint64_t)(int64_t)(int32_t)0xA4207000u;
        regs->use_s2_64 = 1u;
        regs->s2_64 = (uint64_t)(int64_t)(int32_t)0x80220000u;
        const uint64_t callback_r2 = callback
            ? (uint64_t)(int64_t)(int32_t)callback : 0u;
        gdl_guest_call_at(callback ? callback : 0x800DD828u, regs, callback_r2,
                          callback ? 0x800DD980u : 0x800DD990u, frame);
        if ((int64_t)remaining <= 0) break;
        /* The JALR return delay path moves S0 to V0; ADDIU then sign-extends low 32 bits. */
        remaining = (uint64_t)(int64_t)(int32_t)((uint32_t)remaining - 1u);
    }
    gdl_guest_frame_release();
    return remaining;
}

/* 0x800DD944: poll the installed frame callback once before testing the countdown. */
uint64_t timekeeper_800dd944(uint64_t ticks, uint64_t a1, uint64_t a2, uint64_t a3)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gdl_guest_regs regs = {0};
    regs.a64[0] = ticks;
    regs.a64[1] = a1;
    regs.a64[2] = a2;
    regs.a64[3] = a3;
    const uint64_t saved_s0 = gdl_guest_gpr_read64(16u);
    const uint64_t saved_s1 = gdl_guest_gpr_read64(17u);
    const uint64_t saved_s2 = gdl_guest_gpr_read64(18u);
    const uint64_t entry_ra = gdl_guest_gpr_read64(31u);
    const uint64_t result = timekeeper_800dd944_state(
        &regs, gdl_guest_gpr_read64(2u), saved_s0, saved_s1, saved_s2, entry_ra);
    for (unsigned i = 0u; i < 4u; ++i)
        gdl_guest_gpr_out_set(4u + i, regs.a64[i]);
    gdl_guest_gpr_out_set(31u, (uint64_t)(int64_t)(int32_t)(uint32_t)entry_ra);
    return result;
}

/* 0x800DD9B4: run a single frame delay with a0 cleared in the call delay slot. */
uint64_t timekeeper_800dd9b4(uint64_t a1, uint64_t a2, uint64_t a3)
{
    (void)gdl_guest_frame(0x18u);
    uint64_t result = timekeeper_800dd944(0u, a1, a2, a3);
    gdl_guest_frame_release();
    return result;
}
