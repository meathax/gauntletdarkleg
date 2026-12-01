/* Module "select_screens" (0x80021FE0 .. 0x8002394C).  See select_screens.h. */
#include "gdl_fp.h"
#include "select_screens.h"
#include "game/player.h"
#include "game/level_logic.h" /* HudHidePlayer */
#include "engine/mb_assets.h"
#include "ui/text.h"

#define I32(a) GVAR(int32_t, a)
#define U32(a) GVAR(uint32_t, a)
#define U8(a) GVAR(uint8_t, a)
#define PLAYER_AT(i) ((gaddr)(G_PLAYERS + (uint32_t)(i) * PLAYER_STRIDE))
#define REC(r) GPTR(Player, r)
#define HUD_A(player, k) U32(SS_HUD_A + (uint32_t)(player) * 0x1Cu + (uint32_t)(k) * 4u)

/* hide (1) the blits k0.. of row A, all of rows B and C, and the three bar blits (rows 5..7 of E) */
static void hide_rows(int32_t player, int32_t k0)
{
    for (int32_t k = k0; k < 7; k++)
        U8(HUD_A(player, k) + 4) = 1;
    for (int32_t k = 0; k < 12; k++)
        U8(U32(SS_HUD_B + (uint32_t)player * 0x30u + (uint32_t)k * 4u) + 4) = 1;
    for (int32_t k = 0; k < 8; k++)
        U8(U32(SS_HUD_C + (uint32_t)player * 0x20u + (uint32_t)k * 4u) + 4) = 1;
    U8(U32(SS_HUD_E_ROW(6, player)) + 4) = 1;
    U8(U32(SS_HUD_E_ROW(7, player)) + 4) = 1;
    U8(U32(SS_HUD_E_ROW(5, player)) + 4) = 1;
}

static int32_t find_texture(gaddr frame, gaddr name, int32_t first, int32_t last)
{
    I32(frame + 0x10) = 1;
    return MBOX_FindTexture(name, 0, first, last, 1);
}

/* 0x80021FE0  HUD panel of `player` for panel code `code` (kept in record
 * +0x93C), after all its HUD blits are hidden (HudHidePlayer):
 *   0, 3, 4  frame S3_W<colour> and bottom S4_W<colour>; 3 adds S4_INITIALS
 *            (at -0x140), 4 adds S4_CODE (both flagged 0x10 in low
 *            resolution), 0 hides the rest of row A; rows B, C and the bars
 *            hidden, the first bar shown again while the player joins (state
 *            4 or 5);
 *   1, 2     BK_RUNE_STONE_02 and BTMBK_<colour>; code 1 of a player in the
 *            game shows the character name "<code>_NAME" at the pop-up
 *            column; the rune icons show the runes held (not in attract);
 *            the bars are shown for a player in the game; the quest icon
 *            texture is set;
 *   5        the shop: S3_W<colour>, S4_SHOP_<colour> of the shop model and
 *            the character name at y 0x14;
 *   others   nothing more. */
