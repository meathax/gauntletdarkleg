#include <stdint.h>
#include "audio/dcs_monsend.h"
#include "os/gdl_os.h"

#define W(a) GVAR(uint32_t, (a))
#define H(a) GVAR(uint16_t, (a))
#define STR_NO_TRANSACTION 0x8013F3A8u

/* This helper is part of the DcsMonSend source dependency and preserves the original reply-arm write order. */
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

/* 0x800D4168 dcsSendMonCommand(cmd, -, reply): queue a monitor command.  The first command word picks the timeout
 * (microseconds) and the kind of transaction; command 0x1A (download) also converts the next block of the image. */
void DcsMonSend(gaddr cmd, uint32_t unused, gaddr reply)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr t;
    uint16_t c;
    (void)unused;

    if ((int32_t)W(DCS_STATE) <= 0) {
        if (reply != 0) {
            W(reply + 0x14) = 2;
            H(reply + 0x18) = 0xEE00;
        }
        return;
    }
    t = DcsAlloc();
    if (t == 0) {
        gdl_call_i4(FN_FATAL, STR_NO_TRANSACTION, 0, 0, 0);
        return;
    }
    W(t + 0xC) = FN_DCS_MON_DONE;
    W(t + 0x28) = 1;
    H(t + 0x2E) = 0;
    W(t + 0x10) = t;
    W(t + 0x38) = 1;
    H(t + 0x40) = H(cmd);
    W(t + 0x1C) = FN_DCS_TIMEOUT;
    W(t + 0x20) = t;
    if (reply != 0) {
        reply_arm(reply);
        W(t + 0x58) = reply;
    }
    c = H(cmd);
    switch (c) {
    case 0x1A: case 0x5E6A: W(t + 0x24) = 1000000; break;
    case 0x2A: H(t + 0x2E) = 1; W(t + 0x24) = 100000; break;
    case 0x3A: case 0x4A: case 0x5A: case 0xDA: W(t + 0x24) = 3000000; break;
    case 0x6A: case 0x7A: case 0x8A: case 0xBA: case 0xCA: case 0xEA: case 0xFA: case 0x55AA: case 0x55AB:
        W(t + 0x24) = 100000; break;
    case 0x9A: W(t + 0x24) = 500000; break;
    case 0xAA: W(t + 0x24) = 2500000; break;
    default: break;
    }
    c = H(cmd);
    if (c == 0x8A || c == 0x55AA || c == 0x55AB) {
        W(t + 0x38) = 2;
        H(t + 0x42) = H(cmd + 2);
    } else if (c == 0x1A) {
        int32_t idx = (int32_t)W(DCS_COUNT);
        gaddr rec = 0x80158DF0u + (uint32_t)idx * 12u;

        H(t + 0x42) = H(rec + 4);
        H(t + 0x44) = H(rec + 6);
        W(t + 0x38) = 4;
        W(t + 0x54) = W(DCS_DATAPTR);
        H(t + 0x46) = H(rec + 8);
        if (idx >= 0) {
            if (idx < 2) DcsConvertLong(W(rec), t);
            else if (idx < 4) DcsConvertShort(W(rec), t);
        }
        W(DCS_COUNT) = W(DCS_COUNT) + 1;
    }
    DcsPost(t);
}
