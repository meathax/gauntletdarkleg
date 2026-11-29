/* Module "missiles" (0x8008A000 .. 0x8008DA64): help messages, player and enemy
 * missiles, damage adjustment and play-time accounting.  See missiles.h. */
#include "math/fp_precise_single.h"
#include "gdl_fp.h"
#include "gdl_guest_fp_ops.h" /* MissileAimArc / MissileLaunchEnemy report their FP at raw PCs */
#include "game/missiles.h"
#include "game/player.h"
#include "game/effects.h"
#include "game/collision.h"
#include "game/frame_misc.h"
/* anim.h, items.h and level_logic.h each redefine macros of player.h with other values
 * (FN_MAT_FROM_ANGLES, STR_OBJECTS_ROM, STR_BOSSGEN), so the callees are declared here. */
gaddr AtreeMatch(gaddr file, gaddr name, int32_t report); /* 0x8006DC98 (game/anim.h) */
void ItemFree(gaddr item);                                /* 0x8003D318 (game/items.h) */
gaddr EnemyTypeName(int32_t type);                        /* 0x800245F4 (game/level_logic.h) */
void HudUpdatePlayers(int32_t player);                    /* 0x80023F04 (game/level_logic.h) */
#include "ui/text.h"
#include "engine/mb_tree.h"
#include "engine/mb_core.h"
#include "engine/mb_assets.h"
#include "math/gdl_math.h"
#include "os/gdl_os.h"

static inline float fbits(uint32_t u) { return gdl_bits_float(u); }
#define F_0_001 fbits(0x3A83126Fu) /* 0.001 */
#define F_0_8   fbits(0x3F4CCCCDu) /* 0.8 */
#define F_1_2   fbits(0x3F99999Au) /* 1.2 */
#define F_1_8   fbits(0x3FE66666u) /* 1.8 */
#define F_0_707 fbits(0x3F34FDF4u) /* 0.7070 */
#define F_M0_01 fbits(0xBC23D70Au) /* -0.01 */

#define W32(a) GVAR(uint32_t, a)
#define I32(a) GVAR(int32_t, a)
#define F32(a) GVAR(float, a)

/* a word the original stores in its own frame at sp + off (stack arguments of the next call) */
static inline void stack_word(gaddr frame, uint32_t off, uint32_t v) { GVAR(uint32_t, frame + off) = v; }

static gdl_guest_regs bridge(gaddr fn, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t n,
                             uint32_t s0, uint32_t s1)
{
    gdl_guest_regs r = { { a0, a1, a2, a3 } };
    r.stack[0] = s0;
    r.stack[1] = s1;
    r.stack_words = n;
    gdl_guest_call(fn, &r);
    return r;
}

/* ======================================================================== */
/* level-end tally                                                           */
/* ======================================================================== */

static uint32_t tally_call(gaddr fn, uint32_t a0)
{
    return gdl_call_i4(fn, a0, 0, 0, 0);
}

/* 0x8008A09C  Per frame of the level-end statistics screen: for each player
 * in play (state 1) step its tally (stage at +0x944): 0 clears the counters
 * and sets the gold count time ((+0x7B0 - +0x1E4) / 60, at least 10), 1
 * counts the gold (time from the two +0x1CC/+0x1D0 deltas, at least 1), 2
 * the experience (at least 2), 3 the kills, 4 the bonus, 5 and 6 the
 * passport (6 ends after 60 fields); the character_select helpers count and
 * draw.  Below stage 5 the counters are drawn, from stage 5 the panels are
 * shown.  A finished player (stage 100 or 6 timed out, or every player when
 * G_TALLY_DONE_A + G_TALLY_DONE_B is 0) has its panel blits freed and goes
 * to state 7.  Returns 0 while a tally runs, -1 when all are done (the
 * count-up sound then stops; G_TALLY_SKIP set: everything stops at once). */
int32_t LevelEndTallyUpdate(void)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x50);
    int32_t result = -1, stalled = 0, idle = 1;
    int32_t i;

    stack_word(frame, 0x10, 0xFFFFFFFFu);
    stack_word(frame, 0x14, 0);
    if (I32(G_TALLY_SKIP) != 0) {
        W32(G_TALLY_DONE_A) = 0;
        W32(G_TALLY_DONE_B) = 0;
        I32(G_TALLY_D094) = -100;
        gdl_call_i4(FN_TALLY_SOUND_STOP, 0, 0, 0, 0);
        gdl_guest_frame_release();
        return -1;
    }
    W32(G_TALLY_SCALE) = I32(G_LOWRES) != 0 ? 0x3EF00000u : 0x3EE66666u; /* 0.46875 / 0.45 */
    if (I32(G_PAUSED) != 0 || I32(G_COMBO_BLOCK) != 0) {
        result = 0;
        goto tail;
    }
    for (i = 0; i < 4; i++) {
        gaddr p = PlayerAddr(i);
        gaddr blits = TALLY_BLITS + (uint32_t)i * TALLY_BLITS_STRIDE;
        gaddr shown = TALLY_TIMES + (uint32_t)i * 4u;
        int32_t done = 0, t;

        if (I32(p + 0xC8) != 1)
            continue;
        gdl_call_i4(FN_PLAYER_DATA_LOAD, (uint32_t)i, W32(p + 8), 0, 0);
        switch (I32(p + TALLY_STAGE)) {
        case 0:
            W32(TALLY_CLEAR_0 + (uint32_t)i * 4u) = 0;
            W32(TALLY_CLEAR_1 + (uint32_t)i * 4u) = 0;
            W32(TALLY_CLEAR_2 + (uint32_t)i * 4u) = 0;
            W32(TALLY_CLEAR_3 + (uint32_t)i * 4u) = 0;
            W32(TALLY_CLEAR_4 + (uint32_t)i * 4u) = 0;
            W32(TALLY_CLEAR_5 + (uint32_t)i * 4u) = 0;
            W32(TALLY_CLEAR_6 + (uint32_t)i * 4u) = 0;
            W32(TALLY_CLEAR_7 + (uint32_t)i * 4u) = 0x78;
            t = (I32(p + 0x7B0) - I32(p + 0x1E4)) / 60;
            I32(p + TALLY_STAGE) = I32(p + TALLY_STAGE) + 1;
            I32(shown) = t;
            if (t < 10)
                I32(shown) = 10;
            /* fall through */
        case 1:
            idle = 0;
            if (tally_call(FN_TALLY_GOLD_STEP, p) != 0) {
                t = ((I32(p + 0x1CC) - I32(p + 0x1E8)) + (I32(p + 0x1D0) - I32(p + 0x1EC))) / 60;
                I32(p + TALLY_STAGE) = I32(p + TALLY_STAGE) + 1;
                I32(shown) = t;
                if (t <= 0)
                    I32(shown) = 1;
            } else {
                stalled = 1;
            }
            tally_call(FN_TALLY_GOLD, p);
            break;
        case 2:
            idle = 0;
            tally_call(FN_TALLY_GOLD, p);
            if (tally_call(FN_TALLY_KILLS_STEP, p) != 0) {
                t = (I32(p + 0x7A4) - I32(p + 0x1F0)) / 60;
                I32(p + TALLY_STAGE) = I32(p + TALLY_STAGE) + 1;
                I32(shown) = t;
                if (t < 2)
                    I32(shown) = 2;
            } else {
                stalled = 1;
            }
            tally_call(FN_TALLY_KILLS, p);
            break;
        case 3:
            idle = 0;
            tally_call(FN_TALLY_GOLD, p);
            tally_call(FN_TALLY_KILLS, p);
            if (tally_call(FN_TALLY_XP_STEP, p) != 0)
                I32(p + TALLY_STAGE) = I32(p + TALLY_STAGE) + 1;
            else
                stalled = 1;
            tally_call(FN_TALLY_XP_LINE, p);
            break;
        case 4:
            idle = 0;
            tally_call(FN_TALLY_GOLD, p);
            tally_call(FN_TALLY_KILLS, p);
            tally_call(FN_TALLY_XP_LINE, p);
            if (tally_call(FN_TALLY_PASSPORT, p) != 0)
                I32(p + TALLY_STAGE) = I32(p + TALLY_STAGE) + 1;
            break;
        case 5:
            if (tally_call(FN_TALLY_SAVED, (uint32_t)i) == 0)
                tally_call(FN_TALLY_SAVE_START, p);
            I32(p + TALLY_STAGE) = I32(p + TALLY_STAGE) + 1;
            /* fall through */
        case 6:
            tally_call(FN_TALLY_GOLD, p);
            tally_call(FN_TALLY_PASSPORT, p);
            if (tally_call(FN_TALLY_SAVED, (uint32_t)i) == 0)
                done = (int32_t)tally_call(FN_TALLY_SAVE_STEP, (uint32_t)i);
            tally_call(FN_TALLY_SAVE_A, (uint32_t)i);
            tally_call(FN_TALLY_SAVE_B, (uint32_t)i);
            if (tally_call(FN_TALLY_SAVED, (uint32_t)i) != 0) {
                idle = 0;
                t = I32(p + TALLY_TIMER) + I32(G_FIELDS_THIS_FRAME);
                if (!(t < 60))
                    done = 1;
                I32(p + TALLY_TIMER) = t;
            }
            break;
        case 100:
            done = 1;
            break;
        default:
            break;
        }
        if (I32(p + TALLY_STAGE) < 5) {
            tally_call(FN_TALLY_DRAW_A, (uint32_t)i);
            tally_call(FN_TALLY_DRAW_B, (uint32_t)i);
            tally_call(FN_TALLY_DRAW_C, (uint32_t)i);
        } else {
            gaddr b = W32(blits + 8);
            if (b != 0)
                GVAR(uint8_t, b + 4) = 1;
            b = W32(blits + 4);
            if (b != 0)
                GVAR(uint8_t, b + 4) = 1;
        }
        if (done != 0) {
            gaddr b = W32(TALLY_PANELS + (uint32_t)i * 4u);
            if (b != 0)
                GVAR(uint8_t, b + 4) = 1;
            if (W32(blits) != 0) {
                uint32_t k = 0;
                do {
                    gaddr slot = blits + 4 * k;
                    MBFreeBlit(W32(slot));
                    W32(slot) = 0;
                    k++;
                } while (W32(blits + 4 * k) != 0);
            }
        } else {
            result = 0;
        }
        if (I32(G_TALLY_DONE_B) + I32(G_TALLY_DONE_A) == 0 || done != 0)
            I32(p + 0xC8) = 7;
    }
    gdl_call_i4(FN_TALLY_SOUND_TICK, (uint32_t)stalled, 0, 0, 0);