void HudPanelSet(int32_t player, int32_t code)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x60);
    gaddr name = frame + 0x18;
    int32_t model = I32(SS_PLAYER_FILES + (uint32_t)player * 0x3Cu + 0x0Cu);
    gaddr rec = PLAYER_AT(player);
    int32_t character, t;

    HudHidePlayer(player);
    character = REC(rec)->character;
    I32(rec + SS_REC_PANEL) = code;
    switch (code) {
    case 0:
    case 3:
    case 4:
        gdl_call_i4(FN_SS_SPRINTF, name, STR_SS_S3_W, U32(SS_COLOUR_NAMES + (uint32_t)player * 4u), 0);
        t = MBOX_FindTextureMode(name, 0, 1);
        I32(HUD_A(player, 0)) = t;
        U8(HUD_A(player, 0) + 4) = 0;
        GVAR(int16_t, HUD_A(player, 0) + 10) = -0x130;
        gdl_call_i4(FN_SS_SPRINTF, name, STR_SS_S4_W, U32(SS_COLOUR_NAMES + (uint32_t)player * 4u), 0);
        t = find_texture(frame, name, model, model);
        I32(HUD_A(player, 1)) = t;
        U8(HUD_A(player, 1) + 4) = 0;
        if (code == 3 || code == 4) {
            t = MBOX_FindTextureMode(code == 3 ? STR_SS_S4_INITIALS : STR_SS_S4_CODE, 0, 1);
            I32(HUD_A(player, 2)) = t;
            U8(HUD_A(player, 2) + 4) = 0;
            if (code == 3)
                GVAR(int16_t, HUD_A(player, 2) + 10) = -0x140;
            if (I32(SS_LOWRES) != 0)
                GVAR(uint16_t, HUD_A(player, 2) + 6) |= 0x10;
            hide_rows(player, 7);
        } else {
            hide_rows(player, 2);
        }
        if ((uint32_t)(REC(rec)->state - 4) < 2u)
            U8(U32(SS_HUD_E_ROW(5, player)) + 4) = 0;
        break;
    case 5:
        gdl_call_i4(FN_SS_SPRINTF, name, STR_SS_S3_W, U32(SS_COLOUR_NAMES + (uint32_t)player * 4u), 0);
        t = MBOX_FindTextureMode(name, 0, 1);
        I32(HUD_A(player, 0)) = t;
        U8(HUD_A(player, 0) + 4) = 0;
        GVAR(int16_t, HUD_A(player, 0) + 10) = -0x130;
        gdl_call_i4(FN_SS_SPRINTF, name, STR_SS_S4_SHOP, U32(SS_COLOUR_NAMES_SHORT + (uint32_t)player * 4u), 0);
        t = find_texture(frame, name, I32(SS_SHOP_MODEL), I32(SS_SHOP_MODEL));
        I32(HUD_A(player, 1)) = t;
        U8(HUD_A(player, 1) + 4) = 0;
        gdl_call_i4(FN_SS_SPRINTF, name, STR_SS_NAME, SS_CLASS_CODES + (uint32_t)character * 4u, 0);
        t = find_texture(frame, name, model, model);
        I32(HUD_A(player, 2)) = t;
        GVAR(int16_t, HUD_A(player, 2) + 8) = (int16_t)(GVAR(uint16_t, SS_POPUP_X + (uint32_t)player * 2u) - 8);
        GVAR(int16_t, HUD_A(player, 2) + 10) = 0x14;
        U8(HUD_A(player, 2) + 4) = 0;
        GVAR(uint16_t, HUD_A(player, 2) + 6) &= 0xFFEF;
        hide_rows(player, 3);
        break;
    case 1:
    case 2:
        gdl_call_i4(FN_SS_SPRINTF, name, STR_SS_RUNE_STONE, 0, 0);
        t = find_texture(frame, name, 0, 0);
        I32(HUD_A(player, 0)) = t;
        U8(HUD_A(player, 0) + 4) = 0;
        GVAR(int16_t, HUD_A(player, 0) + 10) = -0x132;
        gdl_call_i4(FN_SS_SPRINTF, name, STR_SS_BTMBK, U32(SS_COLOUR_NAMES + (uint32_t)player * 4u), 0);
        t = find_texture(frame, name, model, model);
        I32(HUD_A(player, 1)) = t;
        U8(HUD_A(player, 1) + 4) = 0;
        for (int32_t k = 2; k < 7; k++)
            U8(HUD_A(player, k) + 4) = 1;
        if (code == 1 && (U32(SS_PLAYERS_IN_GAME) & (1u << player)) != 0) {
            gdl_call_i4(FN_SS_SPRINTF, name, STR_SS_NAME, SS_CLASS_CODES + (uint32_t)character * 4u, 0);
            t = find_texture(frame, name, model, model);
            I32(HUD_A(player, 2)) = t;
            GVAR(int16_t, HUD_A(player, 2) + 8) = (int16_t)(GVAR(uint16_t, SS_POPUP_X + (uint32_t)player * 2u) - 8);
            GVAR(int16_t, HUD_A(player, 2) + 10) = -0x152;
            U8(HUD_A(player, 2) + 4) = 0;
        }
        GVAR(uint16_t, HUD_A(player, 2) + 6) &= 0xFFEF;
        if ((U32(SS_GAME_STATE) & 0x8000) == 0)
            for (int32_t k = 0; k < 12; k++)
                U8(U32(SS_HUD_B + (uint32_t)player * 0x30u + (uint32_t)k * 4u) + 4) =
                    (uint8_t)((U32(rec + 0x7B8) & (1u << k)) == 0);
        {
            uint8_t hidden = (U32(SS_PLAYERS_IN_GAME) & (1u << player)) != 0 ? 0 : 1;
            U8(U32(SS_HUD_E_ROW(6, player)) + 4) = hidden;
            U8(U32(SS_HUD_E_ROW(7, player)) + 4) = hidden;
            U8(U32(SS_HUD_E_ROW(5, player)) + 4) = hidden;
        }
        t = MBOX_FindTextureMode(STR_SS_QUEST_ICON, 0, 0);
        I32(U32(SS_HUD_E_ROW(10, player))) = t;
        break;
    default:
        break;
    }
    gdl_guest_frame_release();
}

