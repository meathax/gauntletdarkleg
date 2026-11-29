/* Self-test menu framework (module selftest_menu, 0x800C9314 .. 0x800CA84C): the text menus of the operator test
 * mode.  A menu is an array of records {text, function, ...} with a caller-given stride; its first record is the
 * title.  The screen is the text display of the 'video' module (bridged), the buttons come from the latched
 * switch word of kernel_sync (bridged, SwitchBits). */
#include "debug/selftest_menu.h"
#include "libc/gdl_libc.h"
#include "engine/gdl_engine.h"

#define I32(a) GVAR(int32_t, (a))
#define U32(a) GVAR(uint32_t, (a))
#define S8(a) GVAR(int8_t, (a))
#define U8(a) GVAR(uint8_t, (a))

/* strings of the module (rodata) */
#define S_GAME_PREFIX 0x8013DE00u      /* " GAME: " */
#define S_NO_GAME_AT 0x8013DE08u       /* "No  GAME at 0x" */
#define S_GUTS_PREFIX 0x8013DE18u      /* " GUTS: " */
#define S_NOT_AVAILABLE 0x8013DE20u    /* "Not available" */
#define S_EPROM_PREFIX 0x8013DE30u     /* "EPROM: " */
#define S_SPACE 0x8013DE38u            /* " " */
#define S_PRE_ST_GAME 0x8013DE3Cu      /* "PRE_ST_GAME" */
#define S_PRE_GAME 0x8013DE48u         /* "PRE_GAME" */
#define S_REBOOT_PREPARATION 0x8013DE54u /* "REBOOT PREPARATION" */
#define S_IS_STUCK 0x8013DE68u         /* " IS STUCK" */
#define S_TEST_SWITCH 0x8013DE74u      /* "TEST SWITCH" */
#define S_SOME_SWITCH 0x8013DE80u      /* "SOME SWITCH" */
#define S_TO_RUN_TEST 0x8013DE8Cu      /* "To run test," */
#define S_OR 0x8013DE9Cu               /* "Or," */
#define S_TO_SELECT_TEST 0x8013DEA0u   /* "To select test," */
#define S_NULL_MENU 0x8013DEB0u        /* "Null Menu" */
#define S_GPF_DUDE 0x8013DEBCu         /* "GPF, Dude!" */
#define S_TO_RETURN_TO_GAME 0x8013DEC8u /* "To return to game," */
#define S_PRE_ST 0x8013DEFCu           /* "PRE_ST" */
#define S_SELFTEST_MENU 0x8013DEECu    /* "SELFTEST MENU" */
#define S_GETENV_FAILED 0x8013DF04u    /* "st_getenv() failed" */
#define S_HEARD_YOU 0x8013DF18u        /* "OK, I HEARD YOU" */
#define S_POST_ST 0x8013DF28u          /* "POST_ST" */
#define S_PRESS_P2 0x8014B4D0u         /* "Press P2 START or CREDIT" */
#define S_HOLD_P2 0x8014B4ECu          /* "Press and hold P2 START or CREDIT" */
#define S_PRESS_P1 0x8014B510u         /* "Press P1 START or TEST" */
#define S_USE_JOYSTICK 0x8014B568u     /* "Use Joystick" */
#define S_TO_RETURN_TO_MENU 0x8014B578u /* "to return to menu" */
#define S_GUTS_VERSION 0x8014F554u     /* "1.9 Mar 17 2000 13:55:28" */
#define FN_SHOW_VERSIONS 0x800C9314u    /* StShowVersions */
#define G_SELFTEST_ITEMS 0x8014B95Cu   /* the main menu's records (stride 8) */

/* a word load from hardware memory (the boot ROM); the port provides it, the default reads RAM-mapped memory */
__attribute__((weak)) uint32_t gdl_hw_read32(gaddr addr) { return *(volatile uint32_t *)(gdl_ram + (addr & 0x1FFFFFFFu)); }

