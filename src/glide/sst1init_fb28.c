#include "glide/glide_hw.h"

/* 0x8010FB28: select the device initializer and return its full-width probe result. */
static uint32_t sst1init_hw_8010fb28_fp_probe(uint32_t device,
                                              uint32_t descriptor)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = (uint64_t)(int64_t)(int32_t)device;
    regs.a[1] = (uint64_t)(int64_t)(int32_t)descriptor;
    gdl_guest_call(0x80113F54u, &regs);
    return regs.v0;
}

static uint64_t sst1init_hw_8010fb28_final_probe(uint32_t device)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = (uint64_t)(int64_t)(int32_t)device;
    gdl_guest_call(0x800FC438u, &regs);
    return regs.v0_64;
}

uint64_t sst1init_hw_8010fb28(uint32_t device, gaddr descriptor)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x20u);
    uint64_t result = 0u;
    uint32_t record;
    uint32_t state;

    GPTR(volatile uint32_t, frame + 0x20u)[0] = device;
    GPTR(volatile uint32_t, frame + 0x24u)[0] = descriptor;
    GPTR(volatile uint32_t, frame + 0x10u)[0] = 0u;
    GPTR(volatile uint32_t, frame + 0x14u)[0] = 0u;

    /* The raw zero-local branch always takes FB64; its fallthrough is unreachable. */
    if (GPTR(volatile uint32_t, frame + 0x14u)[0] != 0u)
        goto done;

    if (sst1init_hw_8010d18c(GPTR(volatile uint32_t, frame + 0x20u)[0]) == 0u)
        goto done;

    if (GVAR(volatile uint32_t, 0x8021D418u) == 1u) {
        GPTR(volatile uint32_t, frame + 0x10u)[0] =
            sst1init_hw_8010fb28_fp_probe(
                GPTR(volatile uint32_t, frame + 0x20u)[0],
                GPTR(volatile uint32_t, frame + 0x24u)[0]);
        goto probe_result;
    }

    record = GVAR(volatile uint32_t, 0x8021D404u);
    state = GVAR(volatile uint32_t, record + 0x50u);
    if (state == 0u) {
        GPTR(volatile uint32_t, frame + 0x10u)[0] =
            sst1init_hw_80113940(
                GPTR(volatile uint32_t, frame + 0x20u)[0],
                GPTR(volatile uint32_t, frame + 0x24u)[0]);
        goto probe_result;
    }

    record = GVAR(volatile uint32_t, 0x8021D404u);
    state = GVAR(volatile uint32_t, record + 0x50u);
    if (state == 2u) {
        GPTR(volatile uint32_t, frame + 0x10u)[0] =
            sst1init_hw_80113940(
                GPTR(volatile uint32_t, frame + 0x20u)[0],
                GPTR(volatile uint32_t, frame + 0x24u)[0]);
        goto probe_result;
    }

    record = GVAR(volatile uint32_t, 0x8021D404u);
    state = GVAR(volatile uint32_t, record + 0x50u);
    if (state == 1u) {
        GPTR(volatile uint32_t, frame + 0x10u)[0] =
            sst1init_hw_80113b90(
                GPTR(volatile uint32_t, frame + 0x20u)[0],
                GPTR(volatile uint32_t, frame + 0x24u)[0]);
    }

probe_result:
    if (GPTR(volatile uint32_t, frame + 0x10u)[0] != 0u)
        result = sst1init_hw_8010fb28_final_probe(
            GPTR(volatile uint32_t, frame + 0x20u)[0]);

done:
    gdl_guest_frame_release();
    return result;
}