tail:
    gdl_call_i4(FN_TALLY_FINISH, (uint32_t)idle, 0, 0, 0);
    if (result != 0 && I32(G_TALLY_DONE_B) + I32(G_TALLY_DONE_A) != 0) {
        W32(G_TALLY_DONE_A) = 0;
        W32(G_TALLY_DONE_B) = 0;
        W32(G_TALLY_D094) = 0;
    }
    HudUpdatePlayers(-1);
    if (result != 0)
        gdl_call_i4(FN_TALLY_SOUND_STOP, 0, 0, 0, 0);
    gdl_guest_frame_release();
    return result;
}

/* ======================================================================== */
/* help messages                                                             */
/* ======================================================================== */

/* 0x8008A6B4 (unanalysed code, no callers)  The default message limit, 0x80. */
int32_t HelpMessageDefaultLimit(void)
{
    return 0x80;
}

/* 0x8008A6BC  Width in pixels of the text of message `msg` (scale 1).  The
 * two-line player messages 0x32, 0x59 and 0x5D measure the player's name and
 * character name with a gap (12, or 32 in Japanese); the Japanese level-up
 * message adds its third part.  The wider of the two is returned.  `player`
 * is not used: the names are those of G_HELP_PLAYER. */
static int32_t body_HelpMessageWidth(int32_t player, int32_t msg)
{
    HelpMessage *m = HelpMessageAt(msg);
    int32_t width = TextMessageWidth(m->text, m->line, 1.0f);
    int32_t other;

    (void)player;
    if (msg == 0x32 || msg == 0x59 || msg == 0x5D) {
        int32_t name = TextMessageWidth(3, I32(G_HELP_PLAYER), 1.0f);
        int32_t chr = TextMessageWidth(4, PlayerAt(I32(G_HELP_PLAYER))->character, 1.0f);
        other = name + chr + 0xC;
        if (I32(G_TEXT_LANGUAGE) == 1)
            other = name + chr + 0x20;
    } else if (msg == HELP_MSG_LEVEL_UP && I32(G_TEXT_LANGUAGE) == 1) {
        int32_t character = PlayerAt(I32(G_HELP_PLAYER))->character;
        int32_t name = TextMessageWidth(3, I32(G_HELP_PLAYER), 1.0f);
        int32_t chr = TextMessageWidth(4, character, 1.0f);
        int32_t tail = TextMessageWidth(HELP_MSG_LEVEL_TEXT, 1, 1.0f);
        other = name + (chr + 10) + (tail + 10);
    } else {
        return width;
    }
    return width < other ? other : width;
}

/* HelpMessageWidth: takes the original's frame (0x28 bytes), so that callees run at the original's stack
 * pointer and leave their frame words where the original's callees leave them. */
int32_t HelpMessageWidth(int32_t player, int32_t msg)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gdl_guest_frame(0x28);
    int32_t r = body_HelpMessageWidth(player, msg);
    gdl_guest_frame_release();
    return r;
}

/* 0x8008A864  Forget every shown message and end the shown one: cleared
 * flags, blits, timers; the limit back to 0x80. */
void HelpMessagesReset(void)
{
    uint32_t i;
    int32_t k;

    for (i = 0; i < 0x80; i++)
        GPTR(uint32_t, G_HELP_SHOWN)[i] = 0;
    for (k = 0; k < 0x2D; k++) {
        GPTR(uint32_t, G_HELP_CLEAR_A)[k] = 0;
        GPTR(uint32_t, G_HELP_CLEAR_B)[k] = 0;
    }
    W32(G_HELP_FORCED) = 0;
    for (k = 3; k >= 0; k--)
        GPTR(uint32_t, G_HELP_BLITS)[k] = 0;
    W32(G_HELP_PAUSE) = 0;
    W32(G_HELP_ACTIVE) = 0;
    W32(G_HELP_COOLDOWN) = 0;
    W32(G_HELP_COOLDOWN_INDEX) = 0;
    W32(G_HELP_BLIT_SLOT) = 0;
    W32(G_HELP_LIMIT) = 0x80;
}

/* 0x8008A908  Draw the text of the shown message centred on (G_HELP_X,
 * 0x180 - G_HELP_Y) (vertically centred: flag 0x1000).  Nothing is drawn in
 * attract states (0x8xxx with G_HELP_ATTRACT set) or for a message without
 * text.  Message 0x65 at level 10 or more is the level-up box (three lines:
 * player and character names, the text, the new title by level / 10, or
 * message 0x16 at level 99; in Japanese laid out on two lines with the
 * title at scale 1.25); 0x22 is formatted over all its lines with the
 * level; 0x32 / 0x59 / 0x5D have the player and character names as
 * arguments (0x32 and 0x59 show message 5 instead of the first line while
 * the player has power-up flag 0x400). */
void HelpMessageDraw(void)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x60);
    int32_t msg = I32(G_HELP_MSG);
    HelpMessage *m = HelpMessageAt(msg);
    int32_t y = I32(G_HELP_Y) | 0x1000;
    int32_t gap = 2;

    if ((I32(G_GAME_STATE) & 0x8000) && I32(G_HELP_ATTRACT) != 0)
        goto out;
    if (m->text < 0)
        goto out;
    if (msg == HELP_MSG_LEVEL_UP && I32(G_HELP_LEVEL) >= 10) {
        int32_t tens = I32(G_HELP_LEVEL) / 10;
        gaddr title, name, chr;

        stack_word(frame, 0x28, (uint32_t)tens);
        if (I32(G_HELP_LEVEL) == 99)
            title = TextGetString(0x16, 0, frame + 0x20);
        else
            title = TextListGetString(0, PlayerAt(I32(G_HELP_PLAYER))->character, (tens - 1) >> 1, frame + 0x20);
        name = TextGetString(3, I32(G_HELP_PLAYER), frame + 0x24);
        chr = TextGetString(4, PlayerAt(I32(G_HELP_PLAYER))->character, 0);
        gap = gap + TextMessageHeight(HELP_MSG_LEVEL_TEXT, 0, 2, 1.0f);
        if (I32(G_TEXT_LANGUAGE) != 1) {
            stack_word(frame, 0x10, HELP_MSG_LEVEL_TEXT);
            stack_word(frame, 0x14, 0);
            stack_word(frame, 0x18, name);
            stack_word(frame, 0x1C, chr);
            DrawStringText(-I32(G_HELP_X), y - gap, -1, W32(G_HELP_COLOUR), HELP_MSG_LEVEL_TEXT, 0);
            stack_word(frame, 0x10, HELP_MSG_LEVEL_TEXT);
            stack_word(frame, 0x14, 1);
            DrawStringText(-I32(G_HELP_X), y, -1, W32(G_HELP_COLOUR), HELP_MSG_LEVEL_TEXT, 1);
            stack_word(frame, 0x14, 2);
            stack_word(frame, 0x10, HELP_MSG_LEVEL_TEXT);
            stack_word(frame, 0x18, W32(G_HELP_LEVEL));
            stack_word(frame, 0x1C, title);
            DrawStringText(-I32(G_HELP_X), y + gap, -1, W32(G_HELP_COLOUR), HELP_MSG_LEVEL_TEXT, 2);
        } else {
            int32_t character = PlayerAt(I32(G_HELP_PLAYER))->character;
            int32_t top = y - gap;
            int32_t w_name = TextMessageWidth(3, I32(G_HELP_PLAYER), 1.0f);
            int32_t w_chr = TextMessageWidth(4, character, 1.0f) + 10;
            int32_t w_text = TextMessageWidth(HELP_MSG_LEVEL_TEXT, 0, 1.0f) + 10;
            int32_t x = I32(G_HELP_X) - (w_name + w_chr + w_text) / 2;
            int32_t title_msg, title_line, w_title, w_tail, mid;

            stack_word(frame, 0x10, 3);
            stack_word(frame, 0x14, W32(G_HELP_PLAYER));
            DrawStringText(x, top, -1, W32(G_HELP_COLOUR), 3, I32(G_HELP_PLAYER));
            x = x + w_name;
            stack_word(frame, 0x10, 4);
            stack_word(frame, 0x14, (uint32_t)character);
            DrawStringText(x + 10, top, -1, W32(G_HELP_COLOUR), 4, character);
            x = x + w_chr;
            stack_word(frame, 0x10, HELP_MSG_LEVEL_TEXT);
            stack_word(frame, 0x14, 0);
            DrawStringText(x + 10, top, -1, W32(G_HELP_COLOUR), HELP_MSG_LEVEL_TEXT, 0);
            stack_word(frame, 0x10, HELP_MSG_LEVEL_TEXT);
            stack_word(frame, 0x14, 1);
            stack_word(frame, 0x18, W32(G_HELP_LEVEL));
            DrawStringText(-I32(G_HELP_X), y, -1, W32(G_HELP_COLOUR), HELP_MSG_LEVEL_TEXT, 1);
            if (I32(G_HELP_LEVEL) == 99) {
                title_msg = 0x16;
                title_line = 0;
            } else {
                title_msg = TextListGet(0, character);
                title_line = (I32(frame + 0x28) - 1) >> 1;
            }
            w_title = TextMessageWidth(title_msg, title_line, 1.25f);
            w_tail = TextMessageWidth(HELP_MSG_LEVEL_TEXT, 2, 1.0f);
            x = I32(G_HELP_X) - (w_title + (w_tail + 0x10)) / 2;
            TextPushScale(1.25f);
            mid = y + gap;
            stack_word(frame, 0x10, (uint32_t)title_msg);
            stack_word(frame, 0x14, (uint32_t)title_line);
            DrawStringText(x, mid + 2, I32(frame + 0x20), W32(G_HELP_COLOUR), title_msg, title_line);
            TextPopScale();
            stack_word(frame, 0x10, HELP_MSG_LEVEL_TEXT);
            stack_word(frame, 0x14, 2);
            DrawStringText(x + w_title + 0x10, mid, -1, W32(G_HELP_COLOUR), HELP_MSG_LEVEL_TEXT, 2);
        }
    } else if (msg == 0x22) {
        stack_word(frame, 0x10, W32(G_HELP_COLOUR));
        stack_word(frame, 0x14, (uint32_t)m->text);
        stack_word(frame, 0x18, W32(G_HELP_LEVEL));
        DrawStringTextMLines(-I32(G_HELP_X), y, gap, -1, W32(G_HELP_COLOUR), m->text);
    } else if (msg == 0x32 || msg == 0x59 || msg == 0x5D) {
        gaddr name = TextGetString(3, I32(G_HELP_PLAYER), 0);
        gaddr chr = TextGetString(4, PlayerAt(I32(G_HELP_PLAYER))->character, 0);

        gap = (gap + TextMessageHeight(m->text, 0, 2, 1.0f)) >> 1;
        if ((PlayerAt(I32(G_HELP_PLAYER))->flags_fc & 0x400) && I32(G_HELP_MSG) != 0x5D) {
            stack_word(frame, 0x10, 5);
            stack_word(frame, 0x14, 0);
            DrawStringText(-I32(G_HELP_X), y - gap, -1, W32(G_HELP_COLOUR), 5, 0);
        } else {
            stack_word(frame, 0x14, 0);
            stack_word(frame, 0x18, name);
            stack_word(frame, 0x1C, chr);
            stack_word(frame, 0x10, (uint32_t)m->text);
            DrawStringText(-I32(G_HELP_X), y - gap, I32(G_HELP_FONT), W32(G_HELP_COLOUR), m->text, 0);
        }
        stack_word(frame, 0x14, 1);
        stack_word(frame, 0x10, (uint32_t)m->text);
        DrawStringText(-I32(G_HELP_X), y + gap, I32(G_HELP_FONT), W32(G_HELP_COLOUR), m->text, 1);
    } else if (m->line >= 0) {
        stack_word(frame, 0x10, (uint32_t)m->text);
        stack_word(frame, 0x14, (uint32_t)m->line);
        DrawStringText(-I32(G_HELP_X), y, -1, W32(G_HELP_COLOUR), m->text, m->line);
    } else {
        stack_word(frame, 0x10, W32(G_HELP_COLOUR));
        stack_word(frame, 0x14, (uint32_t)m->text);
        DrawStringTextMulti(-I32(G_HELP_X), y, gap, -1, W32(G_HELP_COLOUR), m->text);
    }
