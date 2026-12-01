/* Module "stats_screens" (0x80016D04 .. 0x80019078): the final statistics
 * tally, the continue count-down, the game-over screen, the credits display,
 * the join prompts, buying health with a credit and the credit word helpers.
 * See stats_screens.h. */
#include "gdl_fp.h"
#include "ui/character_select.h" /* character_select module called as C (harness owner round 5) */
#include "stats_screens.h"
#include "gdl_structs.h"
#include "engine/mb_tree.h"
#include "ui/text.h"
#include "game/level_logic.h" /* HudUpdatePlayers */
#include "game/frame_misc.h"  /* StatGameEnd */
#include "game/player.h"      /* PlayerIsJoining, PlayerStateCode, PlayerModelsLoad */

#define PLAYER(i) (G_PLAYERS + (uint32_t)(i) * SS_PLAYER_STRIDE)
#define I32(a) GVAR(int32_t, a)
#define U32(a) GVAR(uint32_t, a)
#define I16(a) GVAR(int16_t, a)
#define F32(a) GVAR(float, a)
#define BLIT(a) GPTR(MBBlit, a)
#define TALLY(table, n) ((table) + (uint32_t)(n) * 4u) /* int32 per player */

static float from_bits(uint32_t u) { return gdl_bits_float(u); }

#define PLR_MODEL_NAME 0x0D0u /* gaddr [C]: model name passed to PlayerModelsLoad (0 = the default) */
#define WHITE 0xFFFFFFu
#define YELLOW 0xFFFF00u

/* ---- bridged guest calls ---- */

static uint32_t call0(gaddr fn) { return gdl_call_i4(fn, 0, 0, 0, 0); }
static uint32_t call1(gaddr fn, uint32_t a0) { return gdl_call_i4(fn, a0, 0, 0, 0); }
static float call_f(gaddr fn, uint32_t a0)
{
    gdl_guest_regs r = { { a0, 0, 0, 0 } };
    gdl_guest_call(fn, &r);
    return gdl_bits_float(r.f0);
}

/* the printf arguments of the variadic text routines are read from the
 * caller's frame: words at frame + 0x14 (TextPrintf) or frame + 0x18 (the
 * others), as the original stores them */
static void frame_args(gaddr frame, uint32_t at, int n, const uint32_t *w)
{
    for (int k = 0; k < n; k++)
        U32(frame + at + 4u * (uint32_t)k) = w[k];
}

/* ==== final statistics tally ==== */

/* 0x80016D04  Start the final statistics screen (game state 0x4016) after
 * the last boss: the static screen, the "bosstats" animation tree and the
 * camera, one TALBOARD blit per player (at depth 1000), each player's tally
 * stage reset, his model loaded (in play or state 7) and his rune stone
 * shown, then the tally music. */
void StatsLoadBoards(void)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x58);
    gaddr name = frame + 0x10; /* char[]: the TALBOARD name */
    int32_t i;

    I32(G_GAME_STATE) = 0x4016;
    I32(G_PAUSED) = 0;
    gdl_call_i4(FN_SHOW_STATIC_SCREEN, (uint32_t)-1, 1, (uint32_t)-1, 0);
    gdl_call_i4(FN_ATREE_FILE_LOAD, STR_BOSSTATS, 0, 1, (uint32_t)-1);
    call1(FN_CAMERA_INIT_ALL, 1);
    for (i = 0; i < 4; i++) {
        gaddr pos = G_TALLY_BOARD_POS + (uint32_t)i * 8u;
        gaddr board;

        gdl_call_i4(FN_SPRINTF_SS, name, STR_TALBOARD, (uint32_t)i, 0);
        board = MBAddBlitByName(name, (int16_t)I32(pos), I32(pos + 4));
        U32(TALLY(G_TALLY_BOARDS, i)) = board;
        BLIT(board)->z = from_bits(0x447A0000u); /* 1000 */
    }
    for (i = 0; i < 4; i++) {
        gaddr p = PLAYER(i);
        int32_t state = I32(p + PLR_STATE);
        uint32_t code;

        I32(p + PLR_TALLY_STAGE) = 0;
        if (state == 1 || state == 7) {
            PlayerModelsLoad(i, p, -1, U32(p + PLR_MODEL_NAME));
            code = 1;
        } else if (state == 5) {
            code = 2;
        } else {
            code = (uint32_t)PlayerStateCode(I32(p + PLR_NUMBER));
        }
        gdl_call_i4(FN_RUNESTONE_BK, (uint32_t)i, code, 0, 0);
    }
    call0(FN_SOUND_SHOP);
    gdl_guest_frame_release();
}

/* One step of a tally line: add the player's rate (six times as much while
 * a button 0xE00 is held) to his counter; 1 when the counter reached the
 * target (it is then set to the target exactly), 0 while counting or when the
 * game is paused.  The player number is read again after the addition, as the
 * original does. */
static int32_t tally_step(gaddr player, gaddr table, uint32_t target_a, uint32_t target_b)
{
    int32_t n = I32(player + PLR_NUMBER);
    int32_t step = I32(TALLY(G_TALLY_RATE, n));
    int32_t target;

    if (I32(G_PAUSED) != 0)
        return 0;
    if ((U32(G_PLAYER_SWITCHES + (uint32_t)n * 4u) & 0xE00u) != 0)
        step *= 6;
    I32(TALLY(table, n)) += step;
    n = I32(player + PLR_NUMBER);
    target = I32(player + target_a);
    if (target_b != 0)
        target += I32(player + target_b);
    if (I32(TALLY(table, n)) < target)
        return 0;
    I32(TALLY(table, n)) = target;
    return 1;
}

