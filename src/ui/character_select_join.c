/* Module "character_select", character choice of joining players
 * (0x80082FE4 .. 0x80083374, 0x80084078 .. 0x80084478).  See
 * character_select.h. */
#include "gdl_fp.h"
#include "character_select.h"
#include "ui/text.h"
#include "game/player.h"
#include "game/missiles.h"       /* HelpMessageShow, MissilesNop4 */
#include "game/frame_misc.h"     /* StatPlayerBegin, StatAuditCount11 */
#include "game/game_main.h"      /* HealthPerCreditGet */
#include "libc/gdl_libc.h"       /* gdl_strlen */

/* game/effects_tables.h declares PlayerDataLoad but cannot be included together with game/player.h (both define
 * PlayerDamage, one as a function, one as a type): the prototype is repeated here until that is resolved. */
void PlayerDataLoad(int32_t player, int32_t character, int32_t bind); /* 0x80038DD8 */

#define I32(a) GVAR(int32_t, a)
#define U32(a) GVAR(uint32_t, a)
#define F32(a) GVAR(float, a)
#define PLAYER_AT(i) ((gaddr)(G_PLAYERS + (uint32_t)(i) * PLAYER_STRIDE))
#define REC(r) GPTR(Player, r)
#define RI(r, off) GVAR(int32_t, (r) + (off))

static gaddr text_printf(gaddr frame, int32_t x, int32_t y, uint32_t font, uint32_t colour, gaddr fmt)
{
    U32(frame + 0x10) = fmt;
    return TextPrintf(x, y, font, colour, fmt);
}

/* one statistic of the panel: the value right-aligned at x0 + 0x68 */
static void stat_line(gaddr frame, gaddr text, int32_t x0, int32_t y, uint32_t colour, float value)
{
    int32_t width;

    gdl_call_i4(FN_CS_SPRINTF, text, STR_CS_D, (uint32_t)(int32_t)value, 0);
    width = TextStringWidth(text, 5, 1.0f);
    text_printf(frame, x0 - (width - 0x68), y, 5, colour, text);
}

/* 0x80082FE4  Panel text of `player` on the select screen: the level (raised
 * to 1 when not positive) under the player number, and the four statistics
 * (in the order +0xD4, +0xE0, +0xD8, +0xDC) of the record when it keeps its
 * own (the choice in +0x7B4 >> 4 is the character, or the passport check
 * passport_80065048 says so), else the character data maxima (+0x24, +0x2C,
 * +0x34, +0x3C), then the character name (message 4, line = character).  A
 * passport player's level and statistics are loaded first, and the character
 * data (PlayerDataLoad). */
void CsPlayerStatsShow(int32_t player)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x70);
    gaddr text = frame + 0x18;
    gaddr rec = PLAYER_AT(player);
    int32_t character = REC(rec)->character, x0, choice, x, y;
    uint32_t colour = 0xFFFFFF;
    float s0, s1, s2, s3; /* +0xD4, +0xD8, +0xDC, +0xE0 */

    if (I32(CS_LOWRES) == 0)
        colour = U32(CS_HUD_TEXT_COLOURS + (uint32_t)player * 4u);
    x0 = I32(CS_PANEL_X + (uint32_t)player * 4u);
    choice = RI(rec, CS_REC_CHOICE) >> 4;
    if (gdl_call_i4(FN_CS_PASSPORT_KEEP, rec, 0, 0, 0) != 0)
        gdl_call_i4(FN_CS_PASSPORT_LOAD, rec, 1, 0, 0);
    PlayerDataLoad(player, REC(rec)->character, 0);
    if (REC(rec)->level <= 0)
        REC(rec)->level = 1;
    x = GVAR(uint16_t, CS_HUD_NUMBER_X + (uint32_t)player * 2u);
    if (I32(CS_LOWRES) != 0)
        x = -(x + 0x20);
    else
        x = -x;
    y = I32(CS_LOWRES) != 0 ? 0x143 : 0x14A;
    I32(frame + 0x14) = REC(rec)->level;
    text_printf(frame, x, y, 1, 0xFFFFFF, STR_CS_D);
    if ((RI(rec, CS_REC_CHOICE) != 0 && choice == character) || gdl_call_i4(FN_CS_PASSPORT_KEEP, rec, 0, 0, 0) != 0) {
        s0 = REC(rec)->stats[0];
        s1 = REC(rec)->stats[1];
        s2 = REC(rec)->stats[2];
        s3 = REC(rec)->stats[3];
    } else {
        gaddr data = U32(CS_PLAYER_DATA + (uint32_t)player * 4u);
        s0 = F32(data + 0x24);
        s1 = F32(data + 0x34);
        s2 = F32(data + 0x3C);
        s3 = F32(data + 0x2C);
    }
    stat_line(frame, text, x0, 0x140 + (I32(CS_LOWRES) != 0 ? 0x18 : 0x1B), colour, s0);
    stat_line(frame, text, x0, 0x140 + (I32(CS_LOWRES) != 0 ? 0x21 : 0x22), colour, s3);
    stat_line(frame, text, x0, 0x140 + (I32(CS_LOWRES) != 0 ? 0x2A : 0x29), colour, s1);
    stat_line(frame, text, x0, 0x140 + (I32(CS_LOWRES) != 0 ? 0x33 : 0x30), colour, s2);
    x = -(x0 + 0x4A);
    y = I32(CS_LOWRES) != 0 ? 0x140 + 0xE : 0x140 + 0x11;
    I32(frame + 0x10) = 4;
    I32(frame + 0x14) = REC(rec)->character;
    DrawStringText(x, y, 9, 0xFFFFFF, 4, REC(rec)->character);
    gdl_guest_frame_release();
}

