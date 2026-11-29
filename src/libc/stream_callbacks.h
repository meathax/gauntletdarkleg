#ifndef GDL_STREAM_CALLBACKS_H
#define GDL_STREAM_CALLBACKS_H
#include "gdl_newlib.h"
int32_t gdl_sread(gaddr stream,gaddr buffer,uint32_t count);
int32_t gdl_swrite(gaddr stream,gaddr buffer,uint32_t count);
int32_t gdl_sseek(gaddr stream,int32_t offset,int32_t whence);
int32_t gdl_sclose(gaddr stream);
#endif
