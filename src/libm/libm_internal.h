/* Private helpers shared by the files of src/libm. */
#ifndef GDL_LIBM_INTERNAL_H
#define GDL_LIBM_INTERNAL_H
#include "gdl_fp.h"
#include "gdl_libm.h"

#define G_REENT 0x8021D2B4u   /* gaddr: the C library's re-entrancy structure pointer */
#define MATH_ERROR 0x800C4A64u /* MathError(reent, name, x, y, type, value): prints the diagnostic and returns +0.0f */

/* error types passed to MathError */
#define MATH_DOMAIN 1
#define MATH_OVERFLOW 3
#define MATH_UNDERFLOW 4

static inline float libm_bits(uint32_t u) { return gdl_bits_float(u); }
static inline uint32_t libm_exponent_field(float x) { return (gdl_fbits(x) >> 23) & 0xFF; }

static inline float libm_math_error(gaddr reent, gaddr name, float x, float y, uint32_t type, float value)
{
    gdl_guest_regs r = { { reent, name, gdl_fbits(x), gdl_fbits(y) } };
    r.stack[0] = type;
    r.stack[1] = gdl_fbits(value);
    r.stack_words = 2; /* type and value: needed when a caller holds a guest frame (BossCamUpdate), 2026-11-13 */
    gdl_guest_call(MATH_ERROR, &r);
    return gdl_bits_float(r.f0);
}

#define LIBM_INLINE static inline __attribute__((always_inline))

#endif
