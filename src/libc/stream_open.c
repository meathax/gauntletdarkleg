/* 0x801192F8: allocate and open a FILE in a supplied reentrancy context. */
#include "stream_open.h"
gaddr gdl_fopen_r(gaddr reent, gaddr path, gaddr mode)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x28);
    uint32_t flags = gdl_call_i4(0x8011E040u, reent, mode, frame + 0x10, 0);
    gaddr stream = 0;
    if (flags == 0)
        goto done;
    stream = gdl_call_i4(0x8011914Cu, reent, 0, 0, 0);
    if (stream == 0)
        goto done;
    int32_t fd = (int32_t)gdl_call_i4(0x8011DECCu,
        GVAR(gaddr, stream + 0x54), path, GVAR(uint32_t, frame + 0x10), 0x1b6);
    if (fd < 0) {
        GVAR(uint16_t, stream + 0x0c) = 0;
        stream = 0;
        goto done;
    }
    GVAR(uint16_t, stream + 0x0e) = (uint16_t)fd;
    GVAR(gaddr, stream + 0x20) = 0x8011BB00u;
    GVAR(gaddr, stream + 0x24) = 0x8011BB64u;
    GVAR(gaddr, stream + 0x28) = 0x8011BBDCu;
    GVAR(uint16_t, stream + 0x0c) = (uint16_t)flags;
    GVAR(gaddr, stream + 0x1c) = stream;
    GVAR(gaddr, stream + 0x2c) = 0x8011BC44u;
    if (flags & 0x100) {
        gdl_call_i4(0x801196B4u, stream, 0, 2, 0);
        GVAR(uint16_t, stream + 0x0c) &= 0xfeffu;
    }
done:
    gdl_guest_frame_release();
    return stream;
}
