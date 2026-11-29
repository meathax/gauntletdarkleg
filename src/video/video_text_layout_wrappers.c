#include "video_text_layout_wrappers.h"
#include "gdl_guest.h"

#define VIDEO_TEXT_NUMBER_FORMAT 0x800CD544u
#define VIDEO_TEXT_HEX_FORMAT    0x800CD4D8u
#define VIDEO_TEXT_RENDER        0x800DF8A8u

static uint64_t video_text_layout_format_draw(uint32_t x, uint32_t y,
                                               uint32_t value,
                                               uint32_t width,
                                               gaddr formatter)
{
    /* Original frame is 0x38 bytes; its two incoming stack words are at
     * post-prologue SP+0x48 and SP+0x4c. The formatter writes into sp+0x10. */
    const gaddr frame = gdl_guest_frame(0x38u);
    const uint32_t format = GVAR(uint32_t, frame + 0x48u);
    const uint32_t style = GVAR(uint32_t, frame + 0x4Cu);

    gdl_guest_regs format_regs = { { 0u, 0u, 0u, 0u } };
    format_regs.a[0] = value;
    format_regs.a[1] = frame + 0x10u;
    format_regs.a[2] = width;
    format_regs.a[3] = format;
    gdl_guest_call(formatter, &format_regs);

    gdl_guest_regs draw_regs = { { 0u, 0u, 0u, 0u } };
    draw_regs.a[0] = x;
    draw_regs.a[1] = y;
    draw_regs.a[2] = frame + 0x10u;
    draw_regs.a[3] = style;
    gdl_guest_call(VIDEO_TEXT_RENDER, &draw_regs);

    gdl_guest_frame_release();
    return draw_regs.v0_64;
}

uint64_t video_800df69c(uint32_t x, uint32_t y,
                        uint32_t value, uint32_t width)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    return video_text_layout_format_draw(x, y, value, width,
                                         VIDEO_TEXT_NUMBER_FORMAT);
}

uint64_t video_800df6fc(uint32_t value, uint32_t width,
                        uint32_t format, uint32_t style)
{
    const gaddr frame = gdl_guest_frame(0x20u);
    GVAR(uint32_t, frame + 0x10u) = format;
    GVAR(uint32_t, frame + 0x14u) = style;
    const uint64_t result = video_800df69c(0u, 0xFFFFFFFFu,
                                           value, width);
    gdl_guest_frame_release();
    return result;
}

uint64_t video_800df734(uint32_t x, uint32_t y,
                        uint32_t value, uint32_t width)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    return video_text_layout_format_draw(x, y, value, width,
                                         VIDEO_TEXT_HEX_FORMAT);
}

uint64_t video_800df794(uint32_t value, uint32_t width,
                        uint32_t format, uint32_t style)
{
    const gaddr frame = gdl_guest_frame(0x20u);
    GVAR(uint32_t, frame + 0x10u) = format;
    GVAR(uint32_t, frame + 0x14u) = style;
    const uint64_t result = video_800df734(0u, 0xFFFFFFFFu,
                                           value, width);
    gdl_guest_frame_release();
    return result;
}
