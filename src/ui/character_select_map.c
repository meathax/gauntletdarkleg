/* Module "character_select", realm map part (0x80084584 .. 0x800853A4): the
 * level marker blits, the level title and the rune stones of the realm map
 * shown between levels.  See character_select.h. */
#include "gdl_fp.h"
#include "character_select.h"
#include "ui/text.h"
#include "game/player.h"
#include "game/level_logic.h" /* HudUpdateItemIcons */
#include "engine/mb_tree.h"
#include "engine/mb_core.h"
#include "engine/mb_assets.h"

#define I32(a) GVAR(int32_t, a)
#define U32(a) GVAR(uint32_t, a)
#define F32(a) GVAR(float, a)
#define AT4(base, i) GPTR(int32_t, (base) + (uint32_t)(i) * 4u)
#define PLAYER_AT(i) ((gaddr)(G_PLAYERS + (uint32_t)(i) * PLAYER_STRIDE))
#define REC(r) GPTR(Player, r)
#define LEVEL(i) GPTR(CsLevel, CS_LEVELS + (uint32_t)(i) * sizeof(CsLevel))

#define CS_PI 0x40490FDBu       /* pi */
#define CS_MINUS_PI 0xC0490FDBu /* -pi */
#define CS_TWO_PI 0x40C90FDBu   /* 2 pi */
#define CS_PI_8 0x3EC90FDBu     /* pi / 8 */

/* State of a player that counts for the map (joining 4/5, playing 1, 7). */
static int map_player_counts(int32_t state)
{
    return (uint32_t)(state - 4) < 2u || state == 1 || state == 7;
}

/* 0x80084584  Show the two markers of the selected realm level while the map
 * camera is within pi/8 of the level's yaw: the "open" marker
 * (CS_MAP_BLIT_OPEN) when the playing players hold every rune the level needs
 * and none of its passport bits, the "done" marker (CS_MAP_BLIT_DONE) when
 * they hold the passport bit but not every rune, neither otherwise; with both,
 * only the open one.  Away from the level yaw both are hidden. */
void MapLevelMarkers(void)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    uint32_t runes = 0, passports = 0;
    int32_t all = 0, done = 0;
    CsLevel *l;
    float d;

    gdl_guest_frame(0x38);
    for (int32_t i = 0; i < 4; i++) {
        if (!map_player_counts(REC(PLAYER_AT(i))->state))
            continue;
        runes |= GVAR(uint32_t, PLAYER_AT(i) + CS_REC_RUNES);
        passports |= gdl_call_i4(FN_CS_PASSPORT_BITS, PLAYER_AT(i), 0, 0, 0);
    }
    l = LEVEL(I32(CS_MAP_LEVEL));
    d = F32(CS_CAM_YAW) - F32(CS_MAP_YAW);
    if (gdl_bits_float(CS_PI) < d)
        d = d - gdl_bits_float(CS_TWO_PI);
    else if (d <= gdl_bits_float(CS_MINUS_PI))
        d = d + gdl_bits_float(CS_TWO_PI);
    if (!(__builtin_fabsf(d) < gdl_bits_float(CS_PI_8))) {
        if (U32(CS_MAP_BLIT_DONE) != 0)
            GPTR(uint8_t, U32(CS_MAP_BLIT_DONE))[4] = 1;
        if (U32(CS_MAP_BLIT_OPEN) != 0)
            GPTR(uint8_t, U32(CS_MAP_BLIT_OPEN))[4] = 1;
        gdl_guest_frame_release();
        return;
    }
    if (((runes & (uint32_t)l->info10) ^ (uint32_t)l->info10) == 0)
        all = 1;
    if ((passports & l->bit) != 0)
        done = 1;
    switch ((all << 1) + done) {
    case 1: /* passport bit held, runes missing */
        GPTR(uint8_t, U32(CS_MAP_BLIT_DONE))[4] = 0;
        GPTR(uint8_t, U32(CS_MAP_BLIT_OPEN))[4] = 1;
        break;
    case 3: /* both: only the open marker */
        GPTR(uint8_t, U32(CS_MAP_BLIT_DONE))[4] = 1;
        GPTR(uint8_t, U32(CS_MAP_BLIT_OPEN))[4] = 0;
        break;
    default: /* 0 and 2: both hidden */
        GPTR(uint8_t, U32(CS_MAP_BLIT_DONE))[4] = 1;
        GPTR(uint8_t, U32(CS_MAP_BLIT_OPEN))[4] = 1;
        break;
    }
    gdl_guest_frame_release();
}

static gaddr draw_string(gaddr frame, int32_t x, int32_t y, int32_t font, uint32_t colour, int32_t msg, int32_t line)
{
    I32(frame + 0x10) = msg;
    I32(frame + 0x14) = line;
    return DrawStringText(x, y, font, colour, msg, line);
}