/* 0x800C9314  The three version lines of the self-test screens ("GAME:", "GUTS:", "EPROM:") from `line` upwards;
 * returns the next free line. */
int32_t StShowVersions(int32_t line)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gaddr buf = gdl_guest_alloca(0x58);
    char *b = GPTR(char, buf);
    gaddr name = U32(U32(G_ST_GAMEINFO) + 0xC);
    gaddr eprom;
    uint32_t attr, eattr;
    int32_t n, k;

    if (name == 0 || S8(name) == 0) {
        gdl_strncpy(b, GPTR(char, S_NO_GAME_AT), 0x50);
        b[0x50] = 0;
        n = (int32_t)gdl_strlen(b);
        k = 8;
        if (0x50 - n < 9)
            k = 0x50 - n;
        gdl_call_i4(FN_HEXSTR, 0x80126170u, buf + (uint32_t)n, (uint32_t)k, 0); /* the game record's address */
        attr = 0x9000;
    } else {
        gdl_strncpy(b, GPTR(char, S_GAME_PREFIX), 0x50);
        b[0x50] = 0;
        n = (int32_t)gdl_strlen(b);
        gdl_strncpy(b + n, GPTR(char, name), (uint32_t)(0x50 - n));
        attr = 0x8C00;
    }
    b[0x50] = 0;
    TextAt((I32(G_TEXT_COLS) - 0x1A) / 2, line, buf, attr);

    gdl_strncpy(b, GPTR(char, S_GUTS_PREFIX), 0x50);
    b[0x50] = 0;
    n = (int32_t)gdl_strlen(b);
    gdl_strncpy(b + n, GPTR(char, S_GUTS_VERSION), (uint32_t)(0x50 - n));
    b[0x50] = 0;
    line -= 1;
    TextAt((I32(G_TEXT_COLS) - 0x1A) / 2, line, buf, 0x8C00);

    {
        uint32_t rom = gdl_hw_read32(G_ROM_VERSION);
        eattr = 0x8C00;
        if (rom == 0) {
            eprom = S_NOT_AVAILABLE;
            eattr = 0x9000;
        } else {
            eprom = (rom & 0xFFF80000u) + 0x30;
        }
    }
    gdl_strncpy(b, GPTR(char, S_EPROM_PREFIX), 0x50);
    b[0x50] = 0;
    n = (int32_t)gdl_strlen(b);
    gdl_strncpy(b + n, GPTR(char, eprom), (uint32_t)(0x50 - n));
    b[0x50] = 0;
    line -= 1;
    TextAt((I32(G_TEXT_COLS) - 0x1A) / 2, line, buf, eattr);
    return line - 1;
}

/* 0x800C9544  The line the prompts go on: the bottom text line - 1 until a prompt moved it. */
int32_t StLineGet(void)
{
    if (I32(G_ST_LINE) == 0)
        I32(G_ST_LINE) = I32(G_TEXT_ROWS) - 2;
    return I32(G_ST_LINE);
}

/* 0x800C9570  A two-part prompt line "left right" (right-aligned text goes after the left, or the two parts go on
 * two lines when they do not fit).  A negative `line` draws in the alternate plane and moves upwards.  `line` 0 =
 * the current prompt line.  The next prompt line is remembered in G_ST_LINE and returned. */