/* the character number shown for a choice: +8 (the second model) with switch
 * 0x800 held when the passport has reached level 10 of the choice or in game
 * mode 3, as long as that stays below 16 */
static int32_t passport_level(gaddr rec, int32_t choice)
{
    return (int16_t)gdl_call_i4(FN_CS_PASSPORT_LEVEL, rec, (uint32_t)choice, 0, 0);
}

/* 0x80084078  Character choice of every joining player (state 4): switches
 * 0x08 / 0x02 move the choice by 4 (up / down a row of 4, wrapping), 0x20 /
 * 0x80 by one, within 0..7; the character data, the record choice (+0x04),
 * the character (+0x08), the passport statistics (passport_80064170) and the
 * panels are updated when they change, the first change of a passport player
 * may show help message 0x2E; on the select screen (state 0x400A) the class
 * text (text list 3) is drawn, blinking.  Then the panel text, and the player
 * starts (PlayerJoinStart) when `start` is set, outside the select screen with
 * no hold (+0x958, +0x95C), or with switch 0x600.  A player in state 5 whose
 * +0x93C is 0 gets the panel text.  Returns 1 when nobody was choosing; then
 * a running select count-down stops (with G_D06C clamped to 0). */
int32_t CsJoinersUpdate(int32_t start)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    int32_t nobody = 1;
    gaddr frame = gdl_guest_frame(0x48);

    for (int32_t i = 0; i < 4; i++) {
        gaddr rec = PLAYER_AT(i);
        int32_t state = REC(rec)->state;

        if (state == 4) {
            uint32_t raw = U32(CS_SWITCHES_LATCHED + (uint32_t)i * 4u);
            int32_t choice = RI(rec, 4), character, hold = 0;

            nobody = 0;
            switch (raw & 0xAA) {
            case 0x08:
                choice -= 4;
                if (choice < 0)
                    choice += 8;
                break;
            case 0x02:
                choice += 4;
                if (!(choice < 8))
                    choice -= 8;
                break;
            case 0x20:
                choice -= 1;
                break;
            case 0x80:
                choice += 1;
                break;
            default:
                break;
            }
            if (!(choice < 8))
                choice = 0;
            if (!(-1 < choice))
                choice = 7;
            character = choice;
            if (U32(CS_SWITCHES_HELD + (uint32_t)i * 4u) & 0x800) {
                if (!(passport_level(rec, choice) < 10) || I32(CS_GAME_MODE) == 3) {
                    character = choice + 8;
                    if (!(character < 16))
                        character = choice;
                }
            }
            if (choice == RI(rec, 4) && character == RI(rec, 8) && RI(rec, 0x960) != 0) {
                if (I32(CS_GAME_STATE) == 0x400A)
                    goto draw_class;
            } else {
                PlayerDataLoad(i, character, 0);
                if (choice != RI(rec, 4)) {
                    uint32_t flags = U32(rec + CS_REC_CHOICE);
                    if (flags != 0 && (flags & 2) == 0) {
                        if (gdl_call_i4(FN_CS_PASSPORT_KEEP, rec, 0, 0, 0) == 0)
                            HelpMessageShow(0x2E, i, 0);
                        U32(rec + CS_REC_CHOICE) |= 2;
                    }
                }
                RI(rec, 4) = choice;
                if ((U32(CS_SWITCHES_HELD + (uint32_t)i * 4u) & 0x800) && (uint32_t)(choice + 8) < 16u
                    && (!(passport_level(rec, choice) < 10) || I32(CS_GAME_MODE) == 3))
                    RI(rec, 8) = RI(rec, 4) + 8;
                else
                    RI(rec, 8) = RI(rec, 4);
                gdl_call_i4(FN_CS_PASSPORT_LOAD, rec, 1, 0, 0);
                if (U32(CS_PLAYER_FLAGS_D454) & 1) {
                    if (I32(CS_GAME_STATE) == 0x400A)
                        goto draw_class;
                    if (I32(CS_GAME_STATE) == 0x400C)
                        goto after_panel;
                }
                PlayerPanelSetup(i);
            after_panel:
                if (I32(CS_GAME_STATE) == 0x400A) {
                    uint32_t colour;
                    int32_t msg;
                draw_class:
                    colour = 0xFFFFFF;
                    if (U32(CS_FRAME_COUNT) & 2)
                        colour = 0;
                    msg = TextListGet(3, choice);
                    I32(frame + 0x10) = (int32_t)colour;
                    I32(frame + 0x14) = msg;
                    DrawStringTextMulti(-(I32(CS_PANEL_X + (uint32_t)i * 4u) + 0x38), 0xEA, 2, 1, colour, msg);
                }
            }
            CsPlayerStatsShow(i);
            if (I32(CS_GAME_STATE) != 0x400A && I32(CS_GAME_STATE) != 0x4013 && RI(rec, 0x958) == 0 && RI(rec, 0x95C) == 0)
                hold = 1;
            if (start != 0 || hold != 0 || (U32(CS_SWITCHES_LATCHED + (uint32_t)i * 4u) & 0x600) != 0)
                PlayerJoinStart(i);
        } else if (state == 5 && RI(rec, 0x93C) == 0) {
            CsPlayerStatsShow(i);
        }
    }
    if (nobody != 0 && I32(CS_SELECT_ARMED) != 0 && I32(CS_SELECT_MINUTES) + I32(CS_SELECT_SECONDS) != 0) {
        int32_t fade = I32(CS_SELECT_FADE);
        I32(CS_SELECT_SECONDS) = 0;
        I32(CS_SELECT_MINUTES) = 0;
        if (fade > 0)
            I32(CS_SELECT_FADE) = 0;
        MissilesNop4(4);
    }
    gdl_guest_frame_release();
    return nobody;
}