/* 0x80016E84  Count the treasures line up (target +0x1D4). */
int32_t StatsCountTreasures(gaddr player) { return tally_step(player, G_TALLY_TREASURES, PLR_STAT_TREASURES, 0); }

/* 0x80016F20  Count the enemies line up (target +0x1CC). */
int32_t StatsCountEnemies(gaddr player) { return tally_step(player, G_TALLY_ENEMIES, PLR_STAT_ENEMIES, 0); }

/* 0x80016FBC  Count the generators line up (target +0x1D0). */
int32_t StatsCountGenerators(gaddr player) { return tally_step(player, G_TALLY_GENERATORS, PLR_STAT_GENERATORS, 0); }

/* 0x80017058  Count the credits line up (target +0x1BC plus the credits
 * bought, +0x76C). */
int32_t StatsCountCredits(gaddr player) { return tally_step(player, G_TALLY_CREDITS, PLR_STAT_CREDITS, PLR_CREDITS); }

/* 0x800170FC  Count the play time line up (target +0x1C0 plus +0x89C,
 * fields). */
int32_t StatsCountPlaytime(gaddr player) { return tally_step(player, G_TALLY_PLAYTIME, PLR_STAT_PLAYTIME, PLR_PLAYTIME_89C); }

/* 0x800171A0  Print the player's name on his board ("NO NAME" for "___"),
 * right-aligned at the name column, font 7, white, scale 0.6.  The name is
 * copied into a frame buffer that then serves as the format. */
void StatsDrawName(gaddr player)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x30);
    gaddr buf = frame + 0x18;
    int32_t n;

    gdl_call_i4(FN_SPRINTF_SS, buf, STR_PCT_S, player + PLR_NAME, 0);
    if (gdl_call_i4(FN_STRCMP_SS, buf, STR_NO_NAME_MARK, 0, 0) == 0) {
        U32(buf) = U32(STR_NO_NAME);
        U32(buf + 4) = U32(STR_NO_NAME + 4);
    }
    n = I32(player + PLR_NUMBER);
    TextPrintfScaled(-I32(TALLY(G_TALLY_NAME_X, n)), I32(TALLY(G_TALLY_Y, n)) + I32(G_TALLY_LINE_Y),
                     7, WHITE, from_bits(0x3F19999Au) /* 0.6 */, buf);
    gdl_guest_frame_release();
}

/* One line of a board: the label at the label column, the counted value
 * right-aligned at the value column (font 7, white, scale 0.5).  `line` is
 * the row of G_TALLY_LINE_Y; the player number is read once for the label
 * and again for the value and the right-aligned print. */
static void tally_line(gaddr player, gaddr label, gaddr table, int line)
{
    gaddr frame = gdl_guest_frame(0x40);
    gaddr buf = frame + 0x18;
    float scale = 0.5f;
    int32_t n = I32(player + PLR_NUMBER);
    int32_t width;

    TextPrintfScaled(I32(TALLY(G_TALLY_LABEL_X, n)) + 7, I32(TALLY(G_TALLY_Y, n)) + I32(G_TALLY_LINE_Y + 4u * (uint32_t)line),
                     7, WHITE, scale, label);
    gdl_call_i4(FN_SPRINTF_SS, buf, STR_SS_PCT_D, U32(TALLY(table, I32(player + PLR_NUMBER))), 0);
    width = TextStringWidth(buf, 7, scale);
    n = I32(player + PLR_NUMBER);
    TextPrintfScaled(I32(TALLY(G_TALLY_VALUE_X, n)) - width, I32(TALLY(G_TALLY_Y, n)) + I32(G_TALLY_LINE_Y + 4u * (uint32_t)line),
                     7, WHITE, scale, buf);
    gdl_guest_frame_release();
}

/* 0x80017260  Board line 1: ENEMIES. */
void StatsDrawEnemies(gaddr player) { GDL_SAVED_OWN(0x00070000u); tally_line(player, STR_ENEMIES, G_TALLY_ENEMIES, 1); }

/* 0x8001737C  Board line 2: GENERATORS. */
void StatsDrawGenerators(gaddr player) { GDL_SAVED_OWN(0x00070000u); tally_line(player, STR_GENERATORS, G_TALLY_GENERATORS, 2); }

/* 0x80017498  Board line 3: TREASURES. */
void StatsDrawTreasures(gaddr player) { GDL_SAVED_OWN(0x00070000u); tally_line(player, STR_TREASURES, G_TALLY_TREASURES, 3); }

/* 0x800175B4  Board line 4: CREDITS. */
void StatsDrawCredits(gaddr player) { GDL_SAVED_OWN(0x00070000u); tally_line(player, STR_CREDITS, G_TALLY_CREDITS, 4); }

/* 0x800176D0  Board line 5: PLAYTIME as hours:minutes:seconds of the
 * counted fields (60 per second). */
