#include "os/game_services.h"
#include "engine/gdl_engine.h"

/* 0x800C486C. Display the fatal message twice and service the watchdog until
   the interrupt-driven acknowledgement word changes. */
uint64_t GameFatalError(uint64_t format, uint32_t first, uint32_t second, uint32_t third)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x20);
    GVAR(uint32_t, frame + 0x20) = (uint32_t)format;
    GVAR(uint32_t, frame + 0x24) = first;
    GVAR(uint32_t, frame + 0x28) = second;
    GVAR(uint32_t, frame + 0x2c) = third;
    gdl_guest_regs buffer = {0};
    gdl_guest_call(0x800c45f4u, &buffer);
    gdl_guest_regs print = {0};
    print.a64_mask = 3;
    print.a64[0] = buffer.v0_64;
    print.a64[1] = format;
    print.a[2] = frame + 0x24;
    gdl_guest_call(0x8011dc94u, &print);
    GVAR(uint8_t, buffer.v0 + 63) = 0;
    gdl_call_i4(0x800c4568u, buffer.v0, 0, 0, 0);
    gdl_call_i4(0x800e031cu, 0, 0, 0, 0);
    gdl_call_i4(0x800fef34u, 0, 0, 0, 0);
    gdl_call_i4(0x800de3f0u, 0, 0, 0, 0);
    gdl_call_i4(0x800c4658u, 1, 0, 0, 0);
    gdl_call_i4(0x800e031cu, 0, 0, 0, 0);
    gdl_call_i4(0x800fef34u, 0, 0, 0, 0);
    volatile int32_t *ack = &GVAR(int32_t, 0x8020cd90u);
    *ack = 0;
    int32_t value;
    while (!(value = *ack)) {
        gdl_guest_regs watchdog = {0};
        gdl_guest_call(0x800c45e4u, &watchdog);
        if (!watchdog.v0_64) gdl_hw_write8(0xa4207000u, 0);
    }
    gdl_guest_frame_release();
    return (uint64_t)(int64_t)value;
}
