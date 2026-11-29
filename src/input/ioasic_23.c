#include "input/ioasic.h"

#define FN_TEXT_CONTEXT 0x800C9544u
#define FN_TEXT_PRINT   0x800C9570u
#define FN_EEPROM_READ  0x800CAF68u
#define FN_EEPROM_WRITE 0x800CB050u
#define FN_SWITCHES     0x800E7DD4u
#define FN_DRAW_TEXT    0x800DF8A8u
#define FN_DRAW_LINE    0x800DF69Cu
#define FN_DRAW_MASK    0x800DF794u
#define FN_FRAME_WAIT   0x800DD9B4u
#define FN_OPTIONS_REFRESH 0x800D22A0u

#define IA_SWITCH_CONFIG 0x8013DDFCu
#define IA_OPTION_DEFAULT 0x8013EA6Cu
#define IA_OPTIONS_TABLE 0x8013EA04u
#define IA_CURRENT_OPTION 0x8020E210u
#define IA_OPTION_CHANGED 0x8020E20Cu
#define IA_OPTION_REFRESH 0x8020E240u

static uint32_t ioasic_23_call4(gaddr fn, uint32_t a0, uint32_t a1,
                               uint32_t a2, uint32_t a3)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = a0;
    regs.a[1] = a1;
    regs.a[2] = a2;
    regs.a[3] = a3;
    gdl_guest_call(fn, &regs);
    return regs.v0;
}

static uint32_t ioasic_23_call0(gaddr fn)
{
    gdl_guest_regs regs = { 0 };
    gdl_guest_call(fn, &regs);
    return regs.v0;
}

static uint32_t ioasic_23_call1(gaddr fn, uint32_t a0)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = a0;
    gdl_guest_call(fn, &regs);
    return regs.v0;
}

static void ioasic_23_draw(uint32_t x, uint32_t y, gaddr text, uint32_t color)
{
    (void)ioasic_23_call4(FN_DRAW_TEXT, x, y, text, color);
}

