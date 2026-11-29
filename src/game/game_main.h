/* Module "main" (0x80012228 .. 0x80016D04, link order): the top level of the
 * game.  GameInit (start-up, never returns) hands over to GameMainLoop, which
 * runs one frame per iteration: input, frame time, the game state machine
 * GameStateUpdate, camera, HUD, drawing, the buffer swap and the wait for the
 * vertical blank (VBlankIsr counts the fields and performs the swap).  The
 * module also holds the operator options word kept in NVRAM (load, save,
 * defaults), the level timer and "thermometer" HUD, the level start
 * (LevelStart), the volume buttons and their overlay.
 *
 * File name: game_main.* (a file "main.c" would read as the host entry point).
 * [C] = used by the verified code of this module, [I] = inferred. */
#ifndef GDL_GAME_GAME_MAIN_H
#define GDL_GAME_GAME_MAIN_H
#include <stdint.h>
#include "gdl_guest.h"

/* ---- operator options (NVRAM words 0x24 and 0x25), 0x8021D450 .. 0x8021D4AC ---- */
#define G_OPT_START_LEVEL 0x8021D450u /* int32 [C]: NVRAM word 0x25; level code (>> 8 = world; 0xC.. = no world: use G_LEVEL_FALLBACK) */
#define G_PLAYER_FLAGS_D454 0x8021D454u /* int32 [C]: options bits 12-13 (bit 0: no player HUD in state 0x400A, bit 1: map screen after 0x400A) */
#define G_OPT_D458 0x8021D458u        /* int32 [C]: options bit 14 */
#define G_SPAWN_LEVEL 0x8021D45Cu     /* int32 [C]: options bits 0-1 (3 after a reset) */
#define G_OPT_D460 0x8021D460u        /* int32 [C]: options bits 2-3 */
#define G_OPT_D464 0x8021D464u        /* int32 [C]: options bit 4 */
#define G_OPT_D468 0x8021D468u        /* int32 [C]: options bit 5 */
#define G_OPT_D46C 0x8021D46Cu        /* int32 [C]: options bits 4-5 (loaded, never saved) */
#define G_SPAWN_D470 0x8021D470u      /* int32 [C]: options bit 6 */
#define G_MARKERS_SHOW 0x8021D474u    /* int32 [C]: options bit 7; non-zero: the milestone markers stay as they are */
#define G_OPT_D478 0x8021D478u        /* int32 [C]: options bit 8 */
#define G_OPT_D47C 0x8021D47Cu        /* int32 [C]: options bits 9-11 */
#define G_OPT_D484 0x8021D484u        /* int32 [C]: options bits 15-16 (below 3, or below 4 in game mode 3) */
#define G_RANDOM_LEVELS 0x8021D488u   /* int32 [C]: options bit 17 */
#define G_OPT_D48C 0x8021D48Cu        /* int32 [C]: options bit 18 */
#define G_OPT_D490 0x8021D490u        /* int32 [C]: options bit 19 */
#define G_GAME_MODE 0x8021D494u       /* int32 [C]: options bits 20-21; 1 after a reset with NVRAM, 0 without */
#define G_OPT_D498 0x8021D498u        /* int32 [C]: options bit 22 */
#define G_SHOW_TRANSMITTERS 0x8021D49Cu /* int32 [C]: options bit 23 */
#define G_PACE_FIXED 0x8021D4A0u      /* int32 [C]: options bits 24-26 (0..4); non-zero: fixed player count for the pace */
#define G_OPT_D4A4 0x8021D4A4u        /* int32 [C]: options bit 27 */
#define G_OPT_D4A8 0x8021D4A8u        /* int32 [C]: options bit 28 */
#define G_FORCED_PLAYERS 0x8021D4ACu  /* int32 [C]: options bits 30-31 */
#define NV_OPTIONS 0x24               /* NVRAM word of the options bits */
#define NV_START_LEVEL 0x25           /* NVRAM word of G_OPT_START_LEVEL */
#define NV_VOLUME 0x4A                /* NVRAM word: bits 0-7 volume, bits 8-15 volume x scale */
#define NV_PLAY_MINUTES 0x4B          /* NVRAM counter incremented once a minute of play */
#define NV_LANGUAGE_ETC 0x1E          /* NVRAM word of G_MAIN_OPTIONS */
#define NV_WORD_26 0x26               /* NVRAM word copied to G_NV_WORD_26 at start-up */
#define G_OPT_D028 0x8021D028u        /* int32 [C]: set to -1 by an options reset and by a load in attract */

