/* Module "character_select", second part (0x80087D28 .. 0x8008A000): the
 * shop between levels and its tally panels.  See character_select.h.
 *
 * Indexes read from memory (the player number in record +0x00) address the
 * per-player tables with 32-bit guest-address arithmetic, as the original's
 * sll/addu does. */
#include "gdl_fp.h"
#include "character_select.h"
#include "game/saved_width.h" /* registers saved by a child on some paths only (save width) */
#include "ui/text.h"
#include "game/player.h"

#define I32(a) GVAR(int32_t, a)
#define U32(a) GVAR(uint32_t, a)
#define AT4(base, i) GPTR(int32_t, (base) + (uint32_t)(i) * 4u)
#define PLAYER_AT(i) ((gaddr)(G_PLAYERS + (uint32_t)(i) * PLAYER_STRIDE))
#define REC(r) GPTR(Player, r)
#define SHOP_ENTRY(i) GPTR(CsShopBlit, CS_SHOP_TABLE + (uint32_t)(i) * 12u)
#define SHOP_BLIT_SLOT(player, i) (CS_SHOP_BLITS + (uint32_t)(player) * CS_SHOP_BLITS_STRIDE + (uint32_t)(i) * 4u)

#define FN_CS_SPRINTF 0x8011BA20u /* sprintf */

/* record fields of the tally (the totals at the start of the level) */
#define REC_KILLS_A 0x1CCu       /* int32 [C]: kills, first kind */
#define REC_KILLS_B 0x1D0u       /* int32 [C]: kills, second kind */
#define REC_GOLD_START 0x1E4u    /* int32 [C]: gold at the start of the level */
#define REC_KILLS_A_START 0x1E8u /* int32 [C] */
#define REC_KILLS_B_START 0x1ECu /* int32 [C] */
#define REC_EXP_START 0x1F0u     /* int32 [C]: experience at the start of the level */
#define REC_TALLY_STAGE 0x944u   /* int32 [C]: stage of the tally (missiles.h TALLY_STAGE) */
#define RF(r, off) GVAR(int32_t, (r) + (off))

/* 0x80087D28  -1 while the character select runs (G_CHARACTER_SELECT above 1), else 0. */
int32_t CsSelectActive(void)
{
    return GVAR(int32_t, G_CHARACTER_SELECT) > 1 ? -1 : 0;
}

/* 0x80087D44  0 when `player` (every player when negative) is in the game
 * and has the gold for the cheapest shop item that counts (CS_SHOP_PRICES[1]),
 * else -1; always -1 during the character select. */
int32_t ShopAnyoneCanBuy(int32_t player)
{
    int32_t end = player + 1;

    if (GVAR(int32_t, G_CHARACTER_SELECT) > 1)
        return -1;
    if (player < 0) {
        player = 0;
        end = 4;
    }
    for (int32_t i = player; i < end; i++) {
        Player *p = REC(PLAYER_AT(i));
        if (p->state != 0 && !(p->gold < I32(CS_SHOP_PRICES + 4)))
            return 0;
    }
    return -1;
}

/* 0x80088768  The shop count-down starts at 30:59. */
void ShopTimerReset(void)
{
    I32(CS_SHOP_MINUTES) = 30;
    I32(CS_SHOP_SECONDS) = 59;
}

/* 0x80088784  Number of shop items `player` can pay for: the pairs of the
 * table after the frame, in order, until the first one dearer than the gold. */
void ShopCountAffordable(int32_t player)
{
    int32_t *count = AT4(CS_SHOP_AFFORD, player);
    Player *p = REC(PLAYER_AT(player));

    *count = 0;
    for (int32_t i = 0; SHOP_ENTRY(i)->x != -1; i++) {
        if (i < CS_SHOP_FRAME)
            continue;
        if (p->gold < *AT4(CS_SHOP_PRICES, (i - CS_SHOP_FRAME) >> 1))
            break;
        (*count)++;
    }
    *AT4(CS_SHOP_AFFORD, player) >>= 1; /* entries come in pairs */
}

/* 0x80089818  Shop panel of a player in the game (state 1): the frame and
 * every plain item shown, the highlighted items hidden (blit +4 = 1). */
