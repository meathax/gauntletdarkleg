#include "audio/dcs_driver_callback.h"
#include "engine/gdl_engine.h"

#define G32(a) GVAR(uint32_t, (a))
#define G16(a) GVAR(uint16_t, (a))

static uint64_t dcs_driver_callback_guest_call0(gaddr fn)
{
    gdl_guest_regs regs = { 0 };
    gdl_guest_call(fn, &regs);
    return regs.v0_64;
}

static uint64_t dcs_driver_callback_guest_call1(gaddr fn, uint32_t a0)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = a0;
    regs.a64[0] = (uint64_t)(int64_t)(int32_t)a0;
    regs.a64_mask = 1u;
    gdl_guest_call(fn, &regs);
    return regs.v0_64;
}

static uint64_t dcs_driver_callback_body(gaddr t)
{
    (void)dcs_driver_callback_guest_call1(DCS_DRIVER_CALLBACK_TIMER_STOP, t + 0x14u);
    const uint16_t status = G16(t + 0x30u);
    const uint16_t reply = G16(t + 0x2Cu);
    const uint32_t source = G32(t + 0x58u);
    (void)dcs_driver_callback_guest_call1(DCS_DRIVER_CALLBACK_FREE, t);

    if (status != 1u || reply != 0xA1A1u)
        return dcs_driver_callback_guest_call1(DCS_DRIVER_CALLBACK_ERROR, 0xE502u);

    const gaddr queue = (gaddr)dcs_driver_callback_guest_call0(DCS_DRIVER_CALLBACK_POP2);
    if (queue == 0u) {
        G32(DCS_DRIVER_CALLBACK_TIMER_OBJECT + 8u) = DCS_DRIVER_CALLBACK_ENTRY - 0xA0u;
        G32(DCS_DRIVER_CALLBACK_TIMER_OBJECT + 0x0Cu) = 0u;
        G32(DCS_DRIVER_CALLBACK_TIMER_OBJECT + 0x10u) = 0x2000u;
        return dcs_driver_callback_guest_call1(DCS_DRIVER_CALLBACK_TIMER_START,
                                                DCS_DRIVER_CALLBACK_TIMER_OBJECT);
    }

    const uint16_t lower = G16(DCS_DRIVER_CALLBACK_LENGTH_DESC + 4u);
    const uint16_t upper = G16(DCS_DRIVER_CALLBACK_LENGTH_DESC + 6u);
    const uint32_t required = upper < lower ? (uint32_t)lower - upper : lower;
    const uint64_t allocation = dcs_driver_callback_guest_call0(DCS_DRIVER_CALLBACK_ALLOC);
    const gaddr next = (gaddr)allocation;
    if (next == 0u)
        return dcs_driver_callback_guest_call1(DCS_DRIVER_CALLBACK_ERROR, 0xE503u);

    const uint32_t capacity = G32(queue + 8u);
    const uint32_t stored_capacity = (int32_t)capacity < (int32_t)required
                                         ? capacity : required;
    G32(next + 0x4Cu) = stored_capacity;
    G16(next + 0x2Eu) = 5u;
    G32(next + 0x0Cu) = 0x800D63E8u;
    G32(next + 0x1Cu) = 0x800D6B24u;
    G32(next + 0x28u) = 0u;
    G32(next + 0x10u) = next;
    G32(next + 0x58u) = source;
    G32(next + 0x5Cu) = queue;
    G32(next + 0x20u) = next;
    G32(next + 0x24u) = 0x7D00u;
    G32(next + 0x54u) = G32(queue + 0x10u) + G32(queue + 0x0Cu);
    return dcs_driver_callback_guest_call1(DCS_DRIVER_CALLBACK_PUSHPARK, next);
}

/* 0x800D5F38. Retire the reply and prepare the next queued transfer. */
uint64_t DcsDriverCallback(gaddr transaction)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    (void)gdl_guest_frame(0x28u);
    const uint64_t result = dcs_driver_callback_body(transaction);
    gdl_guest_frame_release();
    return result;
}