/* ---- game state ---- */
#define G_GAME_STATE 0x8021CC00u      /* int32 [C]: 0x400x level states, 0x80xx attract (bit 0x8000), 0x8009 operator menu */
#define G_CHARACTER_SELECT 0x8021CC08u /* int32 [C]: 0 none; 1, 2; 13 and up: demo / no player (13..0xFFFF) */
#define G_DEMO_LEVEL 0x8021D120u      /* int32 [C]: level of a demo (character select >= 13) */
#define G_EXIT_DEST_2 0x8021CBE8u     /* int32 [C]: destination of the level exit (< 0: none) */
#define G_LEVEL_FALLBACK 0x8015462Cu  /* int32 [C]: level used when a destination has world >= 13 */
#define G_LEVEL_INFO 0x80154624u      /* gaddr [C]: current level record: +0 flags (4: timed level), +4 flags (1), +0x34 */
#define G_LEVEL_MODE 0x8021CE90u      /* int32 [C]: current level number (-1 before a load; 5/6 boss levels; 12 hub) */
#define G_LEVEL_STATE 0x8021D16Cu     /* int32 [C]: < 0 while the level is played */
#define G_PAUSED 0x8021CBB4u          /* int32 [C]: game paused */
#define G_GAME_FLAGS 0x8021CCF0u      /* uint32 [C]: debug switches: 1 no timer, 2 statistics overlay, 4 one player, 8 pause/step */
#define G_GAME_FLAGS_RAW 0x8021CCE4u  /* uint32 [C]: switch combinations (bit 0x10: run while paused) */
#define G_SYS_SWITCHES 0x8021CCD8u    /* uint32 [C]: bit 31: high resolution; bit 24: do not touch NVRAM */
#define G_INPUT_MASK_BIT3 0x8021CBB8u /* int32 [C]: no NVRAM (the word at physical 0x10 is zero): options are defaults, never saved */
#define G_HELP_PAUSE 0x8021D0C4u            /* int32 [C]: non-zero stops the level timers (a menu is open) */
#define G_CED0 0x8021CED0u            /* int32 [C]: non-zero stops the level-end countdown */
#define G_CAMERA_FREEZE 0x8021CF40u   /* int32 [C]: non-zero: timer drawn but not counted; two fields per frame */
#define G_EXIT_ITEM 0x8021CDACu       /* gaddr [C]: the level exit item (-> item record, type at +0x40) */
#define G_MAIN_OPTIONS 0x8021CBC8u    /* uint32 [C]: NVRAM word 0x1E (language, blood, timers, ...) */

/* ---- frame timing ---- */
#define G_VBL_COUNT 0x8021CC94u       /* int32 [C]: g_vblCount, fields counted by VBlankIsr */
#define G_SWAP_REQUEST 0x8021CC40u    /* int32 [C]: swaps requested */
#define G_SWAP_DONE 0x8021CC80u       /* int32 [C]: swaps performed by VBlankIsr */
#define G_MIN_FIELDS 0x8021CC34u      /* int32 [C]: g_minFieldsPerFrame = 60 / frame rate */
#define G_FRAME_TICKS 0x8021CCB8u     /* int32 [C]: CPU ticks per frame = G_CPU_HZ / (2 x rate) */
#define G_CPU_HZ 0x8021D300u          /* s32: 250000000 */
#define G_FIELDS_THIS_FRAME 0x8021CC98u /* int32 [C]: fields the last frame took (2 after a load) */
#define G_VBL_AT_LAST_FRAME 0x8021CBF4u /* int32 [C]: g_vblAtLastFrame, -1 after a load */
#define G_DT 0x8021CF5Cu              /* float [C]: seconds of the frame */

/* ---- players (G_PLAYERS, 4 records of 0x964) ---- */
#define G_PLAYERS 0x8021E3F0u
#define PLAYER_STRIDE 0x964u
#define GM_PLR_NODE 0x00Cu            /* gaddr [C] */
#define GM_PLR_POS 0x034u             /* float[3] [C] position */
#define GM_PLR_STATE 0x0C8u           /* int32 [C] 0 none, 1 playing, 4/5/7 joining or leaving, 6 waiting, 10, 11 */
#define GM_PLR_FLAGS_FC 0x0FCu        /* uint32 [C] 8: freezes the items; 0x200: slows the creatures in a level */
#define GM_PLR_TIMER_1B0 0x1B0u       /* int16 [C] */
#define GM_PLR_MAGIC 0x774u           /* int32 [C] potion / magic count: one is given to each player without after 3600 idle fields */
#define GM_PLR_EXIT_DEST 0x768u       /* int32 [C] destination of the player's exit */
#define GM_PLR_ITEM_BITS 0x7B8u       /* uint32 [C] collected items (bit n: item type n of the exit) */
#define GM_PLR_LEVEL_BITS 0x7C0u      /* uint32 [C] levels visited (ANDed with the level-mode mask) */
#define GM_PLR_TIME_IN_GAME 0x89Cu    /* int32 [C] fields in a game (VBlankIsr) */
#define GM_PLR_TIME_MULTI 0x8ACu      /* int32 [C] fields in a game with two players or more (VBlankIsr) */

/* ---- level timer and thermometer HUD ---- */
#define G_TIMER_BLITS 0x8021D440u     /* gaddr[4] [C]: timer frame, sand top, sand bottom, sand stream */
#define G_THERMO_BLIT 0x8021CC38u     /* gaddr [C]: thermometer frame (+4 hidden byte) */
#define G_THERMO_BAR 0x8021CC3Cu      /* gaddr [C]: thermometer column */
#define G_THERMO_SCALE 0x801524FCu    /* float [C]: 1 / (0.7 x level diagonal) */
#define G_THERMO_WARM 0x8015AF50u     /* int32 [C]: "warm" sound played */
#define G_THERMO_HOT 0x8015AF4Cu      /* int32 [C]: "hot" sound played */
#define G_LEVEL_HEADER 0x8022BFF0u    /* level header: +0x2C..+0x34 extent */
#define G_TIMER_LEFT 0x8021CBC4u      /* float [C]: seconds left of a timed level */
#define G_TIMER_TOTAL 0x8021CBF0u     /* float [C]: seconds of the timed level */
#define G_PLAYER_SAVED_POS 0x8021D6B0u /* float[4][3] [C]: positions saved at a timed-level end */

