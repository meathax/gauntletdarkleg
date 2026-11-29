#include "glide_80104a58.h"

/* The unconditional jump at 0x80104A68 skips the only backward jump. */
uint64_t glide_80104a58(uint64_t entry_v0, uint64_t entry_fp)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(8);
    GVAR(uint32_t, frame) = (uint32_t)entry_fp;
    gdl_guest_frame_release();
    return entry_v0;
}