out:
    gdl_guest_frame_release();
}

/* 0x8008AFC8  Show message `msg` again now: its shown flags and the cooldown
 * are cleared and it is shown for player 0 at the position of game camera 0
 * with the 60-field pause (G_HELP_FORCED).  Returns HelpMessageShow's result. */
static int32_t body_HelpMessageForce(int32_t msg)
{
    GPTR(uint32_t, G_HELP_SHOWN)[msg] = 0;
    W32(G_HELP_COOLDOWN) = 0;
    W32(G_HELP_FORCED) = 1;
    return HelpMessageShow(msg, 0, HELP_CAMERA_POS);
}

/* HelpMessageForce: takes the original's frame (0x18 bytes), so that callees run at the original's stack
 * pointer and leave their frame words where the original's callees leave them. */
int32_t HelpMessageForce(int32_t msg)
{
    gdl_guest_frame(0x18);
    int32_t r = body_HelpMessageForce(msg);
    gdl_guest_frame_release();
    return r;
}

/* 0x8008B014  Show help message `msg` for `player` (negative: for everybody,
 * blit and colour 4, names of player 0), in a box above the screen position
 * of `pos` (0: above the player's HUD number).  Returns 0 when the message is
 * not shown: number out of range, disabled by flag, already shown (see
 * HelpMessage.repeat), a message of higher or equal priority on screen, or a
 * low message during the cooldown.  Otherwise the box is laid out inside
 * the screen (y 0x50..0x17E, x 0..0x1FF), the blit made, the text drawn
 * once, the message marked shown, the pause and the sound started; returns
 * -1. */
static int32_t body_HelpMessageShow(int32_t msg, int32_t player, gaddr pos)
{
    HelpMessage *m = HelpMessageAt(msg);
    uint32_t *shown = GPTR(uint32_t, G_HELP_SHOWN);
    int32_t spacing, who, x, y, lines, height, box_h, bottom, width, left, timing;
    uint32_t done;
    gaddr blit;

    if (msg < 0)
        return 0;
    if (!(msg < I32(G_HELP_LIMIT)))
        return 0;
    if ((W32(G_MAIN_OPTIONS) & 0x4000) && (m->flags & 1))
        return 0;
    spacing = 8;
    if (I32(G_LOWRES) != 0)
        spacing = 0xC;
    if (I32(G_TEXT_LANGUAGE) == 1)
        spacing = 0xE;
    switch (m->repeat) {
    case 0:
        goto allowed;
    case 1:
        if (((int32_t)shown[msg] >> 4) != I32(G_EXIT_DEST_2))
            goto allowed;
        done = shown[msg] & 0xF;
        break;
    case 2:
        done = (uint32_t)((int32_t)shown[msg] >> (player & 31)) & 1;
        break;
    default:
        done = shown[msg];
        break;
    }
    if (done != 0)
        return 0;
allowed:
    if (I32(G_HELP_ACTIVE) != 0 && !(HelpMessageAt(I32(G_HELP_MSG))->priority < m->priority))
        return 0;
    if (msg < 0x1D || (uint32_t)(msg - 0x2C) < 2 || msg == 0x37 || msg == 0x50) {
        if (I32(G_GAME_STATE) != 0x8006 && I32(G_GAME_STATE) != 0x8003 && I32(G_HELP_COOLDOWN) > 0)
            return 0;
    }
    if (player > -1) {
        who = player;
    } else {
        who = 4;
        player = 0;
    }
    W32(G_HELP_BLIT_SLOT) = 0;
    if (pos != 0) {
        ViewWorldToScreenInt(0, &x, &y, GPTR(const float, pos));
        y = y + 0x3E;
    } else {
        x = GPTR(uint16_t, G_HUD_NUMBER_X_P)[player];
        y = 0x86;
    }
    if (m->line < 0)
        lines = TextMessageLines(m->text);
    else
        lines = 1;
    height = TextMessageHeight(m->text, m->line, spacing, 1.0f);
    box_h = height + 0x10;
    bottom = y + (box_h >> 1);
    if (bottom >= 0x17F) {
        y = y + 0x17E - bottom;
        bottom = 0x17E;
    } else if (bottom - box_h < 0x50) {
        y = y + 0x50 - (bottom - box_h);
        bottom = height + 0x60;
    }
    I32(G_HELP_Y) = 0x180 - y;
    width = HelpMessageWidth(player, msg) + 0x40;
    left = x - (width >> 1);
    if (left < 0) {
        x = x - left;
        left = 0;
    } else if (left + width >= 0x200) {
        x = x + 0x1FF - (left + width);
        left = 0x1FF - width;
    }
    I32(G_HELP_X) = x;
    blit = GPTR(uint32_t, G_HELP_BLITS)[W32(G_HELP_BLIT_SLOT)];
    if (blit != 0) {
        MBFreeBlit(blit);
        GPTR(uint32_t, G_HELP_BLITS)[W32(G_HELP_BLIT_SLOT)] = 0;
    }
    blit = MBAddBlitByName(GPTR(uint32_t, HELP_BLIT_NAMES)[who], (int16_t)left, bottom);
    GPTR(uint32_t, G_HELP_BLITS)[W32(G_HELP_BLIT_SLOT)] = blit;
    GVAR(int16_t, blit + 0xC) = (int16_t)width;
    GVAR(int16_t, GPTR(uint32_t, G_HELP_BLITS)[W32(G_HELP_BLIT_SLOT)] + 0xE) = (int16_t)box_h;
    GVAR(uint8_t, GPTR(uint32_t, G_HELP_BLITS)[W32(G_HELP_BLIT_SLOT)] + 5) = 0x40;
    GVAR(uint8_t, GPTR(uint32_t, G_HELP_BLITS)[W32(G_HELP_BLIT_SLOT)] + 4) = 0;
    W32(G_HELP_FONT) = 1;
    I32(G_HELP_PLAYER) = player;
    I32(G_HELP_MSG) = msg;
    W32(G_HELP_ACTIVE) = 1;
    W32(G_HELP_COLOUR) = GPTR(uint32_t, HELP_COLOURS)[who];
    I32(G_HELP_LEVEL) = PlayerAt(player)->level;
    HelpMessageDraw();
    I32(G_HELP_TIMER) = lines * 60 + 30;
    switch (m->repeat) {
    case 1:
        shown[msg] = ((uint32_t)I32(G_EXIT_DEST_2) << 4) | 0xF;
        break;
    case 0:
        break;
    case 2:
        shown[msg] = shown[msg] | (1u << (player & 31));
        break;
    default:
        shown[msg] = 0xFFFFFFFFu;
        break;
    }
    timing = m->timing;
    if (I32(G_GAME_STATE) == 0x8003 || I32(G_HELP_FORCED) != 0)
        timing = -1;
    if (timing == -1)
        I32(G_HELP_PAUSE) = 0x3C;
    else if (timing == 1)
        I32(G_HELP_PAUSE) = 0x1E;
    else
        I32(G_HELP_PAUSE) = 0;
    if (m->sound != 0) {
        if (msg == HELP_MSG_LEVEL_UP && I32(G_HELP_LEVEL) >= 10) {
            uint32_t sound;
            if (I32(G_HELP_LEVEL) < 99)
                sound = GPTR(uint32_t, HELP_LEVEL_SOUNDS)[PlayerAt(player)->character * 9 + I32(G_HELP_LEVEL) / 10 - 1];
            else
                sound = 0x101BF;
            gdl_call_i4(FN_MSL_SOUND_LEVEL, (uint32_t)player, sound, 0xFFFFFFFFu, 0);
        } else {
            gdl_call_i4(FN_MSL_SOUND_HELP, (uint32_t)player, (uint32_t)m->sound, 0xFFFFFFFFu, 0);
        }
        if (I32(G_GAME_MODE) == 3) {
            I32(G_HELP_COOLDOWN) = 0;
        } else if (I32(G_GAME_STATE) == 0x8003 || I32(G_GAME_STATE) == 0x8006) {
            I32(G_HELP_COOLDOWN) = 0x3C;
        } else {
            int32_t i = I32(G_HELP_COOLDOWN_INDEX);
            const int32_t *cool = GPTR(const int32_t, HELP_COOLDOWNS);
            I32(G_HELP_COOLDOWN) = cool[i];
            I32(G_HELP_COOLDOWN_INDEX) = i + 1;
            if (cool[i + 1] < 0)
                I32(G_HELP_COOLDOWN_INDEX) = i;
        }
    }
    return -1;
}

/* HelpMessageShow: takes the original's frame (0x48 bytes), so that callees run at the original's stack
 * pointer and leave their frame words where the original's callees leave them. */
int32_t HelpMessageShow(int32_t msg, int32_t player, gaddr pos)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gdl_guest_frame(0x48);
    int32_t r = body_HelpMessageShow(msg, player, pos);
    gdl_guest_frame_release();
    return r;
}

