/* 0x800D67D8: stop DCS activity after an error.
 *
 * Records the command in the session and driver state, stops the driver timer, masks
 * the DCS port interrupt (and, with a queue and mode >= 3, sets the port's 0x80 bit),
 * frees every node on the owned list, sends the two monitor messages 0x55D7/0x55D8,
 * pulses the control port reset bit around a 1000-unit delay and reschedules.  If the
 * first reply status is -1 and the second is clear, it then waits until all eight
 * reply slots read -1 again.  Those slots change only in the DCS interrupt, so the wait
 * yields to it with gdl_guest_idle() at the original loop head 0x800D6954.
 *
 * Every callback is issued from its original JAL with the live R2, A0..A3, S0 and S1
 * of that instruction (values left in delay slots included). */
#include "audio/dcs_error_cleanup_67d8.h"
#include "engine/gdl_engine.h"

#include "gdl_guest.h"

#define W(a) GVAR(uint32_t, (a))
#define H(a) GVAR(uint16_t, (a))

enum {
    DCS_CLEANUP_STATE = 0x8020FCF0u,       /* +0x00 flags, +0x08 last command, +0x18 eight reply slots, +0x58 session */
    DCS_CLEANUP_NODE_HEAD = 0x8020FCE0u,
    DCS_CLEANUP_TIMER = 0x8020E458u,
    DCS_CLEANUP_QUEUE = 0x8020E4D0u,
    DCS_CLEANUP_MODE = 0x8020E24Cu,
    DCS_CLEANUP_WAIT_A = 0x8020E278u,
    DCS_CLEANUP_WAIT_B = 0x8020E27Cu,
    DCS_CLEANUP_WAIT_C = 0x8020E280u,
    DCS_CLEANUP_PORT_READY = 0xA4A00006u,
    DCS_CLEANUP_PORT_CONTROL = 0xA4A00012u,
    DCS_CLEANUP_TIMER_STOP = 0x800C9270u,
    DCS_CLEANUP_SET_SR = 0x800111C8u,
    DCS_CLEANUP_FREE = 0x800D6CD0u,
    DCS_CLEANUP_NB_SEND = 0x800D4B38u,
    DCS_CLEANUP_DELAY = 0x80010F40u,
    DCS_CLEANUP_SCHEDULE = 0x800D6994u,
    DCS_CLEANUP_STATUS_A = 0x800DAA20u,
    DCS_CLEANUP_STATUS_B = 0x800DACC8u,
    DCS_CLEANUP_REPLY_SLOTS = 8u
};

typedef struct dcs_cleanup_regs {
    uint64_t a[4];
    uint64_t s0, s1;
    uint64_t r2;
} dcs_cleanup_regs;

static uint64_t dcs_cleanup_sx32(uint32_t value)
{
    return (uint64_t)(int64_t)(int32_t)value;
}

static uint64_t dcs_cleanup_call(uint32_t target, dcs_cleanup_regs *st,
                                 uint32_t jal_pc, gaddr sp)
{
    gdl_guest_regs regs = { 0 };
    for (unsigned i = 0u; i < 4u; ++i) {
        regs.a[i] = (uint32_t)st->a[i];
        regs.a64[i] = st->a[i];
    }
    regs.a64_mask = 0x0Fu;
    regs.capture_a64 = 0x0Fu;
    regs.use_s0_64 = 1u;
    regs.s0_64 = st->s0;
    regs.use_s1_64 = 1u;
    regs.s1_64 = st->s1;
    gdl_guest_call_at(target, &regs, st->r2, jal_pc + 8u, sp);
    for (unsigned i = 0u; i < 4u; ++i) st->a[i] = regs.a64[i];
    st->s0 = regs.s0_64;
    st->s1 = regs.s1_64;
    st->r2 = regs.v0_64;
    return st->r2;
}

static uint64_t dcs_cleanup_return(gaddr sp, uint64_t result)
{
    gdl_guest_gpr_out_set(16u, dcs_cleanup_sx32(GVAR(uint32_t, sp + 0x18u)));
    gdl_guest_gpr_out_set(17u, dcs_cleanup_sx32(GVAR(uint32_t, sp + 0x1Cu)));
    gdl_guest_gpr_out_set(31u, dcs_cleanup_sx32(GVAR(uint32_t, sp + 0x20u)));
    gdl_guest_frame_release();
    return result;
}

