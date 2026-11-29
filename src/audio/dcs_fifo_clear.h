#ifndef GDL_DCS_FIFO_CLEAR_H
#define GDL_DCS_FIFO_CLEAR_H

#include <stdint.h>

/* entry_v0_64 models the unchanged guest r2 value on the zero-count return. */
uint64_t DcsFifoClear(uint64_t count_arg, uint64_t entry_v0_64);

#endif
