/* Module "character_select", screens between levels (0x80085E18 .. 0x8008657C and 0x80086818 on):
 * the wizard of the level-advance screen, the placement of the players on it,
 * its world and its set-up.  See character_select.h. */
#include "gdl_fp.h"
#include "character_select.h"
#include "game/player.h"
#include "game/anim.h"        /* AtreeMatch, AtreeUpdate */
#include "game/pickups_hud.h" /* PlayerFloorAttach */
#include "game/world.h"       /* WorldReset, WorldLoadNamed, WorldMarkersCreate, WorldStart */
#include "game/items.h"       /* ItemLoadWeapons, ItemWeaponTexmodsAdd */
#include "game/effects.h"     /* EffectsInit */
#include "game/camera.h"      /* CameraTrackClear */
#include "engine/mb_tree.h"
#include "engine/mb_assets.h"
#include "math/gdl_math.h"

#define I32(a) GVAR(int32_t, a)
#define U32(a) GVAR(uint32_t, a)
#define F32(a) GVAR(float, a)
#define PLAYER_AT(i) ((gaddr)(G_PLAYERS + (uint32_t)(i) * PLAYER_STRIDE))
#define REC(r) GPTR(Player, r)
#define RI(r, off) GVAR(int32_t, (r) + (off))

/* 0x80085E18  Put the wizard at `pos` turned towards the camera eye (the
 * direction (eye - pos) in the ground plane, frame_misc_80061134), copy the
 * matrix and the position into the wizard's tree, the position into the two
 * words after it (+10 in y), and update the tree. */
void WizardPlace(const float *pos)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x30);
    gaddr dir = frame + 0x10;
    gaddr node;
    float x, y, z;

    F32(U32(CS_WIZARD_NODE) + 0x60) = pos[0];
    F32(U32(CS_WIZARD_NODE) + 0x64) = pos[1];
    F32(U32(CS_WIZARD_NODE) + 0x68) = pos[2];
    F32(dir) = F32(CS_CAM_EYE_X) - pos[0];
    U32(dir + 4) = 0;
    F32(dir + 8) = F32(CS_CAM_EYE_Z) - pos[2];
    gdl_call_i4(FN_CS_MATRIX_FROM_DIR, dir, U32(CS_WIZARD_NODE) + 0x3C, 0, 0);
    MatCopy3x4(GPTR(float, U32(CS_WIZARD_NODE) + 0x3C), GPTR(float, CS_WIZARD_ATREE + 0x54));
    node = U32(CS_WIZARD_NODE);
    x = F32(node + 0x60);
    F32(CS_WIZARD_ATREE + 0x88) = x;
    y = F32(node + 0x64);
    F32(CS_WIZARD_ATREE + 0x8C) = y;
    z = F32(node + 0x68);
    y = y + 10.0f;
    F32(CS_WIZARD_ATREE + 0x94) = x;
    F32(CS_WIZARD_ATREE + 0x90) = z;
    F32(CS_WIZARD_ATREE + 0x9C) = z;
    F32(CS_WIZARD_ATREE + 0x8C) = y;
    F32(CS_WIZARD_ATREE + 0x98) = y;
    AtreeUpdate(CS_WIZARD_ATREE, 0, 0);
    gdl_guest_frame_release();
}

/* 0x80085FB4  Stand player record `rec` at place `slot` of the line-up for
 * CS_LINEUP_COUNT players (table CS_LINEUP, 3 floats per place, 4 places per
 * count), facing -x, and attach it to the floor. */
void LineupPlace(gaddr rec, int32_t slot)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr place;

    gdl_guest_frame(0x20);
    MatCopy3x3(GPTR(float, CS_IDENTITY_MATRIX), GPTR(float, rec + 0x10));
    MatRotateY(F32(CS_LINEUP_YAW), GPTR(float, rec + 0x10));
    place = CS_LINEUP + (uint32_t)slot * 0xCu + (uint32_t)(I32(CS_LINEUP_COUNT) - 1) * 0x30u;
    F32(rec + 0x34) = F32(place);
    F32(rec + 0x38) = F32(place + 4);
    F32(rec + 0x3C) = F32(place + 8);
    PlayerFloorAttach(rec, 0);
    gdl_guest_frame_release();
}

