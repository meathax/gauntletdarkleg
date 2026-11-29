#ifndef GDL_REENT_IO_H
#define GDL_REENT_IO_H
#include "gdl_newlib.h"
int32_t gdl_open_r(gaddr reent,gaddr path,uint32_t flags,uint32_t mode);
int32_t gdl_close_r(gaddr reent,int32_t fd);
int32_t gdl_lseek_r(gaddr reent,int32_t fd,int32_t offset,int32_t whence);
int32_t gdl_read_r(gaddr reent,int32_t fd,gaddr buffer,uint32_t count);
int32_t gdl_write_r(gaddr reent,int32_t fd,gaddr buffer,uint32_t count);
#endif
