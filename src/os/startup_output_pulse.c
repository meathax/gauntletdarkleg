#include "os/startup_cp0.h"
#include "gdl_guest.h"
#include "engine/gdl_engine.h"

/* 0x800107F4: write a byte, wait, restore 0xFF, and wait again.
 * The original retains its return address in a3 without moving SP. */
uint64_t startup_output_pulse(uint64_t value, uint64_t delay)
{
    if (delay == 0u) delay = UINT64_C(100000);
    const uint64_t return_address = gdl_guest_gpr_read64(31u);
    const gaddr sp = gdl_guest_frame(0u);
    gdl_guest_regs regs = { 0 };
    regs.a64[0] = delay;
    regs.a64[1] = delay;
    regs.a64[2] = value;
    regs.a64[3] = return_address;
    regs.a64_mask = 15u;
    regs.capture_a64 = 1u;

    gdl_hw_write8(0xA4800000u, (uint8_t)value);
    gdl_guest_call_at(0x80010F40u, &regs, gdl_guest_entry_r2(),
                       0x8001081Cu, sp);
    gdl_hw_write8(0xA4800000u, 0xFFu);
    regs.a64[0] = regs.a64[1];
    gdl_guest_call_at(0x80010F40u, &regs, UINT64_C(255),
                       0x80010830u, sp);
    for (unsigned k = 0u; k < 4u; ++k)
        gdl_guest_gpr_out_set(4u + k, regs.a64[k]);
    gdl_guest_gpr_out_set(31u, UINT64_C(0xFFFFFFFF80010830));
    gdl_guest_frame_release();
    return regs.v0_64;
}
