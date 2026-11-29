#ifndef GDL_BIGINT_ALLOC_H
#define GDL_BIGINT_ALLOC_H
#include "gdl_guest.h"
gaddr gdl_balloc_a(gaddr reent,uint32_t k);
gaddr gdl_balloc_b(gaddr reent,uint32_t k);
uint32_t gdl_lo0bits_a(gaddr word);
uint32_t gdl_lo0bits_b(gaddr word);
#endif