/* 0x80087AF4  Players who bought in: for each player (only the first when
 * G_GAME_FLAGS bit 2; none with bit 3) who is not shown "please wait", not in
 * the game and has a health purchase waiting (HealthBuyTake), the credit is
 * taken (ioasic_800d22a0 with the player's bit, ioasic_800d1e90); without a
 * credit the "no credit" sound plays.  With one the player joins the game:
 * in-game bit, switch 0x100 and the latch cleared, a fresh passport record
 * (passport_8006542c), the health of a credit (also +0x1C8 and +0x8B4),
 * level 1 with no experience, one credit (+0x76C), the choice of the select
 * screen (CsChoiceState) as class and character, the select count-down 15:59
 * of its own (+0x958, +0x95C), continues counted, statistics, the purchase
 * sound, the rune-stone panel and the HUD panels.  Returns 1 when a player
 * joined. */
int32_t PlayerBuyIn(void)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    uint32_t flags = U32(CS_GAME_FLAGS);
    int32_t joined = 0, players;

    gdl_guest_frame(0x40);
    if (flags & 8) {
        gdl_guest_frame_release();
        return 0;
    }
    players = 4;
    if (flags & 4)
        players = 1;
    for (int32_t i = 0; i < players; i++) {
        gaddr rec = PLAYER_AT(i);
        uint32_t bit;
        float health;
        int32_t choice;

        if ((I32(CS_PLAYERS_WAITING) >> i) & 1)
            continue;
        bit = 1u << i;
        if (U32(CS_PLAYERS_IN_GAME) & bit)
            continue;
        if (HealthBuyTake(i) == 0)
            continue;
        gdl_call_i4(FN_CS_IOASIC_COIN_BIT, bit, 0, 0, 0);
        if (gdl_call_i4(FN_CS_IOASIC_CREDIT, 0, 0, 0, 0) == 0) {
            gdl_call_i4(FN_CS_NO_CREDIT_SOUND, 0, 0, 0, 0);
            continue;
        }
        U32(CS_PLAYERS_IN_GAME) |= bit;
        U32(CS_SWITCHES_LATCHED + (uint32_t)i * 4u) &= ~0x100u;
        U32(CS_LATCH_100 + (uint32_t)i * 4u) = 0;
        REC(rec)->index = i;
        gdl_call_i4(FN_CS_PASSPORT_NEW, (uint32_t)i, 0, 0, 0);
        joined = 1;
        health = HealthPerCreditGet();
        REC(rec)->health = health;
        GVAR(float, rec + 0x1C8) = health;
        GVAR(float, rec + 0x8B4) = health;
        GVAR(float, rec + 0x8BC) = 0.0f;
        GVAR(float, rec + 0x8B8) = 0.0f;
        RI(rec, 0x89C) = 0;
        RI(rec, 0x76C) = 1;
        RI(rec, 0x8A0) = 0;
        RI(rec, CS_REC_CHOICE) = 0;
        REC(rec)->level = 1;
        REC(rec)->xp = 0;
        I32(CS_CONTINUES)++;
        I32(CS_CONTINUES_B)++;
        choice = CsChoiceState(i);
        RI(rec, 4) = choice;
        RI(rec, 8) = choice;
        RI(rec, 0x958) = 0xF;
        RI(rec, 0x95C) = 0x3B;
        RI(rec, 0x960) = 0;
        RI(rec, 0x774) = 0;
        RI(rec, 0x778) = 0;
        GVAR(float, rec + 0x760) = 0.0f;
        GVAR(float, rec + 0x75C) = 0.0f;
        StatPlayerBegin(i);
        StatAuditCount11();
        gdl_call_i4(FN_CS_BOUGHT_SOUND, (uint32_t)i, 0, 0, 0);
        gdl_call_i4(FN_CS_RUNE_PANEL, (uint32_t)i, (uint32_t)PlayerStateCode(REC(rec)->index), 0, 0);
        PlayerPanelSetup(i);
        I32(CS_HEALTH_LOW_FIELDS) = 0;
    }
    gdl_guest_frame_release();
    return joined;
}