void ShopPanelShow(gaddr record)
{
    if (REC(record)->state != 1)
        return;
    for (int32_t i = 0; SHOP_ENTRY(i)->x != -1; i++) {
        gaddr blit = U32(SHOP_BLIT_SLOT(REC(record)->index, i));
        GVAR(uint8_t, blit + 4) = i < CS_SHOP_FRAME ? 0 : (uint8_t)((i & 1) ^ 1);
    }
}

/* One tally bar: count / max scaled to 256, plus 0x3F, kept in `bars` and
 * shown as the height 0x180 - length of the panel blit `slot`. */
static void tally_bar(int32_t player, uint32_t slot, gaddr counted, gaddr max, gaddr bars)
{
    gaddr blits = CS_SHOP_BLITS + (uint32_t)player * CS_SHOP_BLITS_STRIDE + slot * 4u;
    int32_t value, top;
    int32_t *bar;

    if (U32(blits) == 0)
        return;
    value = *AT4(counted, player);
    top = I32(max);
    if (!(value < top))
        value = top;
    bar = AT4(bars, player);
    *bar = (int32_t)((uint32_t)value << 8) / top + 0x3F; /* the original traps on top 0 (break 0x1C00) */
    GVAR(uint16_t, U32(blits) + 0xA) = (uint16_t)(0x180 - *(uint16_t *)bar);
}

/* 0x800898D0  Gold bar of `player`'s panel. */
void TallyGoldBar(int32_t player)
{
    tally_bar(player, 0, CS_TALLY_GOLD, CS_TALLY_GOLD_MAX, CS_TALLY_GOLD_BAR);
}

/* 0x80089978  Kills bar of `player`'s panel. */
void TallyKillsBar(int32_t player)
{
    tally_bar(player, 1, CS_TALLY_KILLS, CS_TALLY_KILLS_MAX, CS_TALLY_KILLS_BAR);
}

/* 0x80089A20  Experience bar of `player`'s panel. */
void TallyExpBar(int32_t player)
{
    tally_bar(player, 2, CS_TALLY_EXP, CS_TALLY_EXP_MAX, CS_TALLY_EXP_BAR);
}

/* One count-up step: the player's rate (six times with switches 0xE00) is
 * added to `counted`; at the target the count stops there and 1 is returned.
 * Nothing moves while the game is paused. */
static int32_t tally_step(gaddr record, gaddr counted, int32_t target_of(gaddr))
{
    int32_t rate = *AT4(CS_TALLY_RATE, REC(record)->index);
    uint32_t index = (uint32_t)REC(record)->index;
    int32_t *count, target;

    if (GVAR(int32_t, G_PAUSED) != 0)
        return 0;
    if (*AT4(G_PLAYER_SWITCHES, index) & 0xE00)
        rate *= 6;
    *AT4(counted, index) += rate;
    count = AT4(counted, REC(record)->index);
    target = target_of(record);
    if (*count < target)
        return 0;
    *count = target;
    return 1;
}
static int32_t gold_target(gaddr r) { return REC(r)->gold - RF(r, REC_GOLD_START); }
static int32_t exp_target(gaddr r) { return REC(r)->xp - RF(r, REC_EXP_START); }

/* 0x80089AC8  Count the gold of the level (gold now minus gold at its start). */
int32_t TallyGoldStep(gaddr record)
{
    return tally_step(record, CS_TALLY_GOLD, gold_target);
}

/* 0x80089B6C  Count the kills of the level (both kinds).  The record words are
 * read before the pause test. */
int32_t TallyKillsStep(gaddr record)
{
    int32_t a = RF(record, REC_KILLS_A), a0 = RF(record, REC_KILLS_A_START);
    int32_t rate = *AT4(CS_TALLY_RATE, REC(record)->index);
    int32_t b = RF(record, REC_KILLS_B), b0 = RF(record, REC_KILLS_B_START);
    uint32_t index = (uint32_t)REC(record)->index;
    int32_t *count, target;

    if (GVAR(int32_t, G_PAUSED) != 0)
        return 0;
    if (*AT4(G_PLAYER_SWITCHES, index) & 0xE00)
        rate *= 6;
    *AT4(CS_TALLY_KILLS, index) += rate;
    count = AT4(CS_TALLY_KILLS, REC(record)->index);
    target = (a - a0) + (b - b0);
    if (*count < target)
        return 0;
    *count = target;
    return 1;
}

