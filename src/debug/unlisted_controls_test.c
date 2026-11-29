/* 0x800E5FD8 .. 0x800E71FC  StControlsTest: the "CONTROLS TEST" screen of the operator diagnostics menu (its entry in the
 * menu table at 0x8014B994: label 0x8014BA78 "CONTROLS TEST", code 0x800E5FD8).  The routine has no entry in
 * docs/symbols/ghidra_functions.tsv (found by agent w9; docs/symbols/unlisted_code.md); one function, 4644 bytes, one exit at
 * 0x800E71F4.  Module unlisted (agent p8_items, 2026-11-17).
 *
 * It shows every cabinet switch as a label that is dim yellow until the switch is seen closed, then green, and red (bright)
 * while it is closed: the coin mechs (1..4, SVC, BILL), the four player panels (START, MAGIC, FIGHT, RUN and the joystick
 * through StDipRow) and the misc switches (TILT, VOL +, VOL -, TEST, ITRLK).  On boards with the extended switch flag
 * (0x8021D290 bit 4) it also lists the raw IOASIC switch words.  The TILT switch drives the coin counter output.  It returns
 * 0 once P2 START / CREDIT (switch bits 0x600000) have been held for 60 frames in a row.
 *
 * The label tables (records of 12 bytes {text, mask, x, y, seen}, ended by a record without mask; see StDipLabels) live in bss at
 * 0x80212B68 and are built on the first call (flag 0x80212DA0); their positions follow the text screen size. */
#include "debug/memory_tests_priv.h"
#include "debug/gdl_debug.h"
#include "engine/gdl_engine.h"
#include "debug/unlisted_controls_test.h"

#define G_BOARD_FLAGS 0x8021D290u       /* bit 4: extended switch board (shows the raw IOASIC words) */
#define G_CT_BUILT 0x80212DA0u          /* u32: the label tables below are built */
#define T_CT_COINS 0x80212B68u          /* coin mechs: 1, 2, 3, 4, SVC, BILL */
#define T_CT_PLAYER1 0x80212BC0u        /* the buttons of player 1..4: START, MAGIC, FIGHT, RUN */
#define T_CT_PLAYER2 0x80212C18u
#define T_CT_PLAYER3 0x80212C70u
#define T_CT_PLAYER4 0x80212CC8u
#define T_CT_MISC 0x80212D20u           /* TILT, VOL +, VOL -, TEST, ITRLK */
#define G_CT_STICK_STATE 0x80212D98u    /* 4 halfwords: the joystick seen-state of StDipRow, one per player */
#define T_BUTTON_NAMES 0x80158E30u      /* 4 pointers: "START", "MAGIC", "FIGHT", "RUN" */
#define S_CT_COIN1 0x8014C9DCu          /* "1"; "2", "3", "4", "SVC", "BILL" follow at +4 each */
#define S_CT_TILT 0x8014C9F8u           /* "TILT"; "VOL +", "VOL -", "TEST", "ITRLK" follow at +8 each */
#define S_CT_RAW_HEAD 0x8014CA20u       /* "  NAME     RAW DATA" */
#define S_CT_RAW_DASH 0x8014CA34u       /* "---------  --------" */
#define S_CT_DIAG 0x8014CA48u           /* "DIAG"; then "MISC", "INPUTS", "EXTEND", "CN_STATUS" */
#define S_CT_MISC_NAME 0x8014CA50u
#define S_CT_INPUTS 0x8014CA58u
#define S_CT_EXTEND 0x8014CA60u
#define S_CT_CN_STATUS 0x8014CA68u
#define S_CT_PLYR1 0x8014CA74u          /* "Plyr 1" */
#define S_CT_DASH6 0x8014CA7Cu          /* "------" */
#define S_CT_PLYR2 0x8014CA84u
#define S_CT_PLYR3 0x8014CA8Cu
#define S_CT_PLYR4 0x8014CA94u
#define S_CT_MISC_HEAD 0x8014CA9Cu      /* "Misc" */
#define S_CT_DASH4 0x8014CAA4u          /* "----" */
#define S_CT_COIN_MECHS 0x8014CAACu     /* "COIN MECHS" */
#define S_CT_DASH10 0x8014CAB8u         /* "----------" */
#define S_CT_PRESS_TILT 0x8014CAC4u     /* "Press TILT switch " */
#define S_CT_TO_COUNTER 0x8014CAD8u     /* "to activate coin counter" */
#define S_CT_GRN 0x8014CAF4u            /* "GRN", "=Switch ok. ", "RED", "=Switch ON. ", "YEL", "=Switch not tested." */
#define S_CT_OK 0x8014CAF8u
#define S_CT_RED 0x8014CB08u
#define S_CT_ON 0x8014CB0Cu
#define S_CT_YEL 0x8014CB1Cu
#define S_CT_NOT_TESTED 0x8014CB20u
#define IO_SW_8 0xA4A00008u             /* IOASIC switch words (halfwords) */
#define IO_SW_A 0xA4A0000Au
#define IO_SW_C 0xA4A0000Cu
#define IO_SW_E 0xA4A0000Eu
#define IO_COIN_COUNTER 0xA4A00010u     /* bit 0: coin counter, bit 4 written set */
#define FN_SWITCH_READ 0x800E7D64u      /* SwitchRead(player, clear): the switch word of player 0..3 */
#define FN_DIP_ROW 0x800E5DBCu          /* StDipRow(x, y, buttons, state, value) (value is a stack argument) */
#define FN_DIP_LABELS 0x800E5F2Cu       /* StDipLabels(table, sel, x) */
#define FN_PROMPT 0x800C9570u           /* StPrompt(line, left, right, attr) -> next line */

