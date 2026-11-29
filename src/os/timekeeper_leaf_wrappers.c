#include "gdl_guest.h"
#include "timekeeper_leaf_wrappers.h"

static uint64_t word_result(uint32_t value)
{
    return (uint64_t)(int64_t)(int32_t)value;
}

static gdl_guest_regs entry_arguments(void)
{
    gdl_guest_regs regs = { 0 };
    regs.a64_mask = 15u;
    for (unsigned k = 0; k < 4; ++k)
        regs.a64[k] = gdl_guest_gpr_read64(4u + k);
    return regs;
}

static gaddr save_return_address(void)
{
    const gaddr frame = gdl_guest_frame(0x18u);
    GVAR(uint32_t, frame + 0x10u) = (uint32_t)gdl_guest_gpr_read64(31u);
    return frame;
}

static void restore_return_address(gaddr frame)
{
    gdl_guest_gpr_out_set(31u, word_result(GVAR(uint32_t, frame + 0x10u)));
    gdl_guest_frame_release();
}

/* 800DB3F8: search using the current lookup context and return the result word. */
uint64_t timekeeper_800db3f8(void)
{
    gdl_guest_regs lookup = entry_arguments();
    lookup.a64[1] = word_result(GVAR(uint32_t, 0x8020FFB0u));
    const gaddr frame = save_return_address();
    gdl_guest_call_at(0x800CA394u, &lookup, word_result(0x80210000u),
                      0x800DB410u, frame);
    const uint64_t result = lookup.v0_64 == 0u ? 0u :
        word_result(GVAR(uint32_t, (gaddr)lookup.v0_64 + 4u));
    restore_return_address(frame);
    return result;
}

/* 800DC4D4: select mode one; the original discards the helper's return value. */
uint64_t timekeeper_800dc4d4(void)
{
    gdl_guest_regs mode = entry_arguments();
    const uint64_t entry_r2 = gdl_guest_gpr_read64(2u);
    const gaddr frame = save_return_address();
    mode.a64[0] = 1u;
    gdl_guest_call_at(0x8008F510u, &mode, entry_r2, 0x800DC4E4u, frame);
    restore_return_address(frame);
    return 0u;
}

/* 800DC4F4: select the mode word in the active descriptor. */
uint64_t timekeeper_800dc4f4(void)
{
    const uint32_t descriptor = GVAR(uint32_t, 0x8021D2CCu);
    gdl_guest_regs mode = entry_arguments();
    const gaddr frame = save_return_address();
    mode.a64[0] = word_result(GVAR(uint32_t, descriptor + 4u));
    gdl_guest_call_at(0x8008F54Cu, &mode, word_result(descriptor),
                      0x800DC50Cu, frame);
    restore_return_address(frame);
    return 0u;
}

/* 800DD1E0: register the full-width incoming handler for vector zero. */
uint64_t timekeeper_800dd1e0(uint64_t handler)
{
    gdl_guest_regs registration = entry_arguments();
    const uint64_t entry_r2 = gdl_guest_gpr_read64(2u);
    const gaddr frame = save_return_address();
    registration.a64[1] = handler;
    registration.a64[0] = 0u;
    gdl_guest_call_at(0x800F7AACu, &registration, entry_r2,
                      0x800DD1F4u, frame);
    restore_return_address(frame);
    return registration.v0_64;
}
