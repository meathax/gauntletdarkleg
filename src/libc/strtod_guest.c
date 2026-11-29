/* 0x80120AB4: the game's newlib _strtod_r (strtod.c of the newlib 1.x line), reentrant decimal text -> binary64.
 * See src/libc/strtod_guest.h for the ABI.
 *
 * The structure follows newlib: skip white space and sign, collect up to sixteen significant digits into a double
 * (first9 and next7 are the original's two integer accumulators), take the exact fast paths for short numbers with
 * small exponents, otherwise scale by powers of ten, then run the correction loop that compares the estimate with
 * the exact decimal value (Bigints from s2b, d2b, pow5mult, lshift, diff) and moves it by whole units in the last
 * place until the difference is below half an ulp.
 * Floating point: every FP instruction of the original that can set a cause (ADD/SUB/MUL/DIV/CVT/TRUNC/C.cond)
 * is reported at its raw PC with its exact IEEE causes (gdl_guest_fp_instruction), so the FCR31 cause field, the
 * sticky flags, the event list and any enabled trap match the original under every rounding mode.
 * For some inputs the original's correction loop does not converge and never returns (for example "-81144103119919.9023"
 * in round-toward-zero mode); the verifier's non-termination contract covers those inputs. */
#include "strtod_guest.h"
#include "adapters.h"
#include "bigint_alloc.h"
#include "bigint_diff.h"
#include "bigint_digits.h"
#include "bigint_helpers.h"
#include "bigint_mul.h"
#include "bigint_pow5.h"
#include "bigint_ratio.h"
#include "bigint_to_float.h"
#include "bigint_shift.h"
#include "double_to_bigint.h"
#include "newlib_runtime.h"
#include "ulp_double.h"
#include "os/gdl_os.h"
#include "gdl_fp.h"
#include <stdint.h>
#include <string.h>
#include <math.h>

static uint64_t dbits(double x) { uint64_t u; memcpy(&u, &x, 8); return u; }

