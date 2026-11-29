/* Module "passport" (0x80063640 .. 0x8006720C): name and code entry on a
 * player's panel (0x8006542C .. 0x800662F0).  See passport.h.
 *
 * Both entries work the same way: the switches of the player (G_PLAYER_REPEAT,
 * low half: 0x82 up, 0x28 down, 0xE00 the buttons) cycle the letter under the
 * cursor; a button takes it ('<' deletes the last one), at most every 5
 * fields once one was taken (30 at the start).  '@' as the first letter
 * means "no passport".  The whole entry times out after 3600 fields, each
 * letter after 900 (never more than what is left of the whole).  The letters
 * are drawn at y 0x154 from G_PP_LETTER_X[player] - 0x22, 20 apart. */
#include "gdl_fp.h"
#include "passport.h"
#include "player.h"
#include "ui/text.h"

#define P32(p, off) GVAR(int32_t, (p) + (off))
#define P16(p, off) GVAR(int16_t, (p) + (off))
#define PU16(p, off) GVAR(uint16_t, (p) + (off))
#define P8(p, off) GVAR(int8_t, (p) + (off))
#define PP_ENTRY(slot) GVAR(int32_t, G_PP_ENTRY + (uint32_t)(slot) * 4u)

#define SW_UP 0x82u
#define SW_DOWN 0x28u
#define SW_TAKE 0xE00u
#define SW_SOUND 0xAAu

#define LETTER_Y 0x154
#define LETTER_FONT 7
#define WHITE 0x00FFFFFFu
#define GREY 0x00808080u

static gaddr player_at(int32_t slot) { return G_PLAYERS + (uint32_t)slot * PP_PLAYER_STRIDE; }
static void sound(gaddr fn, int32_t slot, uint32_t arg) { gdl_call_i4(fn, (uint32_t)slot, arg, 0, 0); }
static uint32_t fields(void) { return GVAR(uint16_t, G_FIELDS_THIS_FRAME); }
static uint32_t letter_x(int32_t slot) { return GVAR(uint16_t, G_PP_LETTER_X + (uint32_t)slot * 2u); }
static uint32_t player_colour(int32_t slot) { return GVAR(uint32_t, G_PP_COLOURS + (uint32_t)slot * 4u); }

/* "___" into the initials and the code */
static void clear_text(gaddr p, uint32_t off)
{
    gdl_call_i4(FN_PP_SPRINTF, p + off, STR_PP_NONE, 0, 0);
}

/* one letter: TextPrintfScaled(x, 0x154, 7, colour, 1.0, fmt) with the stack words of the original
 * (scale at +0x10, fmt at +0x14) */
static void print_letter(gaddr frame, uint32_t x, uint32_t colour, gaddr fmt)
{
    GVAR(uint32_t, frame + 0x10) = 0x3F800000u;
    GVAR(gaddr, frame + 0x14) = fmt;
    TextPrintfScaled((int32_t)((x & 0xFFFFu) - 4u), LETTER_Y, LETTER_FONT, colour, 1.0f, fmt);
}

/* 0x8006542C  Start the name entry of a player: state 2, the entry timers,
 * cursor on '@', no initials, the record's passport counters cleared; the
 * start sound when the player is alone and name entry is not turned off. */
void PassportNameEntryStart(int32_t slot)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr p = player_at(slot);
    uint32_t none;
    int i;

    gdl_guest_frame(0x20);
    P32(p, PLR_BARRED) = 0;
    P32(p, PLR_7C4) = 0;
    GVAR(uint8_t, p + PLR_1F4) = 0;
    for (i = 3; i >= 0; i--)
        P16(p, PLR_1F6 + 2 * i) = 10;
    P32(p, PLR_STATE) = 2;
    P16(p, PLR_NAME_TIME) = 3600;
    P16(p, PLR_NAME_TIMER) = 900;
    P16(p, PLR_NAME_CHAR) = '@';
    P16(p, PLR_NAME_RPT) = 30;
    P16(p, PLR_NAME_LEN) = 0;
    none = GVAR(uint32_t, STR_PP_NONE);
    P8(p, PLR_ENTRY_DONE) = 0;
    P16(p, PLR_MSG_TIMER) = 90;
    P16(p, PLR_RESULT) = 0;
    P16(p, PLR_CODE_FLAG) = 0;
    GVAR(uint32_t, p + PLR_INITIALS) = none;
    P8(p, PLR_INITIALS + 3) = 0;
    P8(p, PLR_INITIALS) = 0;
    if (PlayersInGameCount() == 1 && (GVAR(uint32_t, G_PLAYER_FLAGS_D454) & 1u) == 0)
        sound(FN_PP_SOUND_NAME, slot, 0);
    PassportPlayerClear(p);
    gdl_guest_frame_release();
}

