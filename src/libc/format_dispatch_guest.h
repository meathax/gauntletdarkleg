#ifndef GDL_FORMAT_DISPATCH_GUEST_H
#define GDL_FORMAT_DISPATCH_GUEST_H
#include "gdl_guest.h"
gaddr gdl_format_dispatch_guest(uint32_t context,gaddr buffer,uint32_t bits,uint32_t precision,uint32_t unused,uint32_t format,uint32_t flags);
gaddr gdl_format_dispatch_guest_state(uint32_t context,gaddr buffer,uint32_t bits,uint32_t precision,uint32_t unused,uint32_t format,uint32_t flags,uint64_t caller_s3,uint64_t caller_ra);
#endif