int32_t StPrompt(int32_t line, gaddr left, gaddr right, uint32_t attr)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    gaddr buf = gdl_guest_alloca(0x58); /* the original's buffer is 0x58 bytes (sp+0x10): wider screens overrun it */
    char *b = GPTR(char, buf);
    int32_t room, next;
    uint32_t rlen;
    gaddr text = left;

    if (line == 0)
        line = StLineGet();
    gdl_strncpy(b, GPTR(char, left), (uint32_t)I32(G_TEXT_COLS));
    room = I32(G_TEXT_COLS) - (int32_t)gdl_strlen(b);
    rlen = gdl_strlen(GPTR(char, right));
    if ((uint32_t)(room - 3) < rlen) {
        /* does not fit: the right part on one line, the left part on the line below */
        if (line < 0) {
            line = -line;
            next = line - 1;
            TextAtAlt(-1, line, right, attr);
            line = line - 2;
            TextAtAlt(-1, next, text, attr);
            I32(G_ST_LINE) = -line;
            return -line;
        }
        TextAt(-1, line, right, attr);
        next = line - 2;
        line = line - 1;
    } else {
        gdl_strcat(b, GPTR(char, S_SPACE));
        gdl_strncat(b, GPTR(char, right), (uint32_t)(room - 1));
        if (line < 0) {
            next = -line;
            line = next - 1;
            TextAtAlt(-1, next, buf, attr);
            I32(G_ST_LINE) = -line;
            return -line;
        }
        next = line - 1;
        text = buf;
    }
    TextAt(-1, line, text, attr);
    I32(G_ST_LINE) = next;
    return next;
}

/* 0x800C96D4  "Press P2 START or CREDIT" (or "Press and hold ..." when the switches are not both on one input)
 * above "to return to menu" */
void StPressP2(uint32_t attr)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr text;
    int32_t line;

    I32(G_ST_LINE) = 0;
    StLineGet();
    text = S_PRESS_P2;
    if ((U32(G_ST_SWCFG) & 0x101) == 0)
        text = S_HOLD_P2;
    line = StLineGet();
    StPrompt(line, S_TO_RETURN_TO_MENU, text, attr);
}

/* 0x800C9748  Frames the text screen: a box of characters 3 along all four edges, corners with attribute 0x8000. */
void StDrawBorder(void)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    int32_t i;

    for (i = 0; i < I32(G_TEXT_COLS); i++) {
        TextChar(i, 0, 3, 0);
        TextChar(i, I32(G_TEXT_ROWS) - 1, 3, 0);
    }
    for (i = 0; i < I32(G_TEXT_ROWS); i++) {
        TextChar(0, i, 3, 0);
        TextChar(I32(G_TEXT_COLS) - 1, i, 3, 0);
    }
    TextChar(0, 0, 3, 0x8000);
    TextChar(I32(G_TEXT_COLS) - 1, 0, 3, 0x8000);
    TextChar(0, I32(G_TEXT_ROWS) - 1, 3, 0x8000);
    TextChar(I32(G_TEXT_COLS) - 1, I32(G_TEXT_ROWS) - 1, 3, 0x8000);
}

static void st_run_hook(gaddr name);

#define G_BOOT_NO_AUTOSTART 0x80011F50u /* u32 (a word of the startup code's data): non-zero = always enter the self-test first */

/* 0x800C988C  The boot sequence after the board set-up (never returns): power-on self test, the PRE_ST_GAME hook, status display 0x86;
 * then for ever: start the game when the test switch is off (IOASIC 0xA4A00008 bit 7 and 0xA4A0000A bit 4 are the released test and
 * service switches) and the game record has an entry point, else run the self-test menu and start the game if it has one now.
 * Starting the game: interrupts and sound off, the PRE_GAME hook, status display 0xFF, the game's entry point.  When the game returns
 * (or there is none) the REBOOT PREPARATION hook and the reboot. */
