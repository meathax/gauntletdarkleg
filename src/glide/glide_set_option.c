#include "glide_set_option.h"

/* 0x8010482C. The word returned in r2 depends on the option and on whether
   option zero changed the cached context setting. */
uint64_t GlideSetContextOption(uint32_t option, uint32_t value)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x20);
    GVAR(uint32_t, frame + 0x20) = option;
    GVAR(uint32_t, frame + 0x24) = value;
    gaddr gc = GVAR(gaddr, 0x8025821cu);
    GVAR(gaddr, frame + 0x10) = gc;
    GVAR(gaddr, frame + 0x14) = GVAR(gaddr, gc + 4);
    uint64_t result = (uint64_t)(int64_t)(int32_t)option;
    switch (option) {
    case 0:
        result = (uint64_t)(int64_t)(int32_t)value;
        if (GVAR(uint32_t, gc + 0x250) != value) {
            GVAR(uint32_t, gc + 0x250) = value;
            gdl_guest_regs setup = {0};
            gdl_guest_call(0x80100378u, &setup);
            result = setup.v0_64;
        }
        break;
    case 1:
        GVAR(uint32_t, gc + 0x310) = value;
        result = (uint64_t)(int64_t)(int32_t)gc;
        break;
    case 3:
        GVAR(uint32_t, gc + 0x30c) = GVAR(uint32_t, 0x80258278u) != 0 || value != 0;
        result = (uint64_t)(int64_t)(int32_t)gc;
        break;
    }
    gdl_guest_frame_release();
    return result;
}
