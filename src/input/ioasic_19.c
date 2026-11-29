#include "input/ioasic.h"

#define FN_IOASIC_OPTIONS_MENU 0x800C9A10u
#define FN_IOASIC_PRICING     0x800D2744u
#define FN_IOASIC_GAME_OPTIONS 0x800D28F0u
#define FN_IOASIC_MECH_SETUP  0x800D2744u
#define FN_IOASIC_MECH_ASSIGN 0x800D2918u

#define IA_OPTIONS_GAME_TITLE 0x8013F364u
#define IA_OPTIONS_PRICE_TITLE 0x8013F374u
#define IA_OPTIONS_MECH_TITLE 0x8013F388u
#define IA_OPTIONS_ASSIGN_TITLE 0x8013F394u

/* 0x800D2DB8: choose the operator option table from the selection letter. */
uint32_t ioasic_800d2db8(gaddr selection_ref)
{
    gaddr frame = gdl_guest_frame(0x50u);
    uint32_t *table = GPTR(uint32_t, frame + 0x10u);
    gaddr selection = GPTR(gaddr, selection_ref)[0];
    uint32_t mode;
    uint32_t game_options;
    uint32_t option_index;
    uint32_t result;

    if (GPTR(uint8_t, selection)[0] == 0x0Au)
        ++selection;
    mode = GPTR(uint8_t, selection)[0];
    game_options = mode == (uint32_t)'O' ? 1u : 0u;

    table[0] = selection;
    table[1] = 0u;
    if (game_options != 0u) {
        table[2] = IA_OPTIONS_GAME_TITLE;
        table[3] = FN_IOASIC_GAME_OPTIONS;
    }

    option_index = 2u * (game_options + 1u);
    table[option_index] = IA_OPTIONS_PRICE_TITLE;
    table[option_index + 1u] = FN_IOASIC_PRICING;

    if (mode != (uint32_t)'P') {
        option_index = 2u * (game_options + 2u);
        table[option_index] = IA_OPTIONS_MECH_TITLE;
        table[option_index + 1u] = FN_IOASIC_MECH_SETUP;

        if (mode != (uint32_t)'M') {
            option_index = 2u * (game_options + 3u);
            table[option_index] = IA_OPTIONS_ASSIGN_TITLE;
            table[option_index + 1u] = FN_IOASIC_MECH_ASSIGN;
            table[2u * (game_options + 4u)] = 0u;
            table[2u * (game_options + 4u) + 1u] = 0u;
            result = gdl_call_i4(FN_IOASIC_OPTIONS_MENU,
                                 frame + 0x10u, 8u, 0u, 0u);
            goto done;
        }
    }

    result = gdl_call_i4(FN_IOASIC_PRICING,
                         frame + 0x10u + option_index * 4u, 0u, 0u, 0u);
done:
    gdl_guest_frame_release();
    return result;
}
