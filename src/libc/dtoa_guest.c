/* 0x8011EA20: the game's newlib _dtoa_r (mprec.c / dtoa.c of the newlib 1.x line), reentrant double -> decimal
 * digits.  See src/libc/dtoa_guest.h for the ABI.
 *
 * The routine is newlib's algorithm with the compiler's quirks kept, because they change results:
 *  - d2 of a normalized input keeps the low word of d but takes the high fraction bits from a stale stack word: GCC
 *    read word0(d2) before it stored d2 (frame +0x28/+0x2C, raw 0x8011EBDC..0x8011EBFC);
 *  - the quick path's eps adjustment word0(eps) -= (P-1)*Exp_msk1 is lost the same way (the adjusted word is stored
 *    before the double, raw 0x8011F07C..0x8011F09C), so eps = ieps*d + 7 is at least 7;
 *  - spec_case is only assigned for modes 0 and 1; modes 2..9 read the stale frame word +0x58 (raw 0x8011F80C).
 * Floating point: every FP instruction of the original that can set a cause (ADD/SUB/MUL/DIV/CVT/TRUNC/C.cond) is
 * reported at its raw PC with its exact IEEE causes (gdl_guest_fp_instruction), so the FCR31 cause field, the sticky
 * flags and every event match the original under any rounding mode.  An enabled exception can only be raised by the
 * log10 estimate (0x8011ECA4..0x8011ECE4: its TRUNC.W.D always rounds a non-integer, so Inexact is the latest cause,
 * and no later instruction can overflow, underflow, divide by zero or meet a NaN for a finite input); the estimate
 * therefore also publishes the original's trap state ($v0, $sp, $ra, $f0..$f5 and the frame). */
#include "dtoa_guest.h"
#include "adapters.h"
#include "bigint_alloc.h"
#include "bigint_diff.h"
#include "bigint_helpers.h"
#include "bigint_mul.h"
#include "bigint_multadd.h"
#include "bigint_pow5.h"
#include "bigint_quorem.h"
#include "bigint_shift.h"
#include "double_to_bigint_a.h"
#include "newlib_runtime.h"
#include "os/gdl_os.h"
#include "gdl_fp.h"
#include <stdint.h>
#include <string.h>
#include <math.h>

#define DTOA_TENS     0x80151DB8u /* double[23]: 1e0 .. 1e22 */
#define DTOA_BIGTENS  0x80151E80u /* double[5]: 1e16, 1e32, 1e64, 1e128, 1e256 */
#define DTOA_LOG10_C1 0x80151EC0u /* 0.289529654602168 */
#define DTOA_LOG10_C2 0x80151EC8u /* 0.301029995663981 (log10 2) */
#define DTOA_LOG10_C0 0x80151ED0u /* 0.1760912590558 */
#define DTOA_STR_INFINITY 0x80151EA8u
#define DTOA_STR_NAN      0x80151EB4u
#define DTOA_STR_ZERO     0x80151EB8u
#define REENT_RESULT   0x64u      /* struct _reent: _result (Bigint *) */
#define REENT_RESULT_K 0x68u      /* struct _reent: _result_k */
#define BIGINT_K       0x04u
#define BIGINT_MAXWDS  0x08u
#define BIGINT_SIGN    0x0Cu
#define BIGINT_WDS     0x10u
#define BIGINT_X       0x18u

static uint64_t dbits(double x) { uint64_t u; memcpy(&u, &x, 8); return u; }
static double dfrom(uint64_t u) { double x; memcpy(&x, &u, 8); return x; }
static uint32_t word0(double x) { return (uint32_t)(dbits(x) >> 32); }
static uint32_t word1(double x) { return (uint32_t)dbits(x); }
static double make_double(uint32_t hi, uint32_t lo) { return dfrom(((uint64_t)hi << 32) | lo); }
static double tens(int32_t i) { return GVAR(double, DTOA_TENS + 8u * (uint32_t)i); }
static double bigtens(int32_t i) { return GVAR(double, DTOA_BIGTENS + 8u * (uint32_t)i); }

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
    if (sha > 74u || shb > 74u) return GDL_FP_INEXACT; /* the smaller operand lies entirely below the rounding bit */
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

