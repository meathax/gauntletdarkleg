#include "glide_hw.h"
#include "gdl_guest.h"

static uint64_t f830_call2(gaddr target, uint32_t a0, uint32_t a1)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = a0;
    regs.a[1] = a1;
    gdl_guest_call(target, &regs);
    return regs.v0_64;
}

static uint32_t f830_read32(gaddr address)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = address;
    gdl_guest_call(0x800FCAC0u, &regs);
    return regs.v0;
}

/* 0x8010F830: apply descriptor-selected register fields and publish the mode bit. */
uint64_t sst1init_hw_8010f830(gaddr device, gaddr descriptor,
                              uint32_t set_register_mode)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x20u);
    GPTR(uint32_t, frame + 0x20u)[0] = device;
    GPTR(uint32_t, frame + 0x24u)[0] = descriptor;
    GPTR(uint32_t, frame + 0x28u)[0] = set_register_mode;
    GPTR(uint32_t, frame + 0x10u)[0] = GPTR(uint32_t, frame + 0x20u)[0];

    if (GPTR(uint32_t, frame + 0x28u)[0] != 0u) {
        uint32_t merged_mode_on = f830_read32(
            GPTR(uint32_t, frame + 0x10u)[0] + 0x218u) & 0xFFF007FFu;
        uint32_t field28_mode_on = GPTR(uint32_t,
            GPTR(uint32_t, frame + 0x24u)[0] + 0x28u)[0];
        merged_mode_on |= field28_mode_on << 11;
        merged_mode_on |= 0x00100002u;
        (void)f830_call2(0x800FC928u,
            GPTR(uint32_t, frame + 0x10u)[0] + 0x218u, merged_mode_on);
    } else {
        uint32_t merged_mode_off = f830_read32(
            GPTR(uint32_t, frame + 0x10u)[0] + 0x218u) & 0xFFF007FFu;
        uint32_t field28_mode_off = GPTR(uint32_t,
            GPTR(uint32_t, frame + 0x24u)[0] + 0x28u)[0];
        merged_mode_off |= field28_mode_off << 11;
        (void)f830_call2(0x800FC928u,
            GPTR(uint32_t, frame + 0x10u)[0] + 0x218u, merged_mode_off);
    }

    uint32_t merged_214 = f830_read32(
        GPTR(uint32_t, frame + 0x10u)[0] + 0x214u) & 0xFEFFFF0Fu;
    uint32_t field2c_low = GPTR(uint32_t,
        GPTR(uint32_t, frame + 0x24u)[0] + 0x2Cu)[0];
    merged_214 |= ((field2c_low >> 1) & 0xFu) << 4;
    uint32_t field2c_high = GPTR(uint32_t,
        GPTR(uint32_t, frame + 0x24u)[0] + 0x2Cu)[0];
    merged_214 |= ((field2c_high >> 5) & 1u) << 24;
    (void)f830_call2(0x800FC928u,
        GPTR(uint32_t, frame + 0x10u)[0] + 0x214u, merged_214);

    gaddr record_for_update = GPTR(uint32_t, 0x8021D404u)[0];
    uint32_t global_b4 = GPTR(uint32_t, record_for_update + 0xB4u)[0];
    uint32_t field2c_global = GPTR(uint32_t,
        GPTR(uint32_t, frame + 0x24u)[0] + 0x2Cu)[0];
    global_b4 = (global_b4 & 0xBFFFFFFFu) | ((field2c_global & 1u) << 30);
    GPTR(uint32_t, record_for_update + 0xB4u)[0] = global_b4;

    gaddr record_for_write = GPTR(uint32_t, 0x8021D404u)[0];
    uint64_t final_write_result = f830_call2(0x800FC928u,
        GPTR(uint32_t, frame + 0x10u)[0] + 0x248u,
        GPTR(uint32_t, record_for_write + 0xB4u)[0]);
    gdl_guest_frame_release();
    return final_write_result;
}
