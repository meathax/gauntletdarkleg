#include "glide_debug_levels.h"

#define LEVEL_FLAGS 0x80214938u

static uint64_t scan_level(uint64_t input, gaddr number, gaddr consumed)
{
    gdl_guest_regs scan = {0};
    scan.a64_mask = 1;
    scan.a64[0] = input;
    scan.a[1] = 0x80150944u;
    scan.a[2] = number;
    scan.a[3] = consumed;
    gdl_guest_call(0x8011BA88u, &scan);
    return scan.v0_64;
}

static uint64_t advance(uint64_t input, uint32_t count)
{
    return (uint64_t)(int64_t)(int32_t)((uint32_t)input + count);
}

/* 0x80106434. The parser updates its stack locals as it writes each flag. */
uint64_t GlideDebugLevelRange(uint64_t input, uint64_t enabled)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x38);
    gaddr first = frame + 0x10, consumed = frame + 0x14, last = frame + 0x18;
    scan_level(input, first, consumed);
    uint32_t length = GVAR(uint32_t, consumed);
    uint8_t separator = GVAR(uint8_t, (gaddr)input + length);
    if (separator == '-' || separator == ':') {
        input = advance(input, length + 1);
        scan_level(input, last, consumed);
    } else {
        GVAR(int32_t, last) = GVAR(int32_t, first);
    }
    if (GVAR(int32_t, first) < 0) GVAR(int32_t, first) = 0;
    if (GVAR(int32_t, last) >= 512) GVAR(int32_t, last) = 511;
    if (GVAR(int32_t, last) < GVAR(int32_t, first))
        GVAR(int32_t, last) = GVAR(int32_t, first);
    while (GVAR(int32_t, first) <= GVAR(int32_t, last)) {
        uint32_t current = GVAR(uint32_t, first);
        GVAR(uint8_t, LEVEL_FLAGS + current) = (uint8_t)enabled;
        GVAR(uint32_t, first) = current + 1;
    }
    uint64_t result = advance(input, GVAR(uint32_t, consumed));
    gdl_guest_frame_release();
    return result;
}

/* 0x80106554. Bare numbers enable levels zero through N, +/- edits a range. */
uint64_t GlideDebugConfigureLevels(uint64_t input)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x28);
    gaddr number = frame + 0x10, consumed = frame + 0x14;
    if (GVAR(uint8_t, (gaddr)input) == ',') input = advance(input, 1);
    uint64_t result;
    for (;;) {
        uint8_t ch = GVAR(uint8_t, (gaddr)input);
        if (ch == '+' || ch == '-') {
            input = GlideDebugLevelRange(advance(input, 1), ch == '+');
        } else {
            result = scan_level(input, number, consumed);
            if ((int64_t)result <= 0) break;
            result = (uint64_t)(int64_t)GVAR(int32_t, consumed);
            if (!result) break;
            if (GVAR(int32_t, number) >= 512) GVAR(int32_t, number) = 511;
            while (GVAR(int32_t, number) >= 0) {
                uint32_t current = GVAR(uint32_t, number);
                GVAR(uint8_t, LEVEL_FLAGS + current) = 1;
                GVAR(uint32_t, number) = current - 1;
            }
            input = advance(input, GVAR(uint32_t, consumed));
        }
        result = ',';
        if (GVAR(uint8_t, (gaddr)input) != ',') break;
        input = advance(input, 1);
    }
    gdl_guest_frame_release();
    return result;
}
