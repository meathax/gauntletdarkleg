#include "glide_texture_helpers.h"

/* 0x80105920. The fifth argument selects both even and odd mip levels. */
uint64_t GlideTextureBothLevels(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3)
{
    gdl_guest_frame(0x20);
    gdl_guest_regs call = {0};
    call.a64_mask = 15;
    call.a64[0] = a0;
    call.a64[1] = a1;
    call.a64[2] = a2;
    call.a64[3] = a3;
    call.stack_words = 1;
    call.stack[0] = 3;
    gdl_guest_call(0x801057A4u, &call);
    gdl_guest_frame_release();
    return call.v0_64;
}

/* 0x80105940. The guest uses TRUNC.W.S on either side of the unsigned split.
   Invalid masked conversions produce the MIPS indefinite word (low byte zero). */
uint64_t GlideTextureDetail(uint64_t unit, uint32_t bias, uint32_t scale, float maximum)
{
    float scaled = maximum * GVAR(float, 0x80258248u);
    gdl_guest_frame(0x18);
    float limit = 2147483648.0f;
    float signed_value = scaled >= limit ? scaled - limit : scaled;
    uint32_t fraction = 0;
    if (signed_value >= -limit && signed_value < limit)
        fraction = (uint32_t)(int32_t)signed_value;
    gdl_guest_regs call = {0};
    call.a64_mask = 1;
    call.a64[0] = unit;
    call.a[1] = ((scale & 7u) << 14) | ((bias & 63u) << 8) | (fraction & 255u);
    gdl_guest_call(0x801029C0u, &call);
    gdl_guest_frame_release();
    return call.v0_64;
}
