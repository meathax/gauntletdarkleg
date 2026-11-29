/* Library routines of the game that are not covered by gdl_libc.h (newlib 1.x
 * built for this MIPS executable, plus libgcc's 64-bit division).  Names follow
 * docs/symbols/master_symbols.csv where it has one; the others describe the
 * function.  The newlib routines keep their reentrancy argument (`r`, the
 * address of a struct _reent: the game's single instance is the pointer stored
 * at 0x8021D2B4, _impure_ptr).
 *
 * Pointers that the original keeps in guest memory are gaddr; pointers it only
 * dereferences are host pointers (src/include/gdl_guest.h). */
#ifndef GDL_NEWLIB_H
#define GDL_NEWLIB_H
#include <stdint.h>
#include "gdl_guest.h"

/* The game's _impure_ptr: the address of the one struct _reent. */
#define G_IMPURE_PTR 0x8021D2B4u /* gaddr */

/* ---- libgcc 64-bit division (compiled without optimisation, four copies) ---- */
int64_t gdl_divdi3(int64_t n, int64_t d);                                 /* 0x801218FC */
int64_t gdl_negdi2(int64_t x);                                            /* 0x80121A00 */
uint64_t gdl_udivmoddi4_a(uint64_t n, uint64_t d, uint64_t *rem);         /* 0x80121A5C */
int64_t gdl_moddi3(int64_t n, int64_t d);                                 /* 0x80122AC8 */
int64_t gdl_negdi2_b(int64_t x);                                          /* 0x80122BBC */
uint64_t gdl_udivmoddi4_b(uint64_t n, uint64_t d, uint64_t *rem);         /* 0x80122C18 */
uint64_t gdl_udivdi3(uint64_t n, uint64_t d);                             /* 0x80123C84 */
uint64_t gdl_udivmoddi4_c(uint64_t n, uint64_t d, uint64_t *rem);         /* 0x80123CE4 */
uint64_t gdl_umoddi3(uint64_t n, uint64_t d);                             /* 0x80124D50 */
uint64_t gdl_udivmoddi4_d(uint64_t n, uint64_t d, uint64_t *rem);         /* 0x80124DB4 */

#endif