/* 0x8008645C  Set-up of the screen between levels: weapon texmods, the
 * S3_MID and S4_MID blits, the transition blit (made once, at 0x180 x 0x200
 * by 0x140, made opaque with depth 2.0), the camera (distance 26, yaw pi/2,
 * pitch -0.1745, height 3.25 at G_BCAM +0x58), frame timing reset and the two
 * words CS_LEVELADV_DONE cleared. */
void LevelAdvScreenInit(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gdl_guest_frame(0x20);
    ItemWeaponTexmodsAdd();
    MBAddBlitByName(STR_CS_S3_MID, 0xE0, 0x4F);
    MBAddBlitByName(STR_CS_S4_MID, 0xE0, 0x3F);
    if (U32(CS_TRANSITION_BLIT) == 0) {
        uint32_t tex = (uint32_t)MBOX_FindTextureQuiet(STR_CS_TRANSITION_SCREEN, 0);
        U32(CS_TRANSITION_BLIT) = MBAddBlit(0, tex, 0, 0x180, 0x200, 0x140);
        if (U32(CS_TRANSITION_BLIT) == 0)
            goto camera;
    }
    F32(U32(CS_TRANSITION_BLIT) + 0x10) = 2.0f;
    GVAR(uint8_t, U32(CS_TRANSITION_BLIT) + 5) = 0xFF;
camera:
    I32(CS_VBL_AT_LAST_FRAME) = -1;
    U32(CS_CAM_YAW_V) = 0;
    I32(CS_FIELDS_THIS_FRAME) = 0;
    F32(CS_CAM_DIST) = 26.0f;
    U32(CS_CAM_YAW) = 0x3FC90FDBu;   /* pi / 2 */
    U32(CS_CAM_PITCH) = 0xBE32B8C3u; /* -0.1745 */
    F32(CS_CAM_HEIGHT) = 3.25f;
    for (uint32_t i = 0; i < 2; i++)
        I32(CS_LEVELADV_DONE + i * 4u) = 0;
    gdl_guest_frame_release();
}

/* 0x80085F00  Build the wizard ("WIZARD" of the world's animation file) in
 * its tree slot, under a new node of the effect root, and place it at `pos`. */
void WizardCreate(const float *pos)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x20);
    gaddr set = AtreeMatch(U32(CS_WORLD_ANIM_FILE), STR_CS_WIZARD, 1);

    (void)frame;
    U32(CS_WIZARD_ATREE) = gdl_call_i4(FN_CS_ATREE_BUILD, set, CS_WIZARD_ATREE, 0, 0x881880u);
    GVAR(int16_t, CS_WIZARD_ATREE + 0x38) = 1;
    U32(CS_WIZARD_NODE) = MBNewNode(U32(CS_EFFECT_ROOT), CS_IDENTITY_MATRIX, 1);
    MBNodeReparent(U32(U32(CS_WIZARD_ATREE)), U32(CS_WIZARD_NODE));
    U32(CS_WIZARD_ATREE + 0x84) = 0;
    WizardPlace(pos);
    gdl_guest_frame_release();
}

/* 0x80086064  World of the screen between levels: "lvladv" (`retire` 0) or
 * "retire", after the static screen, the weapon set and a world reset; the
 * markers, the world start, floor height -100, effects, cameras and no fog. */
void LevelAdvWorldLoad(int32_t unused, int32_t retire)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x28);

    (void)unused;
    gdl_call_i4(FN_CS_SHOW_STATIC, (uint32_t)-1, 1, (uint32_t)-1, 0);
    ItemLoadWeapons();
    WorldReset();
    I32(CS_LEVELADV_WORLD) = WorldLoadNamed(retire != 0 ? STR_CS_RETIRE : STR_CS_LVLADV, 1, -1);
    U32(CS_LEVELADV_TREE) = U32(CS_WORLD_ANIM_FILE);
    WorldMarkersCreate(0);
    gdl_call_i4(FN_CS_WORLD_START, 0, 0, 0, 0);
    F32(CS_FLOOR_Y) = -100.0f;
    EffectsInit();
    gdl_call_i4(FN_CS_CAMERA_INIT_ALL, 0, 0, 0, 0);
    U32(frame + 0x10) = 0;
    U32(frame + 0x14) = 0;
    U32(frame + 0x18) = 0;
    MBSetFog(0, 0, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    gdl_guest_frame_release();
}

