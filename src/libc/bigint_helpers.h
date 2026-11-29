#ifndef GDL_BIGINT_HELPERS_H
#define GDL_BIGINT_HELPERS_H
#include "gdl_guest.h"
uint32_t gdl_hi0bits_a(uint32_t value);
uint32_t gdl_hi0bits_b(uint32_t value);
int32_t gdl_bigint_cmp_a(gaddr a,gaddr b);
int32_t gdl_bigint_cmp_b(gaddr a,gaddr b);
#endif