#define F32(a) GVAR(float, a)
#define GAUGE_BLIT(player) U32(SS_HUD_E_ROW(3, player))  /* the gauge */
#define GAUGE_FULL(player) U32(SS_HUD_E_ROW(4, player))  /* the "full" glow */

/* 0x80022D34  Turbo gauge of `player`: the rage (record +0x75C, at most 100)
 * is followed by the shown value (+0x760: up by the fields of the frame, down
 * by twice that, never past the rage).  The gauge texture is green, yellow
 * or red below 30 %, 60 %, 99.99 % of the shown value, TRBO_FULL above; the
 * gauge is hidden in game states 0x4011, 0x4012 and 0x4017.  Below full the
 * gauge's width (+0x0C, twice the part filled) and x (+0x08) follow the
 * shown value within its third (width 22, 18, 12 pixels after 0, 22, 40), with
 * the texture window (+0x1C, +0x20, in 1/128) to match, and the glow is
 * hidden; when full, the gauge is whole and in a level (state 0x400F) the
 * glow pulses (alpha +5 up or down by 12 between 0 and 0xEF). */
void TurboGaugeUpdate(int32_t player)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr rec = PLAYER_AT(player);
    float shown, f, ratio, base, offset, width, part;
    int32_t band, state;

    gdl_guest_frame(0x48);
    if (100.0f < F32(rec + 0x75C))
        F32(rec + 0x75C) = 100.0f;
    shown = F32(rec + 0x760);
    if (shown < F32(rec + 0x75C)) {
        int c;
        f = shown + (float)I32(SS_FIELDS_THIS_FRAME);
        c = F32(rec + 0x75C) < f;
        F32(rec + 0x760) = f;
        if (c)
            F32(rec + 0x760) = F32(rec + 0x75C);
    } else {
        int c;
        f = shown - (float)(int32_t)(U32(SS_FIELDS_THIS_FRAME) << 1);
        c = f < F32(rec + 0x75C);
        F32(rec + 0x760) = f;
        if (c)
            F32(rec + 0x760) = F32(rec + 0x75C);
    }
    ratio = F32(rec + 0x760) * gdl_bits_float(0x3C23D70Au); /* 0.01 */
    if (ratio < gdl_bits_float(0x3E99999Au)) {               /* 0.3 */
        band = 0;
        part = gdl_bits_float(0x3E99999Au);
        offset = 0.0f;
        width = 22.0f;
        base = 0.0f;
    } else if (ratio < gdl_bits_float(0x3F19999Au)) {        /* 0.6 */
        band = 1;
        part = gdl_bits_float(0x3E99999Au);
        offset = 22.0f;
        width = 18.0f;
        base = gdl_bits_float(0x3E99999Au);
    } else if (ratio < gdl_bits_float(0x3F7FF972u)) {        /* 0.9999 */
        band = 2;
        offset = 40.0f;
        width = 12.0f;
        part = gdl_bits_float(0x3ECCCCCDu);                  /* 0.4 */
        base = gdl_bits_float(0x3F19999Au);
    } else {
        band = 3;
        part = 0.0f;
        ratio = 1.0f;
        base = 0.0f;
        offset = 0.0f;
        width = 0.0f;
    }
    {
        int32_t t = MBOX_FindTextureMode(U32(SS_GAUGE_TEXTURES + (uint32_t)band * 4u), 0, 1);
        gaddr gauge = GAUGE_BLIT(player);
        state = I32(SS_GAME_STATE);
        I32(gauge) = t;
        if ((uint32_t)(state - 0x4011) < 2u || state == 0x4017)
            U8(GAUGE_BLIT(player) + 4) = 1;
        else
            U8(GAUGE_BLIT(player) + 4) = 0;
    }
    if (band == 3) {
        GVAR(int16_t, GAUGE_BLIT(player) + 0x0C) = -1;
        GVAR(int16_t, GAUGE_BLIT(player) + 8) = (int16_t)(GVAR(uint16_t, SS_POPUP_X + (uint32_t)player * 2u) - 8);
        I32(GAUGE_BLIT(player) + 0x1C) = 0;
        F32(GAUGE_BLIT(player) + 0x20) = 1.0f;
        if (I32(SS_GAME_STATE) == 0x400F) {
            gaddr glow = GAUGE_FULL(player);
            uint8_t a = U8(glow + 5);
            if (a & 1) {
                U8(glow + 5) = (uint8_t)(a - 0xC);
                if (U8(GAUGE_FULL(player) + 5) < 0xC)
                    U8(GAUGE_FULL(player) + 5) = 0;
            } else {
                U8(glow + 5) = (uint8_t)(a + 0xC);
                if (!(U8(GAUGE_FULL(player) + 5) < 0xF1))
                    U8(GAUGE_FULL(player) + 5) = 0xEF;
            }
            U8(GAUGE_FULL(player) + 4) = 0;
            gdl_guest_frame_release();
            return;
        }
    } else {
        float fill = (ratio - base) / part;
        float rest = 56.0f - (offset + width);
        float x = (float)(int32_t)GVAR(uint16_t, SS_POPUP_X + (uint32_t)player * 2u) - 8.0f;
        float empty = (1.0f - fill) * width;
        float filled = width * fill;
        float right = x + rest + empty;
        int32_t w = (int32_t)(filled + offset);  /* trunc.w.s */
        int32_t px = (int32_t)right + 1;
        gaddr gauge = GAUGE_BLIT(player);

        if (GVAR(int16_t, gauge + 0x0C) != (int16_t)((uint32_t)w << 1) || GVAR(int16_t, gauge + 8) != (int16_t)px) {
            GVAR(int16_t, gauge + 0x0C) = (int16_t)((uint32_t)w << 1);
            GVAR(int16_t, GAUGE_BLIT(player) + 8) = (int16_t)px;
            F32(GAUGE_BLIT(player) + 0x1C) = (empty + rest) * 0.0078125f;
            F32(GAUGE_BLIT(player) + 0x20) = (filled + (offset + 56.0f)) * 0.0078125f;
        }
        U8(GAUGE_BLIT(player) + 5) = 0;
    }
    U8(GAUGE_FULL(player) + 4) = 1;
    gdl_guest_frame_release();
}