/* the letters entered, the cursor letter (grey / white blinking) and '_'
 * for the rest; `text` is the record offset of the letters, `len` and `cur`
 * those of their count and the cursor letter */
static void draw_letters(gaddr frame, int32_t slot, gaddr p, uint32_t text, uint32_t len, uint32_t cur)
{
    uint32_t blink = GVAR(uint16_t, G_FRAME_COUNT) & 0xFu;
    uint32_t x = letter_x(slot) - 0x1Eu;
    uint32_t i = 0;

    GVAR(uint8_t, frame + 0x19) = 0;
    if (P16(p, len) > 0) {
        do {
            GVAR(uint8_t, frame + 0x18) = GVAR(uint8_t, p + text + (int32_t)(int16_t)i);
            print_letter(frame, x, player_colour(slot), frame + 0x18);
            x += 0x14u;
            i++;
        } while ((int16_t)i < P16(p, len));
    }
    if ((int16_t)i < 3) {
        uint32_t colour = (blink & 4u) ? WHITE : GREY;

        GVAR(uint8_t, frame + 0x18) = GVAR(uint8_t, p + cur);
        print_letter(frame, x, colour, frame + 0x18);
        x += 0x14u;
    }
    for (i++; (int16_t)i < 3; i++) {
        print_letter(frame, x, WHITE, STR_PP_BLANK);
        x += 0x14u;
    }
}

/* Take the letter under the cursor ('<': delete the last one); the time for
 * the next letter restarts.  `max_len`-style limits do not exist: the
 * callers finish at three letters. */
static void take_letter(int32_t slot, gaddr p, uint32_t text, uint32_t len, uint32_t cur, uint32_t time,
                        uint32_t timer)
{
    if (P16(p, cur) == '<') {
        int16_t n = P16(p, len);

        if (n > 0) {
            int16_t m = (int16_t)(PU16(p, len) - 1u);

            P16(p, len) = m;
            GVAR(uint8_t, p + text + m) = 0;
        }
    } else {
        uint16_t n = PU16(p, len);

        P16(p, len) = (int16_t)(n + 1u);
        GVAR(uint8_t, p + text + (int16_t)n) = GVAR(uint8_t, p + cur);
        GVAR(uint8_t, p + text + P16(p, len)) = 0;
    }
    {
        uint16_t t = PU16(p, time);

        if (!(P16(p, time) < 0x385))
            t = 900;
        P16(p, timer) = (int16_t)t;
    }
    sound(FN_PP_SOUND_KEY, slot, 1);
}

/* the repeat timer counts down by the fields of the frame (not below 0);
 * 1 when a button is held and it has run out (it then restarts at 5) */
static int repeat_due(gaddr p, uint32_t rpt, uint32_t sw)
{
    uint32_t t = PU16(p, rpt) - fields();

    P16(p, rpt) = (int16_t)t;
    if ((int16_t)t < 0)
        P16(p, rpt) = 0;
    if (P16(p, rpt) != 0 || (sw & SW_TAKE) == 0)
        return 0;
    return 1;
}

/* 0x80065528  One frame of the name entry: move / take letters, draw them.
 * Returns -1 when '@' was taken as the first letter (no passport: initials
 * and code "___", the record's passport data cleared), else 1 once three
 * letters are entered, 0 before. */