#define ATTR_WHITE 0x1C00u

/* the compiler divides by multiplying with these reciprocals; the results are C's truncating divisions */
static int32_t div6(int32_t v) { return v / 6; }
static int32_t div3(int32_t v) { return v / 3; }
static int32_t div2(int32_t v) { return v / 2; }
static int32_t cols(void) { return I32(G_TEXT_COLS); }
static int32_t rows(void) { return I32(G_TEXT_ROWS); }
static int32_t mul4(int32_t v) { return (int32_t)((uint32_t)v * 4u); }
static int32_t mul5(int32_t v) { return (int32_t)((uint32_t)v * 5u); }

static gaddr ct_label(gaddr rec, gaddr text, uint32_t mask, int32_t x, int32_t y)
{
    U32(rec) = text;
    U32(rec + 4) = mask;
    U8(rec + 8) = (uint8_t)x;
    U8(rec + 9) = (uint8_t)y;
    U8(rec + 10) = 0;
    return rec + 12;
}

/* the four buttons of one player: column x, one line apart from the middle of the screen (one more on tall screens) */
static void ct_player_labels(gaddr table, int32_t x)
{
    gaddr rec = table;
    for (int32_t k = 0; k < 4; k++)
        rec = ct_label(rec, U32(T_BUTTON_NAMES + 4u * (uint32_t)k), 0x100u << k, x,
                       div2(rows()) + 2 * k + (rows() < 33 ? 1 : 2));
}

static void ct_text(int32_t x, int32_t y, gaddr s, uint32_t attr) { TextAt(x, y, s, attr); }
static void ct_hex(int32_t x, int32_t y, uint32_t v) { TextHexAt(x, y, v, 8, 0, 0xC00); }
static void ct_labels(gaddr table, uint32_t sel) { gdl_call_i4(FN_DIP_LABELS, table, sel, 0, 0); }
static void ct_stick(int32_t x, int32_t y, uint32_t buttons, gaddr state)
{
    gdl_guest_regs r = { { (uint32_t)x, (uint32_t)y, buttons, state } };
    r.stack[0] = buttons >> 24;
    r.stack_words = 1;
    gdl_guest_call(FN_DIP_ROW, &r);
}
/* the cabinet switches of the misc group as the IOASIC word 0xA4A0000A gives them (three reads) */
static uint32_t ct_misc_raw(void)
{
    uint32_t low = gdl_hw_read16(IO_SW_A) & 0x43u;
    uint32_t tilt = (gdl_hw_read16(IO_SW_A) & 0x8000u) >> 8;
    uint32_t vol = (gdl_hw_read16(IO_SW_A) & 0x180u) >> 5;
    return low | tilt | vol;
}

