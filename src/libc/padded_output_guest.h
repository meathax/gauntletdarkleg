#ifndef GDL_PADDED_OUTPUT_GUEST_H
#define GDL_PADDED_OUTPUT_GUEST_H
#include "gdl_guest.h"
int32_t gdl_padded_output_guest(gaddr text, int64_t length, uint32_t flags,
                              int32_t zeros, int32_t padding, gaddr prefix, gaddr stream);
#endif
