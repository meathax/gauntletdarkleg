#ifndef GDL_LIBC_ADAPTERS_H
#define GDL_LIBC_ADAPTERS_H
#include "gdl_newlib.h"
uint32_t gdl_8011b80c(uint32_t a,uint32_t n,uint32_t b,uint32_t c);
uint32_t gdl_8011b838(uint32_t a,uint32_t b,uint32_t c,uint32_t d);
uint32_t gdl_vfprintf(gaddr stream,gaddr format,gaddr args);
gaddr gdl_i2b_a(gaddr reent,uint32_t value);
gaddr gdl_i2b_b(gaddr reent,uint32_t value);
#endif
