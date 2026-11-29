#ifndef GDL_STRTOD_GUEST_H
#define GDL_STRTOD_GUEST_H
#include "gdl_guest.h"

/* 0x80120AB4 _strtod_r(reent, text, endptr): the game's newlib decimal -> binary64 conversion (strtod.c with the
 * correction loop over Bigints).  Returns the double; *endptr (when non-null) receives the end of the number, or
 * `text` when no number was recognised; reent->_errno (word 0) receives ERANGE (0x22) on overflow or underflow.
 * ABI precondition: CP0 Status.CU1 and Status.FR must both be set (the body uses odd-numbered 64-bit FPRs).
 * For some inputs the original never returns (the correction loop does not converge); see the file header of
 * strtod_guest.c. */
double gdl_strtod_r(gaddr reent, gaddr text, gaddr endptr);

#endif