void StRebootPreparation(void)
{
    gdl_call_i4(FN_BOOTPOST, 0, 0, 0, 0);
    st_run_hook(S_PRE_ST_GAME);
    gdl_hw_write8(0xA4800000u, 0x86);
    gdl_call_i4(FN_STARTUP_10F40, 50000, 0, 0, 0);
    for (;;) {
        int start = U32(G_BOOT_NO_AUTOSTART) == 0 && (gdl_hw_read16(0xA4A00008u) & 0x80) != 0 &&
                    (gdl_hw_read16(0xA4A0000Au) & 0x10) != 0 && U32(U32(G_ST_GAMEINFO)) != 0;

        if (!start) {
            StMainMenu();
            start = U32(U32(G_ST_GAMEINFO)) != 0;
        }
        if (start) {
            gdl_guest_regs r = { { 0 } };

            gdl_call_i4(FN_IOASIC_30E8, (uint32_t)-1, 0, 0, 0);
            gdl_call_i4(FN_IOASIC_30E8, (uint32_t)-2, 0, 0, 0);
            gdl_call_i4(FN_IOASIC_1A30, 0, 0, 0, 0);
            st_run_hook(S_PRE_GAME);
            gdl_call_i4(FN_TIMEKEEPER_D808, 0, 0, 0, 0);
            gdl_hw_write8(0xA4800000u, 0xFF);
            gdl_call_i4(FN_STARTUP_10F40, 50000, 0, 0, 0);
            gdl_guest_call(U32(U32(G_ST_GAMEINFO)), &r); /* the game */
        }
        st_run_hook(S_REBOOT_PREPARATION);
        gdl_call_i4(FN_DCS_A494, 0, 0, 0, 0);
    }
}

/* 0x800C9A10  Runs a menu.  `menu` is the title record, the items follow at `stride`; records are {text, function}.
 * Item text: a leading '?' = shown only with the secret flag, a leading '\n' = one blank line before it.  Buttons:
 * P1 START/TEST and P2 START/CREDIT (or joystick up/down) move the selection, TEST selects (runs the item's
 * function with the record), holding P2 START leaves the menu.  The title record's function is called every
 * loop with the selected record (a non-zero result ends the menu and is returned) and once with 0 after a redraw.
 * flags bit 2: P2 START leaves at once.  Returns -1 / 0 when left by the button. */
int64_t StMenuRun(gaddr menu, int32_t stride, uint32_t unused, uint32_t flags)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr buf = gdl_guest_alloca(0x60);
    char *b = GPTR(char, buf);
    int32_t start_tick = I32(G_ST_TICKS);       /* iVar8 */
    int32_t row;
    uint32_t saved_line = U32(G_ST_LINE);
    int32_t sel = 0;                            /* selected item */
    int32_t shown = -2;                         /* item drawn highlighted (-2: redraw all) */
    int32_t hold = 0;
    uint32_t keys = 0;
    int32_t redraw = 1;
    int32_t title_row = 3;
    gaddr title = U32(menu);
    gaddr title_item = menu;
    gaddr callback = U32(menu + 4);
    int32_t count = 0;
    gaddr pending = 0;                          /* record to run on TEST */
    int32_t dir = 0;                            /* -1 up, 1 down */
    uint32_t sw, sw2, two_player, quick;
    uint32_t colour, attr;
    gaddr item, text;
    int64_t ret;

    (void)unused;
    I32(G_ST_LINE) = 0;
    I32(G_ST_DEPTH) += 1;
    if (title != 0) {
        if (S8(title) == '?')
            title += 1;
        if (S8(title) == '\v') {
            title_row = S8(title + 1) - 0x2D;
            title += 2;
        }
        if (S8(title) == 0)
            title_item = 0;
    }

    /* the buttons must be released at the start: report a stuck switch for a few seconds */
    if ((uint32_t)(I32(G_ST_TICKS) - start_tick) < 0xF0) {
        do {
            sw = SwitchBits(0);
            keys |= ~sw;
            if ((keys & 0x140000) == 0x140000)
                break;
            if ((uint32_t)(I32(G_ST_TICKS) - start_tick) > 0xF) {
                if ((~keys & 0x100000) == 0) {
                    text = S_PRESS_P1;
                    if (S8(text) != 0) {
                        while (S8(text) != ' ' && S8(text) != 0)
                            text += 1;
                    }
                    if (S8(text) != 0)
                        text += 1;
                    if (S8(text) == 0)
                        text = S_SOME_SWITCH;
                } else {
                    text = S_TEST_SWITCH;
                }
                gdl_strncpy(b, GPTR(char, text), 0x46);
                gdl_strncat(b, GPTR(char, S_IS_STUCK), 0x50);
                if (((uint32_t)(I32(G_ST_TICKS) - start_tick) & 0x10) == 0)
                    TextAtAlt(-1, I32(G_TEXT_ROWS) / 2, buf, 0x9000);
                else
                    TextAt(-1, I32(G_TEXT_ROWS) / 2, buf, 0x9000);
            }
            FrameWait();
        } while ((uint32_t)(I32(G_ST_TICKS) - start_tick) < 0xF0);
    }
    quick = flags & 4;
    two_player = U32(G_ST_SWCFG) & 0x101;