/* ---- the log10 estimate with the original's trap state (see the file header) ---- */
typedef struct {
    gaddr frame;      /* the original's $sp */
    uint64_t v0;      /* the original's $v0 while the estimate runs */
    uint64_t s3;      /* $s3: the binary exponent i */
    gaddr b;          /* $s8: the Bigint of d */
    uint64_t f[6];    /* the original's $f0..$f5 */
} TrapState;
static void trap_publish(const TrapState *t)
{
    gdl_guest_gpr_out_set(2u, t->v0);
    gdl_guest_gpr_out_set(16u, (uint64_t)(int64_t)(int32_t)(t->frame + 0x18u)); /* $s0 = &d */
    gdl_guest_gpr_out_set(19u, t->s3);
    gdl_guest_gpr_out_set(29u, (uint64_t)(int64_t)(int32_t)t->frame);
    gdl_guest_gpr_out_set(30u, (uint64_t)(int64_t)(int32_t)t->b);
    gdl_guest_gpr_out_set(31u, UINT64_C(0xFFFFFFFF8011EBB8)); /* return address of the d2b call */
    for (unsigned k = 0; k < 6u; ++k) gdl_guest_fpr_out_set(k, t->f[k]);
}
/* one instruction of the estimate: fd = op(fs, ft); a trapping instruction leaves fd unwritten */
static double estimate_op(TrapState *t, unsigned fd, double x, uint32_t causes, uint32_t pc)
{
    if (causes) trap_publish(t);
    gdl_guest_fp_instruction(causes, pc);
    t->f[fd] = dbits(x);
    return x;
}
static double est_add(TrapState *t, unsigned fd, double l, double r, uint32_t pc)
{
    volatile double vl = l, vr = r, v = vl + vr;
    return estimate_op(t, fd, v, add_causes(l, r, v), pc);
}
static double est_mul(TrapState *t, unsigned fd, double l, double r, uint32_t pc)
{
    volatile double vl = l, vr = r, v = vl * vr;
    return estimate_op(t, fd, v, mul_causes(l, r, v), pc);
}

/* one digit store into the result buffer; a buffer that could not be allocated faults at the original's SB */
static void put_digit(uint32_t pc, gaddr s, uint32_t c) { gdl_guest_store8_checked(pc, s, (uint8_t)c); }