/* ---- exact IEEE causes of one binary64 operation (integer arithmetic, any rounding mode) ---- */
typedef unsigned __int128 u128;
typedef __int128 i128;
static unsigned bit_length(u128 v) { unsigned n = 0; while (v) { ++n; v >>= 1; } return n; }
static int low_bits_nonzero(u128 v, unsigned count)
{
    if (!count) return 0;
    if (count >= 128u) return v != 0;
    return (v & ((((u128)1) << count) - 1u)) != 0;
}
static int is_nan(uint64_t a) { return ((a >> 52) & 0x7FFu) == 0x7FFu && (a & UINT64_C(0x000FFFFFFFFFFFFF)); }
static int is_snan(uint64_t a) { return is_nan(a) && !(a & UINT64_C(0x0008000000000000)); }
static int is_inf(uint64_t a) { return (a & UINT64_C(0x7FFFFFFFFFFFFFFF)) == UINT64_C(0x7FF0000000000000); }
static int is_zero(uint64_t a) { return !(a & UINT64_C(0x7FFFFFFFFFFFFFFF)); }
/* significand and exponent of a finite value: v = sig * 2^exp */
static uint64_t unpack(uint64_t a, int *exp)
{
    const unsigned e = (unsigned)((a >> 52) & 0x7FFu);
    uint64_t sig = a & UINT64_C(0x000FFFFFFFFFFFFF);
    if (e) { sig |= UINT64_C(1) << 52; *exp = (int)e - 1075; } else *exp = -1074;
    return sig;
}
/* causes of rounding the exact value magnitude * 2^scale to `result` */
static uint32_t rounding_causes(u128 magnitude, int scale, int exact_divisor_one, double result)
{
    const unsigned bits = bit_length(magnitude);
    const int top = scale + (int)bits - 1;
    const unsigned result_exp = (unsigned)((dbits(result) >> 52) & 0x7FFu);
    if (top > 1023) return GDL_FP_OVERFLOW | GDL_FP_INEXACT;
    int inexact = !exact_divisor_one;
    if (top < -1022) {
        const int discarded = -1074 - scale;
        if (discarded > 0 && low_bits_nonzero(magnitude, (unsigned)discarded)) inexact = 1;
        if (inexact && result_exp == 0u) return GDL_FP_UNDERFLOW | GDL_FP_INEXACT;
    } else if ((int)bits > 53 && low_bits_nonzero(magnitude, bits - 53u)) {
        inexact = 1;
    }
    if (inexact && top == 1023 && result_exp == 0x7FFu) return GDL_FP_OVERFLOW | GDL_FP_INEXACT;
    return inexact ? GDL_FP_INEXACT : 0u;
}
static uint32_t mul_causes(double l, double r, double result)
{
    const uint64_t a = dbits(l), b = dbits(r);
    if (is_nan(a) || is_nan(b) || is_inf(a) || is_inf(b))
        return (is_snan(a) || is_snan(b) || (is_zero(a) && is_inf(b)) || (is_inf(a) && is_zero(b))) ? GDL_FP_INVALID : 0u;
    int xa, xb;
    const uint64_t sa = unpack(a, &xa), sb = unpack(b, &xb);
    if (!sa || !sb) return 0u;
    return rounding_causes((u128)sa * sb, xa + xb, 1, result);
}
static uint32_t add_causes(double l, double r, double result)
{
    const uint64_t a = dbits(l), b = dbits(r);
    if (is_nan(a) || is_nan(b) || is_inf(a) || is_inf(b))
        return (is_snan(a) || is_snan(b) || (is_inf(a) && is_inf(b) && ((a ^ b) >> 63))) ? GDL_FP_INVALID : 0u;
    int xa, xb;
    const uint64_t sa = unpack(a, &xa), sb = unpack(b, &xb);
    if (!sa || !sb) return 0u;
    const int scale = xa < xb ? xa : xb;
    const unsigned sha = (unsigned)(xa - scale), shb = (unsigned)(xb - scale);
    if (sha > 74u || shb > 74u) {
        /* the smaller operand lies entirely below the rounding bit: inexact; a directed mode can still carry DBL_MAX to
           infinity, which is an overflow (found with 1.7976931348623157081453e+308 in round-to-plus-infinity, V|Z|O|U enabled) */
        return is_inf(dbits(result)) ? (GDL_FP_OVERFLOW | GDL_FP_INEXACT) : GDL_FP_INEXACT;
    }
    i128 ia = (i128)((u128)sa << sha), ib = (i128)((u128)sb << shb);
    if (a >> 63) ia = -ia;
    if (b >> 63) ib = -ib;
    const i128 sum = ia + ib;
    if (!sum) return 0u;
    return rounding_causes(sum < 0 ? (u128)(-sum) : (u128)sum, scale, 1, result);
}
static uint32_t div_causes(double l, double r, double result)
{
    const uint64_t a = dbits(l), b = dbits(r);
    if (is_nan(a) || is_nan(b) || is_inf(a) || is_inf(b))
        return (is_snan(a) || is_snan(b) || (is_inf(a) && is_inf(b))) ? GDL_FP_INVALID : 0u;
    int xa, xb;
    const uint64_t sa = unpack(a, &xa), sb = unpack(b, &xb);
    if (!sb) return sa ? GDL_FP_DIVZERO : GDL_FP_INVALID;
    if (!sa) return 0u;
    uint64_t g = sa, h = sb;
    while (h) { const uint64_t t = g % h; g = h; h = t; }
    uint64_t num = sa / g, den = sb / g;
    int den_pow2 = 0;
    while (!(den & 1u)) { den >>= 1; ++den_pow2; }
    /* the quotient is exact only when the reduced divisor is a power of two */
    return rounding_causes((u128)num, xa - xb - den_pow2, den == 1u, result);
}
static uint32_t compare_causes(double l, double r) { return (is_nan(dbits(l)) || is_nan(dbits(r))) ? GDL_FP_INVALID : 0u; }

