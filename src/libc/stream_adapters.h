#ifndef GDL_STREAM_ADAPTERS_H
#define GDL_STREAM_ADAPTERS_H
#include "gdl_newlib.h"
uint32_t gdl_fwrite(gaddr data,uint32_t size,uint32_t count,gaddr stream);
int32_t gdl_vsprintf(gaddr out,gaddr format,gaddr args);
int32_t strcmp_8011bdc4(gaddr a,gaddr b);
#endif
