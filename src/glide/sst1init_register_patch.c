#include "glide_hw.h"
#include "gdl_guest.h"

/* 0x8010FC7C: update two device registers after the board-code lookup succeeds. */
static uint32_t sst1init_hw_8010fc7c_read32(gaddr address)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = address;
    gdl_guest_call(0x800FCAC0u, &regs);
    return regs.v0;
}

static void sst1init_hw_8010fc7c_write32(gaddr address, uint32_t value)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = address;
    regs.a[1] = value;
    gdl_guest_call(0x800FC928u, &regs);
}

uint32_t sst1init_hw_8010fc7c(gaddr device, uint32_t mode_bits,
                              uint32_t register_23c_value)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x20u);
    GPTR(uint32_t, frame + 0x20u)[0] = device;
    GPTR(uint32_t, frame + 0x24u)[0] = mode_bits;
    GPTR(uint32_t, frame + 0x28u)[0] = register_23c_value;
    GPTR(uint32_t, frame + 0x14u)[0] = GPTR(uint32_t, frame + 0x20u)[0];

    if (GPTR(uint32_t, frame + 0x14u)[0] == 0u) {
        gdl_guest_frame_release();
        return 0u;
    }
    if (sst1init_hw_8010d18c(GPTR(uint32_t, frame + 0x20u)[0]) == 0u) {
        gdl_guest_frame_release();
        return 0u;
    }

    uint32_t merged = sst1init_hw_8010fc7c_read32(
        GPTR(uint32_t, frame + 0x14u)[0] + 0x244u) & 0xFFF0FFFFu;
    merged |= GPTR(uint32_t, frame + 0x24u)[0] & 0x00020000u;
    merged |= GPTR(uint32_t, frame + 0x24u)[0] & 0x00010000u;
    merged |= GPTR(uint32_t, frame + 0x24u)[0] & 0x00080000u;
    merged |= GPTR(uint32_t, frame + 0x24u)[0] & 0x00040000u;
    GPTR(uint32_t, frame + 0x10u)[0] = merged;

    sst1init_hw_8010fc7c_write32(
        GPTR(uint32_t, frame + 0x14u)[0] + 0x23Cu,
        GPTR(uint32_t, frame + 0x28u)[0]);
    sst1init_hw_8010fc7c_write32(
        GPTR(uint32_t, frame + 0x14u)[0] + 0x244u,
        GPTR(uint32_t, frame + 0x10u)[0]);
    gdl_guest_frame_release();
    return 1u;
}
