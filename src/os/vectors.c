#include "os/startup_cp0.h"
#include "gdl_guest.h"

/* 0x80000000: the R5000 TLB-refill vector.  The game maps no TLB pages, so
 * the vector is only a jump to the reset entry 0x80010000; every register is
 * passed on unchanged. */
__attribute__((noreturn)) void vectors_tlb_refill(void)
{
    uint64_t live[32];
    for (unsigned k = 0u; k < 32u; ++k)
        live[k] = k ? gdl_guest_gpr_read64(k) : 0u;
    gdl_guest_terminal_transfer(0x80010000u, 0xFFFFFFFEu, live);
}