gaddr gdl_dtoa_guest(gaddr ptr, gaddr value, uint32_t mode, uint32_t ndigits_arg,
                     gaddr decpt, gaddr sign, gaddr rve)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    const gaddr frame = gdl_guest_frame(0x98u);
    int32_t ndigits = (int32_t)ndigits_arg;
    TrapState ts;

    /* prologue: callee-saved registers and the argument home slots (the frame is part of a trap's state) */
    static const uint8_t saved_reg[] = { 16, 17, 18, 19, 20, 21, 22, 23, 30, 31 };
    for (unsigned k = 0; k < sizeof saved_reg; ++k)
        GVAR(uint32_t, frame + 0x70u + 4u * k) = (uint32_t)gdl_guest_gpr_read64(saved_reg[k]);
    GVAR(gaddr, frame + 0x98u) = ptr;
    GVAR(uint32_t, frame + 0xA0u) = mode;
    GVAR(int32_t, frame + 0xA4u) = ndigits;
    ts.frame = frame;
    ts.v0 = 0;
    for (unsigned k = 0; k < 6u; ++k) ts.f[k] = gdl_guest_fpr_read64(k);
    ts.f[0] = GVAR(uint64_t, value);
    GVAR(uint64_t, frame + 0x18u) = ts.f[0];

    /* release the previous result */
    if (GVAR(gaddr, ptr + REENT_RESULT) != 0) {
        const gaddr old = GVAR(gaddr, ptr + REENT_RESULT);
        GVAR(int32_t, old + BIGINT_K) = GVAR(int32_t, ptr + REENT_RESULT_K);
        GVAR(int32_t, old + BIGINT_MAXWDS) = 1 << (GVAR(uint32_t, ptr + REENT_RESULT_K) & 31u);
        gdl_8011a6d4(ptr, old); /* Bfree */
        GVAR(gaddr, ptr + REENT_RESULT) = 0;
    }
    double d = dfrom(GVAR(uint64_t, value));
    if (word0(d) & 0x80000000u) {
        GVAR(int32_t, sign) = 1;
        d = make_double(word0(d) & 0x7FFFFFFFu, word1(d));
    } else {
        GVAR(int32_t, sign) = 0;
    }
    GVAR(uint64_t, frame + 0x18u) = dbits(d);

    if ((word0(d) & 0x7FF00000u) == 0x7FF00000u) {
        /* Infinity or NaN */
        GVAR(int32_t, decpt) = 9999;
        const gaddr s = (word1(d) == 0 && (word0(d) & 0xFFFFFu) == 0) ? DTOA_STR_INFINITY : DTOA_STR_NAN;
        if (rve) GVAR(gaddr, rve) = GVAR(char, s + 3) ? s + 8 : s + 3;
        gdl_guest_frame_release();
        return s;
    }
    ts.f[1] = dbits(d); ts.f[0] = 0;
    if (feq(d, 0.0, 0x8011EB5Cu)) {
        GVAR(int32_t, decpt) = 1;
        if (rve) GVAR(gaddr, rve) = DTOA_STR_ZERO + 1u;
        gdl_guest_frame_release();
        return DTOA_STR_ZERO;
    }

    /* b = d2b(d, &be, &bbits); be and bbits live at frame +0x20 / +0x24 */
    GVAR(uint64_t, frame + 0x68u) = dbits(d);
    GVAR(gaddr, frame + 0x10u) = frame + 0x20u;
    GVAR(gaddr, frame + 0x14u) = frame + 0x24u;
    gaddr b = gdl_double_to_bigint_a(ptr, word1(d), word0(d), frame + 0x20u, frame + 0x24u);
    const int32_t be = GVAR(int32_t, frame + 0x20u);
    const int32_t bbits = GVAR(int32_t, frame + 0x24u);
    ts.b = b;

    /* d2 = d scaled into [1, 2) (frame +0x28), i = binary exponent; denorm at frame +0x5C */
    int32_t i = (int32_t)((word0(d) >> 20) & 0x7FFu);
    int denorm;
    double d2;
    if (i != 0) {
        /* word0(d2) is read from the frame before d2 is stored (see the file header) */
        const uint32_t hi = (GVAR(uint32_t, frame + 0x2Cu) & 0xFFFFFu) | 0x3FF00000u;
        i -= 1023;
        denorm = 0;
        GVAR(int32_t, frame + 0x5Cu) = 0;
        d2 = make_double(hi, word1(d));
        GVAR(uint64_t, frame + 0x28u) = dbits(d2);
        ts.f[0] = dbits(d);
        ts.v0 = hi;
    } else {
        /* d is denormalized */
        const int32_t e = bbits + be;
        i = e + 1074;
        const uint32_t x = i > 32 ? word0(d) << ((64 - i) & 31) | word1(d) >> ((e + 1042) & 31) : word1(d) << ((32 - i) & 31);
        double xd = fcvt_d_w((int32_t)x, 0x8011EC50u);
        i -= 1075;
        if ((int32_t)x < 0) {
            ts.f[0] = UINT64_C(0x41F0000000000000);
            xd = fadd(xd, 4294967296.0, 0x8011EC6Cu);
        }
        denorm = 1;
        GVAR(int32_t, frame + 0x5Cu) = 1;
        d2 = make_double(word0(xd) - 31u * 0x100000u, word1(xd));
        GVAR(uint64_t, frame + 0x28u) = dbits(d2);
        ts.f[1] = dbits(xd);
        ts.v0 = (uint64_t)(int64_t)(int32_t)(frame + 0x28u);
    }

    /* ds = (d2 - 1.5)*0.289529654602168 + 0.1760912590558 + i*0.301029995663981; k = floor(ds) */
    ts.s3 = (uint64_t)(int64_t)i;
    ts.f[0] = dbits(d2);
    ts.f[1] = dbits(1.5);
    double ds = est_add(&ts, 0, d2, -1.5, 0x8011ECA4u);
    ts.f[1] = dbits(GVAR(double, DTOA_LOG10_C1));
    ds = est_mul(&ts, 0, ds, GVAR(double, DTOA_LOG10_C1), 0x8011ECB0u);
    ts.f[2] = dbits(GVAR(double, DTOA_LOG10_C2));
    ts.f[3] = dbits(GVAR(double, DTOA_LOG10_C0));
    const double di = estimate_op(&ts, 1, (double)i, 0u, 0x8011ECCCu);
    const double i_term = est_mul(&ts, 1, di, GVAR(double, DTOA_LOG10_C2), 0x8011ECD0u);
    ds = est_add(&ts, 0, ds, GVAR(double, DTOA_LOG10_C0), 0x8011ECD4u);
    ds = est_add(&ts, 2, ds, i_term, 0x8011ECD8u);
    ts.f[0] = 0;
    int32_t k;
    {
        /* TRUNC.W.D $f5: the estimate's last instruction that can trap */
        uint32_t causes = 0;
        if (!isfinite(ds) || ds >= 2147483648.0 || ds < -2147483648.0) { causes = GDL_FP_INVALID; k = 0x7FFFFFFF; }
        else { k = (int32_t)trunc(ds); causes = (double)k == ds ? 0u : GDL_FP_INEXACT; }
        if (causes) trap_publish(&ts);
        gdl_guest_fp_instruction(causes, 0x8011ECE4u);
        gdl_guest_fpr_write32(5u, (uint32_t)k);
    }
    GVAR(int32_t, frame + 0x48u) = k;
    if (flt(ds, 0.0, 0x8011ECECu) && !feq(ds, fcvt_d_w(k, 0x8011ED00u), 0x8011ED04u))
        k--;
    int k_check = 1;
    if ((uint32_t)k <= 22u) {
        if (flt(d, tens(k), 0x8011ED4Cu))
            k--;
        k_check = 0;
    }

    int32_t j = bbits - i - 1;
    int32_t b2, s2, b5, s5;
    if (j >= 0) { b2 = 0; s2 = j; } else { b2 = -j; s2 = 0; }
    if (k >= 0) { b5 = 0; s5 = k; s2 += k; } else { b2 -= k; b5 = -k; s5 = 0; }
    if (mode > 9u) mode = 0;
    int try_quick = 1;
    if ((int32_t)mode > 5) { mode -= 4; try_quick = 0; }
    int leftright = 1;
    int32_t ilim = 0, ilim1 = 0;
    switch (mode) {
    case 0:
    case 1:
        ilim = ilim1 = -1;
        i = 18;
        ndigits = 0;
        break;
    case 2:
        leftright = 0;
        /* fall through */
    case 4:
        if (ndigits <= 0) ndigits = 1;
        ilim = ilim1 = i = ndigits;
        break;
    case 3:
        leftright = 0;
        /* fall through */
    case 5:
        i = ndigits + k + 1;
        ilim = i;
        ilim1 = i - 1;
        if (i <= 0) i = 1;
        break;
    }
    /* the result buffer: the smallest Bigint whose words hold i characters */
    GVAR(int32_t, ptr + REENT_RESULT_K) = 0;
    for (uint32_t room = 4; room + 0x18u < (uint32_t)i; room <<= 1)
        GVAR(int32_t, ptr + REENT_RESULT_K) += 1;
    const gaddr s0 = gdl_balloc_a(ptr, GVAR(uint32_t, ptr + REENT_RESULT_K));
    GVAR(gaddr, ptr + REENT_RESULT) = s0;
    gaddr s = s0;
    gaddr S = 0, mhi = 0, mlo = 0;

    if ((uint32_t)ilim <= 14u && try_quick) {
        /* Try to get by with floating-point arithmetic. */
        const int32_t k0 = k, ilim0 = ilim;
        const double d_saved = d;
        int32_t ieps = 2; /* conservative */
        double eps;
        i = 0;
        if (k > 0) {
            ds = tens(k & 0xF);
            j = k >> 4;
            if (j & 0x10) {
                /* prevent overflows */
                j &= 0xF;
                d = fdiv(d, bigtens(4), 0x8011EF3Cu);
                ieps = 3;
            }
            for (; j; j >>= 1, i++)
                if (j & 1) {
                    ieps++;
                    ds = fmul(ds, bigtens(i), 0x8011EF6Cu);
                }
            d = fdiv(d, ds, 0x8011EF7Cu);
        } else if (k < 0) {
            const int32_t j1 = -k;
            d = fmul(d, tens(j1 & 0xF), 0x8011EFB0u);
            for (j = j1 >> 4; j; j >>= 1, i++)
                if (j & 1) {
                    ieps++;
                    d = fmul(d, bigtens(i), 0x8011EFDCu);
                }
        }
        if (k_check && flt(d, 1.0, 0x8011F010u) && ilim > 0) {
            if (ilim1 <= 0)
                goto fast_failed;
            ilim = ilim1;
            k--;
            d = fmul(d, 10.0, 0x8011F048u);
            ieps++;
        }
        /* eps = ieps*d + 7; newlib then subtracts (P-1) from its exponent, which this build loses (file header) */
        eps = fadd(fmul(fcvt_d_w(ieps, 0x8011F068u), d, 0x8011F074u), 7.0, 0x8011F090u);
        if (ilim == 0) {
            d = fsub(d, 5.0, 0x8011F0B8u);
            if (flt(eps, d, 0x8011F0C0u))
                goto one_digit;
            if (flt(d, -eps, 0x8011F0D4u))
                goto no_digits;
            goto fast_failed;
        }
        if (leftright) {
            /* Use Steele & White method of only generating digits needed. */
            eps = fsub(fdiv(0.5, tens(ilim - 1), 0x8011F11Cu), eps, 0x8011F124u);
            for (i = 0;;) {
                const int32_t L = ftrunc_w(d, 0x8011F14Cu);
                d = fsub(d, fcvt_d_w(L, 0x8011F160u), 0x8011F164u);
                put_digit(0x8011F170u, s, (uint32_t)('0' + L));
                s++;
                if (flt(d, eps, 0x8011F17Cu))
                    goto ret1;
                if (flt(fsub(1.0, d, 0x8011F18Cu), eps, 0x8011F190u))
                    goto bump_up;
                if (++i >= ilim)
                    break;
                eps = fmul(eps, 10.0, 0x8011F1B4u);
                d = fmul(d, 10.0, 0x8011F1B8u);
            }
        } else {
            /* Generate ilim digits, then fix them up. */
            eps = fmul(eps, tens(ilim - 1), 0x8011F1E8u);
            for (i = 1;; i++) {
                const int32_t L = ftrunc_w(d, 0x8011F214u);
                d = fsub(d, fcvt_d_w(L, 0x8011F228u), 0x8011F22Cu);
                put_digit(0x8011F238u, s, (uint32_t)('0' + L));
                s++;
                if (i == ilim) {
                    if (flt(fadd(eps, 0.5, 0x8011F24Cu), d, 0x8011F254u))
                        goto bump_up;
                    if (flt(d, fsub(0.5, eps, 0x8011F264u), 0x8011F268u)) {
                        /* never: eps >= 7 here (file header) */
                        while (GVAR(char, --s) == '0')
                            ;
                        s++;
                        goto ret1;
                    }
                    break;
                }
                d = fmul(d, 10.0, 0x8011F2A4u);
            }
        }
    fast_failed:
        s = s0;
        d = d_saved;
        k = k0;
        ilim = ilim0;
    }

    /* Do we have a "small" integer? */
    if (be >= 0 && k <= 14) {
        ds = tens(k);
        if (ndigits < 0 && ilim <= 0) {
            S = mhi = 0;
            if (ilim < 0 || fle(d, fmul(ds, 5.0, 0x8011F324u), 0x8011F32Cu))
                goto no_digits;
            goto one_digit;
        }
        for (i = 1;; i++) {
            const int32_t L = ftrunc_w(fdiv(d, ds, 0x8011F348u), 0x8011F34Cu);
            d = fsub(d, fmul(fcvt_d_w(L, 0x8011F360u), ds, 0x8011F364u), 0x8011F368u);
            put_digit(0x8011F374u, s, (uint32_t)('0' + L));
            s++;
            if (i == ilim) {
                d = fadd(d, d, 0x8011F388u);
                if (flt(ds, d, 0x8011F390u) || (feq(d, ds, 0x8011F3A0u) && (L & 1)))
                    goto bump_up;
                break;
            }
            d = fmul(d, 10.0, 0x8011F428u);
            if (feq(d, 0.0, 0x8011F438u))
                break;
        }
        goto ret1;
    }

    {
        int32_t m2 = b2, m5 = b5;
        uint32_t dig = 0;
        int32_t spec_case;
        if (leftright) {
            if ((int32_t)mode < 2) {
                i = denorm ? be + 1075 : 54 - bbits;
            } else {
                j = ilim - 1;
                if (m5 >= j) {
                    m5 -= j;
                } else {
                    j -= m5;
                    s5 += j;
                    b5 += j;
                    m5 = 0;
                }
                i = ilim;
                if (i < 0) {
                    m2 -= i;
                    i = 0;
                }
            }
            b2 += i;
            s2 += i;
            mhi = gdl_i2b_a(ptr, 1);
        }
        if (m2 > 0 && s2 > 0) {
            i = m2 < s2 ? m2 : s2;
            b2 -= i;
            m2 -= i;
            s2 -= i;
        }
        if (b5 > 0) {
            if (leftright) {
                if (m5 > 0) {
                    mhi = gdl_pow5mult_a(ptr, mhi, m5);
                    const gaddr b1 = gdl_bigint_mul_a(ptr, mhi, b);
                    gdl_8011a6d4(ptr, b);
                    b = b1;
                }
                j = b5 - m5;
                if (j)
                    b = gdl_pow5mult_a(ptr, b, j);
            } else {
                b = gdl_pow5mult_a(ptr, b, b5);
            }
        }
        S = gdl_i2b_a(ptr, 1);
        if (s5 > 0)
            S = gdl_pow5mult_a(ptr, S, s5);

        /* Check for special case that d is a normalized power of 2.  Only modes 0 and 1 assign spec_case; the
         * others use whatever the frame word holds (file header). */
        if ((int32_t)mode < 2) {
            spec_case = 0;
            if (word1(d) == 0 && (word0(d) & 0xFFFFFu) == 0 && (word0(d) & 0x7FF00000u)) {
                /* The special case */
                b2 += 1;
                s2 += 1;
                spec_case = 1;
            }
            GVAR(int32_t, frame + 0x58u) = spec_case;
        }

        /* Arrange for convenient computation of quotients: shift left if necessary so divisor has 4 leading 0 bits. */
        i = (s5 ? 32 - (int32_t)gdl_hi0bits_a(GVAR(uint32_t, S + BIGINT_X + 4u * (GVAR(uint32_t, S + BIGINT_WDS) - 1u))) : 1) + s2;
        i &= 0x1F;
        if (i)
            i = 32 - i;
        if (i > 4) {
            i -= 4;
            b2 += i; m2 += i; s2 += i;
        } else if (i < 4) {
            i += 28;
            b2 += i; m2 += i; s2 += i;
        }
        if (b2 > 0)
            b = gdl_lshift_a(ptr, b, b2);
        if (s2 > 0)
            S = gdl_lshift_a(ptr, S, s2);
        if (k_check && gdl_bigint_cmp_a(b, S) < 0) {
            k--;
            b = gdl_multadd_a(ptr, b, 10, 0); /* we botched the k estimate */
            if (leftright)
                mhi = gdl_multadd_a(ptr, mhi, 10, 0);
            ilim = ilim1;
        }
        if (ilim <= 0 && (int32_t)mode > 2) {
            if (ilim < 0)
                goto no_digits;
            S = gdl_multadd_a(ptr, S, 5, 0);
            if (gdl_bigint_cmp_a(b, S) <= 0)
                goto no_digits; /* no digits, fcvt style */
            goto one_digit;
        }
        if (leftright) {
            if (m2 > 0)
                mhi = gdl_lshift_a(ptr, mhi, m2);
            /* Compute mlo -- check for special case that d is a normalized power of 2. */
            mlo = mhi;
            if (GVAR(int32_t, frame + 0x58u)) {
                mhi = gdl_balloc_a(ptr, GVAR(uint32_t, mhi + BIGINT_K));
                OsMemcpy(GPTR(void, mhi + BIGINT_SIGN), GPTR(void, mlo + BIGINT_SIGN),
                         (int32_t)(GVAR(uint32_t, mlo + BIGINT_WDS) * 4u + 8u)); /* Bcopy */
                mhi = gdl_lshift_a(ptr, mhi, 1);
            }
            for (i = 1;; i++) {
                dig = gdl_bigint_quorem_a(b, S) + '0';
                /* Do we yet have the shortest decimal string that will round to d? */
                j = gdl_bigint_cmp_a(b, mlo);
                const gaddr delta = gdl_bigint_diff_a(ptr, S, mhi);
                int32_t j1 = gdl_guest_load32_checked(0x8011F894u, delta + BIGINT_SIGN) ? 1 : gdl_bigint_cmp_a(b, delta);
                gdl_8011a6d4(ptr, delta);
                if (j1 == 0 && mode == 0 && !(word1(d) & 1)) {
                    if (dig == '9')
                        goto round_9_up;
                    if (j > 0)
                        dig++;
                    put_digit(0x8011F8F4u, s, dig);
                    s++;
                    goto ret;
                }
                if (j < 0 || (j == 0 && mode == 0 && !(word1(d) & 1))) {
                    if (j1 > 0) {
                        b = gdl_lshift_a(ptr, b, 1);
                        j1 = gdl_bigint_cmp_a(b, S);
                        if (j1 > 0 || (j1 == 0 && (dig & 1))) {
                            if (dig++ == '9')
                                goto round_9_up;
                            put_digit(0x8011F97Cu, s, dig);
                        } else {
                            put_digit(j1 != 0 ? 0x8011F958u : 0x8011F964u, s, dig);
                        }
                    } else {
                        put_digit(0x8011F8F4u, s, dig);
                    }
                    s++;
                    goto ret;
                }
                if (j1 > 0) {
                    if (dig == '9') { /* possible if i == 1 */
                    round_9_up:
                        put_digit(0x8011F994u, s, '9');
                        s++;
                        goto roundoff;
                    }
                    put_digit(0x8011F9A4u, s, dig + 1);
                    s++;
                    goto ret;
                }
                put_digit(0x8011F9A8u, s, dig);
                s++;
                if (i == ilim)
                    break;
                b = gdl_multadd_a(ptr, b, 10, 0);
                if (mlo == mhi) {
                    mlo = mhi = gdl_multadd_a(ptr, mhi, 10, 0);
                } else {
                    mlo = gdl_multadd_a(ptr, mlo, 10, 0);
                    mhi = gdl_multadd_a(ptr, mhi, 10, 0);
                }
            }
        } else {
            for (i = 1;; i++) {
                dig = gdl_bigint_quorem_a(b, S) + '0';
                put_digit(0x8011FA40u, s, dig);
                s++;
                if (i >= ilim)
                    break;
                b = gdl_multadd_a(ptr, b, 10, 0);
            }
        }

        /* Round off last digit */
        b = gdl_lshift_a(ptr, b, 1);
        j = gdl_bigint_cmp_a(b, S);
        if (j > 0 || (j == 0 && (dig & 1))) {
        roundoff:
            while (GVAR(char, --s) == '9')
                if (s == s0) {
                    k++;
                    put_digit(0x8011FB0Cu, s, '1');
                    s++;
                    goto ret;
                }
            put_digit(0x8011FAECu, s, (uint32_t)GVAR(uint8_t, s) + 1u);
            s++;
        } else {
            while (GVAR(char, --s) == '0')
                ;
            s++;
        }
        goto ret;
    }

bump_up:
    /* the last digit is at s - 1 */
    while (GVAR(char, --s) == '9')
        if (s == s0) {
            k++;
            put_digit(0x8011F410u, s, '0');
            break;
        }
    put_digit(0x8011F3F0u, s, (uint32_t)GVAR(uint8_t, s) + 1u);
    s++;
    goto ret1;

no_digits:
    k = -1 - ndigits;
    goto ret;
one_digit:
    put_digit(0x8011F7D0u, s, '1');
    s++;
    k++;
ret:
    gdl_8011a6d4(ptr, S);
    if (mhi) {
        if (mlo && mlo != mhi)
            gdl_8011a6d4(ptr, mlo);
        gdl_8011a6d4(ptr, mhi);
    }
ret1:
    gdl_8011a6d4(ptr, b);
    put_digit(0x8011FB84u, s, 0);
    GVAR(int32_t, decpt) = k + 1;
    if (rve)
        GVAR(gaddr, rve) = s;
    gdl_guest_frame_release();
    return s0;
}
