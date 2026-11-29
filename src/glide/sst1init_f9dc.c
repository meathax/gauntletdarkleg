#include "glide/glide_hw.h"

/* 0x8010F9DC: call the still-original scale selector with the raw O32/FPU ABI. */
static uint32_t sst1init_hw_8010f9dc_scale(gaddr frame, uint32_t board_code,
                                           uint32_t scale_bits)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = board_code;
    regs.a[1] = frame + 0x10u;
    regs.f12 = scale_bits;
    gdl_guest_call(0x80112A3Cu, &regs);
    return regs.v0;
}

/* 0x8010F9DC: choose the device initializer after selecting a scale descriptor. */
uint32_t sst1init_hw_8010f9dc(uint32_t board_code, uint32_t scale_bits)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x38u);
    uint32_t result = 0u;

    GPTR(uint32_t, frame + 0x38u)[0] = board_code;
    GPTR(uint32_t, frame + 0x3Cu)[0] = scale_bits;
    GPTR(uint32_t, frame + 0x28u)[0] = 0u;

    if (sst1init_hw_8010d18c(board_code) == 0u)
        goto done;

    if (sst1init_hw_8010f9dc_scale(frame, board_code, scale_bits) == 0u)
        goto done;

    /* Match the original's separate global-pointer/state reads around each branch. */
    uint32_t record = GVAR(volatile uint32_t, 0x8021D404u);
    uint32_t state = GVAR(volatile uint32_t, record + 0x50u);
    if (state == 0u) {
        result = sst1init_hw_80113204(board_code, frame + 0x10u);
        goto done;
    }

    record = GVAR(volatile uint32_t, 0x8021D404u);
    state = GVAR(volatile uint32_t, record + 0x50u);
    if (state == 2u) {
        result = sst1init_hw_80113204(board_code, frame + 0x10u);
        goto done;
    }

    record = GVAR(volatile uint32_t, 0x8021D404u);
    state = GVAR(volatile uint32_t, record + 0x50u);
    if (state == 1u)
        result = sst1init_hw_80113388(board_code, frame + 0x10u);

done:
    gdl_guest_frame_release();
    return result;
}
