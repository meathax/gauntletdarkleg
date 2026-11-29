#ifndef GDL_DTOA_GUEST_H
#define GDL_DTOA_GUEST_H
#include "gdl_guest.h"

/* 0x8011EA20 _dtoa_r(reent, *value, mode, ndigits, decpt, sign, rve): newlib's double -> decimal digits.  `value` is the
 * guest address of the double; decpt and sign are int outputs, rve (may be 0) receives the end of the digits.  Returns
 * the digit string (the reent's _result Bigint, or a static "Infinity" / "NaN" / "0").
 * ABI precondition: CP0 Status.CU1 and Status.FR must both be set; the body uses odd-numbered 64-bit FPRs
 * (for example LDC1/SDC1 $f1). */
gaddr gdl_dtoa_guest(gaddr reent, gaddr value, uint32_t mode, uint32_t digits,
                     gaddr decpt_out, gaddr sign_out, gaddr endp_out);

#endif
