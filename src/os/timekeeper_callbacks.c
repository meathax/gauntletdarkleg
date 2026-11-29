#include <stdint.h>
#include "gdl_guest.h"

#define TIMEKEEPER_CALLBACK_TABLE_PTR 0xA000001Cu

/* The four wrappers all execute `addiu sp,sp,-0x18` before looking up their
 * callback. Keep that guest frame live across the callback so its SP and
 * frame-relative memory match the original bridge boundary. */
static uint64_t timekeeper_call_callback(uint32_t slot, uint64_t a0, uint64_t a1,
                                         uint64_t a2, uint64_t a3)
{
    (void)gdl_guest_frame(0x18u);

    gaddr table = GVAR(gaddr, TIMEKEEPER_CALLBACK_TABLE_PTR);
    if (table == 0) {
        gdl_guest_frame_release();
        return 0;
    }

    gaddr callback = GVAR(gaddr, table + slot);
    if (callback == 0) {
        gdl_guest_frame_release();
        return 0;
    }

    gdl_guest_regs regs = {0};
    const uint64_t args[4] = { a0, a1, a2, a3 };
    for (unsigned k = 0; k < 4; ++k) {
        regs.a[k] = (uint32_t)args[k];
        regs.a64[k] = args[k];
    }
    regs.a64_mask = 0x0Fu;
    gdl_guest_call(callback, &regs);
    gdl_guest_frame_release();
    return regs.v0_64;
}

/* Each wrapper forwards the four full-width incoming registers unchanged. */
uint64_t timekeeper_800db2f8(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3)
{
    return timekeeper_call_callback(0x08u, a0, a1, a2, a3);
}

uint64_t timekeeper_800db330(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3)
{
    return timekeeper_call_callback(0x0Cu, a0, a1, a2, a3);
}

uint64_t timekeeper_800db368(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3)
{
    return timekeeper_call_callback(0x00u, a0, a1, a2, a3);
}

uint64_t timekeeper_800db3a8(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3)
{
    return timekeeper_call_callback(0x04u, a0, a1, a2, a3);
}
