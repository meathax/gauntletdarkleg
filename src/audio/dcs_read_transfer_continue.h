#ifndef GDL_DCS_READ_TRANSFER_CONTINUE_H
#define GDL_DCS_READ_TRANSFER_CONTINUE_H

#include <stdint.h>

#define DCS_READ_TRANSFER_NEXT_ENTRY         0x800D57A0u
#define DCS_READ_TRANSFER_NEXT_END_EXCLUSIVE 0x800D5A48u

uint64_t DcsReadTransferNextCallback(uint64_t transaction);

#endif
