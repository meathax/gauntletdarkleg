#include "glide_texture_attributes.h"

static gaddr texture_record(uint32_t id)
{
    return GVAR(gaddr, 0x8025821cu) + 0x3fcu + 0xc4u * id;
}

/* 0x80104D78. Build the textureMode and tLOD register shadows. */
uint64_t GlideBuildTextureAttributes(uint32_t id)
{
    gaddr r = texture_record(id);
    uint32_t mode = 9u | (GVAR(uint32_t, r + 0x18) << 8);
    if (GVAR(uint32_t, r + 0x24) == 1) mode |= 2;
    if (GVAR(uint32_t, r + 0x20) == 1) mode |= 4;
    if (GVAR(uint32_t, r + 0x28) == 1) mode |= 0x40;
    if (GVAR(uint32_t, r + 0x2c) == 1) mode |= 0x80;
    uint32_t mip_mode = GVAR(uint32_t, r + 0x1c);
    if (mip_mode == 2) mode |= 0x10;
    if (GVAR(uint32_t, r + 0x50)) mode |= 0x40000000;
    uint32_t min_lod = GVAR(uint32_t, r + 0x40);
    uint32_t max_lod = mip_mode ? GVAR(uint32_t, r + 0x3c) : min_lod;
    uint32_t split = GVAR(uint32_t, 0x801507b4u + 4 * GVAR(uint32_t, r + 0x48));
    uint32_t aspect = GVAR(uint32_t, 0x80150798u + 4 * GVAR(uint32_t, r + 0x10));
    uint32_t bias = GVAR(uint32_t, r + 0x38) << 12;
    GVAR(uint32_t, r + 0x34) = mode;
    GVAR(uint32_t, r + 0x30) = (min_lod << 2) | (max_lod << 8) | split | aspect | bias;
    return (uint64_t)(int64_t)(int32_t)bias;
}

/* 0x80104E84. An all-ones argument retains the corresponding texture setting. */
uint32_t GlideChangeTextureAttributes(uint64_t id, uint64_t width, uint64_t height,
                                      uint64_t format, const uint32_t options[8])
{
    gdl_guest_frame(0x18);
    if (id != UINT64_MAX) {
        gaddr r = texture_record((uint32_t)id);
        static const unsigned offsets[] = {0x1c, 0x3c, 0x40, 0x10, 0x28, 0x2c, 0x24, 0x20};
        if (format != UINT64_MAX) GVAR(uint32_t, r + 0x18) = (uint32_t)format;
        for (unsigned i = 0; i < 8; ++i) {
            if (options[i] != UINT32_MAX) GVAR(uint32_t, r + offsets[i]) = options[i];
        }
        if (width != UINT64_MAX) GVAR(uint32_t, r + 8) = (uint32_t)width;
        if (height != UINT64_MAX) GVAR(uint32_t, r + 12) = (uint32_t)height;
        GlideBuildTextureAttributes((uint32_t)id);
    }
    gdl_guest_frame_release();
    return id != UINT64_MAX;
}
