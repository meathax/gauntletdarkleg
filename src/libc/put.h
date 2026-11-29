#ifndef GDL_LIBC_PUT_H
#define GDL_LIBC_PUT_H
#include "gdl_newlib.h"
int32_t gdl_fputc(int32_t value,gaddr stream);
int32_t gdl_fputs(gaddr text,gaddr stream);
#endif