/* 0x800847B0  Title of the selected realm level, drawn while the map camera
 * is exactly at the level's yaw: the level name (message 0x99, line = level
 * index; yellow blinking with bit 2 of the game time when `choosing`), then
 * below it message 0x9B line 0..2 (no rune / some runes / the passport only)
 * when choosing and the players lack runes, or message 0x9A with the level's
 * word +0x0C when not choosing.  Then the markers (MapLevelMarkers). */
void MapLevelTitle(int32_t choosing)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    uint32_t runes = 0;
    int32_t level;
    gaddr frame = gdl_guest_frame(0x40);
    CsLevel *l;

    for (int32_t i = 0; i < 4; i++) {
        if (!map_player_counts(REC(PLAYER_AT(i))->state))
            continue;
        runes |= GVAR(uint32_t, PLAYER_AT(i) + CS_REC_RUNES);
        gdl_call_i4(FN_CS_PASSPORT_BITS, PLAYER_AT(i), 0, 0, 0);
    }
    level = I32(CS_MAP_LEVEL);
    l = LEVEL(level);
    if (F32(CS_CAM_YAW) == F32(CS_MAP_YAW)) {
        float saved = mb_tree_800ae2c4(2.0f);
        uint32_t colour;

        if (choosing == 0) {
            colour = 0xFFFFFF;
        } else {
            colour = 0xFFFF00;
            if (U32(CS_GAME_TIME_MS) & 4)
                colour = 0xFFFFFF;
        }
        TextPushScale(gdl_bits_float(0x3FD9999Au)); /* 1.7 */
        draw_string(frame, -0x100, 10, 6, colour, 0x99, I32(CS_MAP_LEVEL));
        TextPopScale();
        if (choosing != 0) {
            uint32_t have = runes & (uint32_t)l->info10;
            int32_t line = 3;
            if (have != (uint32_t)l->info10) {
                line = 2;
                if (have == 0)
                    line = l->info14 == 1;
            }
            if (line < 3) {
                TextPushScale(0.75f);
                draw_string(frame, -0x100, 0x90, 6, 0xFFFFFF, 0x9B, line);
                TextPopScale();
            }
        } else {
            draw_string(frame, -0x100, 0x90, 6, 0xFFFFFF, 0x9A, l->realm);
        }
        mb_tree_800ae2c4(saved);
    }
    MapLevelMarkers();
    gdl_guest_frame_release();
}

/* 0x80085154  Rune stones of the map: collect the runes (CS_RUNES_HELD) and
 * passport bits (CS_PASSPORTS_HELD) of the players that count, give each of
 * the 12 rune nodes (realm "CMDF"[r], stone 1..3) the object RUNE_ON or
 * RUNE_OFF (object set CS_MAP_OBJSET; +2 = 0x50 when off), hide the level
 * nodes of the first 8 levels whose passport bit nobody holds, and refresh
 * the item icons. */
void MapRunesUpdate(void)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x58);
    gaddr name = frame + 0x10;

    U32(CS_RUNES_HELD) = 0;
    U32(CS_PASSPORTS_HELD) = 0;
    for (int32_t i = 0; i < 4; i++) {
        if (!map_player_counts(REC(PLAYER_AT(i))->state))
            continue;
        U32(CS_RUNES_HELD) |= GVAR(uint32_t, PLAYER_AT(i) + CS_REC_RUNES);
        U32(CS_PASSPORTS_HELD) |= gdl_call_i4(FN_CS_PASSPORT_BITS, PLAYER_AT(i), 0, 0, 0);
    }
    for (int32_t realm = 0; realm < 4; realm++) {
        int32_t letter = GVAR(int8_t, STR_CS_RUNE_REALMS + (uint32_t)realm);
        for (int32_t s = 0; s < 3; s++) {
            int32_t bit = realm * 3 + s;
            int32_t on = (I32(CS_RUNES_HELD) >> bit) & 1;
            gaddr node;
            int32_t id;

            gdl_call_i4(FN_CS_SPRINTF, name, on ? STR_CS_RUNE_ON : STR_CS_RUNE_OFF, (uint32_t)letter, (uint32_t)(s + 1));
            id = MBOX_FindObject(name, I32(CS_MAP_OBJSET), I32(CS_MAP_OBJSET), 1);
            MBSetObject(GPTR(MBNode, U32(CS_RUNE_NODES + (uint32_t)bit * 4u)), id);
            node = U32(CS_RUNE_NODES + (uint32_t)bit * 4u);
            GVAR(int16_t, node + 2) = on ? 0 : 0x50;
        }
    }
    for (int32_t i = 0; i < 8; i++) {
        gaddr node = U32(CS_LEVEL_NODES + (uint32_t)i * 4u);
        if ((U32(CS_PASSPORTS_HELD) & LEVEL(i)->bit) == 0)
            MBNodeSetFlags(node, 1, 0);
        else
            MBNodeClearFlags(node, 1, 0);
    }
    I32(CS_ITEM_ICON_TIMER) = 1;
    HudUpdateItemIcons();
    gdl_guest_frame_release();
}