static gaddr draw_string(gaddr frame, int32_t x, int32_t y, int32_t font, uint32_t colour, int32_t msg, int32_t line)
{
    I32(frame + 0x10) = msg;
    I32(frame + 0x14) = line;
    return DrawStringText(x, y, font, colour, msg, line);
}
/* the queued text of a DrawStringText record (+0x0C) cut after `count` characters */
static void cut_text(gaddr queued, int32_t count) { GVAR(uint8_t, U32(queued + 0x0C) + (uint32_t)count) = 0; }
static int32_t text_length(gaddr queued) { return (int32_t)gdl_strlen(GPTR(const char, U32(queued + 0x0C))); }

/* 0x800838F0  Per frame on the select screen.  Without the select screen
 * (G_PLAYER_FLAGS_D454 bit 0) the fade is set to -60.  While a player chooses
 * (state 4 or 5) the count-down runs (not while paused): minutes and seconds
 * (CS_SELECT_MINUTES / SECONDS, 60 fields a second; at the end all three
 * counters are 0) and the fade; the minutes are printed, and on the select
 * screen message 0x9E is typed out as the fade runs, with a sound the first
 * time.  Otherwise (not paused) the fade runs when `tick` is set and the
 * count-down armed, and the text of players in state 2 (message 0x9C, its
 * second line too when it has one; 14 or 18 characters later) or in state 3
 * (message 0x9D) is typed out, a character per 4 fields, until it is done. */
