/* Exact IEEE causes of one binary64 division in any rounding mode (integer arithmetic), for guest routines that report a DIV.D at its
 * raw PC through gdl_guest_fp_instruction.  Same arithmetic as the division model of src/libc/strtod_guest.c (w1g_strtod_cover). */
#pragma once
#include "gdl_fp.h"
#include <stdint.h>
#include <string.h>

typedef unsigned __int128 fpd_u128;

static inline uint64_t fpd_bits(double x) { uint64_t u; memcpy(&u, &x, 8); return u; }
static inline unsigned fpd_bit_length(fpd_u128 v) { unsigned n = 0; while (v) { ++n; v >>= 1; } return n; }
static inline int fpd_low_bits_nonzero(fpd_u128 v, unsigned count)
{
    if (!count) return 0;
    if (count >= 128u) return v != 0;
    return (v & ((((fpd_u128)1) << count) - 1u)) != 0;
}
static inline int fpd_is_nan(uint64_t a) { return ((a >> 52) & 0x7FFu) == 0x7FFu && (a & UINT64_C(0x000FFFFFFFFFFFFF)); }
static inline int fpd_is_snan(uint64_t a) { return fpd_is_nan(a) && !(a & UINT64_C(0x0008000000000000)); }
static inline int fpd_is_inf(uint64_t a) { return (a & UINT64_C(0x7FFFFFFFFFFFFFFF)) == UINT64_C(0x7FF0000000000000); }
static inline uint64_t fpd_unpack(uint64_t a, int *exp)
{
    const unsigned e = (unsigned)((a >> 52) & 0x7FFu);
    uint64_t sig = a & UINT64_C(0x000FFFFFFFFFFFFF);
    if (e) { sig |= UINT64_C(1) << 52; *exp = (int)e - 1075; } else *exp = -1074;
    return sig;
}
/* causes of rounding the exact value magnitude * 2^scale to `result` */
static inline uint32_t fpd_rounding_causes(fpd_u128 magnitude, int scale, int exact_divisor_one, double result)
{
    const unsigned bits = fpd_bit_length(magnitude);
    const int top = scale + (int)bits - 1;
    const unsigned result_exp = (unsigned)((fpd_bits(result) >> 52) & 0x7FFu);
    if (top > 1023) return GDL_FP_OVERFLOW | GDL_FP_INEXACT;
    int inexact = !exact_divisor_one;
    if (top < -1022) {
        const int discarded = -1074 - scale;
        if (discarded > 0 && fpd_low_bits_nonzero(magnitude, (unsigned)discarded)) inexact = 1;
        if (inexact && result_exp == 0u) return GDL_FP_UNDERFLOW | GDL_FP_INEXACT;
    } else if ((int)bits > 53 && fpd_low_bits_nonzero(magnitude, bits - 53u)) {
        inexact = 1;
    }
    if (inexact && top == 1023 && result_exp == 0x7FFu) return GDL_FP_OVERFLOW | GDL_FP_INEXACT;
    return inexact ? GDL_FP_INEXACT : 0u;
}
static inline uint32_t fpd_div_causes(double l, double r, double result)
{
    const uint64_t a = fpd_bits(l), b = fpd_bits(r);
    if (fpd_is_nan(a) || fpd_is_nan(b) || fpd_is_inf(a) || fpd_is_inf(b))
        return (fpd_is_snan(a) || fpd_is_snan(b) || (fpd_is_inf(a) && fpd_is_inf(b))) ? GDL_FP_INVALID : 0u;
    int xa, xb;
    const uint64_t sa = fpd_unpack(a, &xa), sb = fpd_unpack(b, &xb);
    if (!sb) return sa ? GDL_FP_DIVZERO : GDL_FP_INVALID;
    if (!sa) return 0u;
    uint64_t g = sa, h = sb;
    while (h) { const uint64_t t = g % h; g = h; h = t; }
    uint64_t num = sa / g, den = sb / g;
    int den_pow2 = 0;
    while (!(den & 1u)) { den >>= 1; ++den_pow2; }
    /* the quotient is exact only when the reduced divisor is a power of two */
    return fpd_rounding_causes((fpd_u128)num, xa - xb - den_pow2, den == 1u, result);
}