/* ---- the FP instructions of the original, each reported at its PC ---- */
static double fadd(double l, double r, uint32_t pc)
{
    volatile double vl = l, vr = r, v = vl + vr;
    const double x = v;
    gdl_guest_fp_instruction(add_causes(l, r, x), pc);
    return x;
}
static double fsub(double l, double r, uint32_t pc) { return fadd(l, -r, pc); }
static double fmul(double l, double r, uint32_t pc)
{
    volatile double vl = l, vr = r, v = vl * vr;
    const double x = v;
    gdl_guest_fp_instruction(mul_causes(l, r, x), pc);
    return x;
}
static double fdiv(double l, double r, uint32_t pc)
{
    volatile double vl = l, vr = r, v = vl / vr;
    const double x = v;
    gdl_guest_fp_instruction(div_causes(l, r, x), pc);
    return x;
}
static double fcvt_d_w(int32_t v, uint32_t pc) { gdl_guest_fp_instruction(0u, pc); return (double)v; }
static int32_t ftrunc_w(double v, uint32_t pc)
{
    if (!isfinite(v) || v >= 2147483648.0 || v < -2147483648.0) { gdl_guest_fp_instruction(GDL_FP_INVALID, pc); return 0x7FFFFFFF; }
    const double t = trunc(v);
    gdl_guest_fp_instruction(t == v ? 0u : GDL_FP_INEXACT, pc);
    return (int32_t)t;
}
static int flt(double l, double r, uint32_t pc) { gdl_guest_fp_instruction(compare_causes(l, r), pc); return l < r; }
static int fle(double l, double r, uint32_t pc) { gdl_guest_fp_instruction(compare_causes(l, r), pc); return l <= r; }
static int feq(double l, double r, uint32_t pc) { gdl_guest_fp_instruction(compare_causes(l, r), pc); return l == r; }

/* ---- constants of the original's data section ---- */
#define STRTOD_TENS     0x80151F00u /* double[23]: 1e0 .. 1e22 */
#define STRTOD_BIGTENS  0x80151FC8u /* double[]: 1e16, 1e32, 1e64, ... (large positive scale) */
#define STRTOD_TINYTENS 0x80151FF0u /* double[]: 1e-16, 1e-32, ... (large negative scale) */
#define STRTOD_HUGE     0x80152018u /* HUGE_VAL (overflow result) */
#define STRTOD_HALF_LO  0x801520D8u /* bounds of the final rounding test: lower */
#define STRTOD_HALF_HI  0x801520E0u /* upper */
#define STRTOD_HALF_Z   0x801520E8u /* bound when the estimate has a zero low word */
#define STRTOD_ERANGE   0x22
#define STRTOD_FRAC_MASK 0x000fffffu /* the fraction bits of the high word (frame word 0x3C) */
#define STRTOD_LOOP_LANES ((1u << 16) | (1u << 19) | (1u << 20) | (1u << 23) | (1u << 30))

typedef union { double d; uint64_t u; struct { uint32_t lo, hi; } w; } d64;

static int32_t chr(gaddr p) { return (int32_t)GVAR(int8_t, p); }
static int is_digit(int32_t c) { return c >= '0' && c <= '9'; }
static int is_nonzero_digit(int32_t c) { return c >= '1' && c <= '9'; }
static double ten_pow(unsigned n) { return GVAR(double, STRTOD_TENS + n * 8u); }
static double join(uint32_t lo, uint32_t hi) { d64 v; v.w.lo = lo; v.w.hi = hi; return v.d; }
static uint32_t lo_word(double d) { d64 v; v.d = d; return v.w.lo; }
static uint32_t hi_word(double d) { d64 v; v.d = d; return v.w.hi; }
static int is_zero_bits(double d) { return lo_word(d) == 0u && hi_word(d) == 0u; }

