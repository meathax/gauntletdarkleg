#include "audio/dcs_timeout.h"
#define W(a) GVAR(uint32_t, (a))
#define H(a) GVAR(uint16_t, (a))
#define SWAP_ON() gdl_call_i4(FN_INTR_SWAP, 0x7F00u, 0, 0, 0)
#define SWAP_OFF(old) gdl_call_i4(FN_INTR_SWAP, (old), 0, 0, 0)
/* 0x800D6B24 dcsACTTimeOut: the timeout routine of a transaction: marks it timed out (status 3, result 0xE70E), unlinks it from
 * the three queues when it is their head, and queues its AST. */
void DcsTimeout(gaddr t)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    uint32_t old;

    H(t + 0x30) = 3;
    H(t + 0x2C) = 0xE70E;
    old = SWAP_ON();
    if (t == W(DCS_Q_PEND_H)) {
        uint32_t next = W(t);

        W(DCS_Q_PEND_H) = next;
        if (W(DCS_Q_PEND_T) == t) W(DCS_Q_PEND_T) = next;
    }
    if (t == W(DCS_Q_SENT_H)) {
        uint32_t next = W(t);

        W(DCS_Q_SENT_H) = next;
        if (W(DCS_Q_SENT_T) == t) W(DCS_Q_SENT_T) = next;
    }
    if (t == W(DCS_Q_PARK_H)) {
        uint32_t next = W(t);

        W(DCS_Q_PARK_H) = next;
        if (W(DCS_Q_PARK_T) == t) W(DCS_Q_PARK_T) = next;
    }
    SWAP_OFF(old);
    if (gdl_call_i4(FN_DCS_AST, 0, t + 4, 0, 0) != 0)
        gdl_call_i4(FN_FATAL, STR_FAILED_TO_Q, 0, 0, 0);
}