/* 0x8008B6F8  Per frame: count the cooldown down (not while paused); with
 * no player in play (states 1, 4, 5, 7) the shown message times out.  While
 * a message is shown its pause and timer run down by the fields of the
 * frame; at the end the blits are freed and the message ends, otherwise its
 * text is drawn again and the blit kept visible. */
static void body_HelpMessageUpdate(void)
{
    int32_t i;

    if (I32(G_PAUSED) == 0) {
        int32_t c = I32(G_HELP_COOLDOWN) - I32(G_FIELDS_THIS_FRAME);
        I32(G_HELP_COOLDOWN) = c;
        if (c < 0)
            I32(G_HELP_COOLDOWN) = 0;
    }
    for (i = 0; i < 4; i++) {
        int32_t s = PlayerAt(i)->state;
        if (s == 1 || s == 4 || s == 5 || s == 7)
            break;
    }
    if (i == 4)
        I32(G_HELP_TIMER) = 0;
    if (I32(G_HELP_ACTIVE) == 0)
        return;
    if (I32(G_PAUSED) != 0) {
        if (I32(G_HELP_TIMER) <= 0)
            return;
    } else {
        int32_t fields = I32(G_FIELDS_THIS_FRAME);
        int32_t t = I32(G_HELP_PAUSE) - fields;
        I32(G_HELP_PAUSE) = t;
        if (t < 0)
            I32(G_HELP_PAUSE) = 0;
        t = I32(G_HELP_TIMER) - fields;
        I32(G_HELP_TIMER) = t;
        if (t <= 0) {
            uint32_t *blits = GPTR(uint32_t, G_HELP_BLITS);
            MissilesNop4(4);
            for (i = 0; i < 3; i++) {
                if (blits[i] != 0) {
                    MBFreeBlit(blits[i]);
                    blits[i] = 0;
                }
            }
            W32(G_HELP_ACTIVE) = 0;
            W32(G_HELP_PAUSE) = 0;
            W32(G_HELP_FORCED) = 0;
            return;
        }
    }
    HelpMessageDraw();
    {
        gaddr blit = GPTR(uint32_t, G_HELP_BLITS)[W32(G_HELP_BLIT_SLOT)];
        if (blit != 0)
            GVAR(uint8_t, blit + 4) = 0;
    }
}

/* HelpMessageUpdate: takes the original's frame (0x20 bytes), so that callees run at the original's stack
 * pointer and leave their frame words where the original's callees leave them. */
void HelpMessageUpdate(void)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gdl_guest_frame(0x20);
    body_HelpMessageUpdate();
    gdl_guest_frame_release();
}

/* 0x8008B894 (unanalysed code, no callers)  Store `value` in the word at
 * 0x802019AC and return the value it had. */
uint32_t MissilesSwapWord19AC(uint32_t value)
{
    uint32_t old = W32(0x802019ACu);
    W32(0x802019ACu) = value;
    return old;
}

/* 0x8008B8A4 (unanalysed code, no callers)  Store `value` in the word at 0x802019B0. */
void MissilesSetWord19B0(uint32_t value)
{
    W32(0x802019B0u) = value;
}

/* 0x8008B8B0  Empty routine. */
void MissilesNop(void)
{
}

/* 0x8008B8B8  Empty routine (called with 4 when a help message ends, and
 * from many screens). */
void MissilesNop4(int32_t arg)
{
    (void)arg;
}

/* ======================================================================== */
/* missiles                                                                  */
/* ======================================================================== */

/* 0x8008B8C0  Clear the missile sets of the four players. */
void MissileSetsClear(void)
{
    OsMemset(GPTR(void, MSL_SETS), 0, 0x20);
}

/* 0x8008B8E8  Find the missile trees of a player record (+0 player, +8
 * character, +0x7A0 level) in the player's effects animation file: the
 * throw tree "<name>_THROW<c>" (c by level / 10), the "WEAP_HOLD_<colour>"
 * trees and "WEAP_THROW_<colour>" objects of the four colours, the
 * familiars; and the shared ones in the weapons and power-up trees.  A
 * missing throw tree is reported and makes it fail with FatalError. */
void MissileLoadPlayer(gaddr record)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x60);
    gaddr buf = frame + 0x10; /* char[0x20], names cut at 15 characters */
    const int32_t *rec = GPTR(const int32_t, record);
    int32_t index = rec[0];
    gaddr chr = MSL_CHAR_NAMES + (uint32_t)rec[2] * 0x14u;
    gaddr files = G_PLAYER_FILES + (uint32_t)index * PLAYER_FILES_STRIDE;
    gaddr file = W32(files + 0x38);
    int32_t model = I32(files + 0x24);
    uint32_t *set = GPTR(uint32_t, MSL_SETS + (uint32_t)index * 8u);
    gaddr name;
    int32_t k, obj;

    stack_word(frame, 0x30, 0);
    bridge(FN_MSL_SPRINTF, buf, 0x80131C30u /* "%s_THROW%c" */, chr,
           (uint32_t)(int32_t)GVAR(int8_t, chr + 4 + (uint32_t)(rec[0x7A0 / 4] / 10)), 0, 0, 0);
    set[0] = AtreeMatch(file, buf, 0);
    if (set[0] == 0) {
        bridge(FN_MSL_DEBUG_PRINTF, 0x80131C3Cu /* "Player Missile not found: %s" */, buf, 0, 0, 0, 0, 0);
        stack_word(frame, 0x30, 1);
    }
    set[1] = W32(chr + 0x10);
    for (k = 0, name = MSL_COLOUR_NAMES; k < 5; k++, name += 8) {
        uint32_t slot = (uint32_t)index * 0x14u + (uint32_t)k * 4u;
        if (GVAR(int8_t, name) == 0) {
            W32(MSL_HOLD_SETS + slot) = 0;
            obj = -1;
        } else {
            gaddr tree;
            bridge(FN_MSL_SPRINTF, buf, 0x80131C5Cu /* "WEAP_HOLD_%s" */, name, 0, 0, 0, 0);
            GVAR(uint8_t, buf + 0xF) = 0;
            tree = AtreeMatch(file, buf, 1);
            W32(MSL_HOLD_SETS + slot) = tree;
            bridge(FN_MSL_SPRINTF, buf, 0x80131C6Cu /* "WEAP_THROW_%s" */, name, 0, 0, 0, 0);
            GVAR(uint8_t, buf + 0xF) = 0;
            obj = MBOX_FindObject(buf, model, model, 1);
        }
        I32(MSL_THROW_OBJECTS + slot) = obj;
    }
    I32(G_STREAK_TEXTURE) = MBOX_FindTextureQuiet(0x80131C7Cu /* "WEP_STREAK" */, 0);
    W32(G_MSL_SUPERARROW) = AtreeMatch(W32(G_WEAPONS_TREE), 0x80131C88u, 1);
    W32(G_MSL_BOSSG_ELEC) = AtreeMatch(W32(G_WEAPONS_TREE), 0x80131C94u, 1);
    W32(G_MSL_BOSSG_ACID) = AtreeMatch(W32(G_WEAPONS_TREE), 0x80131CA0u, 1);
    if (W32(G_POWERUPS_TREE) != 0) {
        W32(G_MSL_PHOENIX) = AtreeMatch(W32(G_POWERUPS_TREE), 0x80131CACu, 1);
        W32(G_MSL_WINGS) = AtreeMatch(W32(G_POWERUPS_TREE), 0x80131CB4u, 1);
        W32(G_MSL_POJO) = AtreeMatch(W32(G_POWERUPS_TREE), 0x80131CBCu, 1);
        W32(G_MSL_BREATHE_F) = AtreeMatch(W32(G_POWERUPS_TREE), 0x80131CC4u, 1);
        W32(G_MSL_BREATHE_E) = AtreeMatch(W32(G_POWERUPS_TREE), 0x80131CD4u, 1);
        W32(G_MSL_BREATHE_A) = AtreeMatch(W32(G_POWERUPS_TREE), 0x80131CE4u, 1);
    } else {
        W32(G_MSL_PHOENIX) = 0;
        W32(G_MSL_WINGS) = 0;
        W32(G_MSL_POJO) = 0;
        W32(G_MSL_BREATHE_F) = 0;
        W32(G_MSL_BREATHE_E) = 0;
        W32(G_MSL_BREATHE_A) = 0;
    }
    W32(G_MSL_FW_SHIELD) = AtreeMatch(W32(G_WEAPONS_TREE), 0x80131CF4u, 1);
    W32(MSL_FAMILIARS + (uint32_t)index * 8u) = AtreeMatch(file, 0x80131D04u, 1);
    W32(MSL_FAMILIARS + (uint32_t)index * 8u + 4) = AtreeMatch(file, 0x80131D10u, 1);
    W32(MSL_FAMILIAR_SPIT + (uint32_t)index * 4u) = AtreeMatch(file, 0x80131D1Cu, 1);
    W32(MSL_PHOENIX_FBALL) = AtreeMatch(W32(G_WEAPONS_TREE), 0x80131D2Cu, 1);
    if (I32(frame + 0x30) != 0)
        bridge(FN_MSL_FATAL_ERROR, 0x80131D3Cu /* "InitPlayerMissiles failed. Errors: %d" */, W32(frame + 0x30), 0, 0, 0, 0, 0);
    gdl_guest_frame_release();
}

/* 0x8008BCD8  Find the three missile trees of creature kind `kind`
 * ("<KIND>_ARROW", "_BOMB", "_FBALL", upper case) in its level file; 0 when
 * the kind has no level file. */
void EnemyMissilesLoad(int32_t kind)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x50);
    gaddr buf = frame + 0x10; /* char[0x40] */
    int32_t k;

    for (k = 0; k < 3; k++) {
        gaddr slot = MSL_ENEMY_TREES + ((uint32_t)kind * 3u + (uint32_t)k) * 4u;
        gaddr file = W32(G_LEVEL_FILES + (uint32_t)kind * 4u);
        if (file == 0) {
            W32(slot) = 0;
            continue;
        }
        bridge(FN_MSL_SPRINTF, buf, 0x80131D64u /* "%s_%s" */, EnemyTypeName(kind), MSL_ENEMY_SUFFIX + (uint32_t)k * 8u,
               0, 0, 0);
        if (GVAR(int8_t, buf) != 0) {
            uint8_t *p = GPTR(uint8_t, buf);
            do {
                uint8_t c = *p;
                if (GVAR(uint8_t, G_CTYPE + (uint32_t)(int32_t)(int8_t)c) & 2)
                    *p = (uint8_t)(c - 0x20);
                else
                    *p = c;
                p++;
            } while ((int8_t)*p != 0);
        }
        W32(slot) = AtreeMatch(W32(G_LEVEL_FILES + (uint32_t)kind * 4u), buf, 0);
    }
    gdl_guest_frame_release();
}