/* 0x80120688 ulp-like spacing: the helper stores its argument into the caller's argument home ($sp+0 of the
 * 0x88-byte frame is the helper's own 8-byte frame slot) before returning the spacing. */
static double ulp_at(gaddr frame, double value)
{
    GVAR(double, frame) = value;
    return gdl_ulp_double(value);
}

double gdl_strtod_r(gaddr reent, gaddr text, gaddr endptr)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    /* the original's 0x88-byte frame: the callees write locals (exponent, bit count) by guest address */
    const gaddr frame = gdl_guest_frame(0x88u);
    gaddr p = text, digits = text;
    uint32_t first9 = 0u, next7 = 0u;       /* the first nine and the next seven significant digits */
    int32_t total = 0;                      /* significant digits seen */
    int32_t before = 0;                     /* digits before the decimal point */
    int32_t frac_scale = 0, zeros_since = 0, explicit_exp = 0;
    int32_t negative = 0, had_zero = 0, exp_negative = 0, digit, exp_count;
    int32_t direction = 0;
    double value = 0.0;
    gaddr bc = 0u, bc_copy = 0u, be = 0u, bd = 0u, bscaled = 0u, bdiff = 0u;
    /* callee-saved registers s0, s3, s7 as the original holds them at the top of the correction loop: the caller's
       values on entry, then the previous round's scaled value, difference and unit (0x801217D8..0x80121808) */
    uint32_t loop_s0 = (uint32_t)gdl_guest_gpr_read64(16u), loop_s3 = (uint32_t)gdl_guest_gpr_read64(19u),
             loop_s7 = (uint32_t)gdl_guest_gpr_read64(23u);

    /* leading white space: the original's jump table accepts only these six bytes */
    for (;;) {
        digit = chr(p);
        if (digit == '\t' || digit == '\n' || digit == '\v' || digit == '\f' || digit == '\r' || digit == ' ') ++p;
        else break;
    }
    if (digit == '+') ++p;
    else if (digit == '-') { negative = 1; ++p; }
    if (chr(p) == 0) { p = text; goto finish; }

    /* leading zeros */
    if (chr(p) == '0') {
        ++p;
        had_zero = 1;
        if (chr(p) == '0') {
            ++p;
            while (chr(p) == '0') ++p;
        }
        if (chr(p) == 0) goto finish;
    }
    digits = p;

    /* integer digits */
    while (is_digit(chr(p))) {
        digit = chr(p);
        if (total < 9) first9 = first9 * 10u + (uint32_t)(digit - '0');
        else if (total < 16) next7 = next7 * 10u + (uint32_t)(digit - '0');
        ++total;
        ++p;
    }
    before = total;
    if (chr(p) == '.') {
        ++p;
        if (before == 0) {
            while (chr(p) == '0') { ++p; ++zeros_since; }
            digits = p;
        }
        while (is_digit(chr(p))) {
            digit = chr(p);
            ++zeros_since;
            if (digit != '0') {
                frac_scale += zeros_since;
                int32_t append = zeros_since;
                /* the first nonzero fractional digit follows stripped leading zeroes: they move the exponent
                   but are not part of the digit string */
                if (before == 0 && total == 0) append = 1;
                while (append > 0) {
                    if (total < 9) first9 = first9 * 10u;
                    else if (total < 16) next7 = next7 * 10u;
                    ++total;
                    --append;
                }
                if (total <= 9) first9 += (uint32_t)(digit - '0');
                else if (total <= 16) next7 += (uint32_t)(digit - '0');
                zeros_since = 0;
            }
            ++p;
        }
    }

    /* exponent */
    digit = chr(p);
    if (digit == 'e' || digit == 'E') {
        if (total == 0 && zeros_since == 0 && !had_zero) { p = text; goto finish; }
        gaddr q = p + 1u;
        int32_t ec = chr(q);
        if (ec == '+') ++q;
        else if (ec == '-') { exp_negative = 1; ++q; }
        if (is_digit(chr(q))) {
            while (chr(q) == '0') ++q;
            exp_count = 0;
            if (is_nonzero_digit(chr(q))) {
                do {
                    explicit_exp = explicit_exp * 10 + (chr(q) - '0');
                    ++exp_count;
                    ++q;
                } while (is_digit(chr(q)));
                if (exp_count > 8) explicit_exp = 9999999;
                if (exp_negative) explicit_exp = -explicit_exp;
                p = q;
            } else {
                p = q; /* an all-zero exponent is consumed, including its zeros */
            }
        }
    }

    if (total == 0) {
        if (zeros_since == 0 && !had_zero) p = text;
        goto finish;
    }
    explicit_exp -= frac_scale;
    if (before == 0) before = total;

    /* the first sixteen digits as a double: first9 * 10^(kept-9) + next7 */
    {
        const int32_t kept = total > 16 ? 16 : total;
        value = fcvt_d_w((int32_t)first9, 0x80120E7Cu);
        if (first9 & 0x80000000u) value = fadd(value, 4294967296.0, 0x80120E9Cu);
        if (kept > 9) {
            const double prefix = ten_pow((unsigned)(kept - 9));
            double tail = fcvt_d_w((int32_t)next7, 0x80120ED0u);
            if (next7 & 0x80000000u) tail = fadd(tail, 4294967296.0, 0x80120EECu);
            value = fadd(fmul(prefix, value, 0x80120ED8u), tail, 0x80120EF0u);
        }
        /* exact fast paths: at most fifteen digits and a power of ten that is exact in binary64 */
        if (total < 16) {
            if (explicit_exp == 0) goto finish;
            if (explicit_exp < 0) {
                if (explicit_exp > -23) { value = fdiv(value, ten_pow((unsigned)-explicit_exp), 0x80120FBCu); goto finish; }
            } else if (explicit_exp < 23) {
                value = fmul(value, ten_pow((unsigned)explicit_exp), 0x80120F30u); goto finish;
            } else {
                const int32_t split = 15 - total;
                if (explicit_exp <= -total + 0x25) {
                    value = fmul(value, ten_pow((unsigned)split), 0x80120F74u);
                    value = fmul(value, ten_pow((unsigned)(explicit_exp - split)), 0x80120F84u);
                    goto finish;
                }
            }
        }
    }

    /* scale the double estimate by 10^scale to within a few ulps */
    {
        uint32_t scale = (uint32_t)(explicit_exp + (total - (total < 16 ? total : 16)));
        if ((int32_t)scale < 1) {
            const uint32_t amount = 0u - (uint32_t)scale;
            if ((amount & 15u) != 0u) value = fdiv(value, ten_pow(amount & 15u), 0x80121120u);
            scale = amount >> 4;
            if ((amount & 0xfffffff0u) == 0u) goto correction;
            {
                int32_t index = 0;
                if ((int32_t)scale > 1) {
                    gaddr table = STRTOD_TINYTENS;
                    do {
                        if ((scale & 1u) != 0u) value = fmul(value, GVAR(double, table), 0x80121160u);
                        table += 8u; scale >>= 1; ++index;
                    } while ((int32_t)scale > 1);
                }
                const double factor = GVAR(double, STRTOD_TINYTENS + (uint32_t)index * 8u);
                const double scaled = fmul(value, factor, 0x80121194u);
                if (!feq(scaled, 0.0, 0x801211A4u)) { value = scaled; goto correction; }
                /* underflowed to zero: try the smallest denormal, else ERANGE */
                const double doubled = fadd(value, value, 0x801211B4u);
                if (!feq(fmul(doubled, factor, 0x801211B8u), 0.0, 0x801211C0u)) {
                    value = join(1u, 0u);
                    goto correction;
                }
                value = 0.0;
                GVAR(int32_t, reent) = STRTOD_ERANGE;
                goto finish;
            }
        }
        if ((scale & 15u) != 0u) value = fmul(value, ten_pow(scale & 15u), 0x80120FF4u);
        {
            const uint32_t large = scale & 0xfffffff0u;
            if (large != 0u) {
                uint32_t groups = scale >> 4;
                if (large >= 0x135u) goto overflow;
                if (groups != 0u) {
                    int32_t index = 0;
                    if ((int32_t)groups > 1) {
                        gaddr table = STRTOD_BIGTENS;
                        do {
                            if ((groups & 1u) != 0u) value = fmul(value, GVAR(double, table), 0x80121060u);
                            table += 8u; groups >>= 1; ++index;
                        } while ((int32_t)groups > 1);
                    }
                    /* the last factor is applied through the exponent field so an overflow is detected first */
                    const uint32_t boundary = (hi_word(value) + 0xFCB00000u) & 0x7FF00000u;
                    if (boundary > 0x7CA00000u) goto overflow;
                    if (boundary > 0x7C900000u) {
                        value = join(0xffffffffu, 0x7fefffffu);
                        goto correction;
                    }
                    value = join(lo_word(fmul(value, GVAR(double, STRTOD_BIGTENS + (uint32_t)index * 8u), 0x801210ACu)),
                                 hi_word(value));
                }
            }
        }
    }