void StatsDrawPlaytime(gaddr player)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x50);
    gaddr buf = frame + 0x18;
    float scale = 0.5f;
    int32_t n = I32(player + PLR_NUMBER);
    int32_t seconds = I32(TALLY(G_TALLY_PLAYTIME, n)) / 60;
    int32_t minutes = seconds / 60;
    int32_t hours = minutes / 60;
    int32_t width;

    TextPrintfScaled(I32(TALLY(G_TALLY_LABEL_X, n)) + 7, I32(TALLY(G_TALLY_Y, n)) + I32(G_TALLY_LINE_Y + 20u),
                     7, WHITE, scale, STR_PLAYTIME);
    U32(frame + 0x10) = (uint32_t)(seconds - minutes * 60); /* fifth sprintf argument */
    gdl_call_i4(FN_SPRINTF_SS, buf, STR_HMS, (uint32_t)hours, (uint32_t)(minutes - hours * 60));
    width = TextStringWidth(buf, 7, scale);
    n = I32(player + PLR_NUMBER);
    TextPrintfScaled(I32(TALLY(G_TALLY_VALUE_X, n)) - width, I32(TALLY(G_TALLY_Y, n)) + I32(G_TALLY_LINE_Y + 20u),
                     7, WHITE, scale, buf);
    gdl_guest_frame_release();
}

/* The rate of the next line: target / 60, at least 1. */
static void tally_rate(int32_t i, int32_t target)
{
    int32_t rate = target / 60;

    I32(TALLY(G_TALLY_RATE, i)) = rate;
    if (rate <= 0)
        I32(TALLY(G_TALLY_RATE, i)) = 1;
}

/* 0x80017880  One frame of the final statistics screen (game state 0x4016):
 * "FINAL STATS", then for every player in state 1, 6 or 7 his name and his
 * board, whose lines are counted up one after the other (stage 0 clears the
 * counters, stages 1..5 count ENEMIES .. PLAYTIME, stage 6 holds the board
 * for 480 fields).  The tick sound runs while a line is still counting.
 * Returns 1 when every board is finished; the boards are then freed and the
 * tally loop stopped. */
int32_t StatsDrawFinal(void)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x48);
    int32_t done = 1;
    int32_t counting = 0;
    int32_t i;

    (void)frame; /* held so that the routines called from here run at the original's stack pointer */
    TextPrintfScaled(-0x100, 0, 7, WHITE, from_bits(0x3F400000u) /* 0.75 */, STR_FINAL_STATS);
    for (i = 0; i < 4; i++) {
        gaddr p = PLAYER(i);
        int32_t state = I32(p + PLR_STATE);

        if (state != 1 && state != 7 && state != 6)
            continue;
        StatsDrawName(p);
        switch (U32(p + PLR_TALLY_STAGE)) {
        case 0:
            I32(TALLY(G_TALLY_CREDITS, i)) = 0;
            I32(TALLY(G_TALLY_PLAYTIME, i)) = 0;
            I32(TALLY(G_TALLY_TREASURES, i)) = 0;
            I32(TALLY(G_TALLY_GENERATORS, i)) = 0;
            I32(TALLY(G_TALLY_ENEMIES, i)) = 0;
            I32(TALLY(G_TALLY_HOLD, i)) = 480;
            {
                int32_t target = I32(p + PLR_STAT_ENEMIES);
                I32(p + PLR_TALLY_STAGE) += 1;
                tally_rate(i, target);
            }
            /* fall through */
        case 1:
            done = 0;
            if (StatsCountEnemies(p)) {
                int32_t target = I32(p + PLR_STAT_GENERATORS);
                I32(p + PLR_TALLY_STAGE) += 1;
                tally_rate(i, target);
            } else {
                counting = 1;
            }
            StatsDrawEnemies(p);
            break;
        case 2:
            done = 0;
            StatsDrawEnemies(p);
            if (StatsCountGenerators(p)) {
                int32_t target = I32(p + PLR_STAT_TREASURES);
                I32(p + PLR_TALLY_STAGE) += 1;
                tally_rate(i, target);
            } else {
                counting = 1;
            }
            StatsDrawGenerators(p);
            break;
        case 3:
            done = 0;
            StatsDrawEnemies(p);
            StatsDrawGenerators(p);
            if (StatsCountTreasures(p)) {
                int32_t target = I32(p + PLR_STAT_CREDITS) + I32(p + PLR_CREDITS);
                I32(p + PLR_TALLY_STAGE) += 1;
                tally_rate(i, target);
            } else {
                counting = 1;
            }
            StatsDrawTreasures(p);
            break;
        case 4:
            done = 0;
            StatsDrawEnemies(p);
            StatsDrawGenerators(p);
            StatsDrawTreasures(p);
            if (StatsCountCredits(p)) {
                /* the play time counts at least 60 fields per frame */
                int32_t target = I32(p + PLR_STAT_PLAYTIME) + I32(p + PLR_PLAYTIME_89C);
                int32_t rate = target / 60;
                I32(p + PLR_TALLY_STAGE) += 1;
                I32(TALLY(G_TALLY_RATE, i)) = rate;
                if (rate < 60)
                    I32(TALLY(G_TALLY_RATE, i)) = 60;
            } else {
                counting = 1;
            }
            StatsDrawCredits(p);
            break;
        case 5:
            done = 0;
            StatsDrawEnemies(p);
            StatsDrawGenerators(p);
            StatsDrawTreasures(p);
            StatsDrawCredits(p);
            if (StatsCountPlaytime(p)) {
                /* original: the rate after the last line is computed from the credits statistic */
                int32_t target = I32(p + PLR_STAT_CREDITS);
                I32(p + PLR_TALLY_STAGE) += 1;
                tally_rate(i, target);
            } else {
                counting = 1;
            }
            StatsDrawPlaytime(p);
            break;
        case 6:
            StatsDrawEnemies(p);
            StatsDrawGenerators(p);
            StatsDrawTreasures(p);
            StatsDrawCredits(p);
            StatsDrawPlaytime(p);
            {
                int32_t left = I32(TALLY(G_TALLY_HOLD, i)) - I32(G_FIELDS_THIS_FRAME);
                done = 0;
                I32(TALLY(G_TALLY_HOLD, i)) = left;
                if (left <= 0)
                    I32(p + PLR_TALLY_STAGE) += 1;
            }
            break;
        default:
            StatsDrawEnemies(p);
            StatsDrawGenerators(p);
            StatsDrawTreasures(p);
            StatsDrawCredits(p);
            StatsDrawPlaytime(p);
            break;
        }
    }
    HudUpdatePlayers(-1);
    call1(FN_SOUND_TALLY_TICK, (uint32_t)counting);
    if (done != 0) {
        for (i = 0; i < 4; i++)
            MBFreeBlit(U32(TALLY(G_TALLY_BOARDS, i)));
        call0(FN_SOUND_STOP_LOOP);
    }
    gdl_guest_frame_release();
    return done;
}

