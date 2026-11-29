/* Module "character_select", select-screen panels (0x80082B50 .. 0x80082FE4):
 * the HUD panel textures of a joining player and the character panels of the
 * select screen.  See character_select.h. */
#include "gdl_fp.h"
#include "character_select.h"
#include "game/player.h"
#include "engine/mb_assets.h"

#define I32(a) GVAR(int32_t, a)
#define U32(a) GVAR(uint32_t, a)
#define PLAYER_AT(i) ((gaddr)(G_PLAYERS + (uint32_t)(i) * PLAYER_STRIDE))
#define REC(r) GPTR(Player, r)
#define STR_AT(table, i) GVAR(gaddr, (table) + (uint32_t)(i) * 4u)

/* the blit `slot` of HUD row `player` (CS_HUD_BLITS, 7 per player) */
#define HUD(player, slot) U32(CS_HUD_BLITS + (uint32_t)(player) * 0x1Cu + (slot) * 4u)
/* the select-screen border blit `slot` of `player` (CS_BORDER_BLITS, 4 per player) */
#define BORDER(player, slot) U32(CS_BORDER_BLITS + (uint32_t)(player) * 0x10u + (slot) * 4u)

static int32_t find_texture(gaddr frame, gaddr name, int32_t model)
{
    I32(frame + 0x10) = 1;
    return MBOX_FindTexture(name, 0, model, model, 1);
}

/* 0x80082B50  Panel textures of `player`.  A joining player (state 4 or 5)
 * gets the HUD face ("<character>_face_<letter>"), attributes
 * ("<class>_atts_<letter>") and health bar ("S4_health_<letter>") from the
 * model of its file (PlayerFileTexmod), placed at the player's column, and
 * +0x960 = 1.  On the select screen (game state 0x400A) the four border blits
 * of the player are set: S1_/S2_<character>_<letter> while joining; for a
 * playing player S1_/S2_<letter> and S1_/S2_<class>, all four shown; else
 * S1_/S2_<letter> with the last two hidden. */
void PlayerPanelSetup(int32_t player)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x60);
    gaddr name = frame + 0x18;
    int32_t x = GVAR(int32_t, CS_PANEL_X + (uint32_t)player * 4u);
    gaddr rec = PLAYER_AT(player);
    int32_t model = PlayerFileTexmod(player);
    gaddr letter = CS_PLAYER_LETTERS + (uint32_t)player * 4u;

    if ((uint32_t)(REC(rec)->state - 4) < 2u) {
        int16_t y;

        gdl_call_i4(FN_CS_SPRINTF, name, STR_CS_FACE, STR_AT(CS_CHARACTER_NAMES, REC(rec)->character), U32(letter));
        { int32_t t = find_texture(frame, name, model); GVAR(int32_t, HUD(player, 3)) = t; }
        GPTR(uint8_t, HUD(player, 3))[4] = 0;
        GVAR(int16_t, HUD(player, 3) + 8) = (int16_t)(x + 10);
        GVAR(int16_t, HUD(player, 3) + 10) = -0x141;
        gdl_call_i4(FN_CS_SPRINTF, name, STR_CS_ATTS, STR_AT(CS_CLASS_NAMES, I32(rec + 4)), U32(letter));
        { int32_t t = find_texture(frame, name, model); GVAR(int32_t, HUD(player, 5)) = t; }
        GPTR(uint8_t, HUD(player, 5))[4] = 0;
        GVAR(int16_t, HUD(player, 5) + 8) = (int16_t)(x + 0x2E);
        y = I32(CS_LOWRES) != 0 ? -0x158 : -0x15B;
        GVAR(int16_t, HUD(player, 5) + 10) = y;
        if (I32(CS_LOWRES) != 0)
            GVAR(uint16_t, HUD(player, 5) + 6) |= 0x10;
        gdl_call_i4(FN_CS_SPRINTF, name, STR_CS_HEALTH, U32(letter), 0);
        { int32_t t = find_texture(frame, name, model); GVAR(int32_t, HUD(player, 6)) = t; }
        GPTR(uint8_t, HUD(player, 6))[4] = 0;
        GVAR(int16_t, HUD(player, 6) + 8) = (int16_t)x;
        y = I32(CS_LOWRES) != 0 ? -0x156 : -0x158;
        GVAR(int16_t, HUD(player, 6) + 10) = y;
        if (I32(CS_LOWRES) != 0)
            GVAR(uint16_t, HUD(player, 6) + 6) |= 0x10;
        I32(rec + 0x960) = 1;
    }
    if (I32(CS_GAME_STATE) == 0x400A) {
        GPTR(uint8_t, BORDER(player, 0))[4] = 0;
        GPTR(uint8_t, BORDER(player, 1))[4] = 0;
        GPTR(uint8_t, BORDER(player, 2))[4] = 1;
        GPTR(uint8_t, BORDER(player, 3))[4] = 1;
        if ((uint32_t)(REC(rec)->state - 4) < 2u) {
            gdl_call_i4(FN_CS_SPRINTF, name, STR_CS_S1_CHAR, STR_AT(CS_CHARACTER_NAMES, REC(rec)->character), U32(letter));
            { int32_t t = MBOX_FindTextureMode(name, 0, 1); GVAR(int32_t, BORDER(player, 0)) = t; }
            gdl_call_i4(FN_CS_SPRINTF, name, STR_CS_S2_CHAR, STR_AT(CS_CHARACTER_NAMES, REC(rec)->character), U32(letter));
            { int32_t t = MBOX_FindTextureMode(name, 0, 1); GVAR(int32_t, BORDER(player, 1)) = t; }
        } else if (REC(rec)->state == 1) {
            gdl_call_i4(FN_CS_SPRINTF, name, STR_CS_S1, U32(letter), 0);
            { int32_t t = MBOX_FindTextureMode(name, 0, 1); GVAR(int32_t, BORDER(player, 0)) = t; }
            gdl_call_i4(FN_CS_SPRINTF, name, STR_CS_S2, U32(letter), 0);
            { int32_t t = MBOX_FindTextureMode(name, 0, 1); GVAR(int32_t, BORDER(player, 1)) = t; }
            gdl_call_i4(FN_CS_SPRINTF, name, STR_CS_S1, STR_AT(CS_CLASS_PANELS, I32(rec + 4)), 0);
            { int32_t t = MBOX_FindTextureMode(name, 0, 1); GVAR(int32_t, BORDER(player, 2)) = t; }
            gdl_call_i4(FN_CS_SPRINTF, name, STR_CS_S2, STR_AT(CS_CLASS_PANELS, I32(rec + 4)), 0);
            { int32_t t = MBOX_FindTextureMode(name, 0, 1); GVAR(int32_t, BORDER(player, 3)) = t; }
            GPTR(uint8_t, BORDER(player, 2))[4] = 0;
            GPTR(uint8_t, BORDER(player, 3))[4] = 0;
        } else {
            gdl_call_i4(FN_CS_SPRINTF, name, STR_CS_S1, U32(letter), 0);
            { int32_t t = MBOX_FindTextureMode(name, 0, 1); GVAR(int32_t, BORDER(player, 0)) = t; }
            gdl_call_i4(FN_CS_SPRINTF, name, STR_CS_S2, U32(letter), 0);
            { int32_t t = MBOX_FindTextureMode(name, 0, 1); GVAR(int32_t, BORDER(player, 1)) = t; }
        }
    }
    gdl_guest_frame_release();
}