static int32_t players_model_set(int32_t i, gaddr rec)
{
    return (int32_t)gdl_call_i4(FN_CS_PLAYER_MODELS_LOAD, (uint32_t)i, rec, (uint32_t)-1, U32(rec + 0xD0));
}

/* 0x80086130  Players on the screen between levels: every playing player
 * (state 1 or 7) with a new level waiting (CS_LEVELADV_TO >= 0) is loaded
 * at its former level (CS_LEVELADV_FROM) in state 7 and put in the line-up,
 * the others get their models; the rune-stone panel of each player follows
 * (code 1 for the playing, PlayerStateCode otherwise).  Then every player
 * with a new level gets the model of that level (PlayerModelLoad, file
 * record CS_LEVELADV_FILES). */
void LevelAdvPlayersLoad(void)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    int32_t placed = 0;

    gdl_guest_frame(0x40);

    for (int32_t i = 0; i < 4; i++) {
        gaddr rec = PLAYER_AT(i);
        int32_t code;

        if (REC(rec)->state == 1 || REC(rec)->state == 7) {
            if (I32(CS_LEVELADV_TO + (uint32_t)i * 4u) < 0) {
                RI(rec, 0x74C) = players_model_set(i, rec);
            } else {
                REC(rec)->level = I32(CS_LEVELADV_FROM + (uint32_t)i * 4u);
                gdl_call_i4(FN_CS_PLAYER_LOAD, (uint32_t)i, rec, 0, 0);
                REC(rec)->state = 7;
                RI(rec, 0x22C) = 0;
                LineupPlace(rec, placed);
                placed++;
            }
            code = 1;
        } else {
            code = PlayerStateCode(i);
        }
        gdl_call_i4(FN_CS_RUNE_PANEL, (uint32_t)i, (uint32_t)code, 0, 0);
    }
    for (int32_t i = 0; i < 4; i++) {
        gaddr rec = PLAYER_AT(i);
        gaddr files = CS_LEVELADV_FILES + (uint32_t)i * 0x3Cu;
        gdl_guest_regs r = { { 0 } };

        if (I32(CS_LEVELADV_TO + (uint32_t)i * 4u) < 0)
            continue;
        I32(files + 0x0C) = -1;
        I32(files + 0x10) = -1;
        I32(files + 0x14) = 0;
        I32(files + 0x18) = 0;
        REC(rec)->level = I32(CS_LEVELADV_TO + (uint32_t)i * 4u);
        r.a[0] = (uint32_t)i;
        r.a[1] = rec;
        r.a[2] = (uint32_t)-1;
        r.a[3] = U32(rec + 0xD0);
        r.stack[0] = files;
        r.stack_words = 1;
        gdl_guest_call(FN_CS_PLAYER_MODEL_LOAD, &r);
    }
    gdl_guest_frame_release();
}

/* 0x80086340  Like LevelAdvPlayersLoad for one player: the line-up has one
 * place; the player of CS_SLOT_CUR is loaded at CS_LEVELADV_FROM in state 7
 * and stands there, the other playing players get their models.  Returns 1. */
