#include "audio/dcs_pushpark.h"
#define W(a) GVAR(uint32_t, (a))
#define H(a) GVAR(uint16_t, (a))
#define SWAP_ON() gdl_call_i4(FN_INTR_SWAP, 0x7F00u, 0, 0, 0)
#define SWAP_OFF(old) gdl_call_i4(FN_INTR_SWAP, (old), 0, 0, 0)
/* 0x800D6E58: append a transaction to the parked queue, wake the board (control port bit 3) and mark the wake */
void DcsPushPark(gaddr t)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    uint32_t old;
    uint16_t v;

    W(t) = 0;
    old = SWAP_ON();
    if (W(DCS_Q_PARK_H) == 0) {
        W(DCS_Q_PARK_H) = t;
    } else if (W(DCS_Q_PARK_T) != 0) {
        W(W(DCS_Q_PARK_T)) = t;
    }
    v = gdl_hw_read16(DCS_PORT_CTRL);
    W(DCS_Q_PARK_T) = t;
    gdl_hw_write16(DCS_PORT_CTRL, (uint16_t)(v | 8u));
    W(DCS_WAKE) = 1;
    SWAP_OFF(old);
}
