#include "refill_guest.h"

/* 0x8011B854: prepare a read stream and refill its primary buffer. */
int32_t gdl_refill_guest(gaddr stream)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    int32_t result = -1;
    (void)gdl_guest_frame(0x18u);
    if (GVAR(gaddr, stream + 0x54u) == 0)
        GVAR(gaddr, stream + 0x54u) = GVAR(gaddr, 0x8021D2B4u);
    gaddr reent = GVAR(gaddr, stream + 0x54u);
    if (GVAR(uint32_t, reent + 0x5Cu) == 0)
        gdl_call_i4(0x8011926Cu, reent, 0, 0, 0);
    uint16_t flags = GVAR(uint16_t, stream + 0xCu);
    GVAR(uint32_t, stream + 4u) = 0;
    if (flags & 0x20u) goto done;
    if (!(flags & 4u)) {
        if (!(flags & 0x10u)) goto done;
        if (flags & 8u) {
            if (gdl_call_i4(0x80118D84u, stream, 0, 0, 0)) goto done;
            flags = GVAR(uint16_t, stream + 0xCu);
            GVAR(uint32_t, stream + 8u) = 0;
            GVAR(uint32_t, stream + 0x18u) = 0;
            GVAR(uint16_t, stream + 0xCu) = flags & 0xFFF7u;
        }
        GVAR(uint16_t, stream + 0xCu) |= 4u;
    } else {
        gaddr unget = GVAR(gaddr, stream + 0x30u);
        if (unget) {
            if (unget != stream + 0x40u)
                gdl_call_i4(0x800CE160u, GVAR(gaddr, stream + 0x54u), unget, 0, 0);
            uint32_t saved = GVAR(uint32_t, stream + 0x3Cu);
            GVAR(gaddr, stream + 0x30u) = 0;
            GVAR(uint32_t, stream + 4u) = saved;
            if (saved) {
                GVAR(gaddr, stream) = GVAR(gaddr, stream + 0x38u);
                result = 0;
                goto done;
            }
        }
    }
    if (GVAR(gaddr, stream + 0x10u) == 0)
        gdl_call_i4(0x8011A3FCu, stream, 0, 0, 0);
    if (GVAR(uint16_t, stream + 0xCu) & 3u)
        gdl_call_i4(0x8011A08Cu, GVAR(gaddr, stream + 0x54u), 0x8011B838u, 0, 0);
    gaddr buffer = GVAR(gaddr, stream + 0x10u);
    gaddr cookie = GVAR(gaddr, stream + 0x1Cu);
    gaddr callback = GVAR(gaddr, stream + 0x20u);
    uint32_t capacity = GVAR(uint32_t, stream + 0x14u);
    GVAR(gaddr, stream) = buffer;
    GVAR(uint32_t, stream + 4u) = gdl_call_i4(callback, cookie, buffer, capacity, 0);
    flags = GVAR(uint16_t, stream + 0xCu) & 0xDFFFu;
    int32_t count = GVAR(int32_t, stream + 4u);
    GVAR(uint16_t, stream + 0xCu) = flags;
    if (count > 0) result = 0;
    else if (count == 0) GVAR(uint16_t, stream + 0xCu) = flags | 0x20u;
    else {
        flags = GVAR(uint16_t, stream + 0xCu);
        GVAR(uint32_t, stream + 4u) = 0;
        GVAR(uint16_t, stream + 0xCu) = flags | 0x40u;
    }
done:
    gdl_guest_frame_release();
    return result;
}