/* 0x800D2918: edit and display the six-by-four mechanical option assignment grid. */
uint64_t ioasic_800d2918(void)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    uint32_t context;
    uint32_t text_config;
    uint32_t exit_config;
    uint32_t exit_start_config;
    uint32_t current, initial, selected = 1u;
    uint32_t page = 0u;
    int32_t row = 0;
    int32_t option_hold = 0;
    int32_t row_hold = 0;
    int32_t changed = 1;

    context = ioasic_23_call0(FN_TEXT_CONTEXT);
    text_config = IA_U32(IA_SWITCH_CONFIG);
    if ((text_config & 0x101u) == 0u || (text_config & 0x404u) == 0u) {
        context = ioasic_23_call4(FN_TEXT_PRINT, context, 0x8014B58Cu,
                                  0x8014B4ECu, 0x8800u);
    } else {
        context = ioasic_23_call4(FN_TEXT_PRINT, context, 0x8014B58Cu,
                                  0x8014B4D0u, 0x8800u);
    }
    context = ioasic_23_call4(FN_TEXT_PRINT, context, 0x8014B5A8u,
                              0x8014B528u, 0x8800u);
    context = ioasic_23_call4(FN_TEXT_PRINT, context, 0x8013F318u,
                              0x8014B510u, 0x8800u);
    (void)ioasic_23_call4(FN_TEXT_PRINT, context, 0x8013F32Cu,
                          0x8014B568u, 0x8800u);

    (void)ioasic_23_call4(FN_SWITCHES, 0x740F0Fu, 0u, 0u, 0u);
    current = ioasic_23_call1(FN_EEPROM_READ, 6u);
    if (current == 0xFFFFFFFFu)
        current = IA_U32(IA_OPTION_DEFAULT);
    initial = current;
    IA_U32(IA_CURRENT_OPTION) = current;
    exit_config = IA_U32(IA_SWITCH_CONFIG);
    exit_start_config = exit_config & 0x404u;

    for (;;) {
        const uint32_t buttons = ioasic_23_call4(FN_SWITCHES, 0x740F0Fu,
                                                  0u, 0u, 0u);
        uint32_t held;

        if ((buttons & 0x600000u) != 0u) {
            if ((exit_config & 0x101u) != 0u && exit_start_config != 0u) {
                IA_U32(IA_CURRENT_OPTION) = current;
                ioasic_23_call1(FN_EEPROM_WRITE, 6u);
                if (IA_U32(IA_OPTION_CHANGED) != 0u ||
                    IA_U32(IA_OPTION_REFRESH) != 0u) {
                    const uint32_t refresh = IA_U32(IA_OPTION_REFRESH);
                    IA_U32(IA_OPTION_REFRESH) ^= 1u;
                    ioasic_23_call1(FN_OPTIONS_REFRESH, refresh);
                }
                return 0u;
            }
            ++row;
            if (row > 3) {
                row = 0;
                ++page;
                if (page > 5u)
                    page = 0u;
            }
        }

        if ((buttons & 0xF0Fu) == 0u) {
            if ((buttons & 0x140000u) != 0u) {
                current ^= selected;
                changed = 1;
            }
        } else {
            if ((buttons & 0x101u) != 0u) {
                --page;
                if ((int32_t)page < 0)
                    page = 5u;
            }
            if ((buttons & 0x202u) != 0u) {
                ++page;
                if (page > 5u)
                    page = 0u;
            }
            if ((buttons & 0x404u) != 0u) {
                --row;
                if (row < 0)
                    row = 3;
            }
            if ((buttons & 0x808u) != 0u) {
                ++row;
                if (row > 3)
                    row = 0;
            }
            selected = 1u << ((page + (uint32_t)row * 6u) & 0x1Fu);
            changed = 1;
        }

        held = ioasic_23_call4(FN_SWITCHES, 0u, 0u, 0u, 0u);
        if ((held & 0x140000u) == 0u) {
            option_hold = 0;
        } else if (++option_hold > 0x28) {
            changed = 1;
            current = initial;
        }

        if ((held & 0x600000u) == 0u) {
            row_hold = 0;
        } else if (++row_hold > 0x28) {
            break;
        }

        if (changed) {
            uint32_t category;
            (void)ioasic_23_call4(FN_DRAW_TEXT, 2u, 4u, 0x8013F338u, 0u);
            for (category = 0u; category < 4u; ++category) {
                /* column header: number category + 1, width 1, stack words 1 and the colour (0x9800 for the
                 * selected row), as the raw JAL at 0x800D2C14 passes them */
                gdl_guest_regs regs = { 0 };
                regs.a[0] = category * 4u + 0xBu;
                regs.a[1] = 4u;
                regs.a[2] = category + 1u;
                regs.a[3] = 1u;
                regs.stack[0] = 1u;
                regs.stack[1] = (int32_t)category == row ? 0x9800u : 0u;
                gdl_guest_call(FN_DRAW_LINE, &regs);
            }
            for (category = 0u; category < 6u; ++category) {
                const gaddr entry = IA_OPTIONS_TABLE + category * 8u;
                gaddr name = IA_U32(entry);
                uint32_t color = category == page ? 0x9800u : 0u;
                uint32_t cell;

                if (name == 0u)
                    name = 0x8013F344u;
                ioasic_23_draw(2u, category + 6u, name, color);
                for (cell = 0u; cell < 4u; ++cell) {
                    const uint32_t bit = 1u << ((category + cell * 6u) & 0x1Fu);
                    const gaddr label = (current & bit) != 0u ? 0x8013F348u : 0x8013F34Cu;
                    uint32_t cell_color = 0x800u;

                    if (((current ^ IA_U32(IA_OPTION_DEFAULT)) & bit) != 0u)
                        cell_color = 0u;
                    if ((int32_t)cell == row && category == page)
                        cell_color = 0x9800u;
                    ioasic_23_draw(cell * 4u + 0xAu, category + 6u,
                                   label, cell_color);
                }
            }
            ioasic_23_draw(2u, 13u, 0x8013F350u, 0u);
            (void)ioasic_23_call4(FN_DRAW_MASK, current, 8u, 0u, 0u);
            changed = 0;
        }
        ioasic_23_call0(FN_FRAME_WAIT);
        (void)row_hold;
        (void)option_hold;
    }

    IA_U32(IA_CURRENT_OPTION) = current;
    ioasic_23_call1(FN_EEPROM_WRITE, 6u);
    if (IA_U32(IA_OPTION_CHANGED) != 0u || IA_U32(IA_OPTION_REFRESH) != 0u) {
        const uint32_t refresh = IA_U32(IA_OPTION_REFRESH);
        IA_U32(IA_OPTION_REFRESH) ^= 1u;
        ioasic_23_call1(FN_OPTIONS_REFRESH, refresh);
    }
    return 0u;
}
