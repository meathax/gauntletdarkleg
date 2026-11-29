#include "input/ioasic.h"

#define FN_SWITCHES       0x800E7DD4u
#define FN_MENU_REFRESH   0x800D22F4u

#define IA_OPTIONS_SWITCHES 0x8021D294u
#define IA_OPTIONS_CURRENT  0x8020E238u
#define IA_MECH_OPTIONS     0x8013EA04u

static uint64_t ioasic_21_call_i1(gaddr fn, uint32_t a0)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = a0;
    gdl_guest_call(fn, &regs);
    return regs.v0;
}

/* 0x800D24F4: callback used by the operator mechanical-choice menu. */
uint64_t ioasic_800d24f4(gaddr menu_state)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    gaddr button_state = IA_U32(menu_state + 0x20u);
    uint8_t button_flags = IA_U8(button_state);
    uint32_t switch_mask = (button_flags & 2u) != 0u ? 0x400000u : 0u;
    uint64_t switches = ioasic_21_call_i1(FN_SWITCHES, switch_mask);
    uint64_t callback_result;
    uint32_t current_option;

    if ((switches & 0x140000u) != 0u ||
        (IA_U32(IA_OPTIONS_SWITCHES) & 0x3Eu) == 0u) {
        IA_U8(button_state) = (uint8_t)(button_flags | 1u);
    }

    callback_result = ioasic_21_call_i1(IA_U32(button_state + 4u), menu_state);
    current_option = IA_U32(IA_OPTIONS_CURRENT);
    if (callback_result != 0u) {
        IA_U8(button_state) = (uint8_t)(IA_U8(button_state) | 1u);
        return callback_result;
    }

    button_flags = IA_U8(button_state);
    if ((button_flags & 8u) != 0u) {
        uint16_t scroll = IA_U16(menu_state + 0x18u);
        IA_U16(menu_state + 0x18u) = (uint16_t)(scroll + 4u);
        IA_U8(button_state) = (uint8_t)(IA_U8(button_state) & 0xF7u);
        return 2u;
    }

    if ((button_flags & 2u) != 0u) {
        uint8_t previous_option = IA_U8(button_state + 1u);
        uint32_t option_index = current_option - 1u;

        if ((button_flags & 1u) != 0u) {
            (void)ioasic_21_call_i1(FN_MENU_REFRESH, menu_state);
            IA_U8(button_state) = (uint8_t)(IA_U8(button_state) & 0xFEu);
        }

        if (option_index != (uint32_t)previous_option - 1u) {
                    uint32_t option_name;
            (void)ioasic_21_call_i1(FN_MENU_REFRESH, menu_state);
            if (option_index < 7u) {
                option_name = GPTR(uint32_t, IA_MECH_OPTIONS + option_index * 8u)[0];
                if (option_name != 0u) {
                    int8_t option_class = IA_I8(IA_MECH_OPTIONS + option_index * 8u + 6u);
                    int32_t count = GPTR(int32_t, menu_state)[0];
                    if (option_class >= 0 && count > 0) {
                        int32_t i;
                        for (i = 0; i < count; ++i) {
                            gaddr item = GPTR(gaddr, menu_state + 0x24u + (uint32_t)i * 4u)[0];
                            uint8_t item_flags = IA_U8(item);
                            if ((int32_t)(item_flags >> 3) == option_class &&
                                (item_flags & 7u) == 6u) {
                                GPTR(int32_t, menu_state + 4u)[0] = i;
                                callback_result = 2u;
                            }
                        }
                    }
                    IA_U8(button_state + 1u) = (uint8_t)current_option;
                }
            }
        }
    }

    if ((IA_U8(button_state) & 4u) != 0u) {
        uint32_t menu_flags = GPTR(uint32_t, menu_state + 0x0Cu)[0];
        int32_t count = GPTR(int32_t, menu_state)[0];

        if ((menu_flags & 1u) != 0u) {
            if (count > 1) {
                callback_result = 2u;
                GPTR(int32_t, menu_state)[0] = 1;
                GPTR(int32_t, menu_state + 4u)[0] = 0;
                GPTR(int32_t, menu_state + 8u)[0] = 0;
            }
            if ((menu_flags & 1u) != 0u)
                return callback_result;
        }

        if (count == 1) {
            int32_t expanded = 1;
            for (int32_t i = 0; i < 31; ++i) {
                if (GPTR(uint32_t, menu_state + 0x28u + (uint32_t)i * 4u)[0] == 0u)
                    break;
                ++expanded;
            }
            GPTR(int32_t, menu_state)[0] = expanded;
            GPTR(int32_t, menu_state + 4u)[0] = 0;
            GPTR(int32_t, menu_state + 8u)[0] = 0;
            callback_result = 2u;
        }
    }

    return callback_result;
}