int32_t LevelAdvPlayerLoadOne(void)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    gdl_guest_frame(0x30);
    I32(CS_LINEUP_COUNT) = 1;
    for (int32_t i = 0; i < 4; i++) {
        gaddr rec = PLAYER_AT(i);
        int32_t code;

        if (i == I32(CS_SLOT_CUR)) {
            REC(rec)->level = I32(CS_LEVELADV_FROM + (uint32_t)i * 4u);
            gdl_call_i4(FN_CS_PLAYER_LOAD, (uint32_t)i, rec, 0, 0);
            REC(rec)->state = 7;
            RI(rec, 0x22C) = 0;
            LineupPlace(rec, 0);
            code = 1;
        } else if (REC(rec)->state == 1 || REC(rec)->state == 7) {
            RI(rec, 0x74C) = players_model_set(i, rec);
            code = 1;
        } else {
            code = PlayerStateCode(i);
        }
        gdl_call_i4(FN_CS_RUNE_PANEL, (uint32_t)i, (uint32_t)code, 0, 0);
    }
    gdl_guest_frame_release();
    return 1;
}

/* 0x8008748C  Start of the screen between levels (state 0x4017): the players in the line-up (state 1 or 7) get
 * their current level as the one they come from and go to, the count-down and pause are cleared, the camera
 * tracks nothing and the level mode is -1.  The message of the screen is 0x85 / 0x86 in the castle hub (world
 * code 8: 0x85 when anyone holds rune bit 0x1000) and 0x84 elsewhere; then the music (stream B part 0), the
 * debug text area, the world, the players, stream B 1, the screen's end time (game time + 2 s) and its set-up.
 * Returns 1. */
int32_t LevelAdvScreenStart(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gdl_guest_frame(0x18);
    I32(CS_SLOT_CUR) = -1;
    I32(CS_LEVELADV_SPARE) = 0;
    I32(CS_LEVELADV_DONE + 8) = 0;
    I32(CS_LEVELADV_DONE + 12) = 0;
    I32(CS_LINEUP_COUNT) = 0;
    I32(CS_LEVELADV_DONE + 16) = 0;
    for (uint32_t i = 0; i < 4; i++) {
        gaddr rec = PLAYER_AT(i);

        I32(CS_LEVELADV_TO + i * 4u) = -1;
        if (REC(rec)->state == 1 || REC(rec)->state == 7) {
            I32(CS_LEVELADV_FROM + i * 4u) = REC(rec)->level;
            I32(CS_LINEUP_COUNT) = I32(CS_LINEUP_COUNT) + 1;
            I32(CS_LEVELADV_TO + i * 4u) = REC(rec)->level;
        }
    }
    I32(CS_GAME_STATE) = 0x4017;
    I32(CS_PAUSED) = 0;
    I32(CS_CHARACTER_SELECT) = 0;
    I32(CS_END_COUNTDOWN) = 0;
    CameraTrackClear();
    I32(CS_LEVEL_MODE) = -1;
    if (I32(CS_WORLD_CODE) == 8) {
        uint32_t all = 0;

        for (uint32_t i = 0; i < 4; i++) {
            gaddr rec = PLAYER_AT(i);
            int32_t state = REC(rec)->state;

            if ((uint32_t)(state - 4) < 2u || state == 1 || state == 7)
                all |= (uint32_t)RI(rec, CS_REC_RUNES);
        }
        if ((all & 0x1000u) != 0) {
            I32(CS_LEVELADV_MSG) = 0x85;
            I32(CS_LEVELADV_MSG_KIND) = 1;
        } else {
            I32(CS_LEVELADV_MSG) = 0x86;
            I32(CS_LEVELADV_MSG_KIND) = 2;
        }
    } else {
        I32(CS_LEVELADV_MSG) = 0x84;
        I32(CS_LEVELADV_MSG_KIND) = 0;
    }
    gdl_call_i4(FN_CS_AUDIO_STREAM_B, 0, 0, 0, 0);
    gdl_call_i4(FN_CS_DEBUG_TEXT_RESET, 2, (uint32_t)-1, 0, 0);
    LevelAdvWorldLoad(-1, 0);
    LevelAdvPlayersLoad();
    I32(CS_LEVELADV_STEP) = 0;
    I32(CS_LEVELADV_ACTIVE) = 1;
    gdl_call_i4(FN_CS_AUDIO_STREAM_B, 1, 0, 0, 0);
    F32(CS_LEVELADV_END_TIME) = F32(CS_GAME_TIME) + 2.0f;
    LevelAdvScreenInit();
    gdl_guest_frame_release();
    return 1;
}