int32_t PassportNameEntryInput(int32_t slot)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x50);
    gaddr p = player_at(slot);
    uint32_t sw = GVAR(uint16_t, G_PLAYER_REPEAT + (uint32_t)slot * 4u);
    int none = 0;
    int32_t r;

    if ((sw & SW_TAKE) == 0) {
        if (sw & SW_UP) {
            int16_t c = P16(p, PLR_NAME_CHAR);

            if (c == 'Z')
                P16(p, PLR_NAME_CHAR) = P16(p, PLR_NAME_LEN) != 0 ? '<' : '_';
            else if (c == '<')
                P16(p, PLR_NAME_CHAR) = '_';
            else if (c == '@' || c == '_')
                P16(p, PLR_NAME_CHAR) = 'A';
            else
                P16(p, PLR_NAME_CHAR) = (int16_t)(PU16(p, PLR_NAME_CHAR) + 1u);
        }
        if (sw & SW_DOWN) {
            int16_t c = P16(p, PLR_NAME_CHAR);

            if (c == 'A' || c == '@')
                P16(p, PLR_NAME_CHAR) = '_';
            else if (c == '<')
                P16(p, PLR_NAME_CHAR) = 'Z';
            else if (c == '_')
                P16(p, PLR_NAME_CHAR) = P16(p, PLR_NAME_LEN) != 0 ? '<' : 'Z';
            else
                P16(p, PLR_NAME_CHAR) = (int16_t)(PU16(p, PLR_NAME_CHAR) - 1u);
        }
    }
    if (sw & SW_SOUND)
        sound(FN_PP_SOUND_KEY, slot, 0);
    if (repeat_due(p, PLR_NAME_RPT, sw)) {
        P16(p, PLR_NAME_RPT) = 5;
        take_letter(slot, p, PLR_INITIALS, PLR_NAME_LEN, PLR_NAME_CHAR, PLR_NAME_TIME, PLR_NAME_TIMER);
        if (P16(p, PLR_NAME_CHAR) == '@' && P16(p, PLR_NAME_LEN) == 1) {
            clear_text(p, PLR_INITIALS);
            P8(p, PLR_INITIALS + 3) = 0;
            clear_text(p, PLR_CODE);
            none = 1;
            P8(p, PLR_CODE + 3) = 0;
            PassportPlayerClear(p);
        }
    }
    draw_letters(frame, slot, p, PLR_INITIALS, PLR_NAME_LEN, PLR_NAME_CHAR);
    r = none ? -1 : (2 < P16(p, PLR_NAME_LEN));
    gdl_guest_frame_release();
    return r;
}

/* 0x8006594C  Name entry of a player, per frame.  Returns -1 for no passport
 * (name entry turned off by the options, '@', or the time ran out with no
 * letter), 0 while it runs and while the result is shown, and once the
 * result timer has run out the result (1).  When the name is complete (or
 * the time ran out with letters), the index file of the first initial is
 * loaded into the player's slot and the initials blink for 90 fields. */
int32_t PassportNameEntryUpdate(int32_t slot)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x48);
    gaddr p = player_at(slot);
    int32_t r = 0;

    if ((GVAR(uint32_t, G_PLAYER_FLAGS_D454) & 1u) != 0 || GVAR(int32_t, G_OPT_D458) != 0) {
        clear_text(p, PLR_INITIALS);
        P8(p, PLR_INITIALS + 3) = 0;
        clear_text(p, PLR_CODE);
        P8(p, PLR_CODE + 3) = 0;
        gdl_guest_frame_release();
        return -1;
    }
    if (P8(p, PLR_ENTRY_DONE) == 0) {
        uint32_t f, t;

        r = PassportNameEntryInput(slot);
        if (r > 0) {
            PassportIndexLoad(slot, P8(p, PLR_INITIALS));
            P16(p, PLR_RESULT) = (int16_t)r;
            r = 0;
            P8(p, PLR_ENTRY_DONE) = 1;
        }
        f = fields();
        t = PU16(p, PLR_NAME_TIME) - f;
        P16(p, PLR_NAME_TIME) = (int16_t)t;
        if ((int16_t)t >= 0) {
            t = PU16(p, PLR_NAME_TIMER) - f;
            P16(p, PLR_NAME_TIMER) = (int16_t)t;
            if ((int16_t)t >= 0) {
                gdl_guest_frame_release();
                return r;
            }
        }
        if (P16(p, PLR_NAME_LEN) == 0) {
            clear_text(p, PLR_INITIALS);
            P8(p, PLR_INITIALS + 3) = 0;
            clear_text(p, PLR_CODE);
            r = -1;
            P8(p, PLR_CODE + 3) = 0;
        } else {
            PassportIndexLoad(slot, P8(p, PLR_INITIALS));
            P16(p, PLR_RESULT) = 1;
            r = 0;
            P8(p, PLR_ENTRY_DONE) = 1;
        }
    } else {
        uint32_t t = PU16(p, PLR_MSG_TIMER) - fields();

        P16(p, PLR_MSG_TIMER) = (int16_t)t;
        if ((int16_t)t < 0) {
            r = P16(p, PLR_RESULT);
            P16(p, PLR_MSG_TIMER) = 0;
        } else if (t & 8u) {
            uint32_t x = letter_x(slot) - 0x1Eu;
            int i;

            for (i = 0; i < 3; i++) {
                GVAR(int32_t, frame + 0x18) = P8(p, PLR_INITIALS + i);
                print_letter(frame, x, player_colour(slot), STR_PP_PCT_C);
                x += 0x14u;
            }
        }
    }
    gdl_guest_frame_release();
    return r;
}

