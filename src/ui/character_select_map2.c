/* Module "character_select", realm map screen (wave 1c): the start of the map screen (0x800849D0).
 * See character_select.h. */
#include "gdl_fp.h"
#include "character_select.h"
#include "game/player.h"
#include "game/camera.h"       /* CameraTrackClear */
#include "engine/mb_tree.h"
#include "ui/text.h"
#include "math/gdl_math.h"   /* RandInt, RandFloat */
#include "libc/gdl_libc.h"   /* gdl_strlen */
#include "game/missiles.h"   /* MissilesNop4 */

#define I32(a) GVAR(int32_t, a)
#define U32(a) GVAR(uint32_t, a)
#define F32(a) GVAR(float, a)
#define PLAYER_AT(i) ((gaddr)(G_PLAYERS + (uint32_t)(i) * PLAYER_STRIDE))
#define REC(r) GPTR(Player, r)
#define LEVEL(i) GPTR(CsLevel, CS_LEVELS + (uint32_t)(i) * sizeof(CsLevel))

#define PI_F 0x40490FDBu      /* pi */
#define MINUS_PI_F 0xC0490FDBu /* -pi */
#define TWO_PI_F 0x40C90FDBu  /* 2 pi */
#define HALF_PI_F 0x3FC90FDBu /* pi / 2 */

/* bridged routines (their own tests verify them) */
static gaddr new_object_node_by_name(gaddr name, gaddr parent, uint32_t flags)
{
    return (gaddr)gdl_call_i4(FN_CS_NEW_OBJECT_NODE_BY_NAME, name, 0, parent, flags);
}
static gaddr add_blit_by_name(gaddr name, int32_t x, int32_t y)
{
    return (gaddr)gdl_call_i4(FN_CS_ADD_BLIT_BY_NAME, name, (uint32_t)x, (uint32_t)y, 0);
}

/* the angle brought into (-pi, pi] by one turn */
static float wrap_angle(float a)
{
    if (gdl_bits_float(PI_F) < a)
        return a - gdl_bits_float(TWO_PI_F);
    if (a <= gdl_bits_float(MINUS_PI_F))
        return a + gdl_bits_float(TWO_PI_F);
    return a;
}

/* 0x800849D0  Start of the realm map screen (game state 0x400C): the select world "worldsel" with its
 * ("WSELNS_FIREWALL") fire-wall object, four lightning nodes, the players' panels (the players in state 1 or 7 load
 * their models first), the map markers TRAVELED / COMPLETE, a root node for the map, the 12 rune stones
 * (RUNE_ON<realm><n> for a rune a player holds, else RUNE_OFF with +2 = 0x50) and the 8 level nodes (hidden
 * without their passport bit), the level shown first (map level 8 when the passports of the players have all
 * eight low bits; the first level whose runes are missing from the players' runes when the game was left from
 * level 5, else the level with the smallest word at CS_BLITS_13 when one of them is set), the camera behind it
 * and the title of the level. */