/* 0x8008BE00  Turn the direction `v` into the launch velocity of an arc:
 * the horizontal part becomes a unit vector (when longer than 0.001), the
 * vertical one (v.y + rise) * speed / length + gravity / 2 * length * arc,
 * all times arc. */
static void body_MissileAimArc(float *v, float speed, float arc, float gravity, float rise)
{
    float len = ApproxLength2D(v[0], v[2]);
    float inv = 1.0f;
    float t, s, x, z, half, y;

    /* every FP instruction reports at its raw PC in raw order (precise FP, p8c) */
    if (gfp_lt(F_0_001, len, 0x8008BE4Cu))
        inv = gfp_div(1.0f, len, 0x8008BE54u);
    t = gfp_mul(len, arc, 0x8008BE58u);
    s = gfp_mul(speed, inv, 0x8008BE5Cu);
    x = gfp_mul(v[0], inv, 0x8008BE64u);
    half = gfp_mul(gfp_mul(gravity, 0.5f, 0x8008BE70u), t, 0x8008BE78u);
    y = gfp_add(v[1], rise, 0x8008BE84u);
    z = gfp_mul(v[2], inv, 0x8008BE88u);
    y = gfp_mul(gfp_madd(y, s, half, 0x8008BE8Cu), arc, 0x8008BE90u);
    v[0] = x;
    v[2] = z;
    v[1] = y;
}

/* MissileAimArc: takes the original's frame (0x30 bytes), so that callees run at the original's stack
 * pointer and leave their frame words where the original's callees leave them. */
void MissileAimArc(float *v, float speed, float arc, float gravity, float rise)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gdl_guest_frame(0x30);
    body_MissileAimArc(v, speed, arc, gravity, rise);
    gdl_guest_frame_release();
}

/* 0x8008BEBC  Start a missile effect from tree `tree` at `pos`: velocity
 * dir * def speed (a zero velocity is a fatal error), the definition's
 * acceleration, lifetime, radius (x1.8 and the node scaled with flag
 * 0x2000000), sounds and element (the elemental shots 0x480000 of element 5
 * change it: 0 for the side shots of a volley, else 6, or 7 with 0x400000),
 * damage and mode bits.  `owner` is player + 1 (0: an enemy): a player's
 * missile hits creatures and objects by the level's flags and gets the
 * coloured streak.  Returns the effect id. */
int32_t MissileLaunch(int32_t owner, gaddr pos, gaddr dir, float damage, uint32_t flags, gaddr def,
                      gaddr tree, int32_t volley, uint32_t build)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x50);
    gaddr vel = frame + 0x18;
    float *v = GPTR(float, vel);
    const float *d = GPTR(const float, dir);
    int32_t element = I32(def + MSD_ELEMENT);
    float radius;
    int32_t id;

    if ((flags & 0x480000) && element == 5) {
        if (volley != 0) {
            element = 0;
        } else {
            element = 6;
            if (flags & 0x400000)
                element = 7;
        }
    }
    /* every FP instruction reports at its raw PC in raw order (precise FP, p8c) */
    v[0] = gfp_mul(d[0], F32(def + MSD_SPEED), 0x8008BF3Cu);
    v[1] = gfp_mul(d[1], F32(def + MSD_SPEED), 0x8008BF4Cu);
    {
        const float yy = gfp_mul(v[1], v[1], 0x8008BF54u);
        const float z = gfp_mul(d[2], F32(def + MSD_SPEED), 0x8008BF60u);
        const float xy = gfp_madd(v[0], v[0], yy, 0x8008BF64u);
        float len2;
        v[2] = z; /* stored after the first MADD.S */
        len2 = gfp_madd(z, z, xy, 0x8008BF78u);
        if (gfp_lt(len2, F_0_001, 0x8008BF7Cu))
            bridge(FN_MSL_FATAL_ERROR, 0x80131D6Cu /* "ERROR: ZERO LENGTH MISSILE VEL" */, 0, 0, 0, 0, 0, 0);
    }
    if (owner > 0) {
        uint32_t level_flags = W32(W32(G_LEVEL_INFO));
        if (level_flags & 1)
            build |= 0x200F;
        else if (level_flags & 2)
            build |= 0xF;
        else
            build |= 0xE;
        if (flags & 0x100000)
            build &= ~4u;
    } else {
        build |= 0x150F;
    }
    if (gfp_eq(F32(def + MSD_ACCEL), 0.0f, 0x8008BFE8u) && gfp_eq(F32(def + MSD_ACCEL + 4), 0.0f, 0x8008BFF8u) &&
        gfp_eq(F32(def + MSD_ACCEL + 8), 0.0f, 0x8008C008u))
        build |= 0x20000;
    id = EffectCreate(tree, pos, 5.0f, build | 0x1000000, 0);
    radius = F32(def + MSD_RADIUS);
    if (flags & 0x2000000)
        radius = gfp_mul(radius, F_1_8, 0x8008C058u);
    EffectSetMotion(id, vel, def + MSD_ACCEL, F32(def + MSD_LIFETIME), radius);
    EffectSetSoundUser(id, I32(def + MSD_SOUND), W32(def + MSD_SOUND_B), (uint32_t)element);
    EffectSetParams(id, damage, flags | W32(def + MSD_MODE), F32(def + MSD_AREA), 0.0f, owner);
    if (flags & 0x2000000)
        EffectSetScale(id, F_1_8, F_1_8, F_1_8);
    if (owner > 0) {
        uint32_t colour, width;
        if (flags & 0x100000) {
            colour = 0xFFFFFF;
            width = 0x40;
        } else {
            colour = W32(MSL_STREAK_COLOURS + (uint32_t)(owner - 1) * 4u);
            width = W32(MSL_STREAK_WIDTHS + W32(PlayerAddr(owner - 1) + 4) * 4u);
        }
        bridge(FN_MSL_STREAK, (uint32_t)id, W32(G_STREAK_TEXTURE), colour, width, 2, 0,
               W32(W32(G_PLAYER_DATA + (uint32_t)(owner - 1) * 4u) + 0x88));
    }
    gdl_guest_frame_release();
    return id;
}

/* 0x8008C1A4  Fire the missile volley of a player along `dir` (scaled by
 * `speed` and turned into an arc when speed > 0) with strength `power`.
 * flags: low four bits: level of the shot (damage x1.5 when > 0, picks the
 * held-weapon object), 0x100000 super shot, 0x300000 skips the world test,
 * 0x480000 a volley of three (0x400000: five) fanned shots.  The shot starts
 * at the player position plus the weapon offset of `mode` (1, 2: the
 * character data offsets, power-up 0x400: the shield offset).  A first hit
 * on the world ends it with a spark; a first hit on an object damages it
 * and rewards the player (MissileHitObject) and ends it unless super.
 * Returns the number of shots started (ids in MSL_LAST_LAUNCH) or -1. */
int32_t MissileFirePlayer(gaddr player, gaddr dir, float speed, float power, uint32_t flags, int32_t mode)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0xF8);
    gaddr start = frame + 0x28, target = frame + 0x38, fan = frame + 0x48, hit = frame + 0x58;
    float *s = GPTR(float, start), *t = GPTR(float, target), *f = GPTR(float, fan);
    float *d = GPTR(float, dir);
    const float *pf = GPTR(const float, player);
    const int32_t *pi = GPTR(const int32_t, player);
    int32_t index = pi[0];
    gaddr set = MSL_SETS + (uint32_t)index * 8u;
    uint32_t build = 0, node_flags = W32(set + 4);
    int32_t special = 0, level = (int32_t)(flags & 0xF);
    gaddr def, tree, out;
    float damage;
    int32_t i, id;

    if (pi[0xFC / 4] & 0x8000) {
        def = MSL_DEF_ELEC;
        special = 1;
    } else if (pi[0xFC / 4] & 0x4000) {
        def = MSL_DEF_ACID;
        special = 1;
    } else if (flags & 0x100000) {
        def = MSL_DEF_SUPER;
        special = 1;
    } else {
        def = MSL_DEFS + (uint32_t)pi[1] * MSL_DEF_STRIDE;
    }
    damage = F32(def + MSD_DAMAGE) * power;
    if (level > 0)
        damage = damage * 1.5f;
    if (pi[0xFC / 4] & 0x400)
        MatRotateVec2(GPTR(const float, MSL_SHIELD_OFFSET), s, pf + 4);
    else if (mode == 1)
        MatRotateVec2(GPTR(const float, W32(G_PLAYER_DATA + (uint32_t)index * 4u) + 0x58), s, pf + 4);
    else if (mode == 2)
        MatRotateVec2(GPTR(const float, W32(G_PLAYER_DATA + (uint32_t)index * 4u) + 0x64), s, pf + 4);
    else {
        W32(start) = 0;
        W32(start + 4) = 0;
        W32(start + 8) = 0;
    }
    s[0] = pf[0x50 / 4] + s[0];
    s[1] = pf[0x54 / 4] + s[1];
    s[2] = pf[0x58 / 4] + s[2];
    t[0] = (d[0] + d[0]) + s[0];
    t[1] = (d[1] + d[1]) + s[1];
    t[2] = (d[2] + d[2]) + s[2];
    if (!(flags & 0x300000) && CollTraceAll(start, target, hit, W32(def + MSD_RADIUS)) != 0) {
        EffectStartSpark(hit, flags);
        gdl_guest_frame_release();
        return -1;
    }
    {
        gdl_guest_regs r = bridge(FN_MSL_OBJECT_TRACE, start, target, hit, W32(def + MSD_RADIUS), 2, 0, (uint32_t)index);
        gaddr object = r.v0;
        if (object != 0) {
            gdl_guest_regs q = { { object, gdl_fbits(damage), flags, 0 } };
            float result;
            gdl_guest_call(FN_MSL_OBJECT_DAMAGE, &q);
            result = gdl_bits_float(q.f0);
            if (0.0f <= result) {
                int32_t killed = result == 0.0f;
                MissileHitObject(player, object, killed);
                EffectStartHitPlain(hit, flags, killed);
            } else {
                EffectStartSpark(hit, flags);
            }
            if (!(flags & 0x100000)) {
                gdl_guest_frame_release();
                return -1;
            }
        } else if (!(flags & 0x100000) && 0.0f < speed) {
            d[0] = d[0] * speed;
            d[1] = d[1] * speed;
            d[2] = d[2] * speed;
            MissileAimArc(d, F32(def + MSD_SPEED), F32(def + MSD_ARC), F32(def + MSD_LIFETIME), -0.5f);
        }
    }
    if (pi[0xFC / 4] & 0x8000) {
        tree = W32(G_MSL_BOSSG_ELEC);
        node_flags = 0x3000000;
        build |= 0x10000;
    } else if (pi[0xFC / 4] & 0x4000) {
        tree = W32(G_MSL_BOSSG_ACID);
        node_flags = 0x3000000;
        build |= 0x10000;
    } else if (pi[0xFC / 4] & 0x400) {
        tree = W32(MSL_PHOENIX_FBALL);
        build |= 0x10000;
    } else if (flags & 0x100000) {
        tree = W32(G_MSL_SUPERARROW);
    } else {
        tree = W32(set);
    }
    out = MSL_LAST_LAUNCH;
    for (i = 0; i < 5; i++) {
        float *cs = GPTR(float, frame + 0x68), *sn = GPTR(float, frame + 0x80);
        int32_t k;
        gaddr effect;

        for (k = 0; k < 5; k++) {
            W32(frame + 0x68 + 4 * (uint32_t)k) = W32(MSL_FAN_COS + 4 * (uint32_t)k);
        }
        for (k = 0; k < 5; k++) {
            W32(frame + 0x80 + 4 * (uint32_t)k) = W32(MSL_FAN_SIN + 4 * (uint32_t)k);
        }
        if (i > 0 && (flags & 0x480000) == 0)
            break;
        if (i >= 3 && (flags & 0x400000) == 0)
            break;
        f[1] = d[1];
        f[0] = d[0] * cs[i] + d[2] * sn[i];
        f[2] = -d[0] * sn[i] + d[2] * cs[i];
        if ((pi[1] == 2 || pi[1] == 6) && I32(MSL_THROW_OBJECTS + (uint32_t)level * 4u + (uint32_t)index * 0x14u) >= 0
            && special == 0)
            tree = W32(G_EFFECT_DEFS);
        id = MissileLaunch(pi[0] + 1, target, fan, damage, flags, def, tree, i, build);
        effect = G_EFFECTS + (uint32_t)id * 0xD8u;
        if (special == 0 && I32(MSL_THROW_OBJECTS + (uint32_t)level * 4u + (uint32_t)pi[0] * 0x14u) >= 0) {
            uint32_t nf = level == 1 ? 0x881880u : 0x81880u;
            if (pi[1] == 2 || pi[1] == 6)
                nf |= 0x3000000;
            W32(effect + 0xD0) = MBNewObjectNode(I32(MSL_THROW_OBJECTS + (uint32_t)level * 4u + (uint32_t)pi[0] * 0x14u),
                                                 0, W32(effect), nf);
        }
        if (id >= 0) {
            if (node_flags != 0)
                MBNodeSetFlags(W32(W32(effect) + 0x1C), node_flags, 2);
            if (1.0f < power)
                EffectSetScale(id, power, power, power);
        }
        I32(out) = id;
        out += 4;
    }
    gdl_guest_frame_release();
    return i;
}

