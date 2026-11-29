/* Module "character_select", screen starts (wave 1c): the start of the character select screen (0x800833D4) and the
 * entry of one player into the game (0x80083CFC).  See character_select.h. */
#include "gdl_fp.h"
#include "character_select.h"
#include "game/player.h"
#include "game/camera.h"       /* CameraTrackClear */
#include "game/frame_misc.h"   /* StatGameBegin, StatPlayerBegin, StatHistogram3 */
#include "game/game_main.h"    /* HealthPerCreditGet */
#include "game/missiles.h"     /* HelpMessagesReset */
#include "ui/attract.h"        /* ScreenBorderBlits */
#include "engine/mb_tree.h"
#include "engine/mb_assets.h"
#include "libc/gdl_libc.h"

/* PowerAdd(rec, 9, 0.0f, flags, scale) as guest code: the float scale is the stack word */
static void power_add(gaddr rec, uint32_t flags, float scale)
{
    gdl_guest_regs r = { { 0 } };

    r.a[0] = rec;
    r.a[1] = 9;
    r.a[2] = 0;
    r.a[3] = flags;
    r.stack[0] = gdl_fbits(scale);
    r.stack_words = 1;
    gdl_guest_call(FN_CS_POWER_ADD, &r);
}

#define I32(a) GVAR(int32_t, a)
#define U32(a) GVAR(uint32_t, a)
#define F32(a) GVAR(float, a)
#define PLAYER_AT(i) ((gaddr)(G_PLAYERS + (uint32_t)(i) * PLAYER_STRIDE))
#define REC(r) GPTR(Player, r)
#define RI(r, off) GVAR(int32_t, (r) + (off))
#define BORDER(player, slot) U32(CS_BORDER_BLITS + (uint32_t)(player) * 0x10u + (slot) * 4u)

/* 0x800833D4  Start of the character select screen (game state 0x400A).  `resume` is 0 for a fresh game (the
 * pace counters, the continues and the help messages are reset and the statistics begin) and non-zero when the
 * screen is entered again with the game in progress (the statistics of a joined player are kept).  Every record gets
 * its number, no joined player keeps a state; the sound is stopped, the select animation file and the player
 * panels are made (unless bit 0 of CS_PLAYER_FLAGS_D454 asks for none), the joined players start as state 1
 * with a fresh passport, the health of a credit, level 1 and the choice made by CsChoiceState; the S1_/S2_
 * border blits of each player are named after character 0 and the four mid-screen blits are added.  Returns 1. */