/* one statistic of the 0x4011 panel: "%.0f" of the float bits at record +off, right-aligned at x0 + 0x60 */
static void stat_number(gaddr frame, gaddr text, gaddr rec, uint32_t off, int32_t x0, int32_t y, uint32_t font, uint32_t colour)
{
    int32_t width;

    gdl_call_i4(FN_SS_SPRINTF, text, STR_SS_PCT_0F, U32(rec + off), 0);
    width = TextStringWidth(text, font, 1.0f);
    U32(frame + 0x10) = text;
    TextPrintf(x0 - (width - 0x60), y, font, colour, text);
}

/* 0x8002281C  HUD numbers of `player`.  In game state 0x4011 for a playing
 * player (state 1): the four statistics (+0xD4, +0xE0, +0xD8, +0xDC) right-
 * aligned at the pop-up column, and the four statistic icons
 * "S4_<name><nn>" (row D), animated (frame count / 4 modulo 7) for the
 * statistic that power-up +0x948 (5..8) raises.  Otherwise, unless the HUD
 * is hidden (G_HUD_VISIBLE) or the player is in state 0, 2 or 3: the level
 * under the player number and the gold (at most 99999; with 0x8021D02C set and
 * mode 7 of 0x8021D030, option 0x8021D47C 1 shows +0x764 (at most 999999),
 * option 2 the experience), right-aligned when narrower than 0x20. */
