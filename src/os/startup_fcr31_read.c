#include "os/startup_cp0.h"
#include "gdl_guest.h"

/* 0x800110B8: read the current FP control register, including live FCC bits.
 * CFC1 sign-extends the architectural 32-bit word into the full MIPS GPR. */
uint64_t startup_read_fcr31(void)
{
    const uint32_t value = gdl_guest_fcr31_read32();
    return (uint64_t)(int64_t)(int32_t)value;
}

/* 800110A8: CFC1 writes V0 before CTC1 can transfer to the FP exception vector. */
uint64_t startup_exchange_fcr31(uint32_t value)
{
    const uint64_t previous = startup_read_fcr31();
    gdl_guest_gpr_out_set(2u, previous);
    gdl_guest_fcr31_write_precise(value, 0x800110ACu);
    return previous;
}
