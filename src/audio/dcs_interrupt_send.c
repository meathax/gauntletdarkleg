/* Standalone DCS interrupt-side sender, exact original extent 0x800D6FDC..0x800D7314. */
#include "audio/dcs_interrupt_send.h"
#include "os/gdl_os.h"

#define W(a) GVAR(uint32_t, (a))
#define H(a) GVAR(uint16_t, (a))

/* 0x800D6FDC: send one word from the active interrupt transfer. */
void DcsInterruptSend(void)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    gaddr t = W(DCS_Q_PEND_H);
    if (t == 0) {
        uint16_t ctrl = gdl_hw_read16(DCS_PORT_CTRL);
        gdl_hw_write16(DCS_PORT_CTRL, (uint16_t)(ctrl & 0xFF7Fu));
        return;
    }

    if (W(DCS_INT_STATE) != 0) {
        W(DCS_INT_STATE) = 0;
        uint16_t command = H(t + 0x40u);
        if (command == 0x55D0u || command == 0x55D1u) {
            W(DCS_STATE) = 4;
            W(0x8020E2B0u) = 0;
        }
        gdl_call_i4(FN_TIMER_START, t + 0x14u, 0, 0, 0);
    }

    uint32_t sent = W(t + 0x3Cu);
    uint32_t total = W(t + 0x38u);
    if ((int32_t)sent < (int32_t)total) {
        uint32_t next = sent + 1u;
        uint16_t word = H(t + 0x40u + sent * 2u);
        W(t + 0x3Cu) = next;
        gdl_hw_write16(DCS_PORT_REPLY, word);
        uint32_t start = gdl_call_i4(FN_COUNT_READ, 0, 0, 0, 0);
        for (;;) {
            uint32_t now = gdl_call_i4(FN_COUNT_READ, 0, 0, 0, 0);
            if ((uint32_t)(now - start) > 199u) break;
            if ((gdl_hw_read16(DCS_PORT_STATUS) & 0x80u) == 0) break;
        }

        if (W(DCS_STATE) == 4) {
            if ((int32_t)next < (int32_t)total) return;
            uint16_t ctrl = gdl_hw_read16(DCS_PORT_CTRL);
            gdl_hw_write16(DCS_PORT_CTRL, (uint16_t)(ctrl & 0xFF7Fu));
            ctrl = gdl_hw_read16(DCS_PORT_CTRL);
            W(DCS_INT_STATE) = 1;
            gdl_hw_write16(DCS_PORT_CTRL, (uint16_t)(ctrl | 8u));
            return;
        }
        if ((int32_t)next < (int32_t)total) return;
        if (W(t + 0x54u) != 0) return;
    } else {
        sent = W(t + 0x50u);
        total = W(t + 0x4Cu);
        if ((int32_t)sent >= (int32_t)total) {
            uint16_t ctrl = gdl_hw_read16(DCS_PORT_CTRL);
            gdl_hw_write16(DCS_PORT_CTRL, (uint16_t)(ctrl & 0xFF7Fu));
            return;
        }

        if (W(DCS_STATE) == 4 && W(DCS_CMD0) == 0x55D1u &&
            (gdl_hw_read16(DCS_PORT_STATUS) & 0x8000u) == 0) {
            W(DCS_WAITING) = FN_DCS_INTERRUPT_INIT;
            W(DCS_WAITING_ARG) = 0;
            W(0x8020E2B0u) = W(0x8020E2B0u) + 1u;
            W(DCS_WAITING_PERIOD) = 2000;
            uint16_t ctrl = gdl_hw_read16(DCS_PORT_CTRL);
            gdl_hw_write16(DCS_PORT_CTRL, (uint16_t)(ctrl & 0xFF7Fu));
            gdl_call_i4(FN_TIMER_START, DCS_INT_TIMER, 0, 0, 0);
            return;
        }

        uint32_t next = sent + 1u;
        gaddr data = W(t + 0x54u);
        uint16_t word = H(data + sent * 2u);
        W(t + 0x50u) = next;
        gdl_hw_write16(DCS_PORT_REPLY, word);
        uint32_t start = gdl_call_i4(FN_COUNT_READ, 0, 0, 0, 0);
        for (;;) {
            uint32_t now = gdl_call_i4(FN_COUNT_READ, 0, 0, 0, 0);
            if ((uint32_t)(now - start) > 199u) break;
            if ((gdl_hw_read16(DCS_PORT_STATUS) & 0x80u) == 0) break;
        }
        sent = next;
        if ((int32_t)sent < (int32_t)total) return;
    }

    W(DCS_Q_PEND_H) = W(t);
    W(DCS_INT_STATE) = 1;
    if (W(DCS_Q_PEND_T) == t) W(DCS_Q_PEND_T) = W(DCS_Q_PEND_H);
    if (W(DCS_Q_PEND_H) == 0 || (int32_t)W(DCS_STATE) < 3) {
        uint16_t ctrl = gdl_hw_read16(DCS_PORT_CTRL);
        gdl_hw_write16(DCS_PORT_CTRL, (uint16_t)(ctrl & 0xFF7Fu));
    }
    if (W(0x8020E2B4u) < W(0x8020E2B0u)) W(0x8020E2B4u) = W(0x8020E2B0u);

    if (W(t + 0x28u) == 0) {
        if (W(DCS_STATE) == 4) {
            gdl_call_i4(0x800DAA2Cu, 0, t + 4u, 0, 0);
        } else {
            if (W(t + 0x18u) != 0) gdl_call_i4(FN_TIMER_STOP, t + 0x14u, 0, 0, 0);
            DcsFree(t);
        }
    } else {
        DcsPushSent(t);
    }
}


#undef H
#undef W