int32_t CsScreenStart(int32_t resume)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x60);
    gaddr text = frame + 0x10;
    uint32_t in_game = U32(CS_PLAYERS_IN_GAME);

    U32(CS_GAME_STATE) = 0x400A;
    I32(CS_PAUSED) = 0;
    I32(CS_CHARACTER_SELECT) = 0;
    I32(CS_END_COUNTDOWN) = 0;
    I32(CS_DEMO_LEVEL) = -1;
    I32(CS_ICON_TIMER) = 0;
    for (int32_t i = 0; i < 4; i++) {
        gaddr rec = PLAYER_AT(i);

        if ((in_game & (1u << (i & 31))) == 0)
            REC(rec)->state = 0;
        REC(rec)->index = i;
        REC(rec)->timer_1b0 = 0;
        F32(rec + 0x760) = 0.0f;
        F32(rec + 0x75C) = 0.0f;
        I32(rec + 0x778) = 0;
        I32(rec + 0x774) = 0;
        I32(rec + 0x958) = 15;
        I32(rec + 0x95C) = 59;
        I32(rec + 0x7A4) = 0;
    }
    if (resume == 0) {
        HelpMessagesReset();
        CsClearBlits();
        I32(CS_LEVEL_SAVED) = 0;
        I32(CS_PACE_SPEED) = 0;
        I32(CS_PACE_RATE) = 0;
        I32(CS_PACE_HPS) = 0;
        I32(CS_CONTINUES) = 0;
        I32(CS_CONTINUES_B) = 0;
        StatGameBegin();
    }
    gdl_call_i4(FN_CS_SOUND_STOP_ALL, 0, 0, 0, 0);
    gdl_call_i4(FN_CS_AUDIO_PING, 0, 0, 0, 0);
    CameraTrackClear();
    for (int32_t i = 0; i < 4; i++)
        if ((U32(CS_PLAYERS_IN_GAME) & (1u << (i & 31))) != 0)
            gdl_call_i4(FN_CS_BOUGHT_SOUND, (uint32_t)i, 0, 0, 0);
    gdl_call_i4(FN_CS_STREAM_CANCEL, 0, 0, 0, 0);
    gdl_call_i4(FN_CS_MUSIC_MODE, 1, 0, 0, 0);
    gdl_call_i4(FN_CS_DEBUG_TEXT_RESET, 2, (uint32_t)-1, 0, 0);
    I32(CS_LEVEL_MODE) = -1;
    if ((U32(CS_PLAYER_FLAGS_D454) & 1) == 0) {
        gdl_call_i4(FN_CS_SHOW_STATIC, (uint32_t)-1, 1, (uint32_t)-1, 0);
        gdl_call_i4(FN_CS_ANIM_FILE_LOAD, STR_CS_SELECT_ANIM, 0, 1, (uint32_t)-1);
    }
    ScreenBorderBlits();
    gdl_call_i4(FN_CS_CAMERA_INIT_ALL, 0, 0, 0, 0);
    for (int32_t i = 0; i < 4; i++) {
        gaddr rec = PLAYER_AT(i);
        gaddr letter = CS_PLAYER_LETTERS + (uint32_t)i * 4u;

        I32(rec + CS_REC_EXIT_DEST) = I32(CS_EXIT_DEST_2);
        if ((U32(CS_PLAYERS_IN_GAME) & (1u << (i & 31))) == 0) {
            I32(rec + 0x76C) = 0;
        } else {
            float health;
            int32_t choice;

            gdl_call_i4(FN_CS_PASSPORT_ENTRY, (uint32_t)i, 0, 0, 0);
            health = HealthPerCreditGet();
            F32(rec + 0x758) = health;
            F32(rec + 0x1C8) = health;
            F32(rec + 0x8B4) = health;
            F32(rec + 0x8BC) = 0.0f;
            F32(rec + 0x8B8) = 0.0f;
            I32(rec + 0x89C) = 0;
            I32(rec + 0x76C) = 1;
            I32(rec + 0x7B4) = 0;
            I32(rec + 0x7A0) = 1;
            I32(CS_CONTINUES) = I32(CS_CONTINUES) + 1;
            I32(CS_CONTINUES_B) = I32(CS_CONTINUES_B) + 1;
            choice = CsChoiceState(i);
            I32(rec + 4) = choice;
            I32(rec + 8) = choice;
            if (resume == 0)
                StatPlayerBegin(i);
        }
        if ((U32(CS_PLAYER_FLAGS_D454) & 1) == 0) {
            /* both names use the first character (the word at CS_PORTRAIT_NAMES): original quirk */
            gdl_call_i4(FN_CS_SPRINTF, text, STR_CS_S1_CHAR, U32(CS_PORTRAIT_NAMES), U32(letter));
            { int32_t t = MBOX_FindTextureMode(text, 0, 1); I32(BORDER(i, 0)) = t; }
            GPTR(uint8_t, BORDER(i, 0))[4] = 1;
            gdl_call_i4(FN_CS_SPRINTF, text, STR_CS_S2_CHAR, U32(CS_PORTRAIT_NAMES), U32(letter));
            { int32_t t = MBOX_FindTextureMode(text, 0, 1); I32(BORDER(i, 1)) = t; }
            GPTR(uint8_t, BORDER(i, 1))[4] = 1;
            GPTR(uint8_t, BORDER(i, 2))[4] = 1;
            GPTR(uint8_t, BORDER(i, 3))[4] = 1;
            {
                uint32_t code = (uint32_t)PlayerStateCode(REC(rec)->index);

                gdl_call_i4(FN_CS_RUNE_PANEL, (uint32_t)i, code, 0, 0);
            }
            PlayerPanelSetup(i);
        }
    }
    if ((U32(CS_PLAYER_FLAGS_D454) & 1) == 0) {
        MBAddBlitByName(STR_CS_S1_MID_STAT, 0xE0, 0x17F);
        MBAddBlitByName(STR_CS_S2_MID_STAT, 0xE0, 0x7F);
        MBAddBlitByName(STR_CS_BK_MID, 0xE0, 0x4F);
        MBAddBlitByName(STR_CS_S4_MID, 0xE0, 0x3F);
        CsSelectTimerReset();
        U32(CS_SELECT_FADE) = 0x78;
        I32(CS_SELECT_SOUNDED) = 0;
        I32(CS_TYPE2_FIELDS) = 0;
        I32(CS_TYPE2_DONE) = 0;
        I32(CS_TYPE3_FIELDS) = 0;
        I32(CS_TYPE3_DONE) = 0;
    } else {
        I32(CS_SELECT_SECONDS) = 0;
        I32(CS_SELECT_MINUTES) = 0;
        U32(CS_SELECT_FADE) = 0;
    }
    I32(CS_SELECT_ARMED) = 0;
    I32(CS_VBL_AT_LAST_FRAME) = -1;
    I32(CS_FIELDS_THIS_FRAME) = 1;
    gdl_guest_frame_release();
    return 1;
}

