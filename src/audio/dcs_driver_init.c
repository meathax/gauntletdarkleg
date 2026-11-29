#include "audio/dcs_driver_init.h"
#include "engine/gdl_engine.h"

#define G32(a) GVAR(uint32_t, (a))
#define G16(a) GVAR(uint16_t, (a))

static uint64_t dcs_driver_guest_call0(gaddr fn)
{
    gdl_guest_regs regs = { 0 };
    gdl_guest_call(fn, &regs);
    return regs.v0_64;
}

static uint64_t dcs_driver_guest_call1(gaddr fn, uint32_t a0)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = a0;
    regs.a64[0] = (uint64_t)(int64_t)(int32_t)a0;
    regs.a64_mask = 1u;
    gdl_guest_call(fn, &regs);
    return regs.v0_64;
}

static uint64_t dcs_driver_init_body(void)
{
    (void)dcs_driver_guest_call1(DCS_DRIVER_INIT_TIMER_STOP,
                                 DCS_DRIVER_INIT_TIMER_OBJECT);

    const uint64_t allocation = dcs_driver_guest_call0(DCS_DRIVER_INIT_ALLOC);
    const gaddr transaction = (gaddr)allocation;
    if (allocation == 0u) {
        return dcs_driver_guest_call1(DCS_DRIVER_INIT_ERROR, 0xE501u);
    }

    G16(transaction + 0x40u) = 0x55B0u;
    G16(transaction + 0x42u) = 0xA1A1u;
    G32(transaction + 0x38u) = 2u;
    G32(transaction + 0x28u) = 1u;
    G16(transaction + 0x2Eu) = 4u;
    G32(transaction + 0x0Cu) = DCS_DRIVER_INIT_CONTINUE;
    G32(transaction + 0x10u) = transaction;
    G32(transaction + 0x1Cu) = DCS_DRIVER_INIT_TIMEOUT;
    G32(transaction + 0x20u) = transaction;
    G32(transaction + 0x24u) = 0x7D00u;
    G32(transaction + 0x58u) = G32(DCS_DRIVER_INIT_SOURCE_WORD);

    return dcs_driver_guest_call1(DCS_DRIVER_INIT_POST, transaction);
}

uint64_t DcsDriverInit(void)
{
    (void)gdl_guest_frame(0x18u);
    const uint64_t result = dcs_driver_init_body();
    gdl_guest_frame_release();
    return result;
}
