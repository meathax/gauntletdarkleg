#include "os/game_services.h"

static void draw_attributed_line(gaddr frame, uint64_t attributes, uint64_t column,
                                 uint64_t line, gaddr format)
{
    if (line == UINT64_MAX) line = (uint64_t)(int64_t)(int32_t)GVAR(uint32_t, 0x8020C2FCu);
    GVAR(uint32_t, 0x8020C2FCu) = (uint32_t)line + 1u;
    (void)gdl_call_i4(0x8011DC94u, frame + 0x10u, format, frame + 0x78u, 0u);
    /* vfprintf saves s0/s1/s2 with SW and restores each with LW. */
    attributes = (uint64_t)(int64_t)(int32_t)attributes;
    column = (uint64_t)(int64_t)(int32_t)column;
    line = (uint64_t)(int64_t)(int32_t)line;
    if (GVAR(uint32_t, 0x80158CE0u) != 0u) {
        uint32_t offset = ((uint32_t)attributes >> 8) & 0x1Cu;
        gdl_guest_regs color = {0}; color.a[0] = GVAR(uint32_t, 0x80135D8Cu + offset);
        gdl_guest_call(0x800AE2E4u, &color);
        gdl_guest_regs draw = {0}; draw.a[0] = (uint32_t)column << 3;
        draw.a[1] = (uint32_t)line << 3; draw.a[2] = frame + 0x10u;
        gdl_guest_call(0x800AE0C0u, &draw);
        gdl_guest_regs restore = {0}; restore.a64_mask = 1u; restore.a64[0] = color.v0_64;
        gdl_guest_call(0x800AE2E4u, &restore);
        if (draw.v0_64 != 0u) {
            gaddr object = draw.v0;
            if (GVAR(uint32_t, 0x80158CE4u) != 0u) GVAR(uint16_t, object + 0x2Au) |= 0x20u;
            if (GVAR(uint32_t, 0x80158CE8u) != 0u) GVAR(uint16_t, object + 0x2Au) |= 0x40u;
        }
    } else {
        gdl_guest_regs draw = {0}; draw.a64_mask = 11u;
        draw.a64[0] = column; draw.a64[1] = line; draw.a[2] = frame + 0x10u; draw.a64[3] = attributes;
        gdl_guest_call(0x800DF8A8u, &draw);
    }
}

/* 0x800C4310: display or clear a diagnostic line with caller-selected attributes. */
void GameDebugAttributedLine(uint64_t attributes, uint64_t column, uint64_t line, gaddr format)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x68u);
    GVAR(uint32_t, frame + 0x74u) = format;
    if (GVAR(uint32_t, 0x8021CCECu) != 0u) {
        if (GVAR(uint32_t, 0x8021CCE8u) != 0u) {
            draw_attributed_line(frame, attributes, column, line, format);
            GVAR(uint32_t, 0x8020C300u) = 1u;
        } else if (GVAR(uint32_t, 0x8020C300u) != 0u) {
            game_services_800c3f34();
        }
    }
    gdl_guest_frame_release();
}
