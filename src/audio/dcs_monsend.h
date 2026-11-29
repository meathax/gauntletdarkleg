#ifndef GDL_DCS_MONSEND_H
#define GDL_DCS_MONSEND_H
#include "audio/dcs_post.h"
#define DCS_STATE2 0x8020E250u
#define DCS_MODE 0x8020E26Cu
#define DCS_COUNT 0x8020E284u
#define DCS_SERIAL 0x8020E298u
#define DCS_FLAGS 0x8020E2ACu
#define DCS_DATAPTR 0x8020E2B8u
#define DCS_PARAMS 0x8020FCF0u
#define FN_DCS_MON_DONE 0x800D44BCu
#define FN_DCS_TIMEOUT 0x800D6B24u
void DcsMonSend(gaddr cmd, uint32_t unused, gaddr reply);
#endif
