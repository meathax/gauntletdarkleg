#include "input/ioasic.h"

#define FN_DRAW_LABEL    0x800DF4FCu
#define FN_TEXT_WIDTH    0x800DF5C8u
#define FN_DRAW_COUNT    0x800DF6FCu
#define FN_DRAW_TEXT     0x800DF8A8u

#define IA_MECH_OPTIONS  0x8013EA04u
#define IA_MECH_TITLE    0x8013F2D8u
#define IA_MECH_NONE     0x8013F304u
#define IA_MECH_YES      0x8013F300u
#define IA_OPTIONS_CURRENT 0x8020E238u
#define IA_OPTIONS_WIDTH   0x8021D324u
#define IA_OPTIONS_HOLD    0x8020E1ECu

static uint32_t ioasic_22_text_width(gaddr text)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = text;
    regs.a[1] = 0u;
    gdl_guest_call(FN_TEXT_WIDTH, &regs);
    return regs.v0;
}

static void ioasic_22_draw4(gaddr fn, uint32_t a0, uint32_t a1,
                            uint32_t a2, uint32_t a3)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = a0;
    regs.a[1] = a1;
    regs.a[2] = a2;
    regs.a[3] = a3;
    gdl_guest_call(fn, &regs);
}

/* 0x800D22F4: render the seven mechanical options around the active choice. */
void ioasic_800d22f4(gaddr menu_state)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    const gaddr button_state = IA_U32(menu_state + 0x20u);
    int32_t total_width = 0;
    uint32_t option_count = 0u;
    uint32_t index;

    for (index = 0u; index < 7u; ++index) {
        const gaddr entry = IA_MECH_OPTIONS + index * 8u;
        const gaddr name = IA_U32(entry);
        int32_t width;

        if (name == 0u)
            break;
        width = (int32_t)ioasic_22_text_width(name);
        total_width += 2 + width;
        ++option_count;
    }

    if (total_width > IA_I32(IA_OPTIONS_WIDTH))
        return;

    {
        const int32_t start_x = (IA_I32(IA_OPTIONS_WIDTH) - (total_width - 1)) / 2;
        const uint32_t base_y = IA_U16(menu_state + 0x18u);
        const uint32_t current_index = IA_U32(IA_OPTIONS_CURRENT) - 1u;
        uint16_t selected_mask = IA_U16(button_state + 2u);
        int32_t cursor_x = start_x;

        ioasic_22_draw4(FN_DRAW_TEXT, 0xFFFFFFFFu, base_y - 4u,
                        IA_MECH_TITLE, 0x8800u);

        for (index = 0u; index < option_count; ++index) {
            const gaddr entry = IA_MECH_OPTIONS + index * 8u;
            const gaddr name = IA_U32(entry);
            const int32_t x = cursor_x;
            const uint32_t y = base_y - 3u;
            const int8_t option_class = IA_I8(entry + 6u);
            uint32_t color = ((selected_mask >> index) & 1u) << 11;
            uint32_t item_count = 0u;

            ioasic_22_draw4(FN_DRAW_LABEL, (uint32_t)x, y, name, 0u);

            if (IA_U8(IA_OPTIONS_HOLD + index) == 0u) {
                color = 0x1000u;
            } else if (index == current_index) {
                color = 0x9800u;
                selected_mask = (uint16_t)(selected_mask | (uint16_t)(1u << index));
                IA_U16(button_state + 2u) = selected_mask;
            }

            ioasic_22_draw4(FN_DRAW_TEXT, (uint32_t)x, y, name, color);

            if (option_class >= 0) {
                const uint32_t shift = (uint32_t)(uint8_t)option_class & 31u;
                const uint32_t menu_flags = IA_U32(menu_state + 0x0Cu);
                item_count = ((menu_flags >> shift) & 0x3Fu) + 1u;
            }

            if (option_class < 0 || item_count < 2u) {
                ioasic_22_draw4(FN_DRAW_LABEL, (uint32_t)(x + 1), base_y - 2u,
                                IA_MECH_NONE, 0u);
            } else {
                ioasic_22_draw4(FN_DRAW_TEXT, (uint32_t)(x + 1), base_y - 2u,
                                IA_MECH_YES, 0u);
                ioasic_22_draw4(FN_DRAW_COUNT, item_count, 2u, 2u, 0u);
            }

            cursor_x += 2 + (int32_t)ioasic_22_text_width(name);
        }
    }
}