/* ---- level progress ---- */
#define G_LEVEL_FIELDS 0x8021CC28u    /* int32 [C]: fields played in the level (not while paused) */
#define G_HINT_COUNT 0x8021CBE0u      /* int32 [C]: times the route markers were shown */
#define G_HINT_FORCE 0x8021CC68u      /* int32 [C]: no player playing: markers hidden at once */
#define G_HINT_TIMER 0x8021CC78u      /* int32 [C]: fields toward the next marker blink */
#define G_HINT_SHOWN 0x8021CC58u      /* int32 [C]: markers shown now */
#define G_HINT_SHOWN_PREV 0x8015AF38u /* int32 [C]: G_HINT_SHOWN before the last blink */
#define G_MILESTONE_COUNT 0x8021CDC4u /* int32 [C]: milestones of the level */
#define G_MILESTONES 0x80226C50u      /* 0x50-byte records, +0 node */
#define MILESTONE_STRIDE 0x50u
#define G_CAMERA_EYES 0x8022C388u     /* float[3] at +0xF8 of each 0x140-byte camera record (G_GAME_CAMERAS + 0xF8): eye position */
#define CAMERA_STRIDE 0x140u
#define G_CUR_CAMERA 0x8021CF04u      /* int32 [C]: current camera */
#define G_END_COUNTDOWN 0x8021CBB0u   /* int32 [C]: fields left of the level-end countdown */
#define G_END_DONE 0x8021CC84u        /* int32 [C]: set when the countdown ends */
#define G_TIMERS_RUN 0x8021CC20u      /* int32 [C]: -1 while a countdown runs in this frame */
#define G_MAGIC_IDLE 0x8021CC90u      /* int32 [C]: fields left until a free magic potion */
#define G_MAGIC_PERIOD 0x8021CBD4u    /* int32 [C]: period of the free potion (3600 after the first) */

/* ---- per-frame player counting (GameMiscPerFrame) ---- */
#define G_ITEMS_FROZEN 0x8021CC6Cu    /* int32 [C]: a playing player has flag 8 */
#define G_PLAYERS_PRESENT 0x8021CCA8u /* uint32 [C]: bit n: player n in a state of the game */
#define G_PLAYERS_IN_GAME_N 0x8021CC14u /* int32 [C]: players in a state of the game */
#define G_PLAYERS_ACTIVE 0x8021CBD0u  /* int32 [C]: players playing (1, 6, 7, 10), at most 4 */
#define G_PACE_PLAYERS 0x8021CC8Cu    /* int32 [C]: player count for the pace */
#define G_ACTIVE_PLAYERS 0x8021CC30u  /* int32 [C]: player count for the difficulty, 1..10 */
#define G_SLOW_FACTOR 0x8021CC04u     /* float [C]: 1, times 0.667 per slowing player */
#define G_SLOW_FACTOR_PREV 0x8021CC1Cu /* float [C]: G_SLOW_FACTOR of the previous frame */
#define G_DEMO_PLAYERS 0x8021D124u    /* int16 [C]: non-zero: count the playing players only */
#define G_EXTRA_PLAYERS 0x8021CCBCu   /* float [C]: added (minus one, truncated) to the player count */

/* ---- creatures (25 records of 0x368) ---- */
#define G_CREATURES 0x80220BB0u
#define CREATURE_STRIDE 0x368u

/* ---- volume ---- */
#define G_VOLUME_SHOW 0x80152548u     /* int32 [C]: fields left of the volume overlay */
#define G_VOLUME 0x8015254Cu          /* int32 [C]: volume 0..255 */
#define G_VOLUME_SCALE 0x80152550u    /* float [C]: NVRAM high byte / low byte (0.75 when the volume is 0) */
#define G_HEALTH_PER_CREDIT 0x80157000u /* float[8] [C]: health bought with one credit, indexed by G_MAIN_OPTIONS bits 3-5 */

/* ---- strings (rodata) ---- */
#define STR_THERMBASE 0x80126180u
#define STR_THERMCOL 0x8012618Cu
#define STR_TIMER 0x80126198u
#define STR_TIMER_SAND 0x801261A0u
#define STR_SAND_ANIM 0x801261ACu
#define STR_TIMER_FMT 0x801261B8u     /* "%.1f" */
#define STR_VOLUME_FMT 0x8012648Cu    /* "VOLUME: %d" */


/* ---- GameStateUpdate ---- */
#define G_FRAME_COUNT 0x8021CC18u     /* int32 [C]: frames of GameStateUpdate (+1 at 0x80013A34) */
#define G_COINS_PENDING 0x8021CC10u   /* uint8 [C]: coin events counted by ioasic_800d19cc, handled one per 4 frames */
#define G_STATS_TIMER 0x8021CCACu     /* int32 [C]: set to 11 (state 0x4013) or 7200 (attract demo end) */
#define G_STATS_CBD8 0x8021CBD8u      /* int32 [C] */
#define G_TO_ATTRACT 0x8021D024u      /* int32 [C]: request to leave the game for attract */
#define G_HUD_VISIBLE 0x80152DE8u     /* int32 [C] */
#define G_ANY_SWITCHES 0x8021CCF8u    /* uint32 [C]: 0x800 selects camera 1 in a game-mode-3 demo */
#define G_D050 0x8021D050u            /* int32 [C] */
#define G_D054 0x8021D054u            /* int32 [C] */
#define G_D06C 0x8021D06Cu            /* int32 [C]: below -15: the movie/screen of state 0x400A has faded out */
#define G_D094 0x8021D094u            /* int32 [C]: below -15: the screen of state 0x4011 has faded out */
#define G_NEXT_LEVEL 0x801524F4u      /* int32 [C]: level to load next */
#define G_MAP_SCREEN 0x801524F0u      /* int32 [C]: MapScreenLoad result (-1: none) */
#define G_WORLD_CODE 0x8021CE64u      /* int32 [C]: with the byte at G_WORLD_SUB: 0x802 = the castle hub */
#define G_WORLD_SUB 0x8021CE6Cu       /* uint8 [C] */
#define G_LEVEL_D04C 0x8021D04Cu      /* int32 [C]: level mode saved when a level is left */
#define G_WORLD_CE58 0x8021CE58u      /* int32 [C] */
#define G_WORLD_CE48 0x8021CE48u      /* int32 [C] */
#define G_HEALTH_LOW_SHOWN 0x8021CC9Cu /* int32 [C]: the low-health warning was given */
#define G_HEALTH_LOW_FIELDS 0x8021CC74u /* int32 [C]: fields toward it */
#define G_CC24 0x8021CC24u            /* int32 [C]: -1 in a level */
#define G_SAVED_GAME_STATE 0x8015AF48u /* int32 [C]: state to return to from the operator menu (0x8009) */
#define G_PLAYERS_IN_GAME 0x8021CC44u  /* uint32 [C]: players that paid (bit n) */
#define GM_PLR_STAT_TIME 0x8BCu       /* float [C] seconds counted into StatSlotAdd1 at a level end */
#define GM_PLR_STAT_DONE 0x8E8u       /* int16 [C] cleared when counted */
#define GM_PLR_STAT_SKIP 0x8ECu       /* int16 [C] non-zero: not counted */
#define G_START_AF40 0x8015AF40u      /* int32 [C]: -1 after a game start */
#define G_START_AF44 0x8015AF44u      /* int32 [C]: 0 after a game start */
#define G_START_CBCC 0x8021CBCCu      /* int32 [C]: -1 after a game start and a level start */