/* 0x80065B98  Start the code entry: state 3, the entry timers, cursor on '@',
 * no code; the start sound when the player is alone. */
void PassportCodeEntryStart(int32_t slot)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr p = player_at(slot);
    uint32_t none;

    gdl_guest_frame(0x18);
    P32(p, PLR_STATE) = 3;
    P16(p, PLR_CODE_TIME) = 3600;
    P16(p, PLR_CODE_TIMER) = 900;
    P16(p, PLR_CODE_CHAR) = '@';
    P16(p, PLR_CODE_RPT) = 30;
    P8(p, PLR_ENTRY_DONE) = 0;
    P16(p, PLR_CODE_LEN) = 0;
    none = GVAR(uint32_t, STR_PP_NONE);
    P16(p, PLR_CODE_FLAG) = 0;
    GVAR(uint32_t, p + PLR_CODE) = none;
    P8(p, PLR_CODE + 3) = 0;
    P8(p, PLR_CODE) = 0;
    if (PlayersInGameCount() == 1)
        sound(FN_PP_SOUND_CODE, slot, 0);
    gdl_guest_frame_release();
}

/* 0x80065C40  One frame of the code entry (digits '0'..'9' and '<'); as
 * PassportNameEntryInput.  '@' as the first character: no code ("___"), the
 * record's passport data cleared, the failure sound when the player is
 * alone; returns -1. */
int32_t PassportCodeEntryInput(int32_t slot)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x50);
    gaddr p = player_at(slot);
    uint32_t sw = GVAR(uint16_t, G_PLAYER_REPEAT + (uint32_t)slot * 4u);
    int none = 0;
    int32_t r;

    if ((sw & SW_TAKE) == 0) {
        if (sw & SW_UP) {
            int16_t c = P16(p, PLR_CODE_CHAR);

            if (c == '9')
                P16(p, PLR_CODE_CHAR) = P16(p, PLR_CODE_LEN) != 0 ? '<' : '0';
            else if (c > '9' && (c == '<' || c == '@'))
                P16(p, PLR_CODE_CHAR) = '0';
            else
                P16(p, PLR_CODE_CHAR) = (int16_t)(PU16(p, PLR_CODE_CHAR) + 1u);
        }
        if (sw & SW_DOWN) {
            int16_t c = P16(p, PLR_CODE_CHAR);

            if (c == '0')
                P16(p, PLR_CODE_CHAR) = P16(p, PLR_CODE_LEN) != 0 ? '<' : '9';
            else if (c > '0' && (c == '<' || c == '@'))
                P16(p, PLR_CODE_CHAR) = '9';
            else
                P16(p, PLR_CODE_CHAR) = (int16_t)(PU16(p, PLR_CODE_CHAR) - 1u);
        }
    }
    if (sw & SW_SOUND)
        sound(FN_PP_SOUND_KEY, slot, 0);
    if (repeat_due(p, PLR_CODE_RPT, sw)) {
        P16(p, PLR_CODE_RPT) = 5;
        take_letter(slot, p, PLR_CODE, PLR_CODE_LEN, PLR_CODE_CHAR, PLR_CODE_TIME, PLR_CODE_TIMER);
        if (P16(p, PLR_CODE_CHAR) == '@' && P16(p, PLR_CODE_LEN) == 1) {
            clear_text(p, PLR_CODE);
            P8(p, PLR_CODE + 3) = 0;
            none = 1;
            PassportPlayerClear(p);
            if (PlayersInGameCount() == 1)
                sound(FN_PP_SOUND_FAIL, slot, 0);
        }
    }
    draw_letters(frame, slot, p, PLR_CODE, PLR_CODE_LEN, PLR_CODE_CHAR);
    r = none ? -1 : (2 < P16(p, PLR_CODE_LEN));
    gdl_guest_frame_release();
    return r;
}

