#ifndef GDL_DCS_READ_START_H
#define GDL_DCS_READ_START_H

#include <stdint.h>
#include "gdl_guest.h"

#define DCS_READ_START_ENTRY       0x800D527Cu
#define DCS_READ_START_END         0x800D52D0u
#define DCS_READ_START_QIO_READ   0x800E8A1Cu
#define DCS_READ_START_ASYNC_ERROR 0x800D50F8u
#define DCS_READ_START_READ_DONE  0x800D52D0u

void DcsReadStart(gaddr transaction);

#endif