#define FN_IOASIC_SELECT 0x800D22A0u   /* ioasic_800d22a0(player mask) */
#define FN_COIN_EVENTS 0x800D19CCu     /* GameStateUpdate_helper_19cc(): coin events since the last call */
#define FN_COIN_STATE 0x800D1DE0u      /* GameStateUpdate_helper_1de0(): ioasic_800d1d08(0) */
#define FN_COIN_SOUND 0x8004B234u      /* GameStateUpdate_helper_b234(whole credit) */
#define FN_SOUND_STOP_ALL 0x800465F0u
#define FN_ATTRACT_START 0x80080DB0u   /* attract_80080db0(state) */
#define FN_GSU_0344 0x80050344u        /* GameStateUpdate_helper_0344 (world objects) */
#define FN_ITEM_EFFECTS 0x80043674u    /* item_effects_80043674 */
#define FN_ENEMY_DEBUG_DRAW 0x800285F8u /* EnemyDebugDraw */
#define FN_GSU_79E0 0x800279E0u
#define FN_ATTRACT_DEMO 0x80081A10u    /* attract_80081a10(): non-zero while the demo plays */
#define FN_SOUND_AF80 0x8004AF80u      /* game_sound_8004af80(2, 0) */
#define FN_ATTRACT_INFO 0x80082854u    /* AttractInfoScreen */
#define FN_ATTRACT_VERSION 0x800813C4u /* AttractVersionScreen */
#define FN_ATTRACT_1FF0 0x80081FF0u
#define FN_ATTRACT_2280 0x80082280u
#define FN_ATTRACT_1C80 0x80081C80u
#define FN_ATTRACT_1890 0x80081890u
#define FN_AUDIO_WAIT_LOAD 0x80044E8Cu /* AudioWaitLoad(timeout): non-zero while loading */
#define FN_SOUND_46634 0x80046634u     /* game_sound_80046634(): non-zero while busy */
#define FN_GSU_49D0 0x800849D0u
#define FN_MAP_SCREEN_LOAD 0x800518E4u /* MapScreenLoad(0x78, flag) */
#define FN_GSU_53A4 0x800853A4u
#define FN_MISSILES_B8B8 0x8008B8B8u   /* stub_missiles_8008b8b8(4) */
#define FN_GSU_6818 0x80086818u
#define FN_GSU_926C 0x8008926Cu
#define FN_GSU_76AC 0x800876ACu
#define FN_SOUND_48834 0x80048834u     /* game_sound_80048834(level mode) */
#define FN_GSU_1C60 0x80051C60u
#define FN_GSU_221C 0x8005221Cu
#define FN_GSU_2448 0x80052448u
#define FN_GSU_748C 0x8008748Cu
#define FN_SOUND_473B0 0x800473B0u
#define FN_PASSPORT_4470 0x80064470u   /* passport_80064470(player record, mask) */
#define FN_GSU_1C1C 0x80091C1Cu
#define FN_HEALTH_WARN 0x80048758u     /* GameStateUpdate_helper_8758(player) */
#define FN_DEMO_RECORD_1A24 0x80091A24u
#define FN_GSU_657C 0x8008657Cu
#define FN_GSU_A09C 0x8008A09Cu
#define FN_GSU_783C 0x8006783Cu        /* operator menu: 2 = leave */
#define FN_IOASIC_USE_CREDIT 0x800D1E90u /* ioasic_800d1e90(0): take a credit, 0 = none */
#define FN_SOUND_NO_CREDIT 0x8004B270u
#define FN_ATTRACT_1284 0x80081284u
#define FN_CHARSEL_33D4 0x800833D4u
/* module stats_screens (0x80016D04 ..), not merged yet: called through the bridge */
#define FN_STATS_LOAD_BOARDS 0x80016D04u   /* StatsLoadBoards */
#define FN_STATS_DRAW_FINAL 0x80017880u    /* StatsDrawFinal(): non-zero when done */
#define FN_CONTINUE_START 0x80017E78u      /* GameStateUpdate_helper_7e78 */
#define FN_CONTINUE_UPDATE 0x80017F90u     /* GameStateUpdate_helper_7f90 */
#define FN_CONTINUE_END 0x800180ECu        /* stats_screens_800180ec */
#define FN_GAME_OVER_UPDATE 0x80018244u    /* GameStateUpdate_helper_8244 */
#define FN_PLAYERS_BUY_HEALTH 0x8001833Cu  /* GameStateUpdate_helper_833c */
#define FN_STATS_MENU 0x80018530u          /* StatsMenu (credits line) */
#define FN_JOIN_PROMPTS 0x80018AE0u        /* GameStateUpdate_helper_8ae0 */
#define FN_FIRST_PLAYER_CREDIT 0x80018F90u /* GameStateUpdate_helper_8f90(): player + 1 with a credit, 0 none */
#define FN_HISCORE_INIT 0x80061B00u        /* GameInit_helper_1b00 (module hiscore, not merged yet) */

