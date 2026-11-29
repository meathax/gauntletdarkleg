#ifndef GDL_FSYS_BULK_TAIL_H
#define GDL_FSYS_BULK_TAIL_H

#include <stdint.h>
#include "gdl_guest.h"

uint32_t fsys_fstat(gaddr request, gaddr stat); /* 0x800EFBF8 */
uint32_t fsys_readdir(gaddr request, gaddr directory, gaddr output); /* 0x800EFF2C */

#endif
