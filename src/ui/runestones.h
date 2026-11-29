/* Module "runestones" (0x800527F4 .. 0x80053B8C, link order; 0x80053B8C and
 * 0x80053C4C, also listed in this range, belong to the movie player and are
 * in game/movie.c): the screen after a level that shows the runestones the
 * players have collected (RunestonesUpdate, RunestonesHideMissing), and the
 * contest "postcard" screen shown after the game is won (PostcardStart,
 * PostcardUpdate).
 *
 * [C] = used by the verified code of this module, [I] = inferred from its use
 * elsewhere or from the data. */
#ifndef GDL_UI_RUNESTONES_H
#define GDL_UI_RUNESTONES_H
#include <stdint.h>
#include "gdl_guest.h"
#include "gdl_structs.h"

/* ---- player records (0x964 bytes each, 4 at G_PLAYERS) ---- */
#define G_PLAYERS 0x8021E3F0u /* player records, stride 0x964 */
#define PLAYER_RECORD_SIZE 0x964u
#define PR_STATE 0xC8u               /* int32 [C]: 1 = playing, 7 = [I] playing (other state) */
#define PR_RUNESTONES 0x7B8u         /* u32 [C]: runestones collected, bit 3*realm + n (12 bits) */
#define PR_FLASH 0x734u              /* flash state (FlashStateInit) at +0x734 [C] */

/* ---- runestone screen ---- */
#define G_ITEMS_TEXMOD_LEVEL 0x8021CD68u /* int32: model of the level (MBOX_FindObject) */
#define STR_RUNESTONE_REALMS 0x8012B360u /* char[4] "CMDF": realm letters of the runestone object names */
#define STR_RUNESTONE_FMT 0x8012B364u    /* "RUNESTONES%c%d" */
#define STR_RUNESTONE_CENTRE 0x8012B374u /* "RUNESTONESCENTE" (centre stone, needs all twelve) */
#define G_NAME_BUFFER 0x80191EE0u        /* char[]: name built with sprintf */

/* ---- contest postcard screen (game state 0x4010) ---- */
#define G_GAME_STATE 0x8021CC00u
#define G_PAUSED 0x8021CBB4u             /* int32 */
#define G_DT 0x8021CF5Cu                 /* float: seconds per logic frame */
#define G_PLAYER_SWITCHES_RAW 0x8021D790u /* u32[]: latched switch reads per player (input/moves.h) */
#define G_POSTCARD_BLITS 0x801924B8u     /* gaddr[4]: "victory%02d" blits (fade out on page 0, then the pages) */
#define G_POSTCARD_BLITS2 0x801924C8u    /* gaddr[4]: "victory2%02d" blits (fade in on page 0) */
#define G_POSTCARD_PAGE 0x801924D8u      /* int32: page shown (0 = the victory picture) */
#define G_POSTCARD_PAGES 0x801924DCu     /* int32: pages to show (7 with the sweepstakes, else 0) */
#define G_POSTCARD_SKIP 0x801924E0u      /* int32: a player pressed switch 0x800 */
#define G_POSTCARD_PAGE_TIME 0x801924E4u /* float: seconds left on the page (30 per page) */
#define G_POSTCARD_MIN_TIME 0x801924E8u  /* float: seconds before a page can be skipped */
#define G_POSTCARD_INPUT_DELAY 0x801924ECu /* float: seconds before the skip switch is read */
#define G_POSTCARD_CODE 0x801924F0u      /* char[]: sweepstakes code printed on page 1 (frame_misc_800618f8) */
#define G_POSTCARD_POS 0x8015569Cu       /* int32[4][2]: x, y of the four picture blits */
#define G_SOUND_STREAM_BUSY 0x801540C8u  /* int32: a sound stream is playing [I] */
#define G_MAIN_OPTIONS 0x8021CBC8u       /* u32: bit 21 = sweepstakes pages enabled [I] */
#define G_TEXT_LANGUAGE 0x8021CBFCu      /* int32: 1 = [I] a language without the sweepstakes */
#define STR_CONTEST 0x8012B3F4u          /* "contest" */
#define STR_VICTORY_FMT 0x8012B3FCu      /* "victory%02d" */
#define STR_VICTORY2_FMT 0x8012B408u     /* "victory2%02d" */
#define STR_POSTCARD 0x8012B418u         /* "postcard" (sound stream) */
#define STR_PAGE_LETTERS 0x8012B424u     /* char[]: letter of each sweepstakes page */
#define STR_SWEEPSTAKES_FMT 0x8012B42Cu  /* "sweepstakes_pg%c%02d" */

/* ---- original routines called from this module ---- */
#define FN_SPRINTF_RS 0x8011BA20u        /* int sprintf(char *, const char *, ...) */
#define FN_SOUND_STOP_ALL_RS 0x800465F0u /* void game_sound_800465f0(void) (sound hardware) */
#define FN_SHOW_STATIC_SCREEN 0x80015AFCu /* void GameShowStaticScreen(int, int, int) */
#define FN_ATREE_FILE_LOAD 0x8004E708u   /* texmod world_Anim_e708(name, gaddr *tree, int, int) */
#define FN_CAMERA_INIT_ALL 0x800551C8u   /* void CameraInitAll(int) */
#define FN_MISSILES_STUB 0x8008B8B8u     /* void stub_missiles_8008b8b8(int): empty */
#define FN_POSTCARD_CODE 0x800618F8u     /* void frame_misc_800618f8(char *out): the sweepstakes code (EEPROM) */
#define FN_SOUND_STREAM_NAMED 0x80047AA0u /* void game_sound_D0AudioStreams_7aa0(const char *name, int loop) */

