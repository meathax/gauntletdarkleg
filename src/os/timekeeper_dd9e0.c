#include <stdint.h>

#include "gdl_guest.h"

/* 0x800DD9E0: debugger stop.  The routine is a BREAK followed by a jump back
 * to it, so a debugger that resumes past the trap stops here again; the game
 * never continues.  Every register is still the caller's at the trap. */
__attribute__((noreturn)) void timekeeper_800dd9e0(void)
{
    uint64_t live[32];
    for (unsigned k = 0u; k < 32u; ++k)
        live[k] = k ? gdl_guest_gpr_read64(k) : 0u;
    gdl_guest_break(0x800DD9E0u, 0x0000000Du, 0xFFFFFFFEu, live);
}