/* 0x80089C20  Count the experience of the level. */
int32_t TallyExpStep(gaddr record)
{
    return tally_step(record, CS_TALLY_EXP, exp_target);
}

/* TextPrintfScaled with the scale (and an optional printf argument) in the
 * caller's stack argument area, where the text routine reads them. */
static void print_scaled(gaddr frame, int32_t x, int32_t y, gaddr fmt)
{
    float scale = GVAR(float, CS_TALLY_SCALE);

    GVAR(float, frame + 0x10) = scale;
    U32(frame + 0x14) = fmt;
    TextPrintfScaled(x, y, 7, 0xFFFFFF, scale, fmt);
}

/* Label at the left of the column, number right-aligned at its right edge.
 * The number is `value`, or (counted != 0) the player's entry of `counted`
 * read after the label is queued, as the original does. */
static void tally_line(gaddr record, int32_t y, gaddr label, gaddr counted, int32_t value)
{
    gaddr frame = gdl_guest_frame(0x38);
    gaddr text = frame + 0x18;
    int32_t width;

    print_scaled(frame, *AT4(CS_TALLY_X_LEFT, REC(record)->index) + 7, y, label);
    if (counted != 0)
        value = *AT4(counted, REC(record)->index);
    gdl_call_i4(FN_CS_SPRINTF, text, STR_CS_D, (uint32_t)value, 0);
    width = TextStringWidth(text, 7, GVAR(float, CS_TALLY_SCALE));
    print_scaled(frame, *AT4(CS_TALLY_X_RIGHT, REC(record)->index) - width, y, text);
    gdl_guest_frame_release();
}

/* 0x80089CC4  "GOLD" line: the gold counted so far, or the whole gold of the
 * player once the tally is past stage 4. */
void TallyGoldDraw(gaddr record)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    int32_t value = *AT4(CS_TALLY_GOLD, REC(record)->index);

    if (!(RF(record, REC_TALLY_STAGE) < 5))
        value = REC(record)->gold;
    tally_line(record, 0x36, STR_CS_GOLD, 0, value);
}

/* 0x80089DC0  "KILLS" line with the kills counted so far. */
void TallyKillsDraw(gaddr record)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    tally_line(record, 0x44, STR_CS_KILLS, CS_TALLY_KILLS, 0);
}

/* 0x80089EA8  "EXP" line with the experience counted so far. */
void TallyExpDraw(gaddr record)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    tally_line(record, 0x53, STR_CS_EXP, CS_TALLY_EXP, 0);
}

/* 0x80089F90  "LEVEL %d" with the player's level. */
void TallyLevelDraw(gaddr record)
{
    gaddr frame = gdl_guest_frame(0x28);
    float scale = GVAR(float, CS_TALLY_SCALE);
    int32_t x = -*AT4(CS_TALLY_X_LEVEL, REC(record)->index);

    U32(frame + 0x14) = STR_CS_LEVEL;
    GVAR(float, frame + 0x10) = scale;
    I32(frame + 0x18) = REC(record)->level;
    TextPrintfScaled(x, 0x28, 7, 0xFFFFFF, scale, STR_CS_LEVEL);
    gdl_guest_frame_release();
}

/* 0x80089FF4  The level line waits CS_TALLY_LEVEL_TIME fields (not counted
 * while paused); it is drawn when the wait is over or in frames with bit 3 of
 * the frame count (blinking).  Returns 1 when the wait is over. */
int32_t TallyLevelStep(gaddr record)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    int32_t done;
    saved_width sw; /* s1..s7 / fp come back sign-extended iff TallyLevelDraw (it saves them) ran */

    gdl_guest_frame(0x18);
    if (GVAR(int32_t, G_PAUSED) == 0)
        *AT4(CS_TALLY_LEVEL_TIME, REC(record)->index) -= GVAR(int32_t, G_FIELDS_THIS_FRAME);
    saved_width_begin(&sw, 0x40FE0000u);
    if ((GVAR(uint32_t, CS_FRAME_COUNT) & 8) != 0 || *AT4(CS_TALLY_LEVEL_TIME, REC(record)->index) < 1) {
        TallyLevelDraw(record);
        saved_width_sext(&sw, 0x40FE0000u);
    }
    saved_width_end(&sw);
    done = *AT4(CS_TALLY_LEVEL_TIME, REC(record)->index) < 1;
    gdl_guest_frame_release();
    return done;
}
