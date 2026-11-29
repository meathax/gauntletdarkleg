/* The game's math library.  It is not fdlibm: it is a small single-precision
 * library (polynomial kernels evaluated with MADD.S, an error hook that
 * formats "%s(%g): DOMAIN error").  It exists twice in the executable: once
 * under the double-precision names (the compiler was run with 32-bit doubles)
 * and once under the float names.  Both copies are instruction-identical
 * except for the helpers they call.
 *
 * Kept as source because the results feed game logic bit for bit; a host
 * libm would give different last-place rounding. */
#ifndef GDL_LIBM_H
#define GDL_LIBM_H
#include <stdint.h>
#include "gdl_guest.h"

float gdl_fabsf(float x);            /* 0x80115ABC */
float gdl_infinity(void);            /* 0x80115F24 (double-name copy) */
float gdl_infinityf(void);           /* 0x80115F38 */
float gdl_two23(void);               /* 0x80115F6C (double-name copy) */
float gdl_two23f(void);              /* 0x80115F80 */
float gdl_sin_kernel(float x);       /* 0x801167EC (double-name copy) */
float gdl_sin_kernelf(float x);      /* 0x80116A7C */
float gdl_atan_kernel(float x);      /* 0x8011746C (double-name copy) */
float gdl_atan_kernelf(float x);     /* 0x8011552C */
float gdl_atan_positive(float x);    /* 0x8011750C (double-name copy) */
float gdl_atan_positivef(float x);   /* 0x801155CC */
float gdl_atanf(float x);            /* 0x8011566C */

/* entry points (src/libm/trig.c).  The *_impl routines take the C library's
 * re-entrancy pointer first; it is only passed on to MathError. */
float gdl_frexp_impl(gaddr reent, float x, int32_t *exponent);  /* 0x80115D4C (double-name copy) */
float gdl_frexpf_impl(gaddr reent, float x, int32_t *exponent); /* 0x80115E38 */
float gdl_ldexp_impl(gaddr reent, float x, int32_t n);          /* 0x80115F90 (forwards to ldexpf) */
float gdl_ldexpf_impl(gaddr reent, float x, int32_t n);         /* 0x80115FD8 */
float gdl_fmod_impl(gaddr reent, float x, float y);             /* 0x801175E4 (double-name copy) */
float gdl_fmodf_impl(gaddr reent, float x, float y);            /* 0x80115BCC */
float gdl_fmodf(float x, float y);                              /* 0x80115D20 */
float gdl_sin_impl(gaddr reent, float x);                       /* 0x80116878 (double-name copy) */
float gdl_sin(float x);                                         /* 0x801169BC */
float gdl_sinf_impl(gaddr reent, float x);                      /* 0x80116B08 */
float gdl_sinf(float x);                                        /* 0x80116C4C */
float gdl_cos_impl(gaddr reent, float x);                       /* 0x801169E4 (double-name copy) */
float gdl_cos(float x);                                         /* 0x80116A54 */
float gdl_cosf_impl(gaddr reent, float x);                      /* 0x80116C74 */
float gdl_cosf(float x);                                        /* 0x80116CE4 */

/* src/libm/elementary.c */
float gdl_modf(float x, float *ip);                             /* 0x8011612C (double-name copy) */
float gdl_modff(float x, float *ip);                            /* 0x80116218 */
float gdl_floor(float x);                                       /* 0x80115AFC (double-name copy) */
float gdl_floorf(float x);                                      /* 0x80115B64 */
float gdl_ceil(float x);                                        /* 0x80115B44 (double-name copy) */
float gdl_ceilf(float x);                                       /* 0x80115BAC */
float gdl_atan2(float y, float x);                              /* 0x80115364 (double-name copy) */
float gdl_atan2f(float y, float x);                             /* 0x80115448 */
float gdl_asincos_impl(gaddr reent, float x, int32_t is_acos, gaddr name);  /* 0x80114DDC (double-name copy) */
float gdl_asincosf_impl(gaddr reent, float x, int32_t is_acos, gaddr name); /* 0x801150A0 */
float gdl_acos_r(gaddr reent, float x);                         /* 0x8011504C */
float gdl_acos(float x);                                        /* 0x80115070 */
float gdl_acosf_r(gaddr reent, float x);                        /* 0x80115310 */
float gdl_acosf(float x);                                       /* 0x80115334 */
float gdl_exp_impl(gaddr reent, float x);                       /* 0x801156A4 (double-name copy) */
float gdl_exp(float x);                                         /* 0x80115888 */
float gdl_expf_impl(gaddr reent, float x);                      /* 0x801158B0 */
float gdl_log_impl(gaddr reent, float x);                       /* 0x80117764 (double-name copy) */
float gdl_logf_impl(gaddr reent, float x);                      /* 0x80117928 */
float gdl_pow_impl(gaddr reent, float x, float y);              /* 0x80116304 (double-name copy, unused) */
float gdl_powf_impl(gaddr reent, float x, float y);             /* 0x80116578 */
float gdl_pow(float x, float y);                                /* 0x8011654C (uses the float copy) */
float gdl_powf(float x, float y);                               /* 0x801167C0 */
float gdl_sqrt_impl(gaddr reent, float x);                      /* 0x80116D0C (double-name copy) */
float gdl_sqrt(float x);                                        /* 0x80116EE4 */
float gdl_sqrtf_impl(gaddr reent, float x);                     /* 0x80116F0C */
float gdl_sqrtf(float x);                                       /* 0x801170E4 */
float gdl_tanf_impl(gaddr reent, float x, float ax, int32_t mode); /* 0x8011710C */
float gdl_cotanf_impl(gaddr reent, float x);                    /* 0x80117338 */
float gdl_tanf_r(gaddr reent, float x);                         /* 0x801173E8 */
float gdl_tanf(float x);                                        /* 0x80117430 */

#endif
