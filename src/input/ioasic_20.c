#include "input/ioasic.h"

#define FN_ST_CHOICE_INPUT  0x800E5704u
#define FN_ST_CHOICE_MENU   0x800E5710u
#define FN_ST_CHOICE_PROMPT 0x800E5B28u
#define FN_STARTUP_FATAL    0x800116D0u
#define FN_D2744_CALLBACK   0x800D24F4u

#define IA_OPTIONS_FLAG          0x8020E1E8u
#define IA_OPTIONS_PRICE_RESULT  0x8020E214u
#define IA_OPTIONS_MECH_RESULT   0x8020E218u
#define IA_OPTIONS_PRICE_SPEC    0x8021D2CCu
#define IA_OPTIONS_PRICE_FALLBACK 0x8013EA70u
#define IA_OPTIONS_MECH_SPEC     0x8013ED58u
#define FN_EEPROM_WRITE          0x800CB050u

static uint32_t ioasic_20_call_i0(gaddr fn)
{
    gdl_guest_regs regs = { 0 };
    gdl_guest_call(fn, &regs);
    return regs.v0;
}

static uint32_t ioasic_20_call_i1(gaddr fn, uint32_t a0)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = a0;
    gdl_guest_call(fn, &regs);
    return regs.v0;
}

static void ioasic_20_call_i2(gaddr fn, uint32_t a0, uint32_t a1)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = a0;
    regs.a[1] = a1;
    gdl_guest_call(fn, &regs);
}

static uint32_t ioasic_20_choice_menu(gaddr spec, uint32_t value, uint32_t bottom,
                                      gaddr input, gaddr option_state)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = spec;
    regs.a[1] = value;
    regs.a[2] = 3u;
    regs.a[3] = bottom;
    regs.stack[0] = input;
    regs.stack[1] = option_state;
    regs.stack_words = 2u;
    gdl_guest_call(FN_ST_CHOICE_MENU, &regs);
    return regs.v0;
}

static void ioasic_20_start_choice_state(gaddr frame, uint8_t value)
{
    IA_U8(frame + 0x18u) = value;
}

static void ioasic_20_finish_choice_state(gaddr frame)
{
    IA_U8(frame + 0x19u) = 0u;
    IA_U16(frame + 0x1Au) = 0u;
}

/* 0x800D2744: operator price and mechanical-setup choice screens. */
uint32_t ioasic_800d2744(gaddr option_entry)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x40u);
    uint8_t saved_flag = IA_U8(IA_OPTIONS_FLAG);
    uint32_t interrupt_state;
    gaddr title;
    uint8_t mode;

    IA_U8(IA_OPTIONS_FLAG) = 0u;
    interrupt_state = ioasic_800d1540(0u);
    title = GPTR(gaddr, option_entry)[0];
    mode = GPTR(uint8_t, title)[0];
    if (mode == 0x0Au)
        mode = GPTR(uint8_t, title + 1u)[0];

    if (mode == (uint8_t)'P') {
        gaddr root = IA_U32(IA_OPTIONS_PRICE_SPEC);
        gaddr spec = GPTR(gaddr, root + 8u)[0];
        uint32_t count;
        uint32_t initial;
        uint32_t input;
        uint32_t selected;

        if (spec == 0u)
            spec = IA_OPTIONS_PRICE_FALLBACK;
        count = ioasic_20_call_i1(FN_ST_CHOICE_PROMPT, option_entry);
        ioasic_20_start_choice_state(frame, 5u);
        initial = ioasic_20_call_i1(FN_EEPROM_READ, 0x1Cu);
        ioasic_20_finish_choice_state(frame);
        input = ioasic_20_call_i0(FN_ST_CHOICE_INPUT);
        IA_U32(frame + 0x1Cu) = input;
        selected = ioasic_20_choice_menu(spec, initial, count - 1u,
                                         FN_D2744_CALLBACK, frame + 0x18u);
        ioasic_20_call_i2(FN_EEPROM_WRITE, 0x1Cu, selected);
        IA_U32(IA_OPTIONS_PRICE_RESULT) = selected;
    } else if (mode == (uint8_t)'M') {
        uint32_t count = ioasic_20_call_i1(FN_ST_CHOICE_PROMPT, option_entry);
        uint32_t initial = (uint32_t)ioasic_800d1348();
        uint32_t input;
        uint32_t selected;
        uint32_t stored;

        ioasic_20_start_choice_state(frame, 0x0Bu);
        ioasic_20_finish_choice_state(frame);
        input = ioasic_20_call_i0(FN_ST_CHOICE_INPUT);
        IA_U32(frame + 0x1Cu) = input;
        selected = ioasic_20_choice_menu(IA_OPTIONS_MECH_SPEC, initial, count - 1u,
                                         FN_D2744_CALLBACK, frame + 0x18u);
        IA_U32(IA_OPTIONS_MECH_RESULT) = selected;
        ioasic_20_call_i2(FN_EEPROM_WRITE, 0x1Du, selected);
        stored = ioasic_20_call_i1(FN_EEPROM_READ, 0x1Du);
        if (selected != stored)
            (void)ioasic_20_call_i1(FN_STARTUP_FATAL, 0x8013F308u);
    }

    IA_U8(IA_OPTIONS_FLAG) = saved_flag;
    (void)ioasic_800d1540(interrupt_state);
    gdl_guest_frame_release();
    return 0u;
}
