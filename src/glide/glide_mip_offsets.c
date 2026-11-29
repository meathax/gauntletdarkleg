#include "glide_mip_offsets.h"

/* 0x801056D0. Each aspect row contains ten offsets followed by six untouched
   words. The split table accumulates even and odd mip levels separately. */
uint32_t GlideBuildMipOffsets(void)
{
    for (unsigned row = 0; row < 4; ++row) {
        gaddr sizes = 0x801507c4u + row * 0x40;
        gaddr both = 0x80214710u + row * 0x40;
        gaddr split = 0x80214810u + row * 0x40;
        GVAR(uint32_t, both) = 0;
        for (unsigned level = 1; level < 10; ++level) {
            unsigned previous = 4 * (level - 1);
            GVAR(uint32_t, both + 4 * level) =
                GVAR(uint32_t, both + previous) + GVAR(uint32_t, sizes + previous);
        }
        GVAR(uint32_t, split) = 0;
        GVAR(uint32_t, split + 4) = 0;
        for (unsigned level = 2; level < 10; ++level) {
            unsigned previous = 4 * (level - 2);
            GVAR(uint32_t, split + 4 * level) =
                GVAR(uint32_t, split + previous) + GVAR(uint32_t, sizes + previous);
        }
    }
    return 0;
}
