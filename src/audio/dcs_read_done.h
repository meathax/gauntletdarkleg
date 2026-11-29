#ifndef GDL_DCS_READ_DONE_H
#define GDL_DCS_READ_DONE_H

#include <stdint.h>
#include "gdl_guest.h"

#define DCS_READ_DONE_ENTRY          0x800D52D0u
#define DCS_READ_DONE_END            0x800D5388u
#define DCS_READ_DONE_ALLOC          0x800D6BF8u
#define DCS_READ_DONE_ASYNC_ERROR    0x800D50F8u
#define DCS_READ_DONE_POST           0x800D6D44u
#define DCS_READ_DONE_TIMEOUT        0x800D6B24u
#define DCS_READ_DONE_CONTINUE       0x800D5388u
#define DCS_READ_DONE_ERROR_RESULT   2u
#define DCS_READ_DONE_ALLOC_ERROR   0xEF0Eu
#define DCS_READ_DONE_STATUS_ERROR  0xEB01u

void DcsReadDone(gaddr transaction);

#endif