/* 0x8008657C  Start of the screen for players who gained levels (state 0x4012).  For each playing player (state
 * 1 or 7) the level at the start of the level (from the experience at rec +0x1F0) and now (rec +0x7A4) are
 * compared: a player who reached level 99 from a lower one is shown at the old level (CS_SLOTS, CS_LEVELADV_SPARE
 * counts them, CS_SLOT_CUR is the first), the others are in the line-up when the tens digit of the level changed
 * (from the old level to the new one).  With nobody in either list it returns 0.  Otherwise: the count-down and
 * pause are cleared, the camera tracks nothing, stream A part 0 plays, and the world and the players are loaded
 * (the whole line-up, stream A 1, step 0) or, with an empty line-up, those of the next player in CS_SLOTS
 * (CsNextSlot: world "retire", one player, step 10, stream A 2).  Returns 1. */
int32_t LevelAdvPromoteStart(void)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    int32_t part;

    gdl_guest_frame(0x38);
    I32(CS_LINEUP_COUNT) = 0;
    I32(CS_SLOT_CUR) = -1;
    I32(CS_LEVELADV_SPARE) = 0;
    for (uint32_t i = 0; i < 4; i++) {
        gaddr rec = PLAYER_AT(i);

        I32(CS_LEVELADV_TO + i * 4u) = -1;
        I32(CS_SLOTS + i * 4u) = -1;
        if (REC(rec)->state == 1 || REC(rec)->state == 7) {
            int32_t old_level = LevelFromXp(RI(rec, 0x1F0));
            int32_t level = LevelFromXp(REC(rec)->xp);

            if (level >= 99 && old_level < 99) {
                I32(CS_LEVELADV_FROM + i * 4u) = old_level;
                I32(CS_SLOTS + i * 4u) = old_level;
                if (I32(CS_SLOT_CUR) < 0)
                    I32(CS_SLOT_CUR) = (int32_t)i;
                I32(CS_LEVELADV_SPARE) = I32(CS_LEVELADV_SPARE) + 1;
            } else if (old_level / 10 != level / 10) {
                I32(CS_LEVELADV_FROM + i * 4u) = old_level;
                I32(CS_LEVELADV_TO + i * 4u) = level;
                I32(CS_LINEUP_COUNT) = I32(CS_LINEUP_COUNT) + 1;
            }
        }
    }
    if (I32(CS_LINEUP_COUNT) == 0 && I32(CS_LEVELADV_SPARE) == 0) {
        gdl_guest_frame_release();
        return 0;
    }
    I32(CS_GAME_STATE) = 0x4012;
    I32(CS_PAUSED) = 0;
    I32(CS_CHARACTER_SELECT) = 0;
    I32(CS_END_COUNTDOWN) = 0;
    CameraTrackClear();
    I32(CS_LEVEL_MODE) = -1;
    gdl_call_i4(FN_CS_AUDIO_STREAM_A, 0, 0, 0, 0);
    gdl_call_i4(FN_CS_DEBUG_TEXT_RESET, 2, (uint32_t)-1, 0, 0);
    if (I32(CS_LINEUP_COUNT) != 0) {
        LevelAdvWorldLoad(-1, 0);
        LevelAdvPlayersLoad();
        I32(CS_LEVELADV_STEP) = 0;
        part = 1;
    } else {
        if (CsNextSlot() == 0) {
            gdl_guest_frame_release();
            return 0;
        }
        LevelAdvWorldLoad(I32(CS_SLOT_CUR), 1);
        LevelAdvPlayerLoadOne();
        part = 2;
        I32(CS_LEVELADV_STEP) = 10;
    }
    I32(CS_LEVELADV_ACTIVE) = part;
    gdl_call_i4(FN_CS_AUDIO_STREAM_A, (uint32_t)part, 0, 0, 0);
    F32(CS_LEVELADV_END_TIME) = F32(CS_GAME_TIME) + 2.0f;
    LevelAdvScreenInit();
    gdl_guest_frame_release();
    return 1;
}