/* ---- LevelStart ---- */
#define G_CC88 0x8021CC88u            /* int32 [C]: cleared at a level start */
#define G_LEVEL_CE40 0x8021CE40u      /* int32 [C]: level mode copied at a level start */
#define G_WORLD_CE98 0x8021CE98u      /* int32 [C]: G_WORLD_CE58 copied at a level start */
#define G_LOCATOR_DEBUG 0x8021D034u   /* int32 [C]: cleared at a level start */
#define G_ATTRACT_STAGE 0x8021CBC0u   /* int32 [C]: cleared at a level start */
#define G_ITEM_ICON_TIMER 0x8021CD20u   /* int32 [C]: 300 fields of item icons after a level start */
#define G_IDENTITY_MATRIX 0x80158D60u /* float[9]: identity */
#define GM_PLR_CHARACTER 0x008u       /* int32 [C] */
#define GM_PLR_05C 0x05Cu             /* int32 [C] cleared at a level start */
#define GM_PLR_0D0 0x0D0u             /* gaddr [C] model name of a joining player (state 5) */
#define GM_PLR_828 0x828u             /* int32 [C] cleared for a demo player */
#define GM_PLR_960 0x960u             /* int32 [C] cleared for a player not in the level */
#define FN_GAME_CLOCK_RESET 0x800673B8u
#define FN_AUDIO_RESET 0x80044C44u     /* AudioReset(0) */
#define FN_TIMEKEEPER_DCFCC 0x800DCFCCu /* timekeeper_800dcfcc(-1) */
#define FN_GAME_SERVICES_496C 0x800C496Cu
#define FN_GAME_DEBUG_A598 0x8007A598u /* game_debug_8007a598(1) */
#define FN_SHOW_STATIC_SCREEN 0x80015AFCu /* GameShowStaticScreen (this module; see LevelStart) */
#define FN_SOUND_LEVELS 0x800472A0u    /* game_sound_Levels_72a0 */
#define FN_WORLD_FIND_OBJECTS 0x8004FD44u /* world_CanFindWorldobj_fd44 */
#define FN_CAMERA_INIT_ALL 0x800551C8u /* CameraInitAll(0) */
#define FN_PLAYER_DATA_LOAD 0x80038DD8u /* PlayerDataLoad(player, character, 1) */
#define FN_RUNE_STONE_1FE0 0x80021FE0u /* select_screens_BkRuneStone_1fe0(player, state code) */
#define FN_CAMERA_D0B8 0x8005D0B8u     /* camera_8005d0b8(0) */
#define FN_DEMO_RECORD_2CE4 0x80092CE4u

