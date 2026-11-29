#ifndef GDL_STREAM_POOL_H
#define GDL_STREAM_POOL_H
#include "gdl_newlib.h"
int32_t gdl_fileno(gaddr stream);
gaddr gdl_moreglue(gaddr reent,uint32_t count);
gaddr gdl_sfp(gaddr reent);
uint32_t gdl_sinit(gaddr reent);
#endif
