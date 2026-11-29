#include "makebuf_guest.h"

/* 8011A3FC: choose a stream buffer from descriptor metadata. */
void gdl_makebuf_guest(gaddr s)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x60u);
    uint32_t size = 1024u, character = 0;
    if (GVAR(uint16_t,s+12) & 2u) {
        GVAR(gaddr,s) = s+0x43u;
        GVAR(gaddr,s+0x10u) = s+0x43u;
        GVAR(uint32_t,s+0x14u) = 1;
        goto done;
    }
    int32_t fd = GVAR(int16_t,s+14);
    if (fd >= 0 && (int32_t)gdl_call_i4(0x80119B6Cu,GVAR(gaddr,s+0x54u),(uint32_t)fd,frame+0x10u,0) >= 0) {
        uint32_t mode = GVAR(uint32_t,frame+0x14u) & 0xF000u;
        int32_t block = GVAR(int32_t,frame+0x3Cu);
        character = mode == 0x2000u;
        if (block > 0) size = (uint32_t)block;
        if (mode == 0x8000u && GVAR(gaddr,s+0x28u) == 0x8011BBDCu) {
            GVAR(uint16_t,s+12) |= 0x400u;
            GVAR(uint32_t,s+0x4Cu) = GVAR(uint32_t,frame+0x3Cu);
        } else GVAR(uint16_t,s+12) |= 0x800u;
    } else GVAR(uint16_t,s+12) |= 0x800u;
    gaddr buffer = gdl_call_i4(0x800CE120u,GVAR(gaddr,s+0x54u),size,0,0);
    if (!buffer) {
        GVAR(gaddr,s) = s+0x43u;
        GVAR(gaddr,s+0x10u) = s+0x43u;
        GVAR(uint32_t,s+0x14u) = 1;
        GVAR(uint16_t,s+12) |= 2u;
    } else {
        GVAR(gaddr,GVAR(gaddr,s+0x54u)+0x60u) = 0x80119228u;
        uint16_t flags = GVAR(uint16_t,s+12);
        GVAR(gaddr,s) = buffer;
        GVAR(gaddr,s+0x10u) = buffer;
        GVAR(uint32_t,s+0x14u) = size;
        GVAR(uint16_t,s+12) = flags | 0x80u;
        if (character && gdl_call_i4(0x800EB8D0u,(uint32_t)(int32_t)GVAR(int16_t,s+14),0,0,0))
            GVAR(uint16_t,s+12) |= 1u;
    }
done:
    gdl_guest_frame_release();
}