/* ---- main loop, start-up, loading screen ---- */
#define G_BOSS_CAM_ACTIVE 0x80157168u /* u32 [C]: boss camera initialised (0 = BossCamUpdate initialises it, then 1; cleared by BossFightStart and before a level); non-zero also turns the screen-edge limiter off and lets the boss camera decide whether cameras update (was G_BOSS_CAM_ACTIVE / G_BOSS_CAM_ACTIVE) */
#define G_MOVIE_CAMERA 0x8021CC4Cu    /* int32 [C]: a movie owns the camera */
#define G_LOAD_TICKS 0x8021CCB0u      /* int32 [C]: game_services_800c563c ticks taken by a level reset */
#define G_CCB4 0x8021CCB4u            /* int32 [C]: cleared by a level reset */
#define G_AF3C 0x8015AF3Cu            /* int32 [C]: cleared when the main loop starts */
#define G_FIELD_HISTORY 0x8021D4B0u   /* int32[128] [C]: fields of the last frames (at most 9) */
#define G_FIELD_HISTORY_POS 0x8021CC5Cu /* int32 [C] */
#define G_PLAY_SECONDS 0x8015AF54u    /* float [C]: seconds toward the next NVRAM minute (steps of at most 0.1) */
#define G_STEP_SLOW 0x80152500u       /* int32 [C]: pause step lasts 30 fields when 1, 2 when 0 */
#define G_SCREEN_DUMP 0x80152504u     /* int32 [C]: next screen dump number (0..99) */
#define G_SWITCHES_D790 0x8021D790u   /* uint32[4] [C]: switch words; +8 and +0xC bit 0x100 dump the screen while paused */
#define G_PLAYER_SWITCHES 0x8021D6F0u /* uint32[4] [C]: held switches per player */
#define G_GAME_TIME 0x8021CF58u       /* float [C]: seconds */
#define G_GAME_TIME_MS 0x8021CF60u    /* uint32 [C]: G_GAME_TIME in milliseconds */
#define G_ANIM_TIME 0x8021CF4Cu       /* float [C] */
#define G_GAME_TICK 0x8021CF54u       /* uint32 [C]: frames with time running */
#define G_MB_STATS 0x8024B450u        /* renderer statistics: +4, +0xC, +0x10 polygon counts */
#define G_SCREEN_W_D1F0 0x8021D1F0u   /* int32 [C] */
#define G_SCREEN_H_D1F8 0x8021D1F8u   /* int32 [C] */
#define G_MEM_USED 0x8021D27Cu        /* int32 [C] heap bytes in use */
#define G_MEM_TOTAL 0x8021D280u       /* int32 [C] heap bytes */
#define G_ITEM_COUNT_CDA0 0x8021CDA0u /* int32 [C] printed as I# */
#define G_NODE_COUNT_7290 0x80157290u /* int32 [C] printed as N# */
#define G_BOSS_FIGHT 0x8021D168u      /* gaddr [C]: boss camera record (+0xF4 distance) during a boss fight */
#define G_PACE_DIFFICULTY 0x8021CBECu /* float [C] printed as RAMP */
#define G_PACE_HPS 0x8021CC54u        /* float [C] printed as HPS */
#define G_PACE_EPS 0x8021CDCCu        /* float [C] printed as EPS */
#define G_PACE_SKILL_CHAR 0x80157434u /* int8 [C] printed with %c */
#define G_CE70 0x8021CE70u            /* int32 [C] printed as Q */
#define G_INPUT_FLAG_CCE0 0x8021CCE0u /* int32 [C] */
#define G_INPUT_FLAG_CCE8 0x8021CCE8u /* int32 [C]: a debug switch combination is held */
#define G_D268 0x8021D268u            /* int32 [C]: 1 while not paused */
#define G_CAMERA_CF20 0x8021CF20u     /* int32 [C]: cleared before the normal camera update */
#define G_HOLD_TIMES 0x8021D430u      /* float[4] [C]: seconds switch 0x100 has been held per player */
#define G_DEBUG_MENU 0x8021D260u      /* int32 [C]: debug menu state 0, 1, 2 */
#define G_LEVEL_CHEAT 0x80157F68u     /* int32 [C]: player + 2 of the level-up cheat, 0 none */
#define G_MB_DEBUG_LEVEL 0x80157BBCu  /* int32 [C]: renderer debug pages shown */
#define HW_KEEP_ALIVE 0xA4207000u     /* write-only keep-alive byte */
#define G_WORLD_CE9C 0x8021CE9Cu      /* int32 [C]: cleared by the loading screen */
#define G_CC50 0x8021CC50u            /* int32 [C]: cleared by the loading screen */
#define G_LOWRES 0x8021CC7Cu   /* int32 [C]: 1 = low-resolution models (512x256) */
#define G_NV_WORD_26 0x8021CBF8u      /* int32 [C] */
#define G_PORT_MAP_ROW 0x8021CCC0u    /* int32 [C]: options bits 18-20 */
#define G_PORT_MAP_WORDS 0x80152528u  /* uint32[7]: NVRAM word 6 for each port map */
#define G_PORT_MAP_TABLE 0x80152508u  /* int32[8]: copied to G_PORT_MAP_CCA0 */
#define G_PORT_MAP_CCA0 0x8021CCA0u   /* int32 [C] */
#define G_CC2C 0x8021CC2Cu            /* int32 [C]: options bits 7-8 x 500 (coin mode), else 99999 */
#define G_TEXT_LANGUAGE_CBFC 0x8021CBFCu /* int32 [C]: options bits 11-13 */
#define G_NO_BLOOD 0x8021CC70u        /* int32 [C]: options bit 6 */
#define G_PASSPORT_CC64 0x8021CC64u   /* int32 [C]: options bits 22-23 */
#define G_PACE_RATE_CCA4 0x8021CCA4u  /* int32 [C]: cleared at start-up */
#define G_CCC4 0x8021CCC4u            /* int16 [C]: cleared at start-up */
#define G_CBBC 0x8021CBBCu            /* int32 [C]: cleared at start-up */
#define G_CBE4 0x8021CBE4u            /* int32 [C]: cleared at start-up */
#define G_CREDITS_PER_COIN_CBDC 0x8021CBDCu /* int32 [C]: options bits 0-2, plus 1 */

#define STR_OUT_OF_HEAP 0x801261E4u   /* "Out of heap space: %d bytes free" */
#define STR_HEAP 0x80126208u          /* "HEAP:%d  " */
#define STR_FPS_STATS 0x80126214u     /* "FPS:%02.0f PPS:%03.0fk DC:%3.1f W:%2.0f%%  " */
#define STR_MEM_STATS 0x80126240u     /* "M:%d/%dk TEX:%dk I#%d N#%d" */
#define STR_FPS_BOSS 0x8012625Cu      /* "FPS:%2.0f WAIT:%2.0f%% RAMP:%.1f/%.1f BOSS:%.1f HPS:%.1f NP:%d [%c] Q:%d " */
#define STR_FPS_EPS 0x801262A8u       /* "FPS:%2.0f WAIT:%2.0f%% RAMP:%.1f/%.1f EPS:%.1f HPS:%.1f NP:%d [%c]  " */
#define STR_3DFX_TIMEOUT 0x801262F0u  /* "3Dfx timeout" */
#define STR_STATIC_LR 0x80126300u     /* "static_lr" */
#define STR_STATIC 0x8012630Cu        /* "static" */
#define STR_RESET_MODELS_TIMEOUT 0x80126314u /* "ResetModels Timeout" */
#define STR_AAAWHITE 0x80126328u      /* "AAAWHITE" */
#define STR_3DFX_INITIALIZED 0x80126334u
#define STR_INIT_DISK 0x80126348u
#define STR_INIT_DISK_DONE 0x80126360u
#define STR_INIT_PASSWORDS 0x8012637Cu
#define STR_INIT_PASSWORDS_DONE 0x80126398u
#define STR_RESTORING_PASSWORDS 0x801263B8u
#define STR_RECOVERED_PASSWORDS 0x801263D0u /* "Restoring Passwords... Recovered %d." */
#define STR_BAD_PASSWORDS 0x801263F8u
#define STR_INIT_AUDIO 0x80126414u
#define STR_INIT_AUDIO_DONE 0x8012642Cu
#define STR_LOADING_GAME 0x80126448u
#define STR_TEST 0x80126458u          /* "test" */
#define STR_WORLDS_ROM 0x80126460u    /* "worlds.rom" */
#define STR_MONSTERS_TRO 0x8012646Cu  /* "monsters/tro" */
#define STR_RTMOVIES_TEST 0x8012647Cu /* "rtmovies/test" */