int32_t RunestonesHideMissing(gaddr atree);   /* 0x800527F4 (runestones_Cmdfrunestones_27f4) */
int32_t PostcardStart(void);                  /* 0x80053618 (GameStateUpdate_helper_3618) */
int32_t PostcardUpdate(void);                 /* 0x8005380C (GameStateUpdate_helper_380c) */

/* ---- the runestone screen after a level (RunestonesUpdate 0x80052984) ---- */
#define RS_STATE 0x8021CE9Cu             /* int32 [C]: screen state 1 .. 11, 0 off */
#define RS_LEVEL 0x8021D16Cu             /* int32 [C]: level record +0x34 (the boss levels 0x1E .. 0x28), < 0: none */
#define RS_REALM_ID 0x8021CE90u          /* int32 [C]: id of the current realm */
#define RS_TIMER 0x8019249Cu             /* float [C]: game time the current wait ends */
#define RS_ALPHA 0x801924A0u             /* int32 [C]: fade-in alpha of the displays, 255 down to 0 */
#define RS_LINE 0x801924A4u              /* int32 [C]: line of the text being typed, -1: waiting */
#define RS_CLOCK 0x801924A8u             /* int32 [C]: fields spent on the line (the typing budget is half) */
#define RS_HOLD 0x801924ACu              /* int32 [C]: fields the finished line is held (60) */
#define RS_STONES_ALL 0x80192478u        /* int32 [C]: all twelve stones are there (RunestonesHideMissing), level 0x26 */
#define RS_CAM_YAW 0x801924B0u           /* int32 [C] */
#define RS_CAM_PLAYER 0x801924B4u        /* int32 [C]: player the camera follows first (realm id modulo 4) */
#define RS_ATREE_A 0x8022C150u           /* wizard display: atree handle (+0 node, +0x38 half) */
#define RS_NODE_A 0x8022C1A0u            /* its node (+0x60 position, +0x3C matrix) and the camera context copy */
#define RS_ATREE_B 0x801923E0u           /* stone display of level 0x26 */
#define RS_NODE_B 0x80192428u            /* its node */
#define RS_WIZARD_SET 0x8021CD78u        /* gaddr [C]: atree set the displays are matched in */
#define RS_ROOT_NODE 0x8021CF80u         /* gaddr [C]: parent of the new nodes */
#define RS_EFFECT_ID 0x8021CF84u         /* int32 [C]: argument of FlashStateInit */
#define RS_COUNTDOWN 0x8021CBB0u         /* int32 [C]: fields until the screen ends (0x78, 0xF0 with the stone display) */
#define G_GAME_TIME 0x8021CF58u          /* float [C]: seconds */
#define G_FIELDS_THIS_FRAME 0x8021CC98u  /* int32 [C]: video fields of this logic frame */
#define G_IDENTITY_3X4 0x80158D60u       /* float[12] [C]: identity matrix */
#define STR_RS_WIZARD 0x8012B384u        /* "WIZARD" */
#define STR_RS_STONES 0x8012B38Cu        /* "RUNESTONES" */
#define FN_RS_PASSPORT_ITEMS 0x8006453Cu /* PassportItemsGet(player record) */
#define FN_RS_LEVEL_INFO_A 0x800844ECu   /* LevelInfoA(realm): runestone mask of the realm */
#define FN_RS_LEVEL_INFO_B 0x80084524u   /* LevelInfoB(realm) */
#define FN_RS_ATREE_MATCH 0x8006DC98u    /* AtreeMatch(set, name, 1) */
#define FN_RS_ATREE_BUILD 0x8006D7A0u    /* AtreeBuild(match, handle, 0, flags) */
#define FN_RS_ATREE_UPDATE 0x8006E548u   /* AtreeUpdate(handle, a, b) */
#define FN_RS_NEW_NODE 0x800AB7B8u       /* MBNewNode(parent, matrix, type) */
#define FN_RS_NODE_REPARENT 0x800ABAF0u  /* MBNodeReparent(node, new parent) */
#define FN_RS_MAT_COPY 0x800C61B8u       /* MatCopy3x4(src, dst) */
#define FN_RS_CAMERA_FOLLOW 0x80052644u  /* RuneCameraFollow(free, next) */
#define FN_RS_CAMERA_ADD 0x80056888u     /* CameraTrackAdd(context) */
#define FN_RS_HIDE_MISSING 0x800527F4u   /* RunestonesHideMissing(atree) */
#define FN_RS_NODE_SET_TRANSPARENCY 0x800AC3E8u /* MBNodeSetTransparency(node, alpha, mode) */
#define FN_RS_SOUND 0x8004BDCCu          /* GameSound8004BDCC(level, kind) */
#define FN_RS_FLASH_INIT 0x80076560u     /* FlashStateInit(state, effect, 10, 0.5f, 1) */
#define FN_RS_TEXT_REVEAL 0x80051F50u    /* RuneTextReveal(msg, line, budget, y) */
void RunestonesUpdate(void);                  /* 0x80052984 */
#endif