/* 0x8008C8F0  Throw missile `type` (0 arrow, 1 bomb, 2 fireball) of
 * creature `creature` from `from` at `target`.  Fireballs fly straight;
 * the others take an arc whose rise grows with the game speed (clamped to
 * 2; above 1.5 they also fly faster).  Nothing is thrown (returns 0) when
 * the kind has no tree for the type (reported), when the target is not
 * within 45 degrees of the creature's facing, or when the first three
 * velocity lengths hit the world or an object.  The start point is raised
 * by a kind-dependent amount (kind 17 starts two steps ahead, kind 23 bombs
 * 2.5 behind, kind 24 has no rise and special flags).  Returns 1 after a
 * launch. */
int32_t MissileLaunchEnemy(gaddr creature, gaddr target, gaddr from, int32_t type)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0xA0);
    gaddr dvec = frame + 0x28, start = frame + 0x38, end = frame + 0x48, unit = frame + 0x58;
    float *d = GPTR(float, dvec), *p = GPTR(float, start), *q = GPTR(float, end), *u = GPTR(float, unit);
    const float *tg = GPTR(const float, target), *fr = GPTR(const float, from);
    const float *cf = GPTR(const float, creature);
    int32_t kind = I32(creature);
    gaddr def = MSL_ENEMY_DEFS + (uint32_t)type * MSL_DEF_STRIDE + (uint32_t)kind * 0x9Cu;
    gaddr tree = W32(MSL_ENEMY_TREES + ((uint32_t)kind * 3u + (uint32_t)type) * 4u);
    uint32_t special = 0, eflags;
    float game, speed, arc, rise, lift, damage;
    int32_t id;

    if (tree == 0) {
        bridge(FN_MSL_DEBUG_PRINTF, 0x80131DB4u /* "ENEMY %d HAS NO MISSILE TYPE %d" */, (uint32_t)kind, (uint32_t)type,
               0, 0, 0, 0);
        gdl_guest_frame_release();
        return 0;
    }
    /* every FP instruction reports at its raw PC in raw order (precise FP, p8c) */
    game = F32(G_PACE_SPEED);
    speed = F32(def + MSD_SPEED);
    if (!gfp_lt(game, 2.0f, 0x8008C9CCu))
        game = 2.0f;
    if (gfp_lt(1.5f, game, 0x8008C9D4u)) {
        speed = gfp_mul(speed, gfp_sub(game, 0.5f, 0x8008C9E8u), 0x8008C9ECu);
        arc = gfp_div(1.0f, speed, 0x8008C9FCu);
    } else {
        arc = F32(def + MSD_ARC);
    }
    d[0] = gfp_sub(tg[0], fr[0], 0x8008CA0Cu);
    d[1] = gfp_sub(tg[1], fr[1], 0x8008CA1Cu);
    d[2] = gfp_sub(tg[2], fr[2], 0x8008CA2Cu);
    if (type == 2) {
        VecNormalizeApprox(d);
    } else {
        float r = RandFloat(5.0f);
        const float slow = gfp_sub(2.0f, game, 0x8008CA60u);
        const float jitter = gfp_add(r, -2.5f, 0x8008CA6Cu);
        rise = gfp_madd(slow, jitter, -3.5f, 0x8008CA80u);
        if (type == 1)
            rise = gfp_sub(rise, 2.0f, 0x8008CA84u);
        MissileAimArc(d, speed, arc, F32(def + MSD_LIFETIME), rise);
    }
    if (gfp_lt(d[1], 0.0f, 0x8008CAA8u))
        d[1] = 0.0f;
    u[0] = d[0];
    u[1] = d[1];
    u[2] = d[2];
    VecNormalizeXZApprox(u);
    if (gfp_lt(gfp_madd(u[0], cf[0x20 / 4], gfp_mul(u[2], cf[0x28 / 4], 0x8008CADCu), 0x8008CAF4u), F_0_707, 0x8008CAF8u)) {
        gdl_guest_frame_release();
        return 0;
    }
    p[0] = fr[0];
    p[1] = fr[1];
    p[2] = fr[2];
    eflags = W32(creature + 0xAC);
    lift = type == 2 ? 0.0f : 2.5f;
    switch (kind) {
    case 4:
        if (type == 0)
            lift = 1.5f;
        break;
    case 7:
        if (type == 2)
            lift = 1.5f;
        break;
    case 13:
        if (type == 0)
            lift = 1.0f;
        break;
    case 14:
        if (type == 2)
            lift = 1.0f;
        else if (type == 0)
            lift = 1.5f;
        break;
    case 17: {
        const float x = gfp_add(p[0], gfp_add(d[0], d[0], 0x8008CBB8u), 0x8008CBC0u);
        const float z = gfp_add(p[2], gfp_add(d[2], d[2], 0x8008CBC8u), 0x8008CBD0u);
        lift = 2.0f;
        p[0] = x; /* both stored after the four additions */
        p[2] = z;
        break;
    }
    case 23:
        if (type == 0) {
            lift = 0.0f;
        } else if (type == 1) {
            const float x = gfp_nmsub(d[0], 2.5f, p[0], 0x8008CC14u); /* NMSUB.S: p - d * 2.5 */
            const float z = gfp_nmsub(d[2], 2.5f, p[2], 0x8008CC18u);
            lift = 0.0f;
            p[0] = x;
            p[2] = z;
        }
        break;
    case 24:
        special |= 0x8000000;
        eflags |= 0x100000;
        lift = 0.0f;
        break;
    default:
        break;
    }
    {
        const float x = gfp_madd(d[0], 3.0f, p[0], 0x8008CC64u);
        const float y = gfp_add(p[1], lift, 0x8008CC68u);
        q[0] = x;
        q[2] = gfp_madd(d[2], 3.0f, p[2], 0x8008CC78u);
        q[1] = gfp_madd(d[1], 3.0f, y, 0x8008CC80u);
        p[1] = y; /* stored after the third MADD.S */
    }
    if (CollTraceAll(start, end, 0, W32(def + MSD_RADIUS)) != 0) {
        gdl_guest_frame_release();
        return 0;
    }
    if (bridge(FN_MSL_OBJECT_TRACE, start, end, 0, W32(def + MSD_RADIUS), 2, 0, 0xFFFFFFFFu).v0 != 0) {
        gdl_guest_frame_release();
        return 0;
    }
    damage = F32(def + MSD_DAMAGE);
    if (gfp_lt(F32(G_ENEMY_SPEED), 1.0f, 0x8008CCDCu))
        damage = gfp_mul(damage, 0.5f, 0x8008CCF0u);
    if (type == 0)
        eflags |= 0x20000;
    if (type == 2)
        eflags |= 0x40000;
    id = MissileLaunch(0, end, dvec, damage, eflags, def, tree, 0, special);
    if (gfp_lt(F32(G_ENEMY_SPEED), 1.0f, 0x8008CD40u)) {
        float k = F32(G_ENEMY_SPEED);
        EffectSetScale(id, k, k, k);
    }
    gdl_guest_frame_release();
    (void)cf;
    return 1;
}

/* 0x8008CD94  Does the segment a..b pass through the upright cylinder at
 * `centre` (radius, half height)?  The closest point of the segment
 * (approximate distance) must lie within the radius horizontally and the
 * half height vertically.  With `side`, a centre within the radius of a
 * also needs the segment to point toward it (horizontal dot product not
 * below -0.01; a zero-length segment only from a centre on a).  On a hit
 * the closest point goes to `out` (if given); returns 1, else 0. */
