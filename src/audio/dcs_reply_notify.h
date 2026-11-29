#ifndef GDL_DCS_REPLY_NOTIFY_H
#define GDL_DCS_REPLY_NOTIFY_H

#include <stdint.h>
#include "gdl_guest.h"

#define DCS_REPLY_NOTIFY_ENTRY 0x800D5250u
#define DCS_REPLY_NOTIFY_END   0x800D527Cu
#define DCS_REPLY_NOTIFY_AST   0x800DAA2Cu

uint64_t DcsReplyNotify(gaddr transaction);

#endif