redraw_all:
    row = title_row;
    pending = 0;
    count = 0;
    if (redraw != 0) {
        uint32_t line;

        gdl_call_i4(FN_VIDEO_RESET1, 0, 0, 0, 0);
        gdl_call_i4(FN_VIDEO_RESET2, 0, 0, 0, 0);
        line = StMenuTitle(title_item, 0x9000, 0x8800, flags);
        line = (uint32_t)StPrompt((int32_t)line, S_TO_RUN_TEST, S_PRESS_P1, 0x8800);
        if (two_player == 0)
            line = (uint32_t)StPrompt((int32_t)line, S_OR, S_PRESS_P2, 0x8800);
        StPrompt((int32_t)line, S_TO_SELECT_TEST, S_USE_JOYSTICK, 0x8800);
        if (callback != 0) {
            gdl_guest_regs r = { { 0 } };
            r.a[0] = 0;
            gdl_guest_call(callback, &r);
        }
        shown = -2;
        redraw = 0;
    }
    dir = 0;
    if (shown != sel) {
        /* draw the items */
        uint32_t stuck = ~keys & 0x140000;

        item = menu + (uint32_t)stride;
        do {
            colour = 0x9800;
            if (stuck != 0)
                colour = 0x9000;
            text = U32(item);
            if (text == 0) {
                shown = sel;
                break;
            }
            {
                int8_t c = S8(text);
                if (c == '?') {
                    text += 1;
                    if ((U32(G_ST_FLAGS) & 0x10) == 0) {
                        if (count == sel)
                            dir = 1;
                        goto next_item;
                    }
                    c = S8(text);
                }
                if (c == '\n') {
                    row += 1;
                    text += 1;
                }
            }
            if (count == shown) {
                if (count == sel)
                    goto selected;
                TextAtAlt(-1, row, text, colour);
                attr = 0;
            } else {
                if (count != sel) {
                    attr = 0;
                } else {
selected:
                    if (hold == 0) {
                        attr = 0;
                    } else {
                        TextAtAlt(-1, row, text, 0);
                        pending = item;
                        attr = colour;
                    }
                }
            }
            TextAt(-1, row, text, attr);
            row += 1;
next_item:
            item += (uint32_t)stride;
            count += 1;
        } while (shown != sel);
        /* (the loop ends at the terminator, which sets shown = sel) */
    }

    for (;;) {
        /* ---- input ---- */
        sw = SwitchBits(0x600303);
        if ((~keys & 0x140000) != 0 && (sw & 0x140000) == 0)
            shown = -2;
        keys |= ~sw;
        if (callback != 0) {
            gdl_guest_regs r = { { 0 } };
            r.a[0] = pending;
            gdl_guest_call(callback, &r);
            ret = (int32_t)r.v0;
            if (ret != 0) {
                U32(G_ST_LINE) = saved_line;
                I32(G_ST_DEPTH) -= 1;
                return ret;
            }
        }
        if (two_player == 0 || (sw & 0x600000) == 0) {
            sw2 = SwitchBits(0);
            if ((sw2 & 0x600000) == 0) {
                if (hold == 0)
                    shown = -0x2A;
                else if (hold < 0x28)
                    dir = 1;
                hold = 0x28;
            } else {
                int32_t h = hold - 1;
                if (hold != 0) {
                    hold = h;
                    if (h < 1 && quick == 0) {
                        ret = -1;
                        if (sel == count)
                            ret = 0;
                        U32(G_ST_LINE) = saved_line;
                        I32(G_ST_DEPTH) -= 1;
                        return ret;
                    }
                }
                SwitchBits(0x140000);
            }
        } else if (quick == 0) {
            ret = -1;
            if (sel == count)
                ret = 0;
            U32(G_ST_LINE) = saved_line;
            I32(G_ST_DEPTH) -= 1;
            return ret;
        }
        if (pending != 0 && (SwitchBits(0x140000) & 0x140000) != 0) {
            /* TEST pressed on a record: run its function in a fresh screen */
            dir = 0;
            gdl_call_i4(FN_VIDEO_RESET1, 0, 0, 0, 0);
            shown = -2;
            gdl_call_i4(FN_VIDEO_RESET2, 0, 0, 0, 0);
            StMenuTitle(pending, 0x9000, 0x8800, 4);
            redraw = 1;
            hold = 0;
            sw = 0;
            {
                gdl_guest_regs r = { { 0 } };
                r.a[0] = pending;
                gdl_guest_call(U32(pending + 4), &r);
            }
            SwitchBits(0x600000);
        }
        if ((sw & 0x101) != 0)
            dir = -1;
        if ((sw & 0x202) != 0)
            dir = 1;
        if (dir != 0) {
            int32_t wraps = 1;

            do {
                if (dir < 1 || (sel += 1) != count) {
                    if (dir < 0) {
                        sel -= 1;
                        if (sel < 0) {
                            sel = count - 1;
                            goto wrapped;
                        }
                    }
                } else {
                    sel = 0;
wrapped:
                    wraps -= 1;
                    if (wraps < 0)
                        gdl_call_i4(FN_STARTUP_116D0, S_NULL_MENU, 0, 0, 0);
                }
            } while (StMenuNextItem(menu + (uint32_t)stride, stride, sel) == 0);
            dir = 0;
        }
        FrameWait();
        if (shown != sel)
            break;
    }
    goto redraw_all;
}