int32_t MissileSegmentHit(gaddr centre, gaddr a, gaddr b, gaddr out, float radius, float height, int32_t side)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x68);
    gaddr closest = frame + 0x10;
    const float *c = GPTR(const float, centre), *pa = GPTR(const float, a), *pb = GPTR(const float, b);
    float *cl = GPTR(float, closest);
    float dist, dx, dy, dz, n1, n2;
    float v1[3], v2[3];
    int32_t result = 0;

    dist = PointSegmentDistApprox(c, pa, pb, closest);
    if (radius + height < dist)
        goto done;
    dx = cl[0] - c[0];
    dy = cl[1] - c[1];
    dz = cl[2] - c[2];
    if (radius < ApproxLength2D(dx, dz))
        goto done;
    if (height < __builtin_fabsf(dy))
        goto done;
    if (side != 0) {
        v1[0] = c[0] - pa[0];
        v1[1] = 0.0f;
        v1[2] = c[2] - pa[2];
        n1 = VecNormalizeXZApprox(v1);
        if (n1 <= radius) {
            v2[0] = pb[0] - pa[0];
            v2[1] = 0.0f;
            v2[2] = pb[2] - pa[2];
            n2 = VecNormalizeXZApprox(v2);
            if (n1 < F_0_001) {
                if (!(n2 < F_0_001))
                    goto done;
            } else if (v2[0] * v1[0] + v2[2] * v1[2] < F_M0_01) {
                goto done;
            }
        }
    }
    if (out != 0) {
        float *o = GPTR(float, out);
        o[0] = cl[0];
        o[1] = cl[1];
        o[2] = cl[2];
    }
    result = 1;
done:
    gdl_guest_frame_release();
    return result;
}

/* 0x8008CF50  The first player in play (state 1, not protected until
 * G_GAME_TIME reaches its +0x874) whose cylinder (+0x50, radius + +0x7E0,
 * height radius + +0x7E4) the segment from..to passes; the hit point to
 * `hit`.  Returns the player record or 0. */
static gaddr body_MissileTracePlayers(gaddr from, gaddr to, gaddr hit, float radius)
{
    int32_t i;

    for (i = 0; i < 4; i++) {
        gaddr p = PlayerAddr(i);
        if (I32(p + 0xC8) != 1)
            continue;
        if (F32(G_GAME_TIME) < F32(p + 0x874))
            continue;
        if (MissileSegmentHit(p + 0x50, from, to, hit, radius + F32(p + 0x7E0), radius + F32(p + 0x7E4), 0) != 0)
            return p;
    }
    return 0;
}

/* MissileTracePlayers: takes the original's frame (0x48 bytes), so that callees run at the original's stack
 * pointer and leave their frame words where the original's callees leave them. */
gaddr MissileTracePlayers(gaddr from, gaddr to, gaddr hit, float radius)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    gdl_guest_frame(0x48);
    gaddr r = body_MissileTracePlayers(from, to, hit, radius);
    gdl_guest_frame_release();
    return r;
}

/* 0x8008D034  The first of the 25 creatures (in use: +0x9C 1 or 8; with
 * `timed`, not protected until G_GAME_TIME reaches its +0x290 + slot * 4)
 * whose cylinder (+0x48, radius + +0x21C, height radius + +0x220) the
 * segment from..to passes, after a quick test around `to`.  Returns the
 * creature number or -1. */
static int32_t body_MissileTraceCreatures(gaddr from, gaddr to, gaddr hit, float radius, int32_t slot, int32_t timed)
{
    const float *f = GPTR(const float, from), *t = GPTR(const float, to);
    float dz = t[2] - f[2], dy = t[1] - f[1], dx = t[0] - f[0];
    float dz2 = dz * dz, dy2 = dy * dy;
    float dxz2 = dx * dx + dz2;
    int32_t i;

    for (i = 0; i < 25; i++) {
        gaddr c = G_CREATURES + (uint32_t)i * CREATURE_RECORD_STRIDE;
        int32_t st = I32(c + 0x9C);
        float ex, ez, r, h, near, far;

        if (st != 1 && st != 8)
            continue;
        if (timed != 0 && F32(G_GAME_TIME) < F32(c + 0x290 + (uint32_t)slot * 4u))
            continue;
        ex = F32(c + 0x48) - t[0];
        ez = F32(c + 0x50) - t[2];
        r = radius + F32(c + 0x21C);
        far = ez * ez;
        h = radius + F32(c + 0x220);
        near = r * r + dxz2;
        far = ex * ex + far;
        if (near < far)
            continue;
        if (h + dy2 < F32(c + 0x4C) - t[1])
            continue;
        if (MissileSegmentHit(c + 0x48, from, to, hit, r, h, 0) != 0)
            return i;
    }
    return -1;
}

/* MissileTraceCreatures: takes the original's frame (0x60 bytes), so that callees run at the original's stack
 * pointer and leave their frame words where the original's callees leave them. */
int32_t MissileTraceCreatures(gaddr from, gaddr to, gaddr hit, float radius, int32_t slot, int32_t timed)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gdl_guest_frame(0x60);
    int32_t r = body_MissileTraceCreatures(from, to, hit, radius, slot, timed);
    gdl_guest_frame_release();
    return r;
}

/* 0x8008D1D0  The player a cast belongs to by the low four bits of its
 * flags: 1 -> 2, 2 -> 1, 3 -> 0, 4 -> 3, others -1. */
int32_t MissileOwnerFromFlags(uint32_t flags)
{
    switch (flags & 0xF) {
    case 1: return 2;
    case 2: return 1;
    case 3: return 0;
    case 4: return 3;
    default: return -1;
    }
}

/* 0x8008D234  Adjust damage `*amount` of element `*flags & 0xF` (1..4) by
 * the armour bits: flag 0x100000 turns more than 1 into a heal of 1 (-1),
 * else 0; 0x10000 makes it 0; 0x40000 removes the element bits 0x70 and
 * 0x10000 from *flags.  A positive amount is x0.8 when the armour resists
 * the element (bit 1, 2, 4, 8), 0 when it is immune (0x100, 0x200, 0x300,
 * 0x400), x1.2 when it is weak to it.  Unless *flags has 0x300, a positive
 * amount is then reduced by `resist` (0 when not above it) and a
 * non-positive one negated. */
void DamageAdjust(float *amount, uint32_t *flags, uint32_t armour, float resist)
{
    /* precise FP contract (math/fp_precise_single.h): every compare, multiply and the subtraction is reported at its PC; at a
     * trap v0 (the value the branch delay slots left), v1 (the element), a3 (the flags word) and f0 (the constant of the
     * instruction) / f2 (0.0) are published */
    FpBank b;
    uint32_t f = *flags;
    uint32_t element = f & 0xF;
    float a = *amount;
    uint32_t weak;

    fpb_begin(&b, 0x5u, 0x8Cu);
    fpb_gw(&b, 7, f);
    fpb_gw(&b, 3, element);
    if (armour & 0x100000) {
        fpb_gw(&b, 2, armour & 0x100000);
        fpb_f(&b, 0, 1.0f);
        if (fpb_c_lt(&b, 1.0f, a, 0x8008D258u)) {
            *amount = -1.0f;
            return;
        }
        *amount = 0.0f;
        return;
    }
    if (armour & 0x10000) {
        *amount = 0.0f;
        return;
    }
    fpb_gw(&b, 2, 0xFFFE0000u);
    if (armour & 0x40000) {
        *flags = f & 0xFFFEFF8Fu;
        fpb_gw(&b, 2, f & 0xFFFEFF8Fu);
    }
    fpb_f(&b, 2, 0.0f);
    if (fpb_c_lt(&b, 0.0f, a, 0x8008D2A8u)) {
        switch (element) {
        case 1:
            fpb_gw(&b, 2, armour & 0x100);
            if (armour & 1) {
                fpb_f(&b, 0, F_0_8);
                a = fpb_mul(&b, 1, a, F_0_8, 0x8008D304u);
            }
            if (armour & 0x100)
                a = 0.0f;
            weak = armour & 0x202;
            break;
        case 2:
            fpb_gw(&b, 2, armour & 0x200);
            if (armour & 2) {
                fpb_f(&b, 0, F_0_8);
                a = fpb_mul(&b, 1, a, F_0_8, 0x8008D32Cu);
            }
            if (armour & 0x200)
                a = 0.0f;
            weak = armour & 0x101;
            break;
        case 3:
            fpb_gw(&b, 2, armour & 0x300);
            if (armour & 4) {
                fpb_f(&b, 0, F_0_8);
                a = fpb_mul(&b, 1, a, F_0_8, 0x8008D354u);
            }
            if (armour & 0x300)
                a = 0.0f;
            weak = armour & 0x408;
            break;
        case 4:
            fpb_gw(&b, 2, armour & 0x400);
            if (armour & 8) {
                fpb_f(&b, 0, F_0_8);
                a = fpb_mul(&b, 1, a, F_0_8, 0x8008D378u);
            }
            if (armour & 0x400)
                a = 0.0f;
            weak = armour & 0x304;
            break;
        default:
            weak = 0;
            break;
        }
        if (weak != 0) {
            fpb_gw(&b, 2, weak);
            fpb_f(&b, 0, F_1_2);
            a = fpb_mul(&b, 1, a, F_1_2, 0x8008D398u);
        }
    }
    if ((*flags & 0x300) == 0) {
        fpb_gw(&b, 2, 0);
        fpb_f(&b, 0, 0.0f);
        if (fpb_c_lt(&b, 0.0f, a, 0x8008D3B0u)) {
            if (fpb_c_le(&b, a, resist, 0x8008D3BCu))
                a = 0.0f;
            else
                a = fpb_sub(&b, 1, a, resist, 0x8008D3C4u);
        } else {
            a = -a;
        }
    }
    *amount = a;
}

/* 0x8008D3D4  Reward player record `player` for a missile hit on object
 * record `object` (killed: the hit destroyed it).  A kind-1 object of
 * subkind 4 not yet counting down (+0xAE <= 0) is a magic potion: the
 * player casts at its position (power 0.8, the object's flags), help
 * message 0xE is shown and the object freed.  A kind-3 object (generator)
 * gives gold and experience by its definition index (-2, -3 and other
 * negative indices are 1, 2, 0); a kill also counts at +0x1D0 and clears
 * +0x8C4. */
