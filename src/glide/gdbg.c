/* Glide debug-global accessors with original-code address provenance. */
#include "glide_api.h"

/* 0x80106B64: store the callback pointer into the registered debug global. */
void FUN_80106b64(uint32_t value)
{
    GVAR(uint32_t, 0x8021D3E4u) = value;
}

/* 0x80107330: fill width*height halfwords contiguously with the low 16 bits. */
void FUN_80107330(uint32_t dest, uint32_t value, int32_t width, int32_t height)
{
    int32_t y;
    if (height <= 0 || width <= 0)
        return;
    for (y = 0; y < height; ++y) {
        int32_t x;
        for (x = 0; x < width; ++x)
            GVAR(uint16_t, dest + ((uint32_t)y * (uint32_t)width + (uint32_t)x) * 2u) = (uint16_t)value;
    }
}

/* 0x8010736C. Allocate a complete RGB565 mip chain and color each level. */
uint64_t GlideDebugCreateMipMap(void)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    static const uint16_t colors[] = {0xf800, 0x07e0, 0x001f, 0xffff, 0,
                                      0xf800, 0x07e0, 0x001f, 0xffff};
    gdl_guest_frame(0x20);
    gdl_guest_regs allocate = {0};
    allocate.a[0] = 0x2aaaau;
    gdl_guest_call(0x800CE294u, &allocate);
    uint64_t base = allocate.v0_64;
    uint64_t dest = base;
    if (base) {
        for (unsigned i = 0; i < sizeof(colors) / sizeof(colors[0]); ++i) {
            unsigned side = 256u >> i;
            gdl_guest_regs fill = {0};
            fill.a64_mask = 1;
            fill.a64[0] = dest;
            fill.a[1] = colors[i];
            fill.a[2] = side;
            fill.a[3] = side;
            gdl_guest_call(0x80107330u, &fill);
            dest = (uint64_t)(int64_t)(int32_t)((uint32_t)dest + 2u * side * side);
        }
    }
    gdl_guest_frame_release();
    return base;
}

/* 0x80106CEC. Choose one of four alpha combine presets. */
uint64_t GlideDebugAlphaCombine(int64_t mode)
{
    static const uint32_t presets[4][4] = {
        {1, 0, 1, 2}, {1, 0, 0, 2}, {3, 8, 1, 1}, {3, 1, 0, 1}
    };
    gaddr frame = gdl_guest_frame(0x20);
    uint64_t result;
    if ((uint64_t)mode < 4) {
        gdl_guest_regs combine = {0};
        for (unsigned i = 0; i < 4; ++i) combine.a[i] = presets[mode][i];
        GVAR(uint32_t, frame + 0x10) = 0;
        gdl_guest_call(0x800FE798u, &combine);
        result = combine.v0_64;
    } else {
        result = mode < 2 ? 1u : 3u;
    }
    gdl_guest_frame_release();
    return result;
}