void MapScreenStart(void)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x68);
    gaddr text = frame + 0x10;
    uint32_t runes = 0, passports = 0;
    gaddr obj, root;

    U32(CS_GAME_STATE) = 0x400C;
    I32(CS_PAUSED) = 0;
    I32(CS_CHARACTER_SELECT) = 0;
    I32(CS_END_COUNTDOWN) = 0;
    CameraTrackClear();
    I32(CS_LEVEL_MODE) = -1;
    gdl_call_i4(FN_CS_MUSIC_MODE, 2, 0, 0, 0);
    gdl_call_i4(FN_CS_DEBUG_TEXT_RESET, 2, (uint32_t)-1, 0, 0);
    gdl_call_i4(FN_CS_SHOW_STATIC, (uint32_t)-1, 1, (uint32_t)-1, 0);
    gdl_call_i4(FN_CS_WORLD_RESET, 0, 0, 0, 0);
    I32(CS_MAP_OBJSET) = (int32_t)gdl_call_i4(FN_CS_WORLD_LOAD_NAMED, STR_CS_WORLDSEL, 1, (uint32_t)-1, 0);
    U32(CS_LEVELADV_TREE) = U32(CS_WORLD_ANIM_FILE);
    gdl_call_i4(FN_CS_WORLD_MARKERS, 0, 0, 0, 0);
    gdl_call_i4(FN_CS_WORLD_START, 0, 0, 0, 0);
    gdl_call_i4(FN_CS_CAMERA_INIT_ALL, 0, 0, 0, 0);
    obj = (gaddr)gdl_call_i4(FN_CS_WORLD_OBJ_FIND, STR_CS_FIREWALL, 0, 0, 0);
    if (obj == 0)
        U32(CS_MAP_FIREWALL) = 0;
    else
        U32(CS_MAP_FIREWALL) = U32(obj + 0x28);
    U32(CS_MAP_D05C) = 0;
    gdl_call_i4(FN_CS_CAMERA_INIT_ALL, 0, 0, 0, 0);
    gdl_call_f1(FN_CS_SET_FOV, F32(CS_MAP_FOV));
    for (int32_t i = 0; i < 4; i++) {
        gaddr node;

        gdl_call_i4(FN_CS_SPRINTF, text, STR_CS_LIGHTNING, (uint32_t)i, 0);
        node = new_object_node_by_name(text, 0, 0);
        U32(CS_MAP_LIGHTNING + (uint32_t)i * 4u) = node;
        MBNodeSetFlags(node, 0x880801u, 0);
        F32(CS_MAP_LIGHT_TIME) = F32(CS_GAME_TIME) + 2.0f;
        U32(CS_MAP_LIGHT_TIME + 4) = 0;
    }
    for (int32_t i = 0; i < 4; i++) {
        gaddr rec = PLAYER_AT(i);
        int32_t state = REC(rec)->state;
        uint32_t code;

        if (state == 1 || state == 7) {
            gdl_call_i4(FN_CS_PLAYER_MODELS_LOAD, (uint32_t)i, rec, (uint32_t)-1, U32(rec + 0xD0));
            code = 1;
        } else {
            code = (uint32_t)PlayerStateCode(i);
        }
        gdl_call_i4(FN_CS_RUNE_PANEL, (uint32_t)i, code, 0, 0);
        state = REC(rec)->state;
        if ((uint32_t)(state - 4) < 2u || state == 1 || state == 7) {
            runes |= U32(rec + CS_REC_RUNES);
            passports |= gdl_call_i4(FN_CS_PASSPORT_BITS, rec, 0, 0, 0);
        }
    }
    add_blit_by_name(STR_CS_S3_MID, 0xE0, 0x4F);
    add_blit_by_name(STR_CS_S4_MID, 0xE0, 0x3F);
    U32(CS_MAP_BLIT_DONE) = add_blit_by_name(STR_CS_TRAVELED, 0xC0, 0x17F);
    GPTR(uint8_t, U32(CS_MAP_BLIT_DONE))[4] = 1;
    GVAR(int16_t, U32(CS_MAP_BLIT_DONE) + 0xC) = 0x80;
    GVAR(int16_t, U32(CS_MAP_BLIT_DONE) + 0xE) = 0x80;
    U32(CS_MAP_BLIT_OPEN) = add_blit_by_name(STR_CS_COMPLETE, 0xC0, 0x17F);
    GPTR(uint8_t, U32(CS_MAP_BLIT_OPEN))[4] = 1;
    GVAR(int16_t, U32(CS_MAP_BLIT_OPEN) + 0xC) = 0x80;
    GVAR(int16_t, U32(CS_MAP_BLIT_OPEN) + 0xE) = 0x80;
    U32(CS_MAP_ROOT) = (gaddr)gdl_call_i4(FN_CS_NEW_OBJECT_NODE, (uint32_t)-1, 0, 0, 0);
    MBNodeSetFlags(U32(CS_MAP_ROOT), 8, 0);
    root = U32(CS_MAP_ROOT);
    U32(CS_MAP_SCALE) = 0x3F4CCCCDu;
    F32(root + 0x30) = gdl_bits_float(0x3F4CCCCDu);
    F32(root + 0x34) = gdl_bits_float(0x3F4CCCCDu);
    F32(root + 0x38) = gdl_bits_float(0x3F4CCCCDu);
    U32(CS_MAP_POS) = 0;
    U32(CS_MAP_POS + 4) = 0;
    U32(CS_MAP_POS + 8) = 0;
    for (int32_t realm = 0; realm < 4; realm++) {
        for (int32_t s = 0; s < 3; s++) {
            int32_t bit = realm * 3 + s;
            gaddr node;

            if ((runes & (1u << (bit & 31))) == 0) {
                gdl_call_i4(FN_CS_SPRINTF, text, STR_CS_RUNE_OFF, (uint32_t)(int32_t)GVAR(int8_t, STR_CS_RUNE_REALMS + (uint32_t)realm), (uint32_t)(s + 1));
                node = new_object_node_by_name(text, U32(CS_MAP_ROOT), 0x800);
                U32(CS_RUNE_NODES + (uint32_t)bit * 4u) = node;
                GVAR(int16_t, node + 2) = 0x50;
            } else {
                gdl_call_i4(FN_CS_SPRINTF, text, STR_CS_RUNE_ON, (uint32_t)(int32_t)GVAR(int8_t, STR_CS_RUNE_REALMS + (uint32_t)realm), (uint32_t)(s + 1));
                node = new_object_node_by_name(text, U32(CS_MAP_ROOT), 0x800);
                U32(CS_RUNE_NODES + (uint32_t)bit * 4u) = node;
            }
        }
    }
    for (int32_t i = 0; i < 8; i++) {
        gaddr node;

        gdl_call_i4(FN_CS_SPRINTF, text, STR_CS_LEVEL_NODE, (uint32_t)(int32_t)GVAR(int8_t, CS_LEVELS + (uint32_t)i * 0x24u + 4u), 0);
        node = new_object_node_by_name(text, U32(CS_MAP_ROOT), 0x800);
        U32(CS_LEVEL_NODES + (uint32_t)i * 4u) = node;
        if ((passports & LEVEL(i)->bit) == 0)
            MBNodeSetFlags(node, 1, 0);
    }
    F32(CS_MAP_TIME) = F32(CS_GAME_TIME) + 2.0f;
    if ((passports & 0xFFu) == 0xFFu) {
        I32(CS_MAP_LEVEL) = 8;
    } else if (I32(CS_LEVEL_SAVED) == 5) {
        int32_t idx = 0;

        do {
            if ((runes & (uint32_t)LEVEL(idx)->info10) != (uint32_t)LEVEL(idx)->info10)
                break;
            idx++;
        } while (idx < 9);
        I32(CS_MAP_LEVEL) = idx == 9 ? 0 : idx;
    } else {
        int32_t best = 0x7FFFFFFF;
        int32_t any = 0;

        for (int32_t i = 0; i < 9; i++) {
            int32_t v = I32(CS_BLITS_13 + (uint32_t)i * 4u);

            if (v != 0)
                any = 1;
            if (v < best) {
                best = v;
                I32(CS_MAP_LEVEL) = i;
            }
            if (!any)
                I32(CS_MAP_LEVEL) = 0;
        }
    }
    {
        float yaw = F32(CS_LEVELS + (uint32_t)I32(CS_MAP_LEVEL) * 0x24u + 8u);
        float a, b;

        U32(CS_CAM_PITCH_BLOCK + 0xA4) = 0x41A00000u;   /* camera distance 20 */
        U32(CS_CAM_PITCH_BLOCK + 0xB4) = 0xBE060A92u;   /* pitch */
        U32(CS_CAM_PITCH_BLOCK + 0x58) = 0x40900000u;   /* height 4.5 */
        U32(CS_MAP_CAM_A) = 0x42340000u;
        U32(CS_MAP_CAM_A + 8) = 0xC25C0000u;
        U32(CS_MAP_CAM_A + 4) = 0x40F00000u;
        F32(CS_MAP_YAW) = yaw;
        U32(CS_MAP_ANGLES) = 0;
        a = yaw + gdl_bits_float(PI_F);
        F32(CS_CAM_YAW) = yaw;
        F32(CS_MAP_ANGLES + 4) = wrap_angle(a);
        b = F32(CS_MAP_YAW) - gdl_bits_float(HALF_PI_F);
        F32(CS_MAP_ANGLES + 8) = wrap_angle(b);
    }
    F32(root + 0x60) = F32(CS_MAP_POS);
    F32(root + 0x64) = F32(CS_MAP_POS + 4);
    F32(root + 0x68) = F32(CS_MAP_POS + 8);
    gdl_call_i4(FN_CS_MAT_FROM_ANGLES, root + 0x3C, CS_MAP_ANGLES, 0, 0);
    gdl_call_i4(FN_CS_MAP_LEVEL_TITLE, 0, 0, 0, 0);
    gdl_call_i4(FN_CS_SOUND_B37C, 0, 0, 0, 0);
    I32(CS_VBL_AT_LAST_FRAME) = -1;
    I32(CS_FIELDS_THIS_FRAME) = 0;
    gdl_guest_frame_release();
}

