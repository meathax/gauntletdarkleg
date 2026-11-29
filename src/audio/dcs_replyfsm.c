/* 0x800D4530: reply handler of the monitor start-up sequence.  The reply record `rep` holds the last command (+0x20) and its
 * answer (+0x18); each answer is stored and the next command of the sequence 8A, 6A, 7A, 3A, 4A, 5A, AA, 1A (download),
 * 2A is sent with DcsMonSend (a handshake: the answer must carry the complement or the 0xCC0n acknowledgement). */
#include "audio/dcs_replyfsm.h"
#include "os/gdl_os.h"

#define W(a) GVAR(uint32_t, (a))
#define H(a) GVAR(uint16_t, (a))
#define R_6A 0x8025804Cu
#define R_7A 0x8025804Eu
#define R_3A 0x80258050u
#define R_4A 0x80258052u
#define R_5A 0x80258054u
#define R_AA 0x80258056u
#define R_1A 0x80258058u
#define R_2A 0x8025805Au

void DcsReplyFsm(gaddr rep)
{
    uint16_t next[2];
    uint32_t send = 0;
    uint32_t a3 = W(rep + 0x14);
    uint16_t cmd;
    gaddr frame;

    if (a3 != 1) return;
    frame = gdl_guest_frame(0x20);
    cmd = H(rep + 0x20);
    switch (cmd) {
    case 0x8A:
        if (H(rep + 0x18) == (uint16_t)~H(rep + 0x24)) {
            send = 1;
            if (W(DCS_FLAG) == 0) {
                W(DCS_COUNT) = 0;
                H(DCS_CKSUM) = 0;
                next[0] = 0x1A;
                W(DCS_FLAGS) = W(DCS_FLAGS) & 0xFFFFFF03u;
                W(DCS_STATE2) = 2;
                W(DCS_STATE) = W(DCS_STATE2);
            } else {
                next[0] = 0x6A;
            }
        }
        break;
    case 0x6A:
        send = 1;
        W(DCS_FLAGS) = W(DCS_FLAGS) & 0xFFFFFFDFu;
        next[0] = 0x7A;
        H(R_6A) = H(rep + 0x18);
        break;
    case 0x7A:
        send = 1;
        W(DCS_FLAGS) = W(DCS_FLAGS) & 0xFFFFFFBFu;
        next[0] = 0x3A;
        H(R_7A) = H(rep + 0x18);
        break;
    case 0x3A:
        if (H(rep + 0x18) == 0xCC01) W(DCS_FLAGS) = W(DCS_FLAGS) & 0xFFFFFFFBu;
        send = 1;
        next[0] = 0x4A;
        H(R_3A) = H(rep + 0x18);
        break;
    case 0x4A:
        if (H(rep + 0x18) == 0xCC02) W(DCS_FLAGS) = W(DCS_FLAGS) & 0xFFFFFFF7u;
        send = 1;
        next[0] = 0x5A;
        H(R_4A) = H(rep + 0x18);
        break;
    case 0x5A:
        if (H(rep + 0x18) == 0xCC03) W(DCS_FLAGS) = W(DCS_FLAGS) & 0xFFFFFFEFu;
        send = 1;
        next[0] = 0xAA;
        H(R_5A) = H(rep + 0x18);
        break;
    case 0xAA:
        if (H(rep + 0x18) == 0xCC04) {
            send = 1;
            W(DCS_COUNT) = 0;
            H(DCS_CKSUM) = 0;
            next[0] = 0x1A;
            W(DCS_FLAGS) = W(DCS_FLAGS) & 0xFFFFFF7Fu;
            W(DCS_STATE2) = 2;
            W(DCS_STATE) = W(DCS_STATE2);
        }
        H(R_AA) = H(rep + 0x18);
        break;
    case 0x1A:
        if (H(rep + 0x18) == H(DCS_CKSUM)) {
            if (W(DCS_COUNT) == 4) {
                H(R_1A) = 0xCC08;
                next[0] = 0x2A;
                W(DCS_FLAGS) = W(DCS_FLAGS) & 0xFFFFFEFFu;
                send = 1;
            } else {
                next[0] = cmd;
                send = 1;
            }
        } else {
            H(R_1A) = 0xEE06;
        }
        break;
    case 0x5E6A:
        if (H(rep + 0x18) == 0xCC08) {
            next[0] = 0x2A;
            send = 1;
            W(DCS_FLAGS) = W(DCS_FLAGS) & 0xFFFFFEFFu;
        }
        break;
    case 0x2A:
        if (H(rep + 0x18) == 0xC) {
            W(DCS_FLAGS) = W(DCS_FLAGS) & 0xFFFFFDFFu;
            W(DCS_STATE2) = 3;
            W(DCS_STATE) = W(DCS_STATE2);
            H(DCS_HW) = (uint16_t)a3;
        }
        H(R_2A) = H(rep + 0x18);
        break;
    default:
        break;
    }
    if (send != 0) {
        W(rep + 0x20) = next[0];
        H(frame + 0x10) = next[0];
        if (send == 2) W(rep + 0x24) = H(frame + 0x12);
        W(rep + 0x1C) = FN_DCS_REPLY_FSM;
        DcsMonSend(frame + 0x10, send, rep);
    }
    gdl_guest_frame_release();
}