/* 0x800CA110  The n-th record of a menu's item list (records from `item`), 0 when there is none or it is a
 * secret one that is not shown. */
gaddr StMenuNextItem(gaddr item, int32_t stride, int32_t n)
{
    int32_t i;

    if (n < 0)
        return 0;
    i = 0;
    if (0 < n) {
        do {
            i += 1;
            if (U32(item) == 0)
                return 0;
            item += (uint32_t)stride;
        } while (i < n);
    }
    if (U32(item) != 0) {
        if (S8(U32(item)) == '?') {
            gaddr r = 0;
            if ((U32(G_ST_FLAGS) & 0x10) != 0)
                r = item;
            return r;
        }
        return item;
    }
    return 0;
}

/* 0x800CA17C  The title of a menu screen: the frame, the version lines (flags bit 0), the title text in
 * underscore-padded form (centred when it fits) and the "Press P2 START ..." prompt unless flags bit 2.  Returns
 * the next free prompt line. */
uint32_t StMenuTitle(gaddr item, uint32_t attr_a, uint32_t attr_b, uint32_t flags)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    gaddr buf = gdl_guest_alloca(0x58);
    char *b = GPTR(char, buf);
    uint32_t line, attr;
    gaddr text;
    int32_t i, width;
    gaddr left, right;

    StDrawBorder();
    I32(G_ST_LINE) = 0;
    line = (uint32_t)StLineGet();
    if ((flags & 1) != 0)
        line = gdl_call_i4(FN_SHOW_VERSIONS, line, 0, 0, 0); /* bridged: StShowVersions reads the boot ROM (unverified) */
    if (item == 0)
        text = S_GPF_DUDE;
    else
        text = U32(item);
    if (S8(text) == '?')
        text += 1;
    if (S8(text) == '\v')
        text += 2;
    if (S8(text) == '\n')
        text += 1;
    i = 0;
    if (0 < I32(G_TEXT_COLS)) {
        char *p = b;
        do {
            char c = (char)S8(text + (uint32_t)i);
            if (c == ' ') {
                *p = '_';
            } else {
                *p = (char)S8(text + (uint32_t)i);
                if (c == 0)
                    break;
            }
            i += 1;
            p += 1;
        } while (i < I32(G_TEXT_COLS));
    }
    b[i] = 0;
    width = TextWidth(buf, attr_a | 3);
    attr = attr_a | 3;
    if (I32(G_TEXT_COLS) - 2 < width && b[0] != 0) {
        attr = attr_a;
        i = 0;
        do {
            if (b[i] == '_')
                b[i] = ' ';
            i += 1;
        } while (b[i] != 0);
    }
    TextAt(-1, 0, buf, attr);
    if ((flags & 4) == 0) {
        right = S_PRESS_P2;
        if ((U32(G_ST_SWCFG) & 0x101) == 0)
            right = S_HOLD_P2;
        left = I32(G_ST_DEPTH) < 2 ? S_TO_RETURN_TO_GAME : S_TO_RETURN_TO_MENU;
        line = (uint32_t)StPrompt((int32_t)line, left, right, attr_b);
    }
    I32(G_ST_LINE) = (int32_t)line;
    return line;
}