#define FN_READ_CP0_COUNT 0x80010FBCu /* ReadCp0Count() */
#define FN_FATAL_ERROR 0x800C486Cu    /* FatalError(format, ...) */
#define FN_DEBUG_TEXT_LINE 0x800C3F74u     /* game_services_800c3f74(row, colour, format, ...): debug text line */
#define FN_DEBUG_COUNTER_3914 0x800B3914u /* GameMainLoop_helper_3914(1, 1) */
#define FN_HEAP_BYTES_FREE 0x800CE974u      /* heap_800ce974(): bytes free */
#define FN_DEMO_PLAYBACK_STEP 0x800926C8u /* DemoPlaybackStep(phase) */
#define FN_GAME_SERVICES_4AF0 0x800C4AF0u
#define FN_GAME_SERVICES_4AF8 0x800C4AF8u
#define FN_GAME_SERVICES_4B00 0x800C4B00u
#define FN_GAME_SERVICES_4B08 0x800C4B08u
#define FN_WHITE_SCREEN_777C 0x8006777Cu /* object_glue_Aaawhite_777c() */
#define FN_SOUND_B0CC 0x8004B0CCu     /* GameMainLoop_helper_b0cc(): creatures slowed */
#define FN_WORLD_TIMED_EFFECTS 0x8007A1C8u /* WorldTimedEffectsUpdate(0) */
#define FN_HUD_AND_OVERLAY 0x8007F608u /* HudAndOverlayUpdate() */
#define FN_MB_DEBUG_STATS 0x800AB0A0u /* MBDebugStats() */
#define FN_DEBUG_MENU 0x800C4658u     /* game_services_800c4658(0) */
#define FN_DEBUG_MENU_E6C8 0x800AE6C8u /* GameMainLoop_helper_e6c8(31 switch words) */
#define FN_DEBUG_3680 0x800B3680u     /* GameMainLoop_helper_3680() */
#define FN_MB_DEBUG_E8C0 0x800AE8C0u
#define FN_MB_DEBUG_0684 0x800B0684u
#define FN_MB_DEBUG_FBEC 0x800AFBECu
#define FN_SOUND_4C08 0x80044C08u     /* GameMainLoop_helper_4c08(ticks) */
#define FN_GR_BUFFER_NUM_PENDING 0x800FF04Cu /* grBufferNumPending() */
#define FN_MISSILES_B8C0 0x8008B8C0u
#define FN_GAME_SERVICES_4998 0x800C4998u
#define FN_WORLD_DATA_OPEN 0x8004E868u /* WorldDataOpen() */
#define FN_EFFECTS_TABLES_A5B4 0x8003A5B4u
#define FN_DEMO_RECORD_2E80 0x80092E80u
#define FN_CRITTER_BF60 0x8009BF60u
#define FN_SET_WHITE_TEXTURE 0x800C4AE8u /* stub_game_services_800c4ae8(texture) */
#define FN_STATUS_LED 0x800B382Cu     /* StatusLed(code, 1) */
#define FN_IOASIC_1A30 0x800D1A30u
#define FN_INIT_73F0 0x800673F0u      /* GameInit_helper_73f0 */
#define FN_TIMEKEEPER_D808 0x800DD808u
#define FN_VIDEO_E48C 0x800DE48Cu     /* video_SstColorBuff_e48c */
#define FN_INIT_4464 0x800C4464u      /* GameInit_helper_4464 */
#define FN_INIT_5790 0x800C5790u      /* GameInit_helper_5790 */
#define FN_MB_CORE_63AC 0x800A63ACu
#define FN_SET_VBLANK_HANDLER 0x800DD1E0u /* timekeeper_800dd1e0(handler) */
#define FN_VBLANK_ISR 0x8001350Cu
#define FN_BOOT_LINE 0x800DF8A8u      /* video_800df8a8(2, line, text, 0x1000): boot screen status line */
#define FN_BOOT_LINE_SHOW 0x800DD944u /* timekeeper_800dd944(0) */
#define FN_DISK_INIT_1FE0 0x800F1FE0u /* GameInit_helper_1fe0 */
#define FN_IOASIC_1C5C 0x800D1C5Cu    /* ioasic_800d1c5c(): 0 = free play */
#define FN_PASSWORDS_7198 0x80067198u /* GameInit_helper_7198 */
#define FN_PASSWORDS_3F44 0x80063F44u /* GameInit_helper_3f44(recovered) */
#define FN_PASSPORT_386C 0x8006386Cu  /* passport_8006386c(2) */
#define FN_PASSWORDS_6FF0 0x80066FF0u /* GameInit_helper_6ff0(): passwords restored, < 0 bad data */
#define FN_SPRINTF 0x8011BA20u
#define FN_DEMO_RECORD_1698 0x80091698u
#define FN_ATTRACT_INIT_0CC4 0x80080CC4u /* GameInit_helper_0cc4 */
#define FN_AUDIO_INIT_4B00 0x80044B00u /* game_sound_80044b00 */
#define FN_FILE_EXISTS 0x800C52A4u    /* FileExists(name, file) */
#define FN_WORLD_B14 0x80050B14u      /* world_80050b14(name, 1, -1) */
#define FN_ATREE_FILE_LOAD 0x8004E708u /* world_Anim_e708(name, out, 1, -1) */
#define FN_MISSILES_D74C 0x8008D74Cu
#define FN_MB_DRAW_FRAME 0x800A6474u  /* MBDrawFrame */

