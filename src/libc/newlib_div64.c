/* libgcc 64-bit division as linked into the game.  The compiler emitted four
 * unoptimised copies of the unsigned core (__udivmoddi4 with the C udiv_qrnnd
 * macro), each used by one wrapper; the readable form of every copy is the
 * 64-bit divide/remainder it computes.  A divisor of 0 executes `break 0x1c00`
 * (divide by zero) in the original. Zero divisors are outside the returning
 * input domain verified here; callers must supply a nonzero divisor. */
#include "libc/gdl_newlib.h"

/* 0x80121A00  Two's complement negation of a 64-bit value. */
int64_t gdl_negdi2(int64_t x) { GDL_SAVED_OWN(0x40000000u); return (int64_t)(0 - (uint64_t)x); }

/* 0x80122BBC  Second copy of the negation. */
int64_t gdl_negdi2_b(int64_t x) { GDL_SAVED_OWN(0x40000000u); return (int64_t)(0 - (uint64_t)x); }

static uint64_t udivmod(uint64_t n, uint64_t d, uint64_t *rem)
{
    uint64_t q = n / d;
    if (rem != 0)
        *rem = n % d;
    return q;
}

/* 0x80121A5C  Unsigned quotient; stores the remainder through `rem` when it is not NULL. */
uint64_t gdl_udivmoddi4_a(uint64_t n, uint64_t d, uint64_t *rem) { GDL_SAVED_OWN(0x40000000u); return udivmod(n, d, rem); }
/* 0x80122C18 */
uint64_t gdl_udivmoddi4_b(uint64_t n, uint64_t d, uint64_t *rem) { GDL_SAVED_OWN(0x40000000u); return udivmod(n, d, rem); }
/* 0x80123CE4 */
uint64_t gdl_udivmoddi4_c(uint64_t n, uint64_t d, uint64_t *rem) { GDL_SAVED_OWN(0x40000000u); return udivmod(n, d, rem); }
/* 0x80124DB4 */
uint64_t gdl_udivmoddi4_d(uint64_t n, uint64_t d, uint64_t *rem) { GDL_SAVED_OWN(0x40000000u); return udivmod(n, d, rem); }

/* 0x801218FC  Signed quotient (__divdi3): divide the magnitudes, negate when the signs differ. */
int64_t gdl_divdi3(int64_t n, int64_t d)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    int negate = 0;
    uint64_t un = (uint64_t)n, ud = (uint64_t)d;
    if (n < 0) {
        negate = ~negate;
        un = (uint64_t)gdl_negdi2(n);
    }
    if (d < 0) {
        negate = ~negate;
        ud = (uint64_t)gdl_negdi2(d);
    }
    uint64_t q = gdl_udivmoddi4_a(un, ud, 0);
    if (negate)
        q = (uint64_t)gdl_negdi2((int64_t)q);
    return (int64_t)q;
}

/* 0x80122AC8  Signed remainder (__moddi3): takes the sign of the dividend. */
int64_t gdl_moddi3(int64_t n, int64_t d)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    int negate = 0;
    uint64_t un = (uint64_t)n, ud = (uint64_t)d, r;
    if (n < 0) {
        negate = ~negate;
        un = (uint64_t)gdl_negdi2_b(n);
    }
    if (d < 0)
        ud = (uint64_t)gdl_negdi2_b(d);
    gdl_udivmoddi4_b(un, ud, &r);
    if (negate)
        r = (uint64_t)gdl_negdi2_b((int64_t)r);
    return (int64_t)r;
}

/* 0x80123C84  Unsigned quotient (__udivdi3). */
uint64_t gdl_udivdi3(uint64_t n, uint64_t d) { GDL_SAVED_OWN(0x40000000u); return gdl_udivmoddi4_c(n, d, 0); }

/* 0x80124D50  Unsigned remainder (__umoddi3). */
uint64_t gdl_umoddi3(uint64_t n, uint64_t d)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    uint64_t r;
    gdl_udivmoddi4_d(n, d, &r);
    return r;
}