/* 0x800CA394  Looks a hook up by name in the debugger's hook list (a ring of {name, function, next} records:
 * the list the debugger registered when its magic is valid, else the built-in one), starting after `prev`
 * (0 = from the start).  Returns the record or 0. */
gaddr StHookFind(gaddr name, gaddr prev)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gaddr p, q;

    if (prev == 0) {
        if (U32(G_ST_HOOKMAGIC) == 0xFEEBF00Du) {
            p = U32(G_ST_HOOKLIST);
        } else {
            prev = G_ST_HOOKS;
            p = prev;
        }
    } else {
        p = U32(prev + 8);
    }
    for (;;) {
        if (p == 0) {
            p = G_ST_HOOKS;
            do {
                if (p == prev)
                    return 0;
                p = U32(p + 8);
            } while (p != 0);
            p = G_ST_HOOKS;
            prev = p;
        }
        q = U32(p);
        if (q != 0 && S8(q) == S8(name) && gdl_strcmp(GPTR(char, q), GPTR(char, name)) == 0)
            break;
        p = U32(p + 8);
    }
    return p;
}

/* helper: run a named hook (its record's function) */
static void st_run_hook(gaddr name)
{
    gaddr h = StHookFind(name, 0);

    if (h != 0 && U32(h + 4) != 0) {
        gdl_guest_regs r = { { 0 } };
        gdl_guest_call(U32(h + 4), &r);
    }
}

/* 0x800CA47C  Enters the self-test menu (the test switch): hooks PRE_ST / POST_ST around it, the main menu is the
 * hook "SELFTEST MENU" (else the built-in one).  Holding P1 START/TEST on entry sets the secret flag. */
