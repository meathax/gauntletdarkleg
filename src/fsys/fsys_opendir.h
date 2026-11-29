#ifndef GDL_FSYS_OPENDIR_H
#define GDL_FSYS_OPENDIR_H

#include <stdint.h>
#include "gdl_guest.h"

/* 0x800EFE20 opens a directory path and publishes the allocated directory block. */
uint32_t fsys_opendir(gaddr request, gaddr block_out, gaddr path);

#endif
