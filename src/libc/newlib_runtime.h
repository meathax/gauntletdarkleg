/* Runtime libc entries adjacent to the newlib division routines. */
#ifndef GDL_NEWLIB_RUNTIME_H
#define GDL_NEWLIB_RUNTIME_H

#include <stdint.h>
#include "gdl_guest.h"

/* Guest pointers are retained where an end-pointer result can store them. */
int32_t gdl_atoi(const char *s);                                  /* 0x80117B00 */
int32_t gdl_atol(const char *s);                                  /* 0x80117B20 */
gaddr gdl_get_impure_ptr(void);                                   /* 0x80118C64 */
uint32_t gdl_80119078(gaddr record, uint32_t flags, uint32_t status, gaddr cookie); /* address-only name */
uint32_t gdl_80119228(gaddr record);                               /* address-only name */
uint32_t gdl_80119248(void);                                      /* address-only name */
uint32_t gdl_801193e0(gaddr path, gaddr mode);                      /* address-only name */
gaddr gdl_memchr(gaddr s, uint32_t needle, uint32_t count);         /* 0x8011A560 */
void gdl_8011a6d4(gaddr owner, gaddr node);                         /* address-only name */
void gdl_8011fc98(gaddr owner, gaddr node);                         /* address-only name */
void gdl_8011de30(gaddr value);                                     /* address-only name */
int32_t gdl__strtol_r(gaddr r, gaddr s, gaddr endptr, int32_t base); /* 0x8011C298 */
int32_t gdl_strtol(gaddr s, gaddr endptr, int32_t base);          /* 0x8011C3F0 */
uint32_t gdl__strtoul_r(gaddr r, gaddr s, gaddr endptr, int32_t base); /* 0x8011C424 */
uint32_t gdl_strtoul(gaddr s, gaddr endptr, int32_t base);        /* 0x8011C658 */

#endif