void CsCountdownUpdate(int32_t tick)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    int32_t nobody = 1, any2 = 0, any3 = 0;
    gaddr frame = gdl_guest_frame(0x30);
    gaddr q;
    int32_t shown, len;

    if (U32(CS_PLAYER_FLAGS_D454) & 1) {
        I32(CS_SELECT_FADE) = -0x3C;
        gdl_guest_frame_release();
        return;
    }
    for (int32_t i = 3; i >= 0; i--) {
        int32_t state = REC(PLAYER_AT(3 - i))->state;
        if (!(1u < (uint32_t)(state - 4)))
            nobody = 0;
        if (state == 2)
            any2 = 1;
        if (state == 3)
            any3 = 1;
    }
    if (nobody == 0) {
        I32(CS_SELECT_ARMED) = 1;
        if ((I32(CS_PAUSED) | I32(CS_PAUSE_B) | I32(CS_COMBO_BLOCK)) == 0) {
            int32_t seconds = I32(CS_SELECT_SECONDS), minutes = I32(CS_SELECT_MINUTES);
            int32_t fields = I32(CS_FIELDS_THIS_FRAME);

            I32(CS_SELECT_FADE) = I32(CS_SELECT_FADE) - fields;
            if (minutes + seconds == 0)
                goto done;
            seconds = seconds - fields;
            I32(CS_SELECT_SECONDS) = seconds;
            if (!(0 < seconds)) {
                I32(CS_SELECT_SECONDS) = seconds + 0x3C;
                I32(CS_SELECT_MINUTES) = minutes - 1;
                if (!(-1 < minutes - 1)) {
                    I32(CS_SELECT_MINUTES) = 0;
                    I32(CS_SELECT_SECONDS) = 0;
                    I32(CS_SELECT_FADE) = 0;
                    MissilesNop4(4);
                }
            }
        }
        if (I32(CS_SELECT_MINUTES) + I32(CS_SELECT_SECONDS) == 0)
            goto done;
        U32(frame + 0x10) = STR_CS_D;
        I32(frame + 0x14) = I32(CS_SELECT_MINUTES);
        TextPrintf(-0x100, 0xFC, 6, 0xFF0000, STR_CS_D);
        if (!(0 < I32(CS_SELECT_FADE)))
            goto done;
        if (I32(CS_GAME_STATE) != 0x400A)
            goto done;
        shown = ((0x78 - I32(CS_SELECT_FADE)) >> 2) + 1;
        q = draw_string(frame, -0x100, 0x92, 6, 0xFFFFFF, 0x9E, 0);
        len = text_length(q);
        if (len < shown)
            shown = len;
        cut_text(q, shown);
        if (I32(CS_SELECT_SOUNDED) == 0) {
            gdl_call_i4(FN_CS_SELECT_SOUND, 0, 0, 0, 0);
            I32(CS_SELECT_SOUNDED) = 1;
        }
        goto done;
    }
    if ((I32(CS_PAUSED) | I32(CS_PAUSE_B) | I32(CS_COMBO_BLOCK)) != 0)
        goto done;
    if (tick != 0 && I32(CS_SELECT_ARMED) != 0)
        I32(CS_SELECT_FADE) = I32(CS_SELECT_FADE) - I32(CS_FIELDS_THIS_FRAME);
    if (any2 != 0 && I32(CS_TYPE2_DONE) == 0) {
        int32_t t, delay;

        t = I32(CS_TYPE2_FIELDS) + I32(CS_FIELDS_THIS_FRAME);
        I32(CS_TYPE2_FIELDS) = t;
        t >>= 2;
        delay = t - 0xE;
        if (I32(CS_TEXT_LANGUAGE) == 2)
            delay = t - 0x12;
        if (!(-1 < delay))
            delay = 0;
        shown = t + 1;
        q = draw_string(frame, -0x100, 0x80, 6, 0xFFFFFF, 0x9C, 0);
        len = text_length(q);
        if (!(len < shown))
            goto cut;
        shown = delay + 1;
        cut_text(q, len);
        if (TextMessageLines(0x9C) < 2) {
            if (!(delay < 0x10))
                I32(CS_TYPE2_DONE) = 1;
            goto done;
        }
        q = draw_string(frame, -0x100, 0xA4, 6, 0xFFFFFF, 0x9C, 1);
        len = text_length(q);
        if (!(len < shown))
            goto cut;
        if (len + 0xF < shown)
            I32(CS_TYPE2_DONE) = 1;
        shown = len;
        goto cut;
    }
    if (any3 == 0 || I32(CS_TYPE3_DONE) != 0)
        goto done;
    {
        int32_t t = I32(CS_TYPE3_FIELDS) + I32(CS_FIELDS_THIS_FRAME);

        shown = (t >> 2) + 1;
        I32(CS_TYPE3_FIELDS) = t;
        q = draw_string(frame, -0x100, 0x92, 6, 0xFFFFFF, 0x9D, 0);
    }
    len = text_length(q);
    if (!(len < shown))
        goto cut;
    if (len + 0xF < shown)
        I32(CS_TYPE3_DONE) = 1;
    shown = len;
cut:
    cut_text(q, shown);
done:
    gdl_guest_frame_release();
}