/* ---- guest routines called from this module ---- */
#define FN_NVRAM_ABSENT 0x800C45E4u   /* game_services_800c45e4(): 1 when the word at physical 0x10 is zero */
#define FN_NVRAM_READ 0x800CAF68u     /* eeprom_800caf68(word) */
#define FN_NVRAM_WRITE 0x800CB050u    /* eeprom_800cb050(word, value) */
#define FN_NVRAM_INC 0x800CB19Cu      /* eeprom_800cb19c(word, amount) */
#define FN_EFFECT_EVENT 0x8008B014u   /* missiles_8008b014(event, -1, position) */
#define FN_SOUND_MAGIC_GIVEN 0x8004B64Cu    /* game_sound_8004b64c(player) */
#define FN_PASSPORT_CHECK 0x8006453Cu /* passport_8006453c(player record) */
#define FN_SOUND_THERMO_WARM 0x80048634u /* game_sound_80048634(position) */
#define FN_SOUND_THERMO_HOT 0x800485E8u  /* game_sound_800485e8(position) */
#define FN_SOUND_TIMER_TICK 0x8004800Cu  /* game_sound_8004800c(seconds) */
#define FN_SOUND_TIMER_8 0x80048D74u     /* game_sound_80048d74() */
#define FN_SOUND_TIMER_LOW 0x80048AACu   /* game_sound_80048aac(seconds) */
#define FN_SWAP_FROM_ISR 0x800FB540u  /* SwapFromIsr(0) */
#define FN_WORLD_DATA_LOAD 0x8004EC34u /* WorldDataLoad(level) */
#define FN_WORLD_F198 0x8004F198u     /* world_8004f198(1): the next level */
#define FN_TIMER_READ 0x800C563Cu     /* game_services_800c563c(): a tick count */
#define FN_WORLD_B80 0x80050B80u      /* world_80050b80(level, a2): object count of the level */
#define FN_WORLD_FIRST_VALID 0x8004F050u /* world_NoValidWorlds_f050(level, a1) */
#define FN_WORLD_E9B8 0x8004E9B8u
#define FN_WORLD_DD6C 0x8004DD6Cu
#define FN_EFFECTS_TABLES_RESET 0x8003A5FCu
#define FN_BOSS_HUD_RESET 0x8009E278u
#define FN_MISSILES_B8B0 0x8008B8B0u
#define FN_SOUND_VOLUME 0x80044AB0u   /* game_sound_80044ab0() */
#define FN_SOUND_44AD8 0x80044AD8u    /* game_sound_80044ad8() */
#define FN_SWITCHES_READ 0x800E7DD4u  /* kernel_sync_800e7dd4(0): switch bits (0x08000000 volume down, 0x10000000 up) */
#define FN_CAMERA_UPDATE_ALL 0x80060DC8u /* CameraUpdateAll() */

/* ---- functions ---- */
void GameOptionsReset(void);                  /* 0x80012228 (main_80012228) */
void GameOptionsLoad(void);                   /* 0x800122BC (main_800122bc) */
void GameOptionsSave(void);                   /* 0x80012490 (main_80012490) */
void MilestoneHintUpdate(void);               /* 0x80012648 (GameStateUpdate_helper_2648) */
void LevelEndCountdown(void);                 /* 0x80012854 (GameStateUpdate_helper_2854) */
void MagicIdleBonus(void);                    /* 0x800128C0 (GameStateUpdate_helper_28c0) */
uint32_t PlayersPassportCheck(void);          /* 0x80012A5C (GameStateUpdate_helper_2a5c) */
uint32_t PlayersLevelBits(void);              /* 0x80012B08 (HudThermometerInit_helper_2b08) */
uint32_t PlayersItemBits(void);               /* 0x80012B6C (main_80012b6c) */
void HudThermometerInit(void);                /* 0x80012BD0 */
void HudThermometerUpdate(const float *pos, const float *camera); /* 0x80012DAC (GameStateUpdate_helper_2dac) */
void HudTimerInit(void);                      /* 0x80012F84 */
void HudTimerSetFraction(float total, float left); /* 0x80013198 (main_80013198) */
void HudTimerDraw(void);                      /* 0x8001328C */
void VBlankIsr(void);                         /* 0x8001350C */
void FrameDrawAndWait(void);                  /* 0x800135D8 (main_800135d8) */
int32_t SetFrameRate(int32_t rate);           /* 0x800136EC */
int32_t LevelLoadNext(void);                  /* 0x800137A0 (main_800137a0) */
int32_t GameStartCheck(void);                 /* 0x800138D0 (GameStateUpdate_helper_38d0) */
void GameStateUpdate(void);                   /* 0x80013A10 */
void GameMiscPerFrame(void);                  /* 0x800148E8 */
void GameMainLoop(void);                      /* 0x80014B70, never returns */
void LevelResetAll(int32_t level, int32_t arg1, int32_t arg2); /* 0x800159BC (main_800159bc) */
void GameShowStaticScreen(int32_t level, int32_t arg1, int32_t mode); /* 0x80015AFC */
void GameInit(void);                          /* 0x80015D20, never returns */
void CreaturesClear(int32_t players_too);     /* 0x80016454 (main_80016454) */
void VolumeSet(int32_t volume, int32_t show); /* 0x800164B4 (main_800164b4) */
void GameVolumeOverlay(void);                 /* 0x80016540 */
void VolumeButtons(void);                     /* 0x800166E8 (GameMainLoop_helper_66e8) */
float HealthPerCreditGet(void);                /* 0x80016888 (main_80016888) */
void LevelStart(void);                        /* 0x800168AC (GameStateUpdate_helper_68ac) */
void gdl_guest_idle(void);                    /* wait-for-interrupt hook (game_loop.c, weak no-op) */

#endif
