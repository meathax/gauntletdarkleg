/* 0x800D4EB8: completion routine of a non-blocking transaction. */
#include "os/gdl_os.h"
#include "audio/dcs_nbdone.h"

#define W(a) GVAR(uint32_t, (a))
#define H(a) GVAR(uint16_t, (a))

void DcsNbDone(gaddr t)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr reply;
    uint32_t cb;

    gdl_call_i4(FN_TIMER_STOP, t + 0x14, 0, 0, 0);
    if (H(t + 0x30) != 3) H(t + 0x30) = 1;
    reply = W(t + 0x58);
    if (reply != 0) {
        cb = W(reply + 0x1C);
        H(reply + 0x18) = H(t + 0x2C);
        W(reply + 0x14) = H(t + 0x30);
        if (cb != 0) gdl_call_i4(FN_DCS_AST, 0, reply, 0, 0);
    }
    DcsFree(t);
}

#undef H
#undef W