uint64_t DcsDriverErrorCleanup(uint32_t command)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    const uint64_t caller_s0 = gdl_guest_gpr_read64(16u);
    const uint64_t caller_s1 = gdl_guest_gpr_read64(17u);
    const uint64_t caller_ra = gdl_guest_gpr_read64(31u);
    const gaddr sp = gdl_guest_frame(0x28u);
    GVAR(uint32_t, sp + 0x20u) = (uint32_t)caller_ra;
    GVAR(uint32_t, sp + 0x1Cu) = (uint32_t)caller_s1;
    GVAR(uint32_t, sp + 0x18u) = (uint32_t)caller_s0;

    dcs_cleanup_regs st = { 0 };
    for (unsigned i = 0u; i < 4u; ++i) st.a[i] = gdl_guest_gpr_read64(4u + i);
    st.s0 = caller_s0;
    st.s1 = caller_s1;

    /* Record the failing command, clear the running bit and stop the driver timer. */
    const gaddr session = W(DCS_CLEANUP_STATE + 0x58u);
    H(session + 0x18u) = (uint16_t)command;
    H(DCS_CLEANUP_STATE + 8u) = H(session + 0x18u);
    H(DCS_CLEANUP_STATE) = (uint16_t)(H(DCS_CLEANUP_STATE) & 0xFFFEu);
    st.a[0] = dcs_cleanup_sx32(DCS_CLEANUP_TIMER);
    st.a[1] = dcs_cleanup_sx32(DCS_CLEANUP_STATE);
    st.r2 = H(DCS_CLEANUP_STATE);
    (void)dcs_cleanup_call(DCS_CLEANUP_TIMER_STOP, &st, 0x800D6814u, sp);

    /* With interrupts masked: mask the port, then free the owned nodes. */
    st.a[0] = 0x7F00u;
    st.s1 = dcs_cleanup_call(DCS_CLEANUP_SET_SR, &st, 0x800D681Cu, sp);
    gdl_hw_write16(DCS_CLEANUP_PORT_READY,
                   (uint16_t)(gdl_hw_read16(DCS_CLEANUP_PORT_READY) & 0xFFF7u));
    if (W(DCS_CLEANUP_QUEUE) != 0u && (int32_t)W(DCS_CLEANUP_MODE) >= 3)
        gdl_hw_write16(DCS_CLEANUP_PORT_READY,
                       (uint16_t)(gdl_hw_read16(DCS_CLEANUP_PORT_READY) | 0x0080u));

    st.s0 = dcs_cleanup_sx32(W(DCS_CLEANUP_NODE_HEAD));
    W(DCS_CLEANUP_WAIT_A) = 0u;
    W(DCS_CLEANUP_WAIT_B) = 0u;
    W(DCS_CLEANUP_WAIT_C) = 0u;
    st.r2 = dcs_cleanup_sx32(0x80210000u); /* LUI V0,0x8021 at 0x800D6880 */
    while (st.s0 != 0u) {
        st.a[0] = st.s0;
        (void)dcs_cleanup_call(DCS_CLEANUP_FREE, &st, 0x800D6890u, sp);
        st.s0 = dcs_cleanup_sx32(W((uint32_t)st.s0));
    }
    st.a[0] = st.s1;
    (void)dcs_cleanup_call(DCS_CLEANUP_SET_SR, &st, 0x800D68A4u, sp);

    /* Tell the monitor: messages 0x55D7 and 0x55D8. */
    const gaddr message = sp + 0x10u;
    st.s0 = dcs_cleanup_sx32(message);
    static const struct { uint16_t code; uint32_t jal_pc; } notes[2] = {
        { 0x55D7u, 0x800D68C0u }, { 0x55D8u, 0x800D68D8u },
    };
    for (unsigned i = 0u; i < 2u; ++i) {
        H(message) = notes[i].code;
        st.a[0] = st.s0;
        st.a[1] = 1u;
        st.a[2] = 0u;
        st.r2 = notes[i].code;
        (void)dcs_cleanup_call(DCS_CLEANUP_NB_SEND, &st, notes[i].jal_pc, sp);
    }

    /* Pulse the control port: set bits 1 and 3, hold reset (bit 2) low for 1000, release. */
    st.s0 = dcs_cleanup_sx32(DCS_CLEANUP_PORT_CONTROL);
    gdl_hw_write16(DCS_CLEANUP_PORT_CONTROL,
                   (uint16_t)(gdl_hw_read16(DCS_CLEANUP_PORT_CONTROL) | 0x000Au));
    const uint16_t held = (uint16_t)(gdl_hw_read16(DCS_CLEANUP_PORT_CONTROL) & 0xFFFBu);
    gdl_hw_write16(DCS_CLEANUP_PORT_CONTROL, held);
    st.a[0] = 1000u;
    st.r2 = held;
    (void)dcs_cleanup_call(DCS_CLEANUP_DELAY, &st, 0x800D6904u, sp);
    const uint16_t released = (uint16_t)(gdl_hw_read16(DCS_CLEANUP_PORT_CONTROL) | 0x0004u);
    gdl_hw_write16(DCS_CLEANUP_PORT_CONTROL, released);
    st.a[0] = 0u;
    st.r2 = released;
    (void)dcs_cleanup_call(DCS_CLEANUP_SCHEDULE, &st, 0x800D691Cu, sp);

    const uint64_t status_a = dcs_cleanup_call(DCS_CLEANUP_STATUS_A, &st, 0x800D6924u, sp);
    if (status_a != UINT64_MAX)
        return dcs_cleanup_return(sp, status_a);
    if (dcs_cleanup_call(DCS_CLEANUP_STATUS_B, &st, 0x800D6938u, sp) != 0u)
        return dcs_cleanup_return(sp, dcs_cleanup_sx32(0x80210000u)); /* LUI in the delay slot at 0x800D6944 */

    /* Wait until every reply slot is free (-1). */
    for (;;) {
        gdl_guest_idle();
        uint32_t active = 0u;
        for (uint32_t slot = 0u; slot < DCS_CLEANUP_REPLY_SLOTS; ++slot)
            if (W(DCS_CLEANUP_STATE + 0x18u + slot * 4u) != UINT32_MAX)
                ++active;
        if (active == 0u)
            return dcs_cleanup_return(sp, 0u);
    }
}

#undef H
#undef W