/* print the integer `value` at the map's count-down position (font 6, red) */
static void count_text(gaddr frame, int32_t y, float value)
{
    U32(frame + 0x10) = STR_CS_PERCENT_D;
    I32(frame + 0x14) = (int32_t)value;
    TextPrintf(-0x100, y, 6, 0xFF0000, STR_CS_PERCENT_D);
}

static gaddr draw_string(gaddr frame, int32_t x, int32_t y, int32_t font, uint32_t colour, int32_t msg, int32_t line)
{
    I32(frame + 0x10) = msg;
    I32(frame + 0x14) = line;
    return DrawStringText(x, y, font, colour, msg, line);
}

/* 0x800853A4  One frame of the realm map screen.  The lightning nodes (CS_MAP_LIGHTNING) are shown again when
 * their time is up (CS_MAP_LIGHT_TIME + 4), and one random node is hidden for a random time; the rune stones are
 * refreshed (MapRunesUpdate), the fire wall is shown while the players hold the passport bits 1..6; the world data
 * of the selected level is loaded and the players' exit destination is the level number << 8.  With game mode 2
 * or more the held switches 0x400 / 0x200 of player 3 turn the field of view of the map by 10 degrees a second and
 * print it ("HANG: %.1f").  Then the state machine CS_MAP_D05C runs, timed by CS_MAP_TIME:
 *  0 the text of message 0x98 grows by one character per tenth of a second (3 s), then state 1;
 *  1 the map time is set 30 s ahead, state 2;
 *  2 the level is chosen: the count-down is printed; with time left and none of the switches 0xE00 the title and
 *    the angles / scale of the map root node are set; else the screen leaves: state 8 when the level has a number,
 *    else 3;
 *  3 two seconds, state 4;   4 the three map camera words move in (CS_MAP_CAM_A scaled by 1 - t / 2), state 5;
 *  5 the first of the levels 10 and 11 whose passport and rune needs the players meet is the level (else 9), 15 s,
 *    state 6;
 *  6 the same count-down, the level title (message 0x99) and the markers; the leave test as in state 2, state 8;
 *  8 the leaving: sounds, the visit count of the level raised, state 9, 2 s, the camera distance saved;
 *  7, 9 and above: the camera distance falls back to 1 (returns 1 when the time is up) and the title is shown.
 * With one player (game flags bit 2) the map time is held 30 s ahead; else in states 2 and 6 the map camera yaw
 * is brought to that of the level (at most pi / 2 a second) and, when it has arrived, the players' switches 0x20 /
 * 0x80 step the selection to the previous / next level whose needs are met (levels 0..8 in state 2, 9..11 in
 * state 6). */
