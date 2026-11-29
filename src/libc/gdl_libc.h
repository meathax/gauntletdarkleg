/* C library routines statically linked into the game (newlib, size-optimised
 * byte-at-a-time versions).  Prefixed gdl_ so they do not collide with the
 * host C library.  In the finished port these should simply be the host
 * library functions; they are decompiled here to prove the identification and
 * to exercise the equivalence harness. */
#ifndef GDL_LIBC_H
#define GDL_LIBC_H
#include <stdint.h>
#include "gdl_guest.h"

uint32_t gdl_strlen(const char *s);                               /* 0x8011C110 */
char *gdl_strcpy(char *dst, const char *src);                     /* 0x8011BE04 */
char *gdl_strcat(char *dst, const char *src);                     /* 0x8011BD2C */
char *gdl_strchr(const char *s, int c);                           /* 0x8011BD6C */
int32_t gdl_strcmp(const char *s1, const char *s2);               /* 0x8011BDE4 */
int32_t gdl_strcasecmp(const char *s1, const char *s2);           /* 0x8011BC6C */
char *gdl_strncat(char *dst, const char *src, uint32_t n);        /* 0x8011C134 */
int32_t gdl_strncmp(const char *s1, const char *s2, uint32_t n);  /* 0x8011C198 */
char *gdl_strncpy(char *dst, const char *src, uint32_t n);        /* 0x8011C1F0 */
char *gdl_strstr(const char *haystack, const char *needle);       /* 0x8011C240 */
void *gdl_memmove(void *dst, const void *src, uint32_t n);        /* 0x8011A590 */
int32_t gdl_abs(int32_t x);                                       /* 0x80117AEC */

#endif
