#include "audio/dcs_nbsend.h"
#include "os/gdl_os.h"

#define W(a) GVAR(uint32_t, (a))
#define H(a) GVAR(uint16_t, (a))
static void reply_arm(gaddr reply)
{
    uint32_t cb;
    uint32_t serial;

    W(DCS_SERIAL) = W(DCS_SERIAL) + 1;
    if (W(DCS_SERIAL) == 0) W(DCS_SERIAL) = 1;
    cb = W(reply + 0x1C);
    serial = W(DCS_SERIAL);
    W(reply + 0xC) = reply;
    W(reply + 0x14) = 0;
    H(reply + 0x18) = 0;
    W(reply + 8) = cb;
    W(reply + 0x10) = serial;
}

/* 0x800D4B38: queue a non-blocking command of kind `mode` (1..5) with a reply record; returns the mode when queued, 0 when
 * the command is not allowed in the driver's state or the kind does not accept it */
int32_t DcsNbSend(gaddr cmd, uint32_t mode, gaddr reply)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr t;
    uint32_t kind = mode;
    uint16_t c;

    if (cmd == 0) return 0;
    if (W(DCS_STATE) == 4) return 0;
    if ((int32_t)W(DCS_STATE) < 3) {
        if (reply != 0) {
            W(reply + 0x14) = 2;
            H(reply + 0x18) = 0xEE00;
        }
        return 0;
    }
    if (W(DCS_STATE) == 3) {
        c = H(cmd);
        if (!((uint32_t)c - 0x55A9u < 0x35u) && c < 0x55E7u) return 0;
    }
    t = DcsAlloc();
    if (t == 0) return 0;
    W(t + 0x38) = mode;
    c = H(cmd);
    W(t + 0xC) = FN_DCS_NB_DONE;
    W(t + 0x1C) = FN_DCS_TIMEOUT;
    W(t + 0x10) = t;
    W(t + 0x20) = t;
    W(t + 0x24) = 0x7D00;
    H(t + 0x2E) = 0;
    H(t + 0x40) = (uint16_t)(c & 0x7FFF);
    if (reply != 0) {
        reply_arm(reply);
        W(t + 0x58) = reply;
    }
    if (kind == 5) {
        if (H(cmd) != 0x55D5) {
            kind = 0;
        } else {
            W(t + 0x28) = 1;
            H(t + 0x2E) = 3;
            W(t + 0x24) = 5000000;
            H(t + 0x42) = H(cmd + 2);
            H(t + 0x44) = H(cmd + 4);
            H(t + 0x46) = H(cmd + 6);
            H(t + 0x48) = H(cmd + 8);
        }
    } else if (kind == 3) {
        uint32_t a3 = H(cmd);

        if (a3 >= 0x55AAu && (uint32_t)H(cmd) - 0x55E0u >= 4u) {
            kind = 0;
        } else {
            gaddr rec = 0x8020E300u + W(DCS_IDX) * 12u;
            uint32_t limit = (uint16_t)(H(rec + 8) + H(rec + 10));

            if (a3 < 0x1000u) {
                if (a3 < limit) {
                    W(t + 0x28) = 1;
                    H(t + 0x2E) = 2;
                } else {
                    if (reply != 0) {
                        W(reply + 0x14) = 2;
                        H(reply + 0x18) = 0xEEBC;
                    }
                    kind = 0;
                }
            }
            H(t + 0x42) = H(cmd + 2);
            H(t + 0x44) = H(cmd + 4);
        }
    } else if (kind == 2) {
        uint16_t v = H(cmd);

        if ((uint32_t)v - 0x55AAu < 10u || v == 0x55E4) {
            if (v == 0x55B0) {
                W(t + 0x28) = 1;
                H(t + 0x2E) = 4;
            }
            H(t + 0x42) = H(cmd + 2);
        } else {
            kind = 0;
        }
    } else if (kind == 1) {
        uint16_t v = H(cmd);

        if ((uint32_t)v - 0x55D2u < 3u || (uint32_t)v - 0x55DBu < 3u || (uint32_t)v - 0x55D6u < 4u ||
            (uint32_t)v - 0x55E7u < 3u || v == 0x55EE) {
            if (H(cmd) == 0x55D4) {
                W(t + 0x28) = 1;
                H(t + 0x2E) = 1;
            }
            if (H(cmd) == 0x55DD) {
                W(t + 0x28) = 1;
                H(t + 0x2E) = 6;
            }
            if (H(cmd) == 0x55D9) {
                W(t + 0x28) = 1;
                H(t + 0x2E) = 5;
            }
            if (H(cmd) == 0x55E9) {
                W(t + 0x28) = 1;
                H(t + 0x2E) = 1;
            }
        } else {
            kind = 0;
        }
    } else {
        kind = 0;
    }
    if (kind != 0) {
        DcsPost(t);
        return (int32_t)kind;
    }
    DcsFree(t);
    return 0;
}
