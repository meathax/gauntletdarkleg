#ifndef GDL_FSYS_IOCTL_H
#define GDL_FSYS_IOCTL_H

#include <stdint.h>
#include "gdl_guest.h"

uint32_t fsys_ioctl(gaddr request, uint32_t command, gaddr output);
void fsys_800ef4dc(gaddr request); /* 0x800EF4DC */

#endif