void MissileHitObject(gaddr player, gaddr object, int32_t killed)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    int32_t *p = GPTR(int32_t, player);
    gaddr def = W32(object);
    int32_t kind = I32(def);
    gaddr frame = gdl_guest_frame(0x48);

    if (kind == 1) {
        if (GVAR(int16_t, object + 0xAE) > 0)
            goto done;
        if (I32(def + 4) != 4)
            goto done;
        F32(frame + 0x18) = F32(object + 0x3C);
        F32(frame + 0x1C) = F32(object + 0x40);
        F32(frame + 0x20) = F32(object + 0x44);
        F32(frame + 0x28) = F32(player + 0x44);
        F32(frame + 0x2C) = F32(player + 0x48);
        F32(frame + 0x30) = F32(player + 0x4C);
        stack_word(frame, 0x10, 0);
        PlayerMagicAttack(p[0], frame + 0x18, F_0_8, W32(def + 0x3C), 0);
        HelpMessageShow(0xE, p[0], frame + 0x28);
        ItemFree(object);
    } else if (kind == 3) {
        int32_t k;
        if (killed != 0) {
            int32_t n = p[0x1D0 / 4];
            p[0x8C4 / 4] = 0;
            p[0x1D0 / 4] = n + 1;
        }
        PlayerAddGold(p[0], CharTableB(object, killed));
        k = GVAR(int16_t, object + 0xC4);
        if (k == -2)
            k = 1;
        else if (k == -3)
            k = 2;
        else if (!(-1 < k))
            k = 0;
        PlayerXpGain(p[0], I32((killed != 0 ? MSL_XP_OBJECT_KILL : MSL_XP_OBJECT) + (uint32_t)k * 4u), 0);
    }
done:
    gdl_guest_frame_release();
}

/* 0x8008D538  Reward player record `player` for hitting creature record
 * `creature` with a hit of type 1 or 8 (others give nothing), unless the
 * creature belongs to the current level (+0 == G_LEVEL_STATE) and
 * G_BOSS_FOLLOW is clear.  A creature with +0x2B4 == 0 counts hits at
 * player +0x8C4: from the sixth, while the common items load (level < 0),
 * help message 0x16 is shown.  Gold by CharTableA, experience by the
 * creature kind (-2, -3, other negative: 1, 2, 0) from the object or, with
 * `magic`, the magic tables (kind 1). */
static void body_MissileHitCreature(gaddr player, gaddr creature, int32_t type, int32_t killed, int32_t magic)
{
    int32_t *p = GPTR(int32_t, player);
    int32_t level = I32(G_LEVEL_STATE);
    int32_t k;

    if (I32(creature) == level && I32(G_BOSS_FOLLOW) == 0)
        return;
    if (type != 1 && type != 8)
        return;
    if (GVAR(int16_t, creature + 0x2B4) == 0) {
        int32_t n = p[0x8C4 / 4] + 1;
        p[0x8C4 / 4] = n;
        if (n >= 6 && level < 0)
            HelpMessageShow(0x16, p[0], player + 0x44);
    }
    k = I32(creature);
    if (k == -2)
        k = 1;
    else if (k == -3)
        k = 2;
    else if (!(-1 < k))
        k = 0;
    PlayerAddGold(p[0], CharTableA(creature, killed));
    if (magic != 0)
        PlayerXpGain(p[0], I32((killed != 0 ? MSL_XP_MAGIC_KILL : MSL_XP_MAGIC) + (uint32_t)k * 4u), 1);
    else
        PlayerXpGain(p[0], I32((killed != 0 ? MSL_XP_OBJECT_KILL : MSL_XP_OBJECT) + (uint32_t)k * 4u), 0);
}

/* MissileHitCreature: takes the original's frame (0x28 bytes), so that callees run at the original's stack
 * pointer and leave their frame words where the original's callees leave them. */
void MissileHitCreature(gaddr player, gaddr creature, int32_t type, int32_t killed, int32_t magic)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    gdl_guest_frame(0x28);
    body_MissileHitCreature(player, creature, type, killed, magic);
    gdl_guest_frame_release();
}

/* 0x8008D6B8  Operator screens: print `value` (ticks) as minutes ":" seconds
 * on line `y`, the minutes right-aligned before column x. */
static void body_DrawMinutesSeconds(uint32_t value, int32_t x, int32_t y)
{
    uint32_t minutes = (value / 60) & 0xFFFF;

    gdl_call_i4(FN_MSL_VIDEO_NUMBER, minutes, (uint32_t)(x - 3), 3, (uint32_t)y);
    gdl_call_i4(FN_MSL_VIDEO_TEXT, STR_MSL_COLON, (uint32_t)y, 0, 0);
    gdl_call_i4(FN_MSL_VIDEO_NUMBER, (value - minutes * 60) & 0xFFFF, 2, 0, (uint32_t)y);
}

/* DrawMinutesSeconds: takes the original's frame (0x20 bytes), so that callees run at the original's stack
 * pointer and leave their frame words where the original's callees leave them. */
void DrawMinutesSeconds(uint32_t value, int32_t x, int32_t y)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gdl_guest_frame(0x20);
    body_DrawMinutesSeconds(value, x, y);
    gdl_guest_frame_release();
}

/* ======================================================================== */
/* play time                                                                 */
/* ======================================================================== */

/* 0x8008D74C  Account the ticks since the last call: to the session of each
 * player in G_PLAYTIME_MASK and to the time played with that many players
 * (bit 4, the game, does not count as a player).  Ending play (mask becomes
 * 0) forces the hourly audit pass, which moves whole hours of the by-count
 * times to audit counters 7..11.  Then the mask becomes `mask`.  Returns
 * G_PLAYTIME_BY_COUNT. */
static gaddr body_PlayTimeAccount(int32_t mask)
{
    uint32_t *session = GPTR(uint32_t, G_PLAYTIME_SESSION);
    uint32_t *by_count = GPTR(uint32_t, G_PLAYTIME_BY_COUNT);
    int32_t now = I32(G_TICKS);
    int32_t dt = now - I32(G_PLAYTIME_LAST);
    uint32_t bits = GVAR(uint8_t, G_PLAYTIME_MASK);
    uint32_t old;
    int32_t n = 0;
    uint32_t t;

    I32(G_PLAYTIME_LAST) = now;
    while (bits != 0) {
        uint32_t bit = bits & 1;
        bits >>= 1;
        if (bit != 0) {
            *session = *session + (uint32_t)dt;
            n++;
        }
        session++;
    }
    old = GVAR(uint8_t, G_PLAYTIME_MASK);
    if (old & 0x10)
        n--;
    by_count[n] = by_count[n] + (uint32_t)dt;
    if ((old & 0xFF) != 0 && mask == 0)
        W32(G_PLAYTIME_AUDIT) = 0xE10;
    t = W32(G_PLAYTIME_AUDIT) + (uint32_t)dt;
    W32(G_PLAYTIME_AUDIT) = t;
    if (!(t < 0xE10)) {
        uint32_t i;
        W32(G_PLAYTIME_AUDIT) = 0;
        for (i = 0; i < 5; i++) {
            uint32_t v = by_count[i];
            if (v < 0xE11)
                continue;
            by_count[i] = v % 3600;
            gdl_call_i4(FN_MSL_AUDIT_ADD, i + 7, v / 3600, 0, 0);
        }
    }
    GVAR(uint8_t, G_PLAYTIME_MASK) = (uint8_t)mask;
    return G_PLAYTIME_BY_COUNT;
}

/* PlayTimeAccount: takes the original's frame (0x28 bytes), so that callees run at the original's stack
 * pointer and leave their frame words where the original's callees leave them. */
gaddr PlayTimeAccount(int32_t mask)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gdl_guest_frame(0x28);
    gaddr r = body_PlayTimeAccount(mask);
    gdl_guest_frame_release();
    return r;
}

/* 0x8008D8B4  Start timing player `bit` (4: the game). */
static gaddr body_PlayTimeStart(int32_t bit)
{
    return PlayTimeAccount((int32_t)(GVAR(uint8_t, G_PLAYTIME_MASK) | (1u << (bit & 31))));
}

/* PlayTimeStart: takes the original's frame (0x18 bytes), so that callees run at the original's stack
 * pointer and leave their frame words where the original's callees leave them. */
gaddr PlayTimeStart(int32_t bit)
{
    gdl_guest_frame(0x18);
    gaddr r = body_PlayTimeStart(bit);
    gdl_guest_frame_release();
    return r;
}

/* 0x8008D8E0  Stop timing player `bit`. */
static gaddr body_PlayTimeStop(int32_t bit)
{
    return PlayTimeAccount((int32_t)(GVAR(uint8_t, G_PLAYTIME_MASK) & ~(1u << (bit & 31))));
}

/* PlayTimeStop: takes the original's frame (0x18 bytes), so that callees run at the original's stack
 * pointer and leave their frame words where the original's callees leave them. */
gaddr PlayTimeStop(int32_t bit)
{
    gdl_guest_frame(0x18);
    gaddr r = body_PlayTimeStop(bit);
    gdl_guest_frame_release();
    return r;
}

/* 0x8008D910  End the session of player `bit` (4: the game) after
 * `credits` credits: stop its timing, count the session (audit counter 15
 * for the game, 13 for one credit, 14 for more), add it to the player's
 * total (whole hours of the game's total to counter 12), and enter it in a
 * histogram: the game's in hours (table 2), a player's in minutes per
 * credit (table 0 for one credit, 1 for more). */
static void body_PlayTimeClose(int32_t bit, uint32_t credits)
{
    uint32_t many = !(credits < 2);
    uint32_t *total = GPTR(uint32_t, G_PLAYTIME_TOTAL + (uint32_t)bit * 4u);
    uint32_t *session = GPTR(uint32_t, G_PLAYTIME_SESSION + (uint32_t)bit * 4u);
    uint32_t v, s;

    PlayTimeStop(bit);
    gdl_call_i4(FN_MSL_AUDIT_ADD, bit == 4 ? 0xF : many + 0xD, 1, 0, 0);
    v = *total + *session;
    W32(G_PLAYTIME_AUDIT) = 0xE10;
    *total = v;
    if (!(v < 0xE11)) {
        *total = v % 3600;
        if (bit == 4)
            gdl_call_i4(FN_MSL_AUDIT_ADD, 0xC, v / 3600, 0, 0);
    }
    s = *session;
    *session = 0;
    if (bit == 4) {
        gdl_call_i4(FN_MSL_AUDIT_HISTOGRAM, 2, s / 3600, 0, 0);
    } else {
        uint32_t minutes = s / 60;
        if (credits != 0)
            minutes = minutes / credits;
        gdl_call_i4(FN_MSL_AUDIT_HISTOGRAM, many, minutes, 0, 0);
    }
}

/* PlayTimeClose: takes the original's frame (0x28 bytes), so that callees run at the original's stack
 * pointer and leave their frame words where the original's callees leave them. */
void PlayTimeClose(int32_t bit, uint32_t credits)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gdl_guest_frame(0x28);
    body_PlayTimeClose(bit, credits);
    gdl_guest_frame_release();
}
