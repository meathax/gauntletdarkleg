#ifndef DCS_READ_TRANSFER_POST_CALLBACK_H
#define DCS_READ_TRANSFER_POST_CALLBACK_H

#include <stdint.h>

#define DCS_READ_TRANSFER_POST_CALLBACK_ENTRY 0x800D5A48u
#define DCS_READ_TRANSFER_POST_CALLBACK_END   0x800D5D00u

uint64_t DcsReadTransferPostCallback(uint64_t transaction);

#endif