/* ==== continue and game over ==== */

/* 0x80017D28  Start the continue count-down: 15 seconds, 59 fields. */
void ContinueTimerReset(void)
{
    I32(G_COUNTDOWN) = 15;
    I32(G_COUNTDOWN_FIELDS) = 59;
}

/* Line spacing of the multi-line messages: 4 for Japanese or the
 * low-resolution display, else 0. */
static int32_t message_spacing(void)
{
    if (I32(G_TEXT_LANGUAGE) == 1 || I32(G_LOWRES) != 0)
        return 4;
    return 0;
}

static float continue_text_scale(int32_t message)
{
    int32_t width = TextMessageWidth(message, -1, 1.0f);
    return width > 400 ? 448.0f / (float)width : 1.12f;
}

/* 0x80017D44  The continue text with the seconds left (not below 0):
 * "press start" when the game is on free play or a player has a credit,
 * otherwise the coins still missing for the best player (message 0xA9 when
 * two or more are missing, except in Japanese) or 0xA8. */
void ContinueDrawText(void)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x38);
    uint32_t best = (uint32_t)CreditsMax();
    int32_t spacing = message_spacing();
    int32_t seconds = I32(G_COUNTDOWN);
    int32_t msg;
    uint32_t args[2];
    int nargs;

    if (!(-1 < seconds))
        seconds = 0;
    call1(FN_IOASIC_SELECT, (uint32_t)-1);
    if (call0(FN_IOASIC_COIN_MODE) == 0 || CreditsWhole(best) != 0) {
        msg = MSG_CONTINUE_START;
        args[0] = (uint32_t)seconds;
        nargs = 1;
    } else {
        int32_t need = CreditsCoinsNeeded(best);
        if (need >= 2 && I32(G_TEXT_LANGUAGE) != 1) {
            msg = MSG_CONTINUE_N_COINS;
            args[0] = (uint32_t)need;
            args[1] = (uint32_t)seconds;
            nargs = 2;
        } else {
            msg = MSG_CONTINUE_COINS;
            args[0] = (uint32_t)seconds;
            nargs = 1;
        }
    }
    const float scale = continue_text_scale(msg);
    frame_args(frame, 0x18, nargs, args);
    const float previous_scale = GVAR(float, G_TEXT_SCALE);
    GVAR(float, G_TEXT_SCALE) = scale;
    DrawStringTextMLines(-0x100, 0x10A0, spacing, 1, 0x160C03u, msg);
    GVAR(float, G_TEXT_SCALE) = previous_scale;
    gdl_guest_frame_release();
}

/* 0x80017E78  Enter the continue screen (game state 0x4013): reset the
 * count-down and put a "TEXTSCROLL" box behind the continue message, 64
 * pixels wider and 16 higher than it, centred at (256, 224). */
void ContinueStart(void)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    int32_t spacing = message_spacing();
    int32_t width = 0, height = 0;
    gaddr box;

    I32(G_GAME_STATE) = 0x4013;
    I32(G_PAUSED) = 0;
    ContinueTimerReset();
    /* Reserve the widest localized prompt up front. Credits can change during the countdown. */
    for (int32_t msg = MSG_CONTINUE_COINS; msg <= MSG_CONTINUE_START; ++msg) {
        if (msg == MSG_CONTINUE_N_COINS && I32(G_TEXT_LANGUAGE) == 1)
            continue;
        const float scale = continue_text_scale(msg);
        const int32_t w = TextMessageWidth(msg, -1, scale);
        const int32_t h = TextMessageHeight(msg, -1, spacing, scale);
        if (w > width) width = w;
        if (h > height) height = h;
    }
    width += 0x40;
    height += 0x18;
    box = MBAddBlitByName(STR_TEXTSCROLL, (int16_t)(0x100 - width / 2), 0x180 - (0xA0 - height / 2));
    BLIT(box)->width = (int16_t)width;
    BLIT(box)->height = (int16_t)height;
    U32(G_CONTINUE_BOX) = box;
}

/* 0x80017F90  One frame of the continue screen: ends it as soon as a player
 * joins; otherwise counts a second down every 60 fields (a button 0xE00 of
 * a player who may continue skips to the next second while two or more are
 * left), draws the text, says the seconds left when they changed, and goes
 * to game over when they run out. */