correction:
    /* bc = the decimal digits as a Bigint; the loop below compares the estimate against it and adjusts by one ulp */
    bc = gdl_s2b_b(reent, digits, before, total, first9);
    for (;;) {
        uint32_t low = lo_word(value), high = hi_word(value);
        /* The loop never exits for some inputs.  Report every arrival at the loop top (0x80121240) so the verifier
           can prove the repetition: s0, s3, s4 (the end of the number), s7 and s8 (the decimal exponent). */
        {
            uint64_t lanes[32] = {0};
            lanes[16] = (uint64_t)(int64_t)(int32_t)loop_s0; lanes[19] = (uint64_t)(int64_t)(int32_t)loop_s3;
            lanes[20] = (uint64_t)(int64_t)(int32_t)p;       lanes[23] = (uint64_t)(int64_t)(int32_t)loop_s7;
            lanes[30] = (uint64_t)(int64_t)explicit_exp;
            gdl_guest_loop_head(0x80121240u, STRTOD_LOOP_LANES, lanes, 0u, 0);
        }

        bc_copy = gdl_balloc_b(reent, GVAR(uint32_t, bc + 4u));
        /* ORIGINAL DEFECT, kept on purpose: the copy covers sign, wds, the word at +0x14 and x[0..wds-2] (wds*4+8 bytes from +0x0C);
           the Bigint header here has x[] at +0x18, so the top word x[wds-1] of bc_copy is a stale word of the recycled block.  The
           result therefore depends on free-list heap contents, and some inputs never settle (see README, w1h FINDINGS). */
        OsMemcpy(GPTR(void, bc_copy + 0x0cu), GPTR(void, bc + 0x0cu), (int32_t)(GVAR(uint32_t, bc + 0x10u) * 4u + 8u));
        GVAR(gaddr, frame + 0x10u) = frame + 0x20u;
        GVAR(gaddr, frame + 0x14u) = frame + 0x24u;
        GVAR(double, frame + 0x40u) = value;
        be = gdl_double_to_bigint(reent, low, high, frame + 0x20u, frame + 0x24u);
        bd = gdl_i2b_b(reent, 1u);
        const int32_t exp2 = GVAR(int32_t, frame + 0x20u), bits = GVAR(int32_t, frame + 0x24u);
        const int32_t neg_exp = explicit_exp < 0 ? -explicit_exp : 0;
        const int32_t pos_exp = explicit_exp > 0 ? explicit_exp : 0;
        int32_t be_scale, bc_scale, bd_scale, common, tmp;
        if (exp2 < 0) { bc_scale = pos_exp - exp2; be_scale = neg_exp; }
        else { be_scale = neg_exp + exp2; bc_scale = pos_exp; }
        if (exp2 + bits - 1 < -0x3fe) common = exp2 + 0x433;
        else common = 0x36 - bits;
        be_scale += common; bc_scale += common; bd_scale = exp2 < 0 ? neg_exp : neg_exp + exp2;
        tmp = be_scale; if (bc_scale < tmp) tmp = bc_scale; if (bd_scale < tmp) tmp = bd_scale;
        if (tmp > 0) { be_scale -= tmp; bc_scale -= tmp; bd_scale -= tmp; }
        bscaled = be;
        if (neg_exp > 0) {
            const gaddr power = gdl_pow5mult_b(reent, bd, neg_exp);
            const gaddr product = gdl_bigint_mul_b(reent, power, be);
            gdl_8011fc98(reent, be);
            be = product; bd = power; bscaled = product;
        }
        if (be_scale > 0) {
            bscaled = gdl_lshift_b(reent, bscaled, be_scale);
            be = 0u;
        }
        if (pos_exp > 0) bc_copy = gdl_pow5mult_b(reent, bc_copy, pos_exp);
        if (bc_scale > 0) bc_copy = gdl_lshift_b(reent, bc_copy, bc_scale);
        if (bd_scale > 0) bd = gdl_lshift_b(reent, bd, bd_scale);
        bdiff = gdl_bigint_diff_b(reent, bscaled, bc_copy);
        direction = GVAR(int32_t, bdiff + 0x0cu);
        GVAR(int32_t, bdiff + 0x0cu) = 0;
        const int32_t order = gdl_bigint_cmp_b(bdiff, bd);
        double down, up;
        if (order < 0) {
            /* the estimate is within one unit of the decimal value: only a power of two can still need a step down */
            if (direction != 0 || lo_word(value) != 0u || (hi_word(value) & STRTOD_FRAC_MASK) != 0u) goto rounded;
            bdiff = gdl_lshift_b(reent, bdiff, 1);
            if (gdl_bigint_cmp_b(bdiff, bd) <= 0) goto rounded;
            goto step_down_one_binade;
        }
        if (order == 0) {
            /* the decimal value is exactly half-way between two doubles: round to even */
            const uint32_t lo = lo_word(value), hi = hi_word(value);
            if (direction != 0) {
                if ((hi & STRTOD_FRAC_MASK) == STRTOD_FRAC_MASK && lo == 0xffffffffu) {
                    value = join(0u, (hi & 0x7ff00000u) + 0x00100000u);
                    goto rounded;
                }
            } else if ((hi & STRTOD_FRAC_MASK) == 0u && lo == 0u) {
                goto step_down_one_binade;
            }
            if ((lo & 1u) == 0u) goto rounded;
            if (direction != 0) {
                value = fadd(value, ulp_at(frame, value), 0x801211F8u);
                goto rounded;
            }
            value = fsub(value, ulp_at(frame, value), 0x80121538u);
            if (feq(value, 0.0, 0x80121548u)) goto underflow_exit;
            goto rounded;
        }

        /* the estimate is more than one unit away: `down` is the number of units to move (half the ratio of the
           difference to the unit), `up` its signed counterpart */
        {
            const double ratio = gdl_bigint_ratio(bdiff, bd); /* reports its DIV.D at 0x80120A44 */
            if (!fle(ratio, 2.0, 0x8012157Cu)) {
                down = fmul(ratio, 0.5, 0x80121588u);
                up = direction != 0 ? down : -down;
            } else if (direction != 0) {
                down = 1.0; up = 1.0;
            } else {
                const uint32_t lo = lo_word(value), hi = hi_word(value);
                if (lo != 0u || (hi & STRTOD_FRAC_MASK) != 0u) {
                    if (lo == 1u && hi == 0u) goto underflow_exit;
                    down = 1.0; up = -1.0;
                } else if (flt(ratio, 1.0, 0x8012160Cu)) {
                    down = 0.5; up = -0.5;
                } else {
                    down = fmul(ratio, 0.5, 0x80121618u);
                    up = -down;
                }
            }
        }
        {
            const uint32_t exponent = hi_word(value) & 0x7ff00000u;
            if (exponent == 0x7fe00000u) {
                /* next to the overflow threshold: apply the correction at a reduced exponent */
                const uint32_t original_hi = hi_word(value), original_lo = lo_word(value);
                const uint32_t scaled_hi = original_hi + 0xfcb00000u;
                const double ulp = ulp_at(frame, value);
                double scaled_value = join(original_lo, scaled_hi);
                scaled_value = fadd(scaled_value, fmul(up, ulp, 0x80121670u), 0x80121684u);
                if ((scaled_hi & 0x7ff00000u) < 0x7ca00000u) {
                    value = join(lo_word(scaled_value), original_hi);
                    goto round_test;
                }
                if (original_hi == 0x7fefffffu && original_lo == 0xffffffffu) goto overflow;
                value = join(0xffffffffu, 0x7fefffffu);
                goto not_settled;
            }
            if (exponent < 0x03400001u && fle(1.0, down, 0x801216F4u)) {
                /* denormal range: move by whole units */
                const int32_t units = ftrunc_w(fadd(down, 0.5, 0x80121704u), 0x80121708u);
                up = fcvt_d_w(units, 0x8012171Cu);
                if (direction == 0) up = -up;
            }
            value = fadd(value, fmul(up, ulp_at(frame, value), 0x80121734u), 0x8012173Cu);
round_test:
            if (exponent != (hi_word(value) & 0x7ff00000u)) goto not_settled;
            {
                const int32_t whole = ftrunc_w(down, 0x80121758u);
                down = fsub(down, fcvt_d_w(whole, 0x8012176Cu), 0x80121774u);
                if (direction == 0 && lo_word(value) == 0u && (hi_word(value) & STRTOD_FRAC_MASK) == 0u) {
                    if (flt(down, GVAR(double, STRTOD_HALF_Z), 0x801217C8u)) goto rounded;
                } else {
                    if (flt(down, GVAR(double, STRTOD_HALF_LO), 0x8012179Cu)) goto rounded;
                    if (flt(GVAR(double, STRTOD_HALF_HI), down, 0x801217B4u)) goto rounded;
                }
            }
        }
not_settled:
        /* not settled: free this round's Bigints (not the decimal one) and iterate with the corrected estimate */
        gdl_8011fc98(reent, bscaled); gdl_8011fc98(reent, bc_copy);
        gdl_8011fc98(reent, bd); gdl_8011fc98(reent, bdiff);
        loop_s0 = bscaled; loop_s3 = bdiff; loop_s7 = bd;
        bscaled = bc_copy = bd = bdiff = 0u; be = 0u;
        continue;

step_down_one_binade:
        value = join(0xffffffffu, ((hi_word(value) & 0x7ff00000u) - 0x00100000u) | STRTOD_FRAC_MASK);
rounded:
        gdl_8011fc98(reent, bscaled); gdl_8011fc98(reent, bc_copy);
        gdl_8011fc98(reent, bd); gdl_8011fc98(reent, bc);
        gdl_8011fc98(reent, bdiff);
        goto finish;
    }
underflow_exit:
    /* the correction would underflow to zero: ERANGE and +0, nothing freed (the original leaves its Bigints) */
    value = 0.0;
    GVAR(int32_t, reent) = STRTOD_ERANGE;
    goto finish;
overflow:
    value = GVAR(double, STRTOD_HUGE);
    GVAR(int32_t, reent) = STRTOD_ERANGE;
finish:
    if (endptr) GVAR(gaddr, endptr) = p;
    if (negative) {
        if (is_zero_bits(value)) value = join(0u, 0x80000000u);
        else value = join(lo_word(value), hi_word(value) ^ 0x80000000u);
    }
    gdl_guest_frame_release();
    return value;
}
