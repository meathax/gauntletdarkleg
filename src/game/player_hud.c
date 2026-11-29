/* Player module: the HUD blits of a player (module player). */
#include "gdl_fp.h"
#include "player.h"
#include "pickups_hud.h"

/* MBAddBlit(0, texture, x, y, width, height) */
static gaddr blit(gaddr texture, int32_t x, int32_t y, int32_t w, int32_t h)
{
    gdl_guest_regs r = { { 0, texture, (uint32_t)x, (uint32_t)y } };
    r.stack[0] = (uint32_t)w;
    r.stack[1] = (uint32_t)h;
    r.stack_words = 2;
    gdl_guest_call(FN_MB_ADD_BLIT, &r);
    return r.v0;
}
static gaddr texture_mode(gaddr name) { return gdl_call_i4(FN_MB_FIND_TEXTURE_MODE, name, 0, 1, 0); }
static void hide(gaddr b) { GVAR(uint8_t, b + 4) = 1; }

/* 0x8001C880
 * Create the HUD blits of player index at the player's column x
 * (G_POPUP_COLUMN_X): the seven frame blits (row A, all hidden), the twelve
 * rune blits "SM_RUNE_<colour>_<1..3>" (row B), the eight key blits
 * "SM_KEY_<colour>" (row C), four bars (row D), and in row E the turbo glow,
 * the level, gold and health labels (marked low resolution when
 * G_LOWRES is set), the rune counter and the two RUNE13 blits.  Row E
 * 0..2 are cleared, the player's file slot is marked empty, and the record's
 * model node (+0x0C) and +0x8F0 are cleared. */
void PlayerHudBlitsCreate(int32_t index)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    uint32_t i = (uint32_t)index;
    gaddr col = G_POPUP_COLUMN_X + i * 2u;
    gaddr a = G_HUD_BLITS_A + i * 0x1Cu;
    gaddr rec = PlayerAddr(index);
    gaddr f = G_PLAYER_FILES + i * PLAYER_FILES_STRIDE;
    int32_t k, step;
    gaddr b;

#define X(dx) ((int32_t)GVAR(uint16_t, col) + (dx))
#define ROW_E(r) (G_HUD_BLITS_E + 0x10u * (r) + i * 4u)
    GVAR(gaddr, a + 0x04) = blit(0, X(-8), -0x140, -1, -1);
    GVAR(gaddr, a + 0x00) = blit(0, X(-8), -0x130, -1, -1);
    GVAR(gaddr, a + 0x08) = blit(0, X(-8), -0x140, -1, -1);
    GVAR(gaddr, a + 0x0C) = blit(0, X(10), -0x131, -1, -1);
    GVAR(gaddr, a + 0x10) = blit(0, X(0x2E), -0x13B, -1, -1);
    GVAR(gaddr, a + 0x14) = blit(0, X(0x2F), -0x14B, -1, -1);
    GVAR(gaddr, a + 0x18) = blit(0, X(0), -0x148, -1, -1);
    for (k = 0; k < 7; k++)
        hide(GVAR(gaddr, a + (uint32_t)k * 4u));

    /* runes: three of each colour, one pixel apart, colours eight apart */
    for (k = 0, step = -1; k < 12; k++, step += 8) {
        int32_t colour = k / 3;
        gdl_call_i4(FN_SPRINTF, G_PLAYER_PATH, STR_SM_RUNE_FMT, STR_RUNE_COLOURS + (uint32_t)colour * 4u, (uint32_t)(k - colour * 3 + 1));
        b = blit(texture_mode(G_PLAYER_PATH), X(step) + colour, -0x132, -1, -1);
        GVAR(gaddr, G_HUD_BLITS_B + i * 0x30u + (uint32_t)k * 4u) = b;
        hide(b);
    }
    /* keys */
    for (k = 0, step = 4; k < 8; k++, step += 12) {
        gdl_call_i4(FN_SPRINTF, G_PLAYER_PATH, STR_SM_KEY_FMT, STR_KEY_COLOURS + (uint32_t)k * 4u, 0);
        b = blit(texture_mode(G_PLAYER_PATH), X(step), -0x12C, -1, -1);
        GVAR(gaddr, G_HUD_BLITS_C + i * 0x20u + (uint32_t)k * 4u) = b;
        hide(b);
    }
    for (k = 0, step = 0x12; k < 4; k++, step += 3) {
        b = blit(0, X(0x12), -0x130 - step, -1, -1);
        GVAR(gaddr, G_HUD_BLITS_D + i * 0x10u + (uint32_t)k * 4u) = b;
        hide(b);
    }

    GVAR(gaddr, ROW_E(0)) = 0;
    GVAR(gaddr, ROW_E(1)) = 0;
    GVAR(gaddr, ROW_E(2)) = 0;
    b = blit(0, X(-8), -0x132, -1, -1);
    GVAR(gaddr, ROW_E(3)) = b;
    hide(b);
    b = blit(0, X(-8), -0x132, -1, -1);
    GVAR(gaddr, ROW_E(4)) = b;
    hide(b);
    GVAR(gaddr, GVAR(gaddr, ROW_E(4))) = texture_mode(STR_TURBO_GLOW);
    {
        static const struct { int16_t dx, y; uint32_t name; } labels[3] = {
            { 0x22, -0x143, STR_BTMBK_LEVL }, { 5, -0x165, STR_BTMBK_GOLD }, { 0x35, -0x165, STR_BTMBK_HELTH } };
        for (k = 0; k < 3; k++) {
            gaddr slot = ROW_E(5 + (uint32_t)k);
            GVAR(gaddr, slot) = blit(0, X(labels[k].dx), labels[k].y, -1, -1);
            GVAR(gaddr, GVAR(gaddr, slot)) = texture_mode(labels[k].name);
            hide(GVAR(gaddr, slot));
            if (GVAR(int32_t, G_LOWRES) != 0)
                GVAR(uint16_t, GVAR(gaddr, slot) + 6) |= 0x10;
        }
    }
    GVAR(int16_t, rec + 0x8F0) = 0;
    GVAR(int32_t, f) = -1;
    GVAR(gaddr, f + 8) = 0;
    GVAR(uint32_t, G_PLAYER_HUD_980 + i * 4u) = 0;
    GVAR(int32_t, G_PLAYER_HUD_A50 + i * 4u) = -1;
    GVAR(gaddr, ROW_E(8)) = blit(0, X(-3), -0x121, -1, -1);
    GVAR(gaddr, GVAR(gaddr, ROW_E(8))) = texture_mode(STR_RUNE_COUNT);
    hide(GVAR(gaddr, ROW_E(8)));
    GVAR(int16_t, GVAR(gaddr, ROW_E(8)) + 0xC) = 0x10;
    GVAR(int16_t, GVAR(gaddr, ROW_E(8)) + 0xE) = 0x10;
    GVAR(gaddr, ROW_E(9)) = blit(0, X(0x26), -0x16E, 0x10, 0x10);
    GVAR(gaddr, GVAR(gaddr, ROW_E(9))) = texture_mode(STR_RUNE13);
    hide(GVAR(gaddr, ROW_E(9)));
    b = blit(0, X(0x26), -0x16E, 0x10, 0x10);
    GVAR(gaddr, ROW_E(10)) = b;
    hide(b);
    GVAR(gaddr, rec + 0x0C) = 0;
#undef X
#undef ROW_E
}
