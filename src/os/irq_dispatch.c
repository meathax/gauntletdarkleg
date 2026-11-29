#include "pci.h"
#include "engine/gdl_engine.h"
#ifdef GDL_NATIVE_SAVE_KERNEL
#include "native_save_kernel.h"
#endif

/* 0x800F7D34: dispatch the two dedicated IRQ callbacks, then service other groups. */
uint64_t os_irq_dispatch(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    (void)gdl_guest_frame(0x18u);
    uint32_t pending;
#ifdef GDL_NATIVE_SAVE_KERNEL
    if (gdl_native_services_enabled())
        pending = gdl_native_pending_interrupts();
    else
#endif
        pending = gdl_hw_read32(0xBFA00090u); /* ORACLE-ONLY MMIO read. */
    gdl_guest_regs regs = { 0 };
    regs.a64[0] = a0;
    regs.a64[1] = a1;
    regs.a64[2] = a2;
    regs.a64[3] = a3;
    regs.a64_mask = 15u;
    regs.capture_a64 = 1u;

    if (pending & 0x00200000u) {
        gaddr callback = GVAR(uint32_t, 0x8021D3A4u);
        if (callback) {
            pending &= 0xFFDFFFFFu;
            gdl_guest_call(callback, &regs);
        }
    }
    if (pending & 0x00400000u) {
        gaddr callback = GVAR(uint32_t, 0x8021D368u);
        if (callback) {
            pending &= 0xFFBFFFFFu;
            gdl_guest_call(callback, &regs);
        }
    }

    uint64_t result = 0u;
    if (pending & 0xFFFF0000u) {
        regs.a64[0] = pending >> 16;
        gdl_guest_call(0x800F7B68u, &regs);
        result = regs.v0_64;
    }
    gdl_guest_frame_release();
    return result;
}