void StMainMenu(void)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    uint32_t saved_irq = gdl_call_i4(FN_TIMEKEEPER_D808, 7, 0, 0, 0);

    if (I32(G_ST_DEPTH) == 0) {
        gaddr h, menu;
        uint32_t a, b, c;

        st_run_hook(S_PRE_ST);
        a = gdl_call_i4(FN_TIMEKEEPER_D1E0, 0x800DD9D0u, 0, 0, 0);
        b = gdl_call_i4(FN_IOASIC_1540, 0, 0, 0, 0);
        c = gdl_call_i4(FN_STMAIN_D818, 0, 0, 0, 0);
        gdl_call_i4(FN_VIDEO_RESET2, 0, 0, 0, 0);
        h = StHookFind(S_SELFTEST_MENU, 0);
        if (h == 0) {
            int32_t line = StLineGet();

            TextAt(-1, line, S_GETENV_FAILED, 0x9000);
            TimeDelay(0xF0);
            menu = G_SELFTEST_ITEMS;
        } else {
            menu = U32(h + 4);
        }
        if ((SwitchBits(0) & 1) != 0 && I32(G_ST_TICKS) != -1) {
            int32_t n = 0xB4;

            gdl_hw_write8(0xA4800000u, 0x8E);
            gdl_call_i4(FN_STARTUP_10F40, 50000, 0, 0, 0);
            TextAt(-1, I32(G_TEXT_ROWS) / 2 + 1, S_HEARD_YOU, 0);
            do {
                if ((SwitchBits(0) & 1) == 0) {
                    U32(G_ST_FLAGS) |= 0x10;
                    break;
                }
                n -= 1;
                FrameWait();
            } while (-1 < n);
            TextAtAlt(-1, I32(G_TEXT_ROWS) / 2 + 1, S_HEARD_YOU, 0);
        }
        SwitchBits(0xFFFFFFFFu);
        gdl_hw_write8(0xA4800000u, 0xFF);
        gdl_call_i4(FN_STARTUP_10F40, 50000, 0, 0, 0);
        {
            uint32_t flags = 5; /* (the original sets bit 2 when the game record has no entry point: already set) */

            if (U32(U32(G_ST_GAMEINFO)) == 0)
                flags |= 4;
            StMenuRun(menu, 8, 0, flags);
        }
        st_run_hook(S_POST_ST);
        gdl_call_i4(FN_STMAIN_D818, c, 0, 0, 0);
        gdl_call_i4(FN_IOASIC_1540, b, 0, 0, 0);
        gdl_call_i4(FN_TIMEKEEPER_D1E0, a, 0, 0, 0);
    }
    gdl_call_i4(FN_TIMEKEEPER_D808, saved_irq, 0, 0, 0);
}

/* 0x800CA6EC  Polled every frame (no caller in the code): enters the self-test menu after the test button was
 * held for 30 ticks.  Returns the ticks the menu took, else 0. */
int32_t StTestButtonPoll(void)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    int32_t dt = I32(G_ST_TICKS) - I32(G_ST_LAST_TICK);
    uint32_t a, b;
    int32_t now;

    I32(G_ST_LAST_TICK) = I32(G_ST_TICKS);
    a = SwitchBits(0);
    b = Switch2Bits(0);
    now = I32(G_ST_TICKS);
    if ((b & 0x800000) == 0 && (~a & 0x100000) != 0) {
        if (U32(G_ST_RELEASED) < 0x1F)
            U32(G_ST_RELEASED) += (uint32_t)dt;
        U32(G_ST_HELD) = 0;
    } else {
        uint32_t held = U32(G_ST_HELD) + (uint32_t)dt;

        if (U32(G_ST_HELD) < 0x1E) {
            U32(G_ST_HELD) = held;
            if (held > 0x1D) {
                StMainMenu();
                U32(G_ST_HELD) = 0;
                U32(G_ST_RELEASED) = 0;
                return I32(G_ST_TICKS) - now;
            }
            U32(G_ST_RELEASED) = 0;
        }
    }
    return 0;
}

/* 0x800CA7EC  n + 1, then increased while it does not exceed the doubling sequence 2, 4, 8, ...: the smallest
 * m > n + 1 with m >= the sequence value at that step (record-size rounding of the EEPROM routines). */
int32_t StRoundUp(int32_t n)
{
    int32_t v = 2;
    int32_t cmp;

    n += 1;
    if (1 < n) {
        do {
            n += 1;
            cmp = v < n;
            v = v << 1;
        } while (cmp);
    }
    return n;
}

/* 0x800CA818  Offset of record n in the EEPROM image: n * StRoundUp(0x1C) + 0x8EA. */
int32_t StRecordOffset(int32_t n)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    return n * StRoundUp(0x1C) + 0x8EA;
}
