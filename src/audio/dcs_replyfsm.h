#ifndef GDL_AUDIO_DCS_REPLYFSM_H
#define GDL_AUDIO_DCS_REPLYFSM_H

#include <stdint.h>
#include "audio/dcs_monsend.h"
#define DCS_IDX 0x8020E260u
#define DCS_CMD0 0x8020E264u
#define DCS_RETRY 0x8020E268u
#define DCS_FLAG 0x8020E288u
#define DCS_HW 0x8020E290u
#define FN_DCS_REPLY_FSM 0x800D4530u

#define DCS_REPLYFSM_START 0x800D4530u
#define DCS_REPLYFSM_END_EXCLUSIVE 0x800D4918u
#define DCS_REPLYFSM_BYTES 1000u
#define DCS_REPLYFSM_INSTRUCTIONS 250u

void DcsReplyFsm(gaddr reply);

#endif