void HudNumbersDraw(int32_t player)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x70);
    gaddr rec = PLAYER_AT(player);
    int32_t x0, width, x;
    gaddr text;

    if (I32(SS_GAME_STATE) == 0x4011 && REC(rec)->state == 1) {
        uint32_t font = I32(SS_LOWRES) != 0 ? 0x20D : 0xD;
        uint32_t colour = U32(SS_HUD_TEXT_COLOURS + (uint32_t)player * 4u);

        text = frame + 0x20;
        x0 = GVAR(uint16_t, SS_POPUP_X + (uint32_t)player * 2u);
        stat_number(frame, text, rec, 0xD4, x0, 0x146, font, colour);
        stat_number(frame, text, rec, 0xE0, x0, 0x150, font, colour);
        stat_number(frame, text, rec, 0xD8, x0, 0x15A, font, colour);
        stat_number(frame, text, rec, 0xDC, x0, 0x164, font, colour);
        for (int32_t k = 0; k < 4; k++) {
            int32_t frame_no = 0;
            gaddr slot;
            int32_t t;

            if (I32(rec + 0x948) == 5 + k)
                frame_no = (I32(SS_FRAME_COUNT) >> 2) % 7;
            gdl_call_i4(FN_SS_SPRINTF, text, STR_SS_S4_ICON, U32(SS_STAT_ICON_NAMES + (uint32_t)k * 4u), (uint32_t)frame_no);
            t = MBOX_FindTextureMode(text, 0, 1);
            slot = SS_HUD_D + (uint32_t)k * 4u + (uint32_t)player * 0x10u;
            I32(U32(slot)) = t;
            U8(U32(slot) + 4) = 0;
            if (I32(SS_LOWRES) != 0)
                GVAR(uint16_t, U32(slot) + 6) |= 0x10;
        }
        gdl_guest_frame_release();
        return;
    }
    if (I32(SS_HUD_VISIBLE) != 0 || REC(rec)->state == 2 || REC(rec)->state == 3 || REC(rec)->state == 0) {
        gdl_guest_frame_release();
        return;
    }
    text = frame + 0x18;
    U32(frame + 0x10) = STR_SS_PCT_D;
    I32(frame + 0x14) = REC(rec)->level;
    TextPrintf(-(int32_t)GVAR(uint16_t, SS_HUD_NUMBER_X + (uint32_t)player * 2u), 0x14A, 1, 0xFFFFFF, STR_SS_PCT_D);
    if (0x1869F < REC(rec)->gold)
        REC(rec)->gold = 0x1869F;
    {
        int32_t value = REC(rec)->gold;
        if (I32(SS_COMBO_BLOCK) != 0 && I32(SS_HUD_MODE) == 7) {
            if (I32(SS_HUD_OPTION) == 1) {
                if (0xF423F < I32(rec + 0x764))
                    I32(rec + 0x764) = 0xF423F;
                value = I32(rec + 0x764);
            } else if (I32(SS_HUD_OPTION) == 2) {
                value = REC(rec)->xp;
            }
        }
        gdl_call_i4(FN_SS_SPRINTF, text, STR_SS_PCT_D, (uint32_t)value, 0);
    }
    x0 = GVAR(uint16_t, SS_POPUP_X + (uint32_t)player * 2u);
    if (U8(U32(SS_HUD_E_ROW(6, player)) + 4) == 0) {
        /* Negative X requests centered text. The label's ink center is 18 px into the slot. */
        x = -(x0 + 18);
    } else {
        width = TextStringWidth(text, 4, 1.0f);
        x = x0 + (width < 0x20 ? 0x23 - width : 3);
    }
    if (I32(SS_LOWRES) != 0) {
        U32(frame + 0x10) = 0x3F4CCCCDu; /* 0.8 */
        U32(frame + 0x14) = text;
        TextPrintfScaled(x, 0x170, 4, 0xFFFFFF, gdl_bits_float(0x3F4CCCCDu), text);
    } else {
        U32(frame + 0x10) = text;
        TextPrintf(x, 0x16D, 4, U32(SS_HUD_TEXT_COLOURS + (uint32_t)player * 4u), text);
    }
    gdl_guest_frame_release();
}

