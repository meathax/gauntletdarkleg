#ifndef GDL_AUDIO_DCS_NBSEND_H
#define GDL_AUDIO_DCS_NBSEND_H

#include <stdint.h>
#include "audio/dcs_replyfsm.h"
#define FN_DCS_NB_DONE 0x800D4EB8u

#define DCS_NBSEND_START 0x800D4B38u
#define DCS_NBSEND_END_EXCLUSIVE 0x800D4EB8u
#define DCS_NBSEND_BYTES 896u
#define DCS_NBSEND_INSTRUCTIONS 224u

int32_t DcsNbSend(gaddr command, uint32_t mode, gaddr reply);

#endif