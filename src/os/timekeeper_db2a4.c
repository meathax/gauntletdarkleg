#include <stdint.h>
#include "engine/gdl_engine.h"
#include "gdl_guest.h"
#ifdef GDL_NATIVE_SAVE_KERNEL
#include "native_save_kernel.h"
#endif

#define TIMEKEEPER_DB2A4_INTERRUPT_STATE 0x800111C8u

/* 0x800DB2A4: save a0-a2 in the original 0x20-byte frame, swap interrupt
 * state to 0x7F00, clear *a1, store the low byte of a2 through *a0, then
 * restore the returned state and return that second helper result. */
uint64_t timekeeper_800db2a4(uint64_t a0, uint64_t a1,
                             uint64_t a2, uint64_t a3)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
#ifdef GDL_NATIVE_SAVE_KERNEL
    if (gdl_native_services_enabled()) {
        const uint64_t old = gdl_native_interrupt_mask_swap(0x7f00u);
        if (!gdl_native_bus_write((uint32_t)a1, 1u, 0u) ||
            !gdl_native_bus_write((uint32_t)a0, 1u, a2)) {
            (void)gdl_native_interrupt_mask_swap(old);
            return UINT64_MAX;
        }
        return gdl_native_interrupt_mask_swap(old);
    }
#endif
    /* ORACLE-ONLY: raw helper calls are retained for lockstep proof. */
    (void)gdl_guest_frame(0x20u);

    gdl_guest_regs regs = {0};
    regs.a[0] = (uint32_t)a0;
    regs.a64[0] = a0;
    regs.a[1] = (uint32_t)a1;
    regs.a64[1] = a1;
    regs.a[2] = (uint32_t)a2;
    regs.a64[2] = a2;
    regs.a[3] = (uint32_t)a3;
    regs.a64[3] = a3;
    regs.a64_mask = 0x0Fu;

    regs.a[0] = 0x7F00u;
    regs.a64[0] = UINT64_C(0x7F00);
    gdl_guest_call(TIMEKEEPER_DB2A4_INTERRUPT_STATE, &regs);

    /* The raw move v0->a0 keeps the complete MIPS r2 value. */
    const uint64_t saved_status = regs.v0_64;
    regs.a[0] = (uint32_t)saved_status;
    regs.a64[0] = saved_status;
    /* Raw SB routes these full guest addresses through the MIPS bus. The
     * hardware bridge writes ordinary guest RAM directly and logs/dispatches
     * mapped devices such as the A420 unlock register and A460 NVRAM. */
    gdl_hw_write8((gaddr)a1, 0u);
    gdl_hw_write8((gaddr)a0, (uint8_t)a2);

    gdl_guest_call(TIMEKEEPER_DB2A4_INTERRUPT_STATE, &regs);
    const uint64_t result = regs.v0_64;
    gdl_guest_frame_release();
    return result;
}