/* ---- KeyIcon (0x80023178): the status panel of a player in the game ---- */

/* the bridged text and blit routines of KeyIcon; the printf arguments travel in the stack words of the frame */
static void ki_printf(int32_t x, int32_t y, uint32_t font, uint32_t colour, gaddr fmt, uint32_t arg1, uint32_t arg2,
                      uint32_t nargs)
{
    gdl_guest_regs r = { { (uint32_t)x, (uint32_t)y, font, colour } };
    r.stack[0] = fmt;
    r.stack[1] = arg1;
    r.stack[2] = arg2;
    r.stack_words = 1 + nargs;
    gdl_guest_call(FN_SS_TEXT_PRINTF, &r);
}
static void ki_message(int32_t x, int32_t y, uint32_t font, uint32_t colour, uint32_t msg)
{
    gdl_guest_regs r = { { (uint32_t)x, (uint32_t)y, font, colour } };
    r.stack[0] = msg;
    r.stack[1] = 0;
    r.stack_words = 2;
    gdl_guest_call(FN_SS_DRAW_STRING_TEXT, &r);
}

/* 0x80023178  The panel of `player` in the game: the score (the shield number, at most 10000) under the panel, the
 * key / potion counts and their icons, the level-start waiting text, and the status of the HUD bars.  Only for
 * a player in state 7 (playing) when the game is not in states 0x400C, 0x4012, 0x4017: a level start / end in
 * progress unloads the player (states 0x400F, 0x8006), the panel is set to code 2 and its caption is drawn:
 * message 0xB5 (state 0x4016), 0xC4 (level intro, or the level-end screen 0x4011), the two level names (end of
 * level, realm chosen) or 0xBD.  Unless the HUD is hidden: the number (rage +0x758 as an integer) in font 4,
 * right-aligned at the pop-up column (a wider box when the player is joining), scaled in low resolution.  The
 * HUD bars are released (HudFreePlayerBars).  A player waiting (state 6, +0x1AE 0) gets the blit "TEXTSCROLL" and,
 * every 8 fields when two or more fields ..., the message 0xBE while someone is alive or waiting; every other
 * state frees it and draws the key count (+0x774) and the potion count (+0x778) with their icons KEY_ICON /
 * the potion of the last potion slot, in a wider layout in the level-end screen.  The two bar blits are hidden
 * or shown, then TurboGaugeUpdate. */