void ContinueUpdate(void)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    int32_t changed = 0;
    int32_t skip = 0;
    int32_t last;
    int32_t i;

    HudUpdatePlayers(-1);
    for (i = 0; i < 4; i++) {
        if (PlayerIsJoining(i) != 0) {
            ContinueEnd();
            return;
        }
    }
    if (I32(G_PAUSED) == 0) {
        int32_t left = I32(G_COUNTDOWN_FIELDS) - I32(G_FIELDS_THIS_FRAME);
        I32(G_COUNTDOWN_FIELDS) = left;
        if (left < 0) {
            changed = 1;
            I32(G_COUNTDOWN_FIELDS) = left + 60;
            I32(G_COUNTDOWN) -= 1;
        }
    }
    last = I32(G_COUNTDOWN) < 2;
    for (i = 0; i < 4; i++) {
        if (I16(PLAYER(i) + PLR_JOIN_TIMER) > 0 && (U32(G_PLAYER_SELECT_FLAGS + (uint32_t)i * 4u) & 0xE00u) != 0) {
            if (!last)
                skip = 1;
        }
    }
    if (skip) {
        changed = 1;
        I32(G_COUNTDOWN_FIELDS) = 59;
        I32(G_COUNTDOWN) -= 1;
    }
    ContinueDrawText();
    if (changed)
        call1(FN_SOUND_CONTINUE, U32(G_COUNTDOWN));
    if (I32(G_COUNTDOWN) < 0) {
        ContinueEnd();
        GameOverStart();
    }
}

/* 0x800180EC  Leave the continue screen: free its box (when it is still in
 * a list), forget it, and call stub_missiles_8008b8b8(4). */
void ContinueEnd(void)
{
    gaddr box = U32(G_CONTINUE_BOX);

    if (box != 0 && BLIT(box)->owner != 0)
        MBFreeBlit(box);
    box = U32(G_CONTINUE_BOX);
    if (box != 0) {
        BLIT(box)->owner = 0;
        U32(G_CONTINUE_BOX) = 0;
    }
    call1(FN_MISSILES_STATE, 4);
}

/* 0x80018140  Enter the game-over screen (game state 0x4014, 240 fields):
 * stop the sound and the streams, take every player in play (state 1 or 7)
 * out of the game (high-score hook, state 0, join timer 180, present bit
 * cleared) and
 * close the statistics of the game. */
void GameOverStart(void)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    int32_t i;

    I32(G_GAME_STATE) = 0x4014;
    I32(G_PAUSED) = 0;
    I32(G_GAMEOVER_CCBC) = 0;
    I32(G_GAMEOVER_CCA4) = 0;
    I32(G_GAMEOVER_CC54) = 0;
    call0(FN_SOUND_STOP_ALL);
    call0(FN_SOUND_STREAMS_OFF);
    I32(G_COUNTDOWN) = 240;
    I32(G_COUNTDOWN_FIELDS) = 0;
    for (i = 0; i < 4; i++) {
        gaddr p = PLAYER(i);
        int32_t state = I32(p + PLR_STATE);

        if (state == 7 || state == 1) {
            uint32_t out;
            call1(FN_HISCORE_PLAYER_OUT, (uint32_t)i);
            out = U32(G_PLAYERS_IN_GAME);
            I32(p + PLR_STATE) = 0;
            I16(p + PLR_JOIN_TIMER) = 180;
            U32(G_PLAYERS_IN_GAME) = out & ~(1u << i);
        }
    }
    I32(G_GAMEOVER_CBF4) = -1;
    StatGameEnd();
}

/* 0x80018244  One frame of the game-over screen: "GAME OVER" typed out at
 * one character every 8 fields after the first 60 (the voice at field 60),
 * scale 2; when not paused the 240 fields count down and the attract mode
 * starts (state 0x8001). */
void GameOverUpdate(void)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x28);
    int32_t before = I32(G_COUNTDOWN_FIELDS);
    int32_t now = before + I32(G_FIELDS_THIS_FRAME);
    int32_t chars = (now - 0x3C) >> 3;
    int32_t paused = I32(G_PAUSED);
    gaddr text;

    (void)frame; /* held so that the text routines run at the original's stack pointer */
    I32(G_COUNTDOWN_FIELDS) = now;
    if (before < 0x3C && !(now < 0x3C))
        call0(FN_SOUND_GAME_OVER);
    if (chars < 0)
        chars = 0;
    else if (9 < chars)
        chars = 9;
    TextPushScale(2.0f);
    text = DrawStringText(-0x100, 0x78, 6, WHITE, MSG_GAME_OVER, 0);
    TextPopScale();
    GVAR(char, U32(text + 0xC) + (uint32_t)chars) = 0;
    if (paused == 0) {
        int32_t left = I32(G_COUNTDOWN) - I32(G_FIELDS_THIS_FRAME);
        I32(G_COUNTDOWN) = left;
        if (left <= 0)
            call1(FN_ATTRACT_START, 0x8001);
    }
    gdl_guest_frame_release();
}

/* 0x8001833C  Health for credits: every player in play (state 1 or 7) or
 * joining whom character_select_80087ac8 allows, whose health (plus the
 * amount one credit buys, when G_HEALTH_GAIN_ON > 0) is below G_HEALTH_LIMIT,
 * takes a credit: health and the two related values rise by the amount,
 * +0x8A0 is cleared, the credit counters count and the sound plays (state 4
 * also sets 0x8021D050/54).  No credit: the "no credit" sound.  Nothing when
 * bit 3 of 0x8021CCF0 is set. */
