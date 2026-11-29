#ifndef GDL_DCS_QUEUE_COMPLETE_H
#define GDL_DCS_QUEUE_COMPLETE_H

#include <stdint.h>
#include "audio/dcs_core9.h"

#define DCS_FIFO_MODE 0x8020FCF0u

/* Recovered body at 0x800D677C; returns DcsPush2's architectural v0. */
uint64_t DcsQueueComplete(gaddr transaction);

#endif