void KeyIcon(int32_t player)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x50);
    gaddr rec = G_PLAYERS + (uint32_t)player * PLAYER_STRIDE;
    gaddr text = frame + 0x20;
    int32_t y0 = 0x138;
    int32_t width, x, state;
    uint32_t colour = U32(SS_HUD_TEXT_COLOURS + (uint32_t)player * 4u);
    uint32_t popup = GVAR(uint16_t, SS_POPUP_X + (uint32_t)player * 2u);
    gaddr slot = SS_HUD_E_ROW(2, player);

    if (gdl_bits_float(0x461C3C00u) < GVAR(float, rec + 0x758))
        GVAR(float, rec + 0x758) = gdl_bits_float(0x461C3C00u);
    if (I32(rec + 0xC8) == 7 && I32(SS_GAME_STATE) != 0x400C && I32(SS_GAME_STATE) != 0x4012 &&
        I32(SS_GAME_STATE) != 0x4017) {
        uint32_t number_x = GVAR(uint16_t, SS_HUD_NUMBER_X + (uint32_t)player * 2u);
        if (I32(SS_GAME_STATE) == 0x400F || I32(SS_GAME_STATE) == 0x8006)
            gdl_call_i4(FN_SS_PLAYER_UNLOAD, (uint32_t)player, 0, 0, 0);
        gdl_call_i4(FN_SS_HUD_PANEL_SET, (uint32_t)player, 2, 0, 0);
        state = I32(SS_GAME_STATE);
        if (state == 0x4016) {
            ki_message(-(int32_t)number_x, y0 + 0x20, 1, colour, 0xB5);
        } else if ((I32(SS_LEVEL_DEFAULT) < 0 || state == 0x400E) && U32(SS_LEVEL_NEXT) != 0) {
            if (state != 0x400E && ((state == 0x400F && I32(SS_INTRO) != 0) || I32(SS_GAME_STATE) == 0x4011))
                ki_message(-(int32_t)number_x, y0 + 0x20, 1, colour, 0xC4);
            else
            {
                /* the two names: of the current level in state 0x400E, else of the next level */
                gaddr names = state == 0x400E ? U32(SS_LEVEL_INFO_PTR) : U32(SS_LEVEL_NEXT);
                ki_printf(-(int32_t)number_x, y0 + 0x20, 1, colour, STR_SS_PCT_S_PCT_S, names + 0x10, names + 0x14, 2);
            }
        } else {
            ki_message((int32_t)popup, y0 + 0x20, 1, colour, 0xBD);
        }
    }
    if (I32(SS_HUD_VISIBLE) == 0) {
        gdl_call_i4(FN_SS_SPRINTF, text, STR_SS_PCT_D, (uint32_t)(int32_t)GVAR(float, rec + 0x758), 0);
        width = (int32_t)gdl_call_i4(FN_SS_TEXT_STRING_WIDTH, text, 4, 0x3F800000u, 0);
        x = (int32_t)popup - (width - 0x5C);
        if (U8(U32(SS_HUD_E_ROW(7, player)) + 4) == 0) {
            /* The HEALTH sprite's visible lettering is centered at column + 71. */
            x = -((int32_t)popup + 71);
        } else if ((uint32_t)(I32(rec + 0xC8) - 4) < 2u && (uint32_t)(I32(rec + SS_REC_PANEL) - 1) >= 2u) {
            if (width < 0x20)
                x = (int32_t)popup - (width - 0x23);
            else
                x = (int32_t)popup + 3;
        }
        if (I32(SS_LOWRES) != 0) {
            gdl_guest_regs r = { { (uint32_t)x, (uint32_t)(y0 + 0x38), 4, 0xFFFFFF } };
            r.stack[0] = 0x3F4CCCCDu;
            r.stack[1] = text;
            r.stack_words = 2;
            gdl_guest_call(FN_SS_TEXT_PRINTF_SCALED, &r);
        } else {
            ki_printf(x, y0 + 0x35, 4, colour, text, 0, 0, 0);
        }
    }
    gdl_call_i4(FN_SS_HUD_FREE_BARS, (uint32_t)player, 0, 0, 0);
    if (I32(rec + 0xC8) == 6 && GVAR(int16_t, rec + 0x1AE) == 0) {
        if (U32(slot) == 0) {
            gaddr blit = gdl_call_i4(FN_SS_ADD_BLIT_BY_NAME, STR_SS_TEXTSCROLL, popup - 8, 0x3C, 0);
            U32(slot) = blit;
            GVAR(int16_t, blit + 0xC) = 0x70;
            GVAR(int16_t, U32(slot) + 0xE) = 0x10;
        }
        if ((U32(SS_FRAME_COUNT) & 4) == 0 || I32(SS_BLINK_LIMIT) < 2) {
            U8(U32(slot) + 4) = 1;
        } else {
            if (gdl_call_i4(FN_SS_PLAYERS_ANY_ALIVE, 0, 0, 0, 0) != 0 || gdl_call_i4(FN_SS_PLAYERS_WAITING_COMMON, 0, 0, 0, 0) != 0)
                ki_message((int32_t)popup + 8, y0 + 0x10, 1, 0x160C03, 0xBE);
            U8(U32(slot) + 4) = 0;
        }
    } else {
        if (U32(slot) != 0) {
            gdl_call_i4(FN_SS_FREE_BLIT, U32(slot), 0, 0, 0);
            U32(slot) = 0;
        }
        if (I32(rec + 0xC8) != 4 && I32(rec + SS_REC_PANEL) != 0 && I32(SS_HUD_VISIBLE) == 0) {
            gaddr key_blit = SS_HUD_E_ROW(0, player);
            gaddr potion_blit = SS_HUD_E_ROW(1, player);
            if (I32(SS_GAME_STATE) == 0x4011 && I32(rec + 0xC8) == 1) {
                int32_t yk = y0 + 0xD;
                int32_t yp;
                U32(key_blit) = gdl_call_i4(FN_SS_ADD_BLIT_BY_NAME, STR_SS_KEY_ICON, popup + 1, (uint32_t)-yk, 0);
                ki_printf((int32_t)popup + 0x12, yk, 4, colour, STR_SS_PCT_D, U32(rec + 0x774), 0, 1);
                yp = y0 + 0x23;
                U32(potion_blit) = gdl_call_i4(FN_SS_ADD_BLIT_BY_NAME,
                                               U32(SS_POTION_ICONS + 4u * U32(rec + 0x77C + ((uint32_t)I32(rec + 0x778) - 1u) * 4u)),
                                               popup + 1, (uint32_t)-yp, 0);
                ki_printf((int32_t)popup + 0x12, yp, 4, colour, STR_SS_PCT_D, U32(rec + 0x778), 0, 1);
            } else {
                if (I32(rec + 0x774) > 0) {
                    int32_t yk = y0 + 0xB;
                    U32(key_blit) = gdl_call_i4(FN_SS_ADD_BLIT_BY_NAME, STR_SS_KEY_ICON, popup + 1, (uint32_t)-yk, 0);
                    ki_printf((int32_t)popup + 0x12, yk, 4, colour, STR_SS_PCT_D, U32(rec + 0x774), 0, 1);
                }
                if (I32(rec + 0x778) > 0) {
                    int32_t yp = y0 + 0xB;
                    U32(potion_blit) = gdl_call_i4(FN_SS_ADD_BLIT_BY_NAME,
                                                   U32(SS_POTION_ICONS + 4u * U32(rec + 0x77C + ((uint32_t)I32(rec + 0x778) - 1u) * 4u)),
                                                   popup + 0x44, (uint32_t)-yp, 0);
                    ki_printf((int32_t)popup + 0x52, yp, 4, colour, STR_SS_PCT_D, U32(rec + 0x778), 0, 1);
                }
            }
        }
    }
    U8(U32(SS_HUD_E_ROW(10, player)) + 4) = (I32(SS_GAME_STATE) == 0x400F && I32(rec + 0x7C4) != 0) ? 0 : 1;
    U8(U32(SS_HUD_E_ROW(9, player)) + 4) =
        ((uint32_t)(I32(SS_GAME_STATE) - 0x400E) < 2u && (U32(rec + 0x7B8) & 0x1000) != 0) ? 0 : 1;
    gdl_call_i4(FN_SS_TURBO_GAUGE, (uint32_t)player, 0, 0, 0);
    gdl_guest_frame_release();
}