void PlayersBuyHealth(void)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    int32_t i;

    if ((U32(G_SS_FLAGS_CCF0) & 8u) != 0)
        return;
    for (i = 0; i < 4; i++) {
        gaddr p = PLAYER(i);
        int32_t state = I32(p + PLR_STATE);
        float gain, health;

        if (state != 1 && state != 7 && PlayerIsJoining(i) == 0)
            continue;
        if (HealthBuyTake((int32_t)i) == 0)
            continue;
        gain = call_f(FN_HEALTH_PER_CREDIT, (uint32_t)i);
        health = F32(p + PLR_HEALTH);
        if (I32(G_HEALTH_GAIN_ON) > 0)
            health = health + gain;
        if (!(health < (float)I32(G_HEALTH_LIMIT)))
            continue;
        call1(FN_IOASIC_SELECT, 1u << i);
        if (call1(FN_IOASIC_USE_CREDIT, 1) == 0) {
            call1(FN_SOUND_NO_CREDIT, (uint32_t)i);
            continue;
        }
        {
            int32_t bought = I32(p + PLR_CREDITS);
            float h = F32(p + PLR_HEALTH);
            float h1 = F32(p + PLR_HEALTH_1C8);
            float h2 = F32(p + PLR_HEALTH_8B4);

            I32(p + PLR_HEALTH_8A0) = 0;
            I32(p + PLR_CREDITS) = bought + 1;
            I32(G_CREDITS_SPENT) += 1;
            I32(G_CREDITS_SPENT2) += 1;
            F32(p + PLR_HEALTH) = h + gain;
            F32(p + PLR_HEALTH_1C8) = h1 + gain;
            F32(p + PLR_HEALTH_8B4) = h2 + gain;
        }
        call1(FN_SOUND_HEALTH, (uint32_t)i);
        if (I32(p + PLR_STATE) == 4) {
            I32(G_SS_D050) = 10;
            I32(G_SS_D054) = 59;
        }
    }
}

/* 0x800184E0  Quarter of a 256-field cycle shifted by phase & 0x3F: 0 before
 * the shift, then 1, 2, 3 for each 64 fields, and 0 again from shift + 192. */
int32_t CycleQuarter(int32_t time, uint32_t phase)
{
    int32_t base = (int32_t)(phase & 0x3Fu);

    if (time < base)
        return 0;
    if (time < base + 0x40)
        return 1;
    if (time < base + 0x80)
        return 2;
    return time < base + 0xC0 ? 3 : 0;
}

/* 0x80018530  The credits display at the bottom of the screen (y 0x148):
 * the game states with bit 0x4000 (except 0x400A, 0x400C, 0x4012, 0x4017)
 * show "SHOP" (0x4011), "STATS" (0x4016) or the menu string +0x14 above it;
 * then "FREE PLAY", the left and right coin credits (coin mode 1 or 2), or
 * the best player's credits as a number (with the coins of the next credit
 * as a fraction) and "CREDITS".  A change of the credits blinks the text
 * white for 16 fields. */
