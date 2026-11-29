#ifndef GDL_FSYS_RESUME_H
#define GDL_FSYS_RESUME_H

#include "gdl_guest.h"

/* 0x800EF07C: queue a read request and return the original 64-bit status. */
uint64_t fsys_read(gaddr request, uint32_t arg1, uint32_t arg2);

#endif
