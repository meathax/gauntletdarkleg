/* Exact original extent 0x800D74E0..0x800D7854: DCS queued/FIFO transfer service. */
#include "audio/dcs_service_send.h"
#include "audio/dcs_core9.h"
#include "gdl_guest.h"
#include "os/gdl_os.h"

#define W(a) GVAR(uint32_t, (a))
#define H(a) GVAR(uint16_t, (a))

uint16_t gdl_hw_read16(uint32_t address);
void gdl_hw_write16(uint32_t address, uint16_t value);

static uint64_t dcs_service_call4(gaddr fn, uint32_t a0, uint32_t a1,
                                  uint32_t a2, uint32_t a3)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = a0;
    regs.a[1] = a1;
    regs.a[2] = a2;
    regs.a[3] = a3;
    gdl_guest_call(fn, &regs);
    return regs.v0_64;
}

uint64_t DcsServiceSend(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr t = W(DCS_WAKE) != 0 ? W(DCS_Q_PARK_H) : W(DCS_Q_PEND_H);
    if (t != 0 && W(DCS_STREAM_STATE) != 0) {
        W(DCS_STREAM_STATE) = 0;
        W(0x8020E2B0u) = 0;
        (void)gdl_call_i4(FN_TIMER_START, t + 0x14u, 0, 0, 0);
    }

    if (W(DCS_STATE) == 4u && W(DCS_CMD0) == 0x55D1u &&
        (gdl_hw_read16(DCS_PORT_STATUS) & 0x8000u) == 0) {
        W(DCS_WAITING) = FN_DCS_INTERRUPT_INIT;
        W(DCS_WAITING_ARG) = 0;
        W(0x8020E2B0u) = W(0x8020E2B0u) + 1u;
        uint16_t ctrl = gdl_hw_read16(DCS_PORT_CTRL);
        W(DCS_WAITING_PERIOD) = 2000u;
        gdl_hw_write16(DCS_PORT_CTRL, (uint16_t)(ctrl & 0xFFF7u));
        return dcs_service_call4(FN_TIMER_START, DCS_WAITING_TIMER, 0, 0, 0);
    }

    if (t == 0) {
        uint16_t ctrl = gdl_hw_read16(DCS_PORT_CTRL);
        ctrl = (uint16_t)(ctrl & 0xFFF7u);
        gdl_hw_write16(DCS_PORT_CTRL, ctrl);
        return ctrl;
    }

    uint32_t pos = W(t + 0x50u);
    uint32_t total = W(t + 0x4Cu);
    if ((int32_t)pos >= (int32_t)total) {
        uint16_t ctrl = gdl_hw_read16(DCS_PORT_CTRL);
        ctrl = (uint16_t)(ctrl & 0xFFF7u);
        gdl_hw_write16(DCS_PORT_CTRL, ctrl);
        return ctrl;
    }

    int32_t sent = 0;
    gaddr data = W(t + 0x54u);
    if (W(DCS_WAKE) == 0) {
        int32_t remaining = (int32_t)(total - pos);
        sent = remaining < 0x201 ? remaining : 0x200;
        for (int32_t i = 0; i < sent; ++i) {
            gdl_hw_write16(DCS_PORT_DATA, H(data + pos * 2u));
            ++pos;
        }
        W(t + 0x50u) = pos;
        if ((int32_t)pos < (int32_t)total) return UINT64_C(1);
    } else {
        sent = (int32_t)total;
        if (H(DCS_FIFO_MODE) == 1u) {
            for (int32_t i = 0; i < sent; ++i) {
                gdl_hw_write16(DCS_PORT_DATA, H(data + pos * 2u));
                ++pos;
            }
        } else {
            for (int32_t i = 0; i < sent; ++i) {
                uint16_t word = H(data + pos * 2u);
                gdl_hw_write16(DCS_PORT_DATA, word);
                gdl_hw_write16(DCS_PORT_DATA, word);
                ++pos;
            }
        }
        W(t + 0x50u) = pos;
    }
    uint16_t ctrl = gdl_hw_read16(DCS_PORT_CTRL);
    gdl_hw_write16(DCS_PORT_CTRL, (uint16_t)(ctrl & 0xFFF7u));
    W(0x8020E294u) = 0x004C4BA4u;
    W(DCS_STREAM_STATE) = 1u;

    if (W(DCS_WAKE) != 0) {
        gaddr next = W(t);
        W(DCS_Q_PARK_H) = next;
        if (W(DCS_Q_PARK_T) == t) W(DCS_Q_PARK_T) = next;
        if (sent == H(DCS_FIFO_SIZE)) {
            W(DCS_WAKE) = 0;
            if (W(DCS_Q_PEND_H) != 0 && (int32_t)W(DCS_STATE) >= 3) {
                ctrl = gdl_hw_read16(DCS_PORT_CTRL);
                gdl_hw_write16(DCS_PORT_CTRL, (uint16_t)(ctrl | 0x80u));
            }
        }
        H(t + 0x30u) = 1u;
        return dcs_service_call4(FN_DCS_AST, 0, t + 4u, 0, 0);
    }

    gaddr next = W(t);
    W(DCS_Q_PEND_H) = next;
    if (W(DCS_Q_PEND_T) == t) W(DCS_Q_PEND_T) = next;
    if (next != 0 && (int32_t)W(DCS_STATE) >= 3) {
        ctrl = gdl_hw_read16(DCS_PORT_CTRL);
        gdl_hw_write16(DCS_PORT_CTRL, (uint16_t)(ctrl | 0x80u));
    }
    if (W(t + 0x28u) != 0) {
        return DcsPushSent(t);
    }
    if (W(DCS_STATE) == 4u) {
        return dcs_service_call4(FN_DCS_AST, 0, t + 4u, 0, 0);
    }
    if (W(t + 0x18u) != 0) (void)gdl_call_i4(FN_TIMER_STOP, t + 0x14u, 0, 0, 0);
    return DcsFree(t);
}