void CreditsDraw(void)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x50);
    uint32_t best = 0;
    int32_t free_play = 0;
    int32_t y = 0x148;
    uint32_t colour = YELLOW;
    int32_t lift = I32(G_LOWRES) != 0 ? 3 : 0;
    int32_t state;

    call1(FN_IOASIC_SELECT, (uint32_t)-1);
    if (call0(FN_IOASIC_COIN_MODE) == 0) {
        free_play = 1;
    } else {
        best = (uint32_t)CreditsMax();
        if (U32(G_CREDITS_LAST) != best) {
            GVAR(uint16_t, G_CREDITS_TIMER) = 0;
            I32(G_CREDITS_BLINK) = 16;
        }
        U32(G_CREDITS_LAST) = best;
    }
    CycleQuarter(GVAR(uint8_t, G_CREDITS_TIMER), 1); /* result unused */
    if (I32(G_PAUSED) == 0)
        GVAR(uint16_t, G_CREDITS_TIMER) = (uint16_t)(GVAR(uint16_t, G_CREDITS_TIMER) + GVAR(uint16_t, G_FIELDS_THIS_FRAME));
    CycleQuarter(GVAR(uint8_t, G_CREDITS_TIMER), 1); /* result unused */

    state = I32(G_GAME_STATE);
    if ((state & 0x4000) != 0 && state != 0x400A && state != 0x400C && state != 0x4012 && state != 0x4017) {
        gaddr text;
        if (state == 0x4011)
            text = STR_SHOP;
        else if (state == 0x4016)
            text = STR_STATS;
        else
            text = U32(G_MENU_STRINGS) + 0x14u;
        TextPrintf(-0x100, y + 4, 1, WHITE, text);
    }
    state = I32(G_GAME_STATE);
    if (state == 0x8004 || state == 0x8002)
        y += 10;

    if (free_play) {
        TextPrintf(-0x100, y + 0x14, 1, YELLOW, STR_FREE);
        TextPrintf(-0x100, y + (lift + 0x1C), 1, YELLOW, STR_PLAY);
        gdl_guest_frame_release();
        return;
    }
    if (I32(G_CREDITS_BLINK) > 0) {
        int32_t left = I32(G_CREDITS_BLINK) - I32(G_FIELDS_THIS_FRAME);
        I32(G_CREDITS_BLINK) = left;
        if (left < 0)
            I32(G_CREDITS_BLINK) = 0;
        if ((I32(G_CREDITS_BLINK) & 2) != 0)
            colour = WHITE;
    }
    if ((uint32_t)(I32(G_COIN_MODE) - 1) < 2u) {
        /* left and right coin slots */
        uint32_t c = PlayerCredits(0);
        int32_t whole = CreditsWhole(c);
        uint32_t coins = CreditsCoins(c);
        uint32_t per = CreditsCoinsPerCredit(c);
        int32_t digits;

        TextPrintf(0xE5, y - (lift - 0xF), 3, colour, STR_L);
        if (coins != 0) {
            uint32_t a[3] = { (uint32_t)whole, coins, per };
            frame_args(frame, 0x14, 3, a);
            TextPrintf(0xEF, y - (lift - 0x10), 1, colour, STR_CREDIT_FRAC);
        } else {
            uint32_t a[1] = { (uint32_t)whole };
            frame_args(frame, 0x14, 1, a);
            TextPrintf(0xEF, y - (lift - 0x10), 1, colour, STR_SS_PCT_D);
        }
        TextPrintf(-0x100, y + 0x18, 1, colour, STR_CREDITS);
        c = PlayerCredits(3);
        whole = CreditsWhole(c);
        coins = CreditsCoins(c);
        per = CreditsCoinsPerCredit(c);
        if (!(whole < 100))
            digits = 2;
        else
            digits = !(whole < 10);
        TextPrintf(0x113, y + 0x20, 3, colour, STR_R);
        if (coins != 0) {
            uint32_t a[3] = { (uint32_t)whole, coins, per };
            frame_args(frame, 0x14, 3, a);
            TextPrintf(0xF3 - digits * 8, y + (lift + 0x21), 1, colour, STR_CREDIT_FRAC);
        } else {
            uint32_t a[1] = { (uint32_t)whole };
            frame_args(frame, 0x14, 1, a);
            TextPrintf(0x10B - digits * 8, y + (lift + 0x21), 1, colour, STR_SS_PCT_D);
        }
    } else {
        float scale = I32(G_LOWRES) != 0 ? from_bits(0x3FE66666u) /* 1.8 */ : 2.0f;
        uint32_t coins = CreditsCoins(best);
        uint32_t per = CreditsCoinsPerCredit(best);
        int32_t whole = CreditsWhole(best);
        int32_t digits = 1;

        if (!(whole < 100))
            digits = 3;
        else if (!(whole < 10))
            digits = 2;
        if (coins != 0) {
            uint32_t a[1];
            a[0] = (uint32_t)whole;
            frame_args(frame, 0x18, 1, a);
            TextPrintfScaled(0xF8 - digits * 8, y - (lift - 0x10), 1, colour, scale, STR_SS_PCT_D);
            a[0] = coins;
            frame_args(frame, 0x18, 1, a);
            TextPrintfScaled(0x104, y - (lift - 0x11), 1, colour, 1.0f, STR_PCT_1D);
            TextPrintfScaled(0x10C, y + 0x10, 1, colour, 1.0f, STR_SLASH);
            TextPrintfScaled(0x10A, y + 0x17, 1, colour, 1.0f, STR_SLASH);
            a[0] = per;
            frame_args(frame, 0x18, 1, a);
            TextPrintfScaled(0x110, y + 0x17, 1, colour, 1.0f, STR_PCT_1D);
        } else {
            uint32_t a[1] = { (uint32_t)whole };
            frame_args(frame, 0x18, 1, a);
            TextPrintfScaled(-0x100, y + 0x10, 1, colour, scale, STR_SS_PCT_D);
        }
        TextPrintf(-0x100, y + (lift + 0x20), 1, colour, STR_CREDITS);
    }
    gdl_guest_frame_release();
}

/* 0x80018AE0  The prompt under each player's HUD panel when he is not in
 * play (skipped in attract with 0x8021D048 set, or with the HUD hidden):
 * nothing for a player in the game; while joining, the passport line or
 * "GAME OVER"; "please wait" when flagged; otherwise, in a 256-field cycle,
 * the health one credit buys (quarters 2 and 3, only while no credit blink
 * runs) or "press start" / "insert coin(s)" from the player's credits. */