int32_t StControlsTest(void)
{
    const gaddr frame = gdl_guest_frame(0x48u); /* the original's frame: the stack arguments of its calls live in it */
    const uint32_t extended = U32(G_BOARD_FLAGS) & 0x10u;
    int32_t x, y, raw_x = 0, held, line;
    uint32_t sw;

    if (U32(G_CT_BUILT) == 0) {
        gaddr rec = T_CT_COINS;
        x = extended ? 0x28 : div2(cols() - 12);
        y = rows() < 33 ? 7 : 11;
        rec = ct_label(rec, S_CT_COIN1, 0x01u, x, y);
        rec = ct_label(rec, S_CT_COIN1 + 4u, 0x02u, x + 3, y);
        rec = ct_label(rec, S_CT_COIN1 + 8u, 0x04u, x + 6, y);
        rec = ct_label(rec, S_CT_COIN1 + 12u, 0x08u, x + 9, y);
        rec = ct_label(rec, S_CT_COIN1 + 16u, 0x40u, x, y + 2);
        ct_label(rec, S_CT_COIN1 + 20u, 0x80u, x + 6, y + 2);
        ct_player_labels(T_CT_PLAYER1, div6(cols()) - 1);
        ct_player_labels(T_CT_PLAYER2, div3(cols()) - 1);
        ct_player_labels(T_CT_PLAYER3, div2(cols()) - 1);
        ct_player_labels(T_CT_PLAYER4, div6(mul4(cols())) - 1);
        rec = T_CT_MISC;
        x = div6(mul5(cols()));
        y = div2(rows());
        rec = ct_label(rec, S_CT_TILT, 0x80000u, x, y + 1);
        rec = ct_label(rec, S_CT_TILT + 8u, 0x10000000u, x, y + 3);
        rec = ct_label(rec, S_CT_TILT + 16u, 0x8000000u, x, y + 5);
        rec = ct_label(rec, S_CT_TILT + 24u, 0x100000u, x, y + 7);
        ct_label(rec, S_CT_TILT + 32u, 0x20000000u, x, y + 9);
        U32(G_CT_BUILT) = 1;
    }

    /* headings: the raw-word table on extended boards, else one column per player and the misc column */
    raw_x = div2(cols() - (div3(cols() - 29) + 29));
    if (extended) {
        static const gaddr names[] = { S_CT_RAW_HEAD, S_CT_RAW_DASH, S_CT_DIAG, S_CT_MISC_NAME, S_CT_INPUTS, S_CT_EXTEND, S_CT_CN_STATUS };
        y = rows() < 33 ? 3 : 7;
        for (unsigned k = 0; k < 7u; k++)
            ct_text(raw_x, y + (int32_t)k, names[k], ATTR_WHITE);
    } else {
        ct_text(div6(cols()) - 1, div2(rows()) - 5, S_CT_PLYR1, ATTR_WHITE);
        ct_text(div6(cols()) - 1, div2(rows()) - 4, S_CT_DASH6, ATTR_WHITE);
        ct_text(div3(cols()) - 1, div2(rows()) - 5, S_CT_PLYR2, ATTR_WHITE);
        ct_text(div3(cols()) - 1, div2(rows()) - 4, S_CT_DASH6, ATTR_WHITE);
        ct_text(div2(cols()) - 1, div2(rows()) - 5, S_CT_PLYR3, ATTR_WHITE);
        ct_text(div2(cols()) - 1, div2(rows()) - 4, S_CT_DASH6, ATTR_WHITE);
        ct_text(div6(mul4(cols())) - 1, div2(rows()) - 5, S_CT_PLYR4, ATTR_WHITE);
        ct_text(div6(mul4(cols())) - 1, div2(rows()) - 4, S_CT_DASH6, ATTR_WHITE);
        ct_text(div6(mul5(cols())), div2(rows()) - 5, S_CT_MISC_HEAD, ATTR_WHITE);
        ct_text(div6(mul5(cols())), div2(rows()) - 4, S_CT_DASH4, ATTR_WHITE);
    }
    x = extended ? 0x28 : div2(cols() - 12);
    y = rows() < 33 ? 7 : 11;
    ct_text(x, y - 2, S_CT_COIN_MECHS, ATTR_WHITE);
    ct_text(x, y - 1, S_CT_DASH10, ATTR_WHITE);
    line = (int32_t)gdl_call_i4(FN_PROMPT, (uint32_t)(rows() - 2), S_HOLD_P2, S_TO_RETURN_TO_MENU, 0x8800u);
    line = (int32_t)gdl_call_i4(FN_PROMPT, (uint32_t)line, S_CT_PRESS_TILT, S_CT_TO_COUNTER, 0x8800u);
    ct_text(div2(cols() - 52), line - 1, S_CT_GRN, 0x800u);
    TextCont(S_CT_OK, ATTR_WHITE);
    TextCont(S_CT_RED, 0x9000u);
    TextCont(S_CT_ON, ATTR_WHITE);
    TextCont(S_CT_YEL, 0x1800u);
    TextCont(S_CT_NOT_TESTED, ATTR_WHITE);
    FrameWait();

    held = 60;
    do {
        if (extended) {
            y = rows() < 33 ? 5 : 9;
            ct_hex(raw_x + 11, y, gdl_hw_read16(IO_SW_8));
            ct_hex(raw_x + 11, y + 1, gdl_hw_read16(IO_SW_A));
            ct_hex(raw_x + 11, y + 2, gdl_hw_read16(IO_SW_C));
            ct_hex(raw_x + 11, y + 3, gdl_hw_read16(IO_SW_E));
            ct_hex(raw_x + 11, y + 4, ct_misc_raw());
        }
        /* the coin switches are active low */
        ct_labels(T_CT_COINS, ~ct_misc_raw());
        sw = gdl_call_i4(FN_SWITCH_READ, 0, 0, 0, 0);
        ct_labels(T_CT_PLAYER1, sw);
        ct_stick(div6(cols()), div2(rows()) - 2, sw, G_CT_STICK_STATE);
        sw = gdl_call_i4(FN_SWITCH_READ, 1, 0, 0, 0);
        ct_labels(T_CT_PLAYER2, sw);
        ct_stick(div3(cols()), div2(rows()) - 2, sw, G_CT_STICK_STATE + 2u);
        sw = gdl_call_i4(FN_SWITCH_READ, 2, 0, 0, 0);
        ct_labels(T_CT_PLAYER3, sw);
        ct_stick(div2(cols()), div2(rows()) - 2, sw, G_CT_STICK_STATE + 4u);
        sw = gdl_call_i4(FN_SWITCH_READ, 3, 0, 0, 0);
        ct_labels(T_CT_PLAYER4, sw);
        ct_stick(div6(mul4(cols())), div2(rows()) - 2, sw, G_CT_STICK_STATE + 6u);
        sw = SwitchBits(0);
        ct_labels(T_CT_MISC, sw);
        /* TILT drives the coin counter: bit 4 is written set first, then bit 0 follows the switch */
        {
            const uint32_t v = gdl_hw_read16(IO_COIN_COUNTER);
            gdl_hw_write16(IO_COIN_COUNTER, (uint16_t)(v | 0x10u));
            gdl_hw_write16(IO_COIN_COUNTER, (uint16_t)((sw & 0x80000u) ? (v | 1u) : (v & 0xFFFEu)));
        }
        FrameWait();
        held = (SwitchBits(0) & 0x600000u) ? held - 1 : 60;
    } while (held > 0);
    SwitchBits(0xFFFFFFFFu);
    (void)frame;
    gdl_guest_frame_release();
    return 0;
}
