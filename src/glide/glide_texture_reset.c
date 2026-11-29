#include "glide_texture_reset.h"

/* 0x801052D8. The third record overlaps the active-unit count. */
uint64_t GlideResetTextureMemory(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gdl_guest_frame(0x18);
    gaddr gc = GVAR(gaddr, 0x8025821Cu);
    gdl_call_i4(0x800CD8D0u, gc + 0x3fc, 0, 0x31000, 0);
    GVAR(uint32_t, gc + 0x313fc) = 0;
    int32_t count = GVAR(int32_t, gc + 0x3e8);
    uint64_t result = (uint64_t)(int64_t)count;
    for (int32_t i = 0; i < count; ++i) {
        gaddr record = gc + (uint32_t)i * 0x1c;
        GVAR(uint32_t, gc + 0x324 + (uint32_t)i * 4) = UINT32_MAX;
        GVAR(uint32_t, record + 0x3a4) = 0;
        GVAR(uint32_t, record + 0x3b4) = UINT32_MAX;
        GVAR(uint32_t, record + 0x3b0) = UINT32_MAX;
        GVAR(uint32_t, record + 0x3bc) = 0;
        GVAR(uint32_t, record + 0x3b8) = 0;
        count = GVAR(int32_t, gc + 0x3e8);
        result = 0;
    }
    gdl_guest_frame_release();
    return result;
}