/* 0x80083CFC  Player `player` enters the game: state 1, exit destination from PlayerSharedExitDest, HUD panel
 * hidden, PlayerStart(player, mode) (the record's flags word is read first), the statistics histogram of its
 * character, CS_CC24 = class * 4 + player.  In the select screen, a continue or the game-over screen the
 * power-up 9 (flags 4, 5.0) is added; with the name pair "EGG" / "911" in the record and the options 22-23
 * set the power-up 9 (flags 0x400, 18000.0) too.  The creature records' +0x30C words are cleared;
 * when emitters are off, the attract stage is 10 or more or the game state is 0x4016 every record in state 6/7
 * puts this player in state 7 (taking its exit destination for 6/7).  The camera follows the player's node
 * (or its flag 2 is cleared in the select screens), the player's raw switch bit 8 and latched switch are
 * cleared and its data is loaded for its character.  Returns 1. */
int32_t PlayerEnter(int32_t player, int32_t mode)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr rec = PLAYER_AT(player);
    uint32_t flags;
    int32_t emitters;

    gdl_guest_frame(0x28);
    REC(rec)->state = 1;
    RI(rec, CS_REC_EXIT_DEST) = PlayerSharedExitDest(player);
    gdl_call_i4(FN_CS_HUD_HIDE, (uint32_t)player, 0, 0, 0);
    flags = (uint32_t)RI(rec, CS_REC_CHOICE);
    gdl_call_i4(FN_CS_PLAYER_START, (uint32_t)player, (uint32_t)mode, 0, 0);
    StatHistogram3((uint32_t)REC(rec)->character);
    I32(CS_CC24) = RI(rec, 4) * 4 + player;
    if (U32(CS_GAME_STATE) == 0x400F || flags != 0 || U32(CS_GAME_STATE) == 0x4013)
        power_add(rec, 4, 5.0f);
    if (0 < I32(CS_OPTIONS_CC64) && gdl_strcmp(GPTR(const char, rec + 0x208), GPTR(const char, CS_PLAYER_NAME_A)) == 0 &&
        gdl_strcmp(GPTR(const char, rec + 0x220), GPTR(const char, CS_PLAYER_NAME_B)) == 0)
        power_add(rec, 0x400, 18000.0f);
    for (int32_t i = 0; i < I32(CS_CREATURE_COUNT); i++)
        I32(CS_CREATURES + (uint32_t)i * 0x368u + 0x30C) = 0;
    emitters = I32(CS_EMITTERS_OFF);
    if (emitters != 0 || 9 < I32(CS_ATTRACT_STAGE) || U32(CS_GAME_STATE) == 0x4016) {
        for (int32_t i = 0; i < 4; i++) {
            gaddr other = PLAYER_AT(i);

            if (emitters != 0 || REC(other)->state == 7) {
                if ((uint32_t)(REC(other)->state - 6) < 2u)
                    RI(rec, CS_REC_EXIT_DEST) = RI(other, CS_REC_EXIT_DEST);
                REC(rec)->state = 7;
            }
        }
    }
    if (I32(CS_ATTRACT_STAGE) < 10 && U32(CS_GAME_STATE) != 0x400A && U32(CS_GAME_STATE) != 0x400C)
        gdl_call_i4(FN_CS_CAMERA_TRACK_ADD, rec + 0xC, 0, 0, 0);
    else
        MBNodeSetFlags(REC(rec)->node, 2, 0);
    U32(CS_SWITCHES_RAW + (uint32_t)player * 4u) &= ~0x100u;
    U32(CS_LATCHED_100 + (uint32_t)player * 4u) = 0;
    gdl_call_i4(FN_CS_PLAYER_DATA_LOAD, (uint32_t)player, (uint32_t)REC(rec)->character, 1, 0);
    gdl_guest_frame_release();
    return 1;
}