int32_t MapScreenUpdate(void)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x38);
    int32_t result = 0;
    uint32_t switches = 0;
    float left;
    int32_t level;

    gdl_call_i4(FN_CS_WORLD_ANIMS_UPDATE, 0, 0, 0, 0);
    if (F32(CS_MAP_LIGHT_TIME + 4) <= F32(CS_GAME_TIME)) {
        for (int32_t i = 0; i < 4; i++)
            MBNodeSetFlags(U32(CS_MAP_LIGHTNING + (uint32_t)i * 4u), 1, 0);
    }
    if (F32(CS_MAP_LIGHT_TIME) <= F32(CS_GAME_TIME)) {
        int32_t which = RandInt(4);
        float r1 = RandFloat(1.0f);
        float r2;

        F32(CS_MAP_LIGHT_TIME) = F32(CS_GAME_TIME) + gdl_bits_float(0x3DCCCCCDu) + r1;
        r2 = RandFloat(6.0f);
        F32(CS_MAP_LIGHT_TIME + 4) = (r2 + 3.0f) * gdl_bits_float(0x3D086595u) + F32(CS_GAME_TIME);
        MBNodeClearFlags(U32(CS_MAP_LIGHTNING + (uint32_t)which * 4u), 1, 0);
    }
    gdl_call_i4(FN_CS_MAP_RUNES_UPDATE, 0, 0, 0, 0);
    if ((U32(CS_PASSPORTS_HELD) & 0x7E) == 0x7E)
        MBNodeSetFlags(U32(CS_MAP_FIREWALL), 2, 0);
    else
        MBNodeClearFlags(U32(CS_MAP_FIREWALL), 2, 0);
    level = (int32_t)(U32(CS_LEVELS + (uint32_t)I32(CS_MAP_LEVEL) * 0x24u) << 8);
    gdl_call_i4(FN_CS_WORLD_DATA_LOAD, (uint32_t)level, 0, 0, 0);
    if ((U32(CS_GAME_FLAGS) & 4) == 0) {
        for (int32_t i = 0; i < 4; i++) {
            gaddr rec = PLAYER_AT(i);

            I32(rec + CS_REC_EXIT_DEST) = level;
            if (REC(rec)->state == 1 || REC(rec)->state == 7)
                switches |= U32(CS_SWITCHES_RAW + (uint32_t)i * 4u);
        }
    }
    if (I32(CS_GAME_MODE) >= 2) {
        uint32_t held = U32(CS_SWITCHES_HELD + 8);
        gdl_guest_regs r = { { 0 } };

        if ((held & 0x400) != 0)
            F32(CS_MAP_FOV) = F32(CS_FRAME_TIME) * gdl_bits_float(0x3E32B8C3u) + F32(CS_MAP_FOV);
        if ((held & 0x200) != 0)
            F32(CS_MAP_FOV) = -(F32(CS_FRAME_TIME) * gdl_bits_float(0x3E32B8C3u) - F32(CS_MAP_FOV));
        r.a[0] = 0x1800;
        r.a[1] = 1;
        r.a[2] = 0x1C;
        r.a[3] = STR_CS_HANG;
        r.stack[0] = gdl_fbits(F32(CS_MAP_FOV) * 180.0f * gdl_bits_float(0x3EA2F983u));
        r.stack_words = 1;
        gdl_guest_call(FN_CS_DEBUG_TEXT, &r);
    }
    gdl_call_f1(FN_CS_SET_FOV, F32(CS_MAP_FOV));
    left = F32(CS_MAP_TIME) - F32(CS_GAME_TIME);
    switch (U32(CS_MAP_D05C)) {
    case 0:
        if (left <= 0.0f) {
            U32(CS_MAP_D05C) = 1;
        } else {
            int32_t shown = (int32_t)((3.0f - left) * 10.0f) + 1;
            gaddr text = draw_string(frame, -0x100, 0x90, 6, 0xFFFFFF, 0x98, 0);
            int32_t len = gdl_strlen(GPTR(const char, U32(text + 0xC)));

            if (len < shown)
                shown = len;
            GVAR(uint8_t, U32(text + 0xC) + (uint32_t)shown) = 0;
        }
        break;
    case 1:
        F32(CS_MAP_TIME) = F32(CS_GAME_TIME) + 30.0f;
        U32(CS_MAP_D05C) = 2;
        break;
    case 2:
        count_text(frame, 0x11C, left + 0.5f);
        if (left <= 0.0f || (switches & 0xE00) != 0) {
            U32(CS_MAP_D05C) = I32(CS_LEVELS + (uint32_t)I32(CS_MAP_LEVEL) * 0x24u) != -1 ? 8 : 3;
        } else {
            gaddr root;

            gdl_call_i4(FN_CS_MAP_LEVEL_TITLE, 0, 0, 0, 0);
            F32(CS_MAP_ANGLES + 4) = wrap_angle(F32(CS_CAM_YAW) + gdl_bits_float(PI_F));
            F32(CS_MAP_ANGLES + 8) = wrap_angle(F32(CS_CAM_YAW) - gdl_bits_float(HALF_PI_F));
            root = U32(CS_MAP_ROOT);
            F32(root + 0x60) = F32(CS_MAP_POS);
            F32(root + 0x64) = F32(CS_MAP_POS + 4);
            F32(root + 0x68) = F32(CS_MAP_POS + 8);
            gdl_call_i4(FN_CS_MAT_FROM_ANGLES, root + 0x3C, CS_MAP_ANGLES, 0, 0);
            root = U32(CS_MAP_ROOT);
            F32(root + 0x30) = F32(CS_MAP_SCALE);
            F32(root + 0x34) = F32(CS_MAP_SCALE);
            F32(root + 0x38) = F32(CS_MAP_SCALE);
        }
        break;
    case 3:
        F32(CS_MAP_TIME) = F32(CS_GAME_TIME) + 2.0f;
        U32(CS_MAP_D05C) = 4;
        break;
    case 4:
        if (left <= 0.0f) {
            U32(CS_MAP_D05C) = 5;
        } else {
            for (int32_t i = 0; i < 3; i++) {
                float k = -(left * 0.5f - 1.0f);

                F32(CS_CAM_PITCH_BLOCK + 0x54 + (uint32_t)i * 4u) = F32(CS_MAP_CAM_A + (uint32_t)i * 4u) * k;
            }
        }
        break;
    case 5:
        U32(CS_MAP_D05C) = 6;
        F32(CS_MAP_TIME) = F32(CS_GAME_TIME) + 15.0f;
        I32(CS_MAP_LEVEL) = 9;
        for (int32_t i = 10; i < 12; i++) {
            uint32_t need = U32(CS_LEVELS + (uint32_t)i * 0x24u + 0x18);
            uint32_t need2 = U32(CS_LEVELS + (uint32_t)i * 0x24u + 0x1C);

            if ((U32(CS_PASSPORTS_HELD) & need) == need && (U32(CS_RUNES_HELD) & need2) == need2) {
                I32(CS_MAP_LEVEL) = i;
                break;
            }
        }
        U32(CS_CAM_PITCH_BLOCK + 0x54) = U32(CS_MAP_CAM_A);
        U32(CS_CAM_PITCH_BLOCK + 0x58) = U32(CS_MAP_CAM_A + 4);
        U32(CS_CAM_PITCH_BLOCK + 0x5C) = U32(CS_MAP_CAM_A + 8);
        break;
    case 6:
        count_text(frame, 0x11C, left + 0.5f);
        if (left <= 0.0f || (switches & 0xE00) != 0) {
            U32(CS_MAP_D05C) = 8;
        } else {
            TextPushScale(gdl_bits_float(0x3FD9999Au));
            draw_string(frame, -0x100, 10, 6, 0xFFFFFF, 0x99, I32(CS_MAP_LEVEL));
            TextPopScale();
            gdl_call_i4(FN_CS_MAP_LEVEL_MARKERS, 0, 0, 0, 0);
        }
        break;
    case 8:
        MissilesNop4(4);
        gdl_call_i4(FN_CS_SOUND_B64C, 4, 0, 0, 0);
        gdl_call_i4(FN_CS_SOUND_8834, U32(CS_LEVELS + (uint32_t)I32(CS_MAP_LEVEL) * 0x24u), 0, 0, 0);
        U32(CS_MAP_D05C) = 9;
        I32(CS_BLITS_13 + (uint32_t)I32(CS_MAP_LEVEL) * 4u) = I32(CS_BLITS_13 + (uint32_t)I32(CS_MAP_LEVEL) * 4u) + 1;
        F32(CS_MAP_TIME) = F32(CS_GAME_TIME) + 2.0f;
        F32(CS_MAP_SAVED_DIST) = F32(CS_CAM_DIST);
        break;
    default:
        if (left <= 0.0f) {
            F32(CS_CAM_DIST) = 1.0f;
            result = 1;
        } else {
            F32(CS_CAM_DIST) = (F32(CS_MAP_SAVED_DIST) - 1.0f) * left * 0.5f + 1.0f;
        }
        gdl_call_i4(FN_CS_MAP_LEVEL_TITLE, 1, 0, 0, 0);
        break;
    }
    if ((U32(CS_GAME_FLAGS) & 4) != 0) {
        F32(CS_MAP_TIME) = F32(CS_GAME_TIME) + 30.0f;
    } else if (U32(CS_MAP_D05C) == 2 || U32(CS_MAP_D05C) == 6) {
        if (F32(CS_CAM_YAW) == F32(CS_MAP_YAW)) {
            int32_t dir = -1;

            if ((switches & 0x20) == 0)
                dir = 0;
            if ((switches & 0x80) != 0)
                dir = 1;
            if (dir != 0) {
                int32_t start = I32(CS_MAP_LEVEL);
                uint32_t state = U32(CS_MAP_D05C);

                for (;;) {
                    uint32_t need, need2;

                    I32(CS_MAP_LEVEL) = I32(CS_MAP_LEVEL) + dir;
                    if (state == 2) {
                        if (I32(CS_MAP_LEVEL) < 0)
                            I32(CS_MAP_LEVEL) = 8;
                        if (!(I32(CS_MAP_LEVEL) < 9))
                            I32(CS_MAP_LEVEL) = 0;
                    } else if (I32(CS_MAP_LEVEL) < 9 || !(I32(CS_MAP_LEVEL) < 12)) {
                        I32(CS_MAP_LEVEL) = start;
                        break;
                    }
                    need = U32(CS_LEVELS + (uint32_t)I32(CS_MAP_LEVEL) * 0x24u + 0x18);
                    need2 = U32(CS_LEVELS + (uint32_t)I32(CS_MAP_LEVEL) * 0x24u + 0x1C);
                    if ((U32(CS_PASSPORTS_HELD) & need) == need && (U32(CS_RUNES_HELD) & need2) == need2)
                        break;
                }
            }
            F32(CS_MAP_YAW) = F32(CS_LEVELS + (uint32_t)I32(CS_MAP_LEVEL) * 0x24u + 8u);
        } else {
            float w = wrap_angle(F32(CS_MAP_YAW) - F32(CS_CAM_YAW));
            float step = F32(CS_FRAME_TIME) * gdl_bits_float(HALF_PI_F);
            float delta;

            if (w < -step)
                delta = -step;
            else if (w <= step)
                delta = w;
            else
                delta = step;
            F32(CS_CAM_YAW) = F32(CS_CAM_YAW) + delta;
        }
    }
    gdl_guest_frame_release();
    return result;
}
