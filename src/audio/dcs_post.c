#include "audio/dcs_post.h"
#define W(a) GVAR(uint32_t, (a))
#define H(a) GVAR(uint16_t, (a))
#define SWAP_ON() gdl_call_i4(FN_INTR_SWAP, 0x7F00u, 0, 0, 0)
#define SWAP_OFF(old) gdl_call_i4(FN_INTR_SWAP, (old), 0, 0, 0)
/* 0x800D6D44: append a transaction to the pending queue and wake the board: bit 3 of the control port while the monitor runs
 * a mode 0 transaction, otherwise bit 7 unless a wake is already marked. */
void DcsPost(gaddr t)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    uint32_t old;

    W(t) = 0;
    old = SWAP_ON();
    if (W(DCS_Q_PEND_H) == 0) {
        W(DCS_Q_PEND_H) = t;
    } else if (W(DCS_Q_PEND_T) != 0) {
        W(W(DCS_Q_PEND_T)) = t;
    }
    W(DCS_Q_PEND_T) = t;
    if (W(DCS_STATE) == 4 && W(t + 0x38) == 0) {
        gdl_hw_write16(DCS_PORT_CTRL, (uint16_t)(gdl_hw_read16(DCS_PORT_CTRL) | 8u));
    } else if (W(DCS_WAKE) == 0) {
        gdl_hw_write16(DCS_PORT_CTRL, (uint16_t)(gdl_hw_read16(DCS_PORT_CTRL) | 0x80u));
    }
    SWAP_OFF(old);
}
