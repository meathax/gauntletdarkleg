#include "gdl_guest.h"
#include "timekeeper_options.h"
#include "engine/gdl_engine.h"

static uint64_t sx_word(uint32_t value)
{
    return (uint64_t)(int64_t)(int32_t)value;
}
static gdl_guest_regs option_arguments(void)
{
    gdl_guest_regs r = { 0 };
    r.a64_mask = 15u;
    r.capture_a64 = 1u;
    for (unsigned k = 0; k < 4; ++k)
        r.a64[k] = gdl_guest_gpr_read64(4u + k);
    r.use_s0_64 = r.use_s1_64 = 1u;
    r.s0_64 = gdl_guest_gpr_read64(16u);
    r.s1_64 = gdl_guest_gpr_read64(17u);
    return r;
}
static void restore_word(unsigned reg, gaddr address)
{
    gdl_guest_gpr_out_set(reg, sx_word(GVAR(uint32_t, address)));
}

/* 800DC51C: edit option 38, apply the changed audio bit, then publish flags. */
uint64_t timekeeper_800dc51c(void)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    const uint64_t entry_r2 = gdl_guest_gpr_read64(2u);
    const gaddr frame = gdl_guest_frame(0x20u);
    GVAR(uint32_t, frame + 0x18u) = (uint32_t)gdl_guest_gpr_read64(31u);
    GVAR(uint32_t, frame + 0x14u) = (uint32_t)gdl_guest_gpr_read64(17u);
    GVAR(uint32_t, frame + 0x10u) = (uint32_t)gdl_guest_gpr_read64(16u);
    gdl_guest_regs r = option_arguments();
    r.a64[0] = 0x26u;
    gdl_guest_call_at(0x800CAF68u, &r, entry_r2, 0x800DC534u, frame);

    r.s1_64 = sx_word(0x80220000u);
    r.a64[0] = sx_word(0x8014B734u);
    r.a64[1] = r.v0_64 | (GVAR(uint32_t, 0x8021D290u) & 0x10u);
    r.a64[2] = 0x1A000000u;
    gdl_guest_call_at(0x800E5C58u, &r, r.v0_64, 0x800DC554u, frame);
    r.s0_64 = r.v0_64;
    const gaddr flags_address = (gaddr)r.s1_64 - 0x2D70u;
    if (((sx_word(GVAR(uint32_t, flags_address)) ^ r.s0_64) & 8u) != 0u) {
        r.a64[0] = (((uint32_t)r.s0_64 >> 3) ^ 1u) & 1u;
        gdl_guest_call_at(0x80010FCCu, &r, r.v0_64, 0x800DC578u, frame);
    }
    r.a64[0] = 0x26u;
    r.a64[1] = r.s0_64 & ~UINT64_C(0x10);
    GVAR(uint32_t, (gaddr)r.s1_64 - 0x2D70u) = (uint32_t)r.s0_64;
    gdl_guest_call_at(0x800CB050u, &r, r.v0_64, 0x800DC58Cu, frame);
    restore_word(31u, frame + 0x18u);
    restore_word(17u, frame + 0x14u);
    restore_word(16u, frame + 0x10u);
    gdl_guest_frame_release();
    return 0u;
}

/* 800DC5A4: draw or clear the indicator, preserving the full incoming state. */
uint64_t timekeeper_800dc5a4(uint64_t enabled)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    const gaddr frame = gdl_guest_frame(0x18u);
    GVAR(uint32_t, frame + 0x10u) = (uint32_t)gdl_guest_gpr_read64(16u);
    GVAR(uint32_t, frame + 0x14u) = (uint32_t)gdl_guest_gpr_read64(31u);
    gdl_guest_regs r = option_arguments();
    r.s0_64 = enabled;
    r.a64[0] = UINT64_MAX;
    r.a64[1] = sx_word(GVAR(uint32_t, 0x8021D31Cu) - 8u);
    r.a64[2] = sx_word(0x8014B848u);
    r.a64[3] = 0x1000u;
    gdl_guest_call_at(enabled != 0u ? 0x800DF8A8u : 0x800DF4FCu,
                      &r, sx_word(0x80220000u),
                      enabled != 0u ? 0x800DC5D8u : 0x800DC600u, frame);
    const uint64_t result = r.s0_64;
    restore_word(31u, frame + 0x14u);
    restore_word(16u, frame + 0x10u);
    gdl_guest_frame_release();
    return result;
}

/* 800DCFCC masks interrupts while updating bit 2 in the board control port. */
uint64_t timekeeper_800dcfcc(uint64_t mode)
{
    const gaddr port = 0xA4A00010u;
    const gaddr frame = gdl_guest_frame(0x18u);
    GVAR(uint32_t, frame + 0x10u) = (uint32_t)gdl_guest_gpr_read64(31u);
    gdl_guest_regs regs = option_arguments();
    const int clear_bit = mode == UINT64_MAX;
    regs.a64[0] = 0x7F00u;
    regs.preserve_fp_args = 1u;
    gdl_guest_call_at(0x800111C8u, &regs, UINT64_MAX,
                      clear_bit ? 0x800DCFE4u : 0x800DD00Cu, frame);

    gdl_hw_write16(port, 0x10u);
    const uint16_t value = gdl_hw_read16(port);
    regs.a64[0] = regs.v0_64;
    regs.a64[1] = clear_bit ? (value & 0xFFFBu) : (value | 4u);
    regs.use_entry_v1 = 1u;
    regs.entry_v1_64 = sx_word(port);
    gdl_hw_write16(port, (uint16_t)regs.a64[1]);
    gdl_guest_call_at(0x800111C8u, &regs, regs.v0_64, 0x800DD030u, frame);
    restore_word(31u, frame + 0x10u);
    gdl_guest_frame_release();
    return regs.v0_64;
}
