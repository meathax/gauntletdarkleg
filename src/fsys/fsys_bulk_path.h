#ifndef GDL_FSYS_BULK_PATH_H
#define GDL_FSYS_BULK_PATH_H

#include <stdint.h>
#include "gdl_guest.h"

/* 0x800EC698: resolve a slash-delimited path inside a mounted volume. */
uint32_t fsys_800ec698(gaddr state, gaddr leaf_value_out, gaddr directory_value_out);

#endif
