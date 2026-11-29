#include "glide_debug_color.h"

/* 0x80106D94. Original table order comes from the 17 jumps at 0x80150AD8. */
uint64_t GlideDebugColorCombine(uint64_t mode)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    static const uint8_t presets[][5] = {
        {0,0,1,2,0}, {1,0,1,2,0}, {1,0,0,2,0}, {1,0,0,2,0},
        {3,8,1,1,0}, {3,1,1,1,0}, {3,1,0,1,0}, {3,1,0,1,0},
        {5,1,0,1,0}, {3,3,1,1,0}, {4,3,0,1,0}, {4,8,0,1,0},
        {6,8,0,1,0}, {7,4,1,0,0}, {4,3,0,1,0}, {5,1,0,1,0},
        {0,0,1,2,1}
    };
    gaddr frame = gdl_guest_frame(0x20);
    gdl_call_i4(0x80104078u, 0, 0, 0, 0);
    uint64_t result = UINT64_C(0xffffffff80150000);
    if (mode < sizeof(presets)/sizeof(presets[0])) {
        if (mode == 3 || mode == 7)
            gdl_call_i4(0x80104078u, 1, 0, 0, 0);
        gdl_guest_regs combine = {0};
        for (unsigned i = 0; i < 4; ++i) combine.a[i] = presets[mode][i];
        GVAR(uint32_t, frame + 0x10) = presets[mode][4];
        gdl_guest_call(0x800FF360u, &combine);
        result = combine.v0_64;
    }
    gdl_guest_frame_release();
    return result;
}
