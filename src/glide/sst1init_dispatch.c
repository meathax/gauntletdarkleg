#include "glide_hw.h"
#include "gdl_guest.h"

/* 0x8010F6DC: dispatch the device setup by system mode and descriptor state. */
static uint64_t sst1init_hw_8010f6dc_guest_call(uint32_t target, gaddr device,
                                               uint32_t selector)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = device;
    regs.a[1] = selector;
    gdl_guest_call(target, &regs);
    return regs.v0_64;
}

static uint32_t sst1init_hw_8010f6dc_record_state(void)
{
    gaddr record = GPTR(uint32_t, 0x8021D404u)[0];
    return GPTR(uint32_t, record + 0x50u)[0];
}

uint64_t sst1init_hw_8010f6dc(gaddr device, uint32_t selector)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x20u);
    uint64_t result = 0u;

    GPTR(uint32_t, frame + 0x20u)[0] = device;
    GPTR(uint32_t, frame + 0x24u)[0] = selector;
    GPTR(uint32_t, frame + 0x10u)[0] = 0u;

    if (sst1init_hw_8010d18c(GPTR(uint32_t, frame + 0x20u)[0]) == 0u)
        goto done;

    if (GPTR(uint32_t, 0x8021D418u)[0] == 1u) {
        result = sst1init_hw_8010f6dc_guest_call(
            0x80114638u, GPTR(uint32_t, frame + 0x20u)[0],
            GPTR(uint32_t, frame + 0x24u)[0]);
        goto done;
    }

    if (sst1init_hw_8010f6dc_record_state() == 0u) {
        result = sst1init_hw_8010f6dc_guest_call(
            0x801142ECu, GPTR(uint32_t, frame + 0x20u)[0],
            GPTR(uint32_t, frame + 0x24u)[0]);
        goto done;
    }
    if (sst1init_hw_8010f6dc_record_state() == 2u) {
        result = sst1init_hw_8010f6dc_guest_call(
            0x801142ECu, GPTR(uint32_t, frame + 0x20u)[0],
            GPTR(uint32_t, frame + 0x24u)[0]);
        goto done;
    }
    if (sst1init_hw_8010f6dc_record_state() == 1u)
        result = sst1init_hw_8010f6dc_guest_call(
            0x8011440Cu, GPTR(uint32_t, frame + 0x20u)[0],
            GPTR(uint32_t, frame + 0x24u)[0]);

done:
    gdl_guest_frame_release();
    return result;
}