void JoinPromptsDraw(void)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x58);
    int32_t timer;
    int32_t i;

    if ((I32(G_GAME_STATE) & 0x8000) != 0 && I32(G_ATTRACT_D048) != 0) {
        gdl_guest_frame_release();
        return;
    }
    if (I32(G_HUD_VISIBLE) != 0) {
        gdl_guest_frame_release();
        return;
    }
    timer = I32(G_PROMPT_TIMER);
    if (I32(G_PAUSED) == 0)
        I32(G_PROMPT_TIMER) = timer + I32(G_FIELDS_THIS_FRAME);
    I32(G_PROMPT_TIMER) = GVAR(uint8_t, G_PROMPT_TIMER);
    for (i = 0; i < 4; i++) {
        gaddr p = PLAYER(i);
        uint32_t colour = U32(G_PROMPT_COLOUR + (uint32_t)i * 4u);
        int32_t spacing = message_spacing();
        uint32_t bit = 1u << i;
        uint32_t phase;
        int32_t x, quarter;

        if ((U32(G_PLAYERS_IN_GAME) & bit) != 0)
            continue;
        phase = (uint8_t)(GVAR(uint8_t, G_PROMPT_PHASE + (uint32_t)i) + 1);
        x = GVAR(uint16_t, G_PROMPT_X + (uint32_t)i * 2u);
        quarter = CycleQuarter(timer, phase);
        CycleQuarter(I32(G_PROMPT_TIMER), phase); /* result unused */
        if (!(I32(G_CREDITS_BLINK) < 1))
            quarter = 0;
        if (I16(p + PLR_JOIN_TIMER) > 0) {
            if (call1(FN_PASSPORT_ACTIVE, p) != 0 && I16(p + PLR_PASSPORT_MODE) == 2) {
                gaddr name;
                DrawStringText(-x, 0x1158 - spacing, 1, colour, MSG_GAME_OVER, 0);
                DrawStringText(-x, 0x1160, 1, colour, MSG_PASSPORT_B, 0);
                name = call1(FN_PASSPORT_NAME, p);
                U32(frame + 0x18) = name;
                TextPrintfScaled(-x, 0x116E, 7, colour, 0.5f, STR_PCT_S);
            } else {
                DrawStringText(-x, 0x1160, 1, colour, MSG_GAME_OVER, 0);
            }
            continue;
        }
        if (((U32(G_PLAYERS_WAITING) >> i) & 1u) != 0) {
            DrawStringText(-x, 0x148 + 0x14, 1, colour, MSG_PLEASE_WAIT, 0);
            continue;
        }
        if ((uint32_t)(quarter - 2) < 2u) {
            uint32_t a[1];
            a[0] = (uint32_t)(int32_t)call_f(FN_HEALTH_PER_CREDIT, bit);
            frame_args(frame, 0x18, 1, a);
            DrawStringTextMLines(-x, 0x1160, spacing, 1, colour, MSG_JOIN_HEALTH);
            continue;
        }
        {
            uint32_t flag = I32(p + PLR_STATE) != 0;
            uint32_t credits;

            if ((I32(G_GAME_STATE) & 0x8000) != 0)
                flag = 0;
            call1(FN_IOASIC_SELECT, bit);
            credits = call1(FN_IOASIC_CREDITS, flag);
            if (call0(FN_IOASIC_COIN_MODE) == 0 || CreditsWhole(credits) != 0) {
                DrawStringTextMLines(-x, 0x1160, spacing, 1, colour, MSG_JOIN_START);
            } else {
                int32_t need = CreditsCoinsNeeded(credits);
                if (need >= 2) {
                    uint32_t a[1] = { (uint32_t)need };
                    frame_args(frame, 0x18, 1, a);
                    DrawStringTextMLines(-x, 0x1160, spacing, 1, colour, MSG_JOIN_N_COINS);
                } else {
                    DrawStringTextMLines(-x, 0x1160, spacing, 1, colour, MSG_JOIN_COIN);
                }
            }
        }
    }
    gdl_guest_frame_release();
}

/* ==== credit words ==== */

/* 0x80018E84  The credits of a player's coin slot: whole credits << 16 |
 * coins towards the next << 8 | coins per credit. */
uint32_t PlayerCredits(int32_t player)
{
    call1(FN_IOASIC_SELECT, 1u << (player & 31));
    return call1(FN_IOASIC_CREDITS, 0);
}

/* 0x80018EAC  Coins a player still needs for his next credit (credit word
 * with flag 1). */
int32_t PlayerCoinsMissing(int32_t player)
{
    uint32_t c;

    call1(FN_IOASIC_SELECT, 1u << (player & 31));
    c = call1(FN_IOASIC_CREDITS, 1);
    return (int32_t)(c & 0xFFu) - (int32_t)((c & 0xFFFFu) >> 8);
}

/* 0x80018EE4  The largest credit word of the four players (signed, at
 * least 0). */
int32_t CreditsMax(void)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    int32_t best = 0;

    for (int32_t i = 0; i < 4; i++) {
        int32_t c = (int32_t)PlayerCredits(i);
        if (best < c)
            best = c;
    }
    return best;
}

/* 0x80018F30  Whole credits of a credit word. */
int32_t CreditsWhole(uint32_t credits) { return (int32_t)credits >> 16; }

/* 0x80018F38  Coins towards the next credit. */
uint32_t CreditsCoins(uint32_t credits) { return (credits & 0xFF00u) >> 8; }

/* 0x80018F44  Coins per credit. */
uint32_t CreditsCoinsPerCredit(uint32_t credits) { return credits & 0xFFu; }

/* 0x80018F4C  Coins still needed for a credit: 0 when there is a whole
 * credit, else coins per credit minus coins inserted. */
int32_t CreditsCoinsNeeded(uint32_t credits)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    if (CreditsWhole(credits) != 0)
        return 0;
    return (int32_t)(CreditsCoinsPerCredit(credits) - CreditsCoins(credits));
}

/* 0x80018F90  1 + the first player not in the game who can start (free
 * play, or a whole credit in his slot); 0 when there is none. */
int32_t FirstPlayerWithCredit(void)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    for (int32_t i = 0; i < 4; i++) {
        if ((U32(G_PLAYERS_IN_GAME) & (1u << i)) != 0)
            continue;
        if (call0(FN_IOASIC_COIN_MODE) == 0)
            return i + 1;
        if (CreditsWhole(PlayerCredits(i)) != 0)
            return i + 1;
    }
    return 0;
}

/* 0x80019018  Run the memory test (memory_tests_800e75a8, hardware). */
uint32_t MemoryTestRun(void) { return call0(FN_MEMORY_TEST); }

/* 0x80019034  Clear a player's combo progress (13 entries of 8 bytes). */
void ComboProgressClear(int32_t player)
{
    gaddr row = G_COMBO_PROGRESS + (uint32_t)player * 0x68u;

    for (uint32_t k = 0; k < 13; k++) {
        U32(row + k * 8u) = 0;
        U32(row + k * 8u + 4u) = 0;
    }
}