/* 0x80066048  Code entry of a player, per frame.  When the code is complete
 * the passport is looked up (PassportEntryFind): found and its block intact
 * (status 0) the block is loaded; a bad checksum (1) or none (2) makes a new
 * passport; in use by another player (4) or timed out (3) leaves no
 * passport.  The class of the record is then fetched and the status message
 * blinks for 120 fields; afterwards the result is returned (the entry's
 * result, -1 for no passport). */
int32_t PassportCodeEntryUpdate(int32_t slot)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x28);
    gaddr p = player_at(slot);
    int32_t r = 0, e;

    if (P8(p, PLR_ENTRY_DONE) != 0) {
        uint32_t t = PU16(p, PLR_MSG_TIMER) - fields();
        uint32_t x = letter_x(slot);
        int32_t spacing, status;

        P16(p, PLR_MSG_TIMER) = (int16_t)t;
        if ((int16_t)t < 0) {
            r = P16(p, PLR_RESULT);
            P16(p, PLR_MSG_TIMER) = 0;
        }
        spacing = GVAR(int32_t, G_LOWRES) != 0 ? 2 : 0;
        status = P16(p, PLR_PP_STATUS);
        if (PU16(p, PLR_MSG_TIMER) & 8u) {
            int32_t msg = GVAR(int32_t, G_PP_STATUS_MSG + (uint32_t)status * 4u);

            GVAR(uint32_t, frame + 0x10) = WHITE;
            GVAR(int32_t, frame + 0x14) = msg;
            DrawStringTextMulti(-(int32_t)x, 0x1160, spacing, 1, WHITE, msg);
        }
        gdl_guest_frame_release();
        return r;
    }
    r = PassportCodeEntryInput(slot);
    {
        uint32_t f = fields(), t = PU16(p, PLR_CODE_TIME) - f;

        P16(p, PLR_CODE_TIME) = (int16_t)t;
        if ((int16_t)t < 0 || (t = PU16(p, PLR_CODE_TIMER) - f, P16(p, PLR_CODE_TIMER) = (int16_t)t, (int16_t)t < 0)) {
            clear_text(p, PLR_CODE);
            P16(p, PLR_RESULT) = -1;
            r = 0;
            P16(p, PLR_PP_STATUS) = 3;
            P8(p, PLR_ENTRY_DONE) = 1;
            P8(p, PLR_CODE + 3) = 0;
            P16(p, PLR_MSG_TIMER) = 120;
            if (PlayersInGameCount() == 1)
                sound(FN_PP_SOUND_FAIL, slot, 0);
        }
    }
    if (r <= 0) {
        gdl_guest_frame_release();
        return r;
    }
    e = PassportEntryFind(slot);
    PP_ENTRY(slot) = e;
    if (e < 0) {
        if (e == -1) {
            P16(p, PLR_PP_STATUS) = 2;
            PassportEntryNew(p, 1);
            if (PlayersInGameCount() == 1)
                sound(FN_PP_SOUND_OK, slot, 0);
        } else {
            P16(p, PLR_PP_STATUS) = 4;
            clear_text(p, PLR_CODE);
            r = -1;
            P8(p, PLR_CODE + 3) = 0;
        }
    } else {
        P16(p, PLR_CODE_FLAG) = (e & 0x10000) ? 1 : 0;
        e = GVAR(uint16_t, G_PP_ENTRY + (uint32_t)slot * 4u);
        PP_ENTRY(slot) = e;
        PassportBlockLoad(slot, e);
        if (PassportBlockCheck(slot) != 0) {
            P16(p, PLR_CODE_FLAG) = 0;
            PassportEntryCreate(p, 1);
            P16(p, PLR_PP_STATUS) = 1;
        } else {
            P16(p, PLR_PP_STATUS) = 0;
            if (PlayersInGameCount() == 1)
                sound(FN_PP_SOUND_OK, slot, 0);
        }
    }
    PassportClassFetch(p, 1);
    P16(p, PLR_RESULT) = (int16_t)r;
    P8(p, PLR_ENTRY_DONE) = 1;
    P16(p, PLR_MSG_TIMER) = 120;
    gdl_guest_frame_release();
    return 0;
}
