/* Module "stats_screens" (0x80016D04 .. 0x80019078, link order): the final
 * statistics tally after the last boss (TALBOARD boards, ENEMIES /
 * GENERATORS / TREASURES / CREDITS / PLAYTIME counted up line by line), the
 * continue count-down and the game-over screen, the credits display at the
 * bottom of the screen and the per-player "insert coin / press start"
 * prompts, buying health with a credit, and the IOASIC credit word helpers.
 *
 * [C] = used by the verified code of this module, [I] = inferred from its use
 * elsewhere or from the data. */
#ifndef GDL_UI_STATS_SCREENS_H
#define GDL_UI_STATS_SCREENS_H
#include <stdint.h>
#include "gdl_guest.h"

/* ---- game globals ---- */
#define G_GAME_STATE 0x8021CC00u          /* int32 [C]: 0x4013 continue, 0x4014 game over, 0x4016 final stats; bit 0x4000 game, 0x8000 attract */
#define G_PAUSED 0x8021CBB4u              /* int32 [C]: game paused */
#define G_FIELDS_THIS_FRAME 0x8021CC98u   /* int32 [C]: video fields of this logic frame (2 or 3); CreditsDraw adds its low half */
#define G_TEXT_LANGUAGE 0x8021CBFCu       /* int32 [C]: 1 = Japanese; with G_LOWRES selects the line spacing 4 */
#define G_LOWRES 0x8021CC7Cu           /* int32 [C]: non-zero = low-resolution display */
#define G_PLAYERS 0x8021E3F0u      /* player records, stride 0x964 */
#define G_PLAYER_SELECT_FLAGS 0x8021D790u /* uint32[4] [C]: 0xE00 = buttons pressed (speed up the count-downs) */
#define G_PLAYER_SWITCHES 0x8021D6F0u     /* uint32[4] [C]: held switches; 0xE00 speeds up the tally */
#define G_HUD_VISIBLE 0x80152DE8u         /* int32 [C]: non-zero: the join prompts are not drawn */
#define G_PLAYERS_IN_GAME 0x8021CC44u     /* uint32 [C]: bit n = player n is in the game: no join prompt, no credit check */
#define G_PLAYERS_WAITING 0x8021CC20u     /* uint32 [C]: bit n = player n is shown "please wait" (message 0xBC) */
#define G_SS_FLAGS_CCF0 0x8021CCF0u       /* uint32 [C]: bit 3 = no health purchase */
#define G_HEALTH_LIMIT 0x8021CC2Cu        /* int32 [C]: health below which a credit is spent (converted to float) */
#define G_HEALTH_GAIN_ON 0x8021D494u      /* int32 [C]: > 0: the purchase amount is also added for the comparison */
#define G_CREDITS_SPENT 0x8021CBBCu       /* int32 [C]: credits spent on health (incremented) */
#define G_CREDITS_SPENT2 0x8021CBE4u      /* int32 [C]: likewise, second counter */
#define G_MAIN_OPTIONS 0x8021CBC8u    /* uint32 [I]: bits 3..5 select the health per credit (main_80016888) */
#define G_SS_D050 0x8021D050u             /* int32 [C]: set to 10 when a player in state 4 buys health */
#define G_SS_D054 0x8021D054u             /* int32 [C]: set to 59 likewise */
#define G_ATTRACT_D048 0x8021D048u        /* int32 [C]: non-zero in attract: no join prompts */
#define G_GAMEOVER_CCBC 0x8021CCBCu       /* int32 [C]: cleared at game over */
#define G_GAMEOVER_CCA4 0x8021CCA4u       /* int32 [C]: cleared at game over */
#define G_GAMEOVER_CC54 0x8021CC54u       /* int32 [C]: cleared at game over */
#define G_GAMEOVER_CBF4 0x8021CBF4u       /* int32 [C]: set to -1 at game over */

/* count-downs: the continue screen (seconds + fields of the second) and the game-over screen (fields) */
#define G_COUNTDOWN 0x8021CCACu           /* int32 [C]: continue: seconds left (15..-1); game over: fields left (240) */
#define G_COUNTDOWN_FIELDS 0x8021CBD8u    /* int32 [C]: continue: fields left in the second (59..0); game over: fields elapsed */
#define G_CONTINUE_BOX 0x801524F8u        /* gaddr [C]: MBBlit behind the continue text ("TEXTSCROLL") */

/* credits display */
#define G_CREDITS_LAST 0x8015AF40u        /* int32 [C]: credits word last shown (a change restarts the blink) */
#define G_CREDITS_BLINK 0x8015AF44u       /* int32 [C]: fields of white blinking left after a change */
#define G_CREDITS_TIMER 0x8021CCC4u       /* uint16 [C]: field counter of the display (its low byte is the cycle) */
#define G_COIN_MODE 0x8021CCC0u           /* int32 [C]: 1 or 2: separate left/right coin credits are shown */
#define G_MENU_STRINGS 0x80154624u        /* gaddr [C]: string table; +0x14 the text shown at y 0x14C in game */
#define G_PROMPT_TIMER 0x8021CBCCu        /* int32 [C]: field counter of the join prompts (kept to 8 bits) */
#define G_PROMPT_PHASE 0x801525D0u        /* uint8[4] [C]: phase of each player's prompt cycle (plus 1) */
#define G_PROMPT_COLOUR 0x80152EB0u       /* uint32[4] [C]: colour of each player's prompt */
#define G_PROMPT_X 0x80152ED8u            /* uint16[4] [C]: x of each player's prompt (negated: centred there) */

/* final statistics tally (indexed by player number) */
#define G_TALLY_BOARDS 0x8015AF58u        /* gaddr[4] [C]: the TALBOARD blits */
#define G_TALLY_TREASURES 0x8015AF68u     /* int32[4] [C]: counted-up values */
#define G_TALLY_ENEMIES 0x8015AF78u
#define G_TALLY_GENERATORS 0x8015AF88u
#define G_TALLY_CREDITS 0x8015AF98u
#define G_TALLY_PLAYTIME 0x8015AFA8u      /* fields (60 per second) */
#define G_TALLY_HOLD 0x8015AFB8u          /* int32[4] [C]: fields the finished tally stays (480) */
#define G_TALLY_RATE 0x8015AFC8u          /* int32[4] [C]: added per frame (target / 60, at least 1; credits at least 60) */
#define G_TALLY_BOARD_POS 0x80152554u     /* int32[4][2] [C]: x, y of each board */
#define G_TALLY_LABEL_X 0x80152574u       /* int32[4] [C]: x of the labels (+7) */
#define G_TALLY_NAME_X 0x80152584u        /* int32[4] [C]: x of the name (negated) */
#define G_TALLY_VALUE_X 0x80152594u       /* int32[4] [C]: right edge of the values */
#define G_TALLY_Y 0x801525A4u             /* int32[4] [C]: y of each board's first line */
#define G_TALLY_LINE_Y 0x801525B4u        /* int32[6] [C]: line offsets: name, enemies, generators, treasures, credits, playtime */

#define G_COMBO_PROGRESS 0x8015B158u      /* [C] ComboProgress[4][13] of 8 bytes (stride 0x68 per player) */

/* ---- player record fields (record G_PLAYERS + n * 0x964) ---- */
#define SS_PLAYER_STRIDE 0x964u
#define PLR_NUMBER 0x000u          /* int32 [C]: player number 0..3 */
#define PLR_STATE 0x0C8u           /* int32 [C]: 1 in play, 4, 5, 6, 7 */
#define PLR_JOIN_TIMER 0x1B0u      /* int16 [C]: > 0 while the player may continue / is joining */
#define PLR_STAT_CREDITS 0x1BCu    /* int32 [C]: credits of the game (plus +0x76C) */
#define PLR_STAT_PLAYTIME 0x1C0u   /* int32 [C]: fields played (plus +0x89C) */
#define PLR_HEALTH_1C8 0x1C8u      /* float [C]: raised with the health */
#define PLR_STAT_ENEMIES 0x1CCu    /* int32 [C] */
#define PLR_STAT_GENERATORS 0x1D0u /* int32 [C] */
#define PLR_STAT_TREASURES 0x1D4u  /* int32 [C] */
#define PLR_NAME 0x208u            /* char[] [C]: entered name, "___" = none */
#define PLR_PASSPORT_MODE 0x20Eu   /* int16 [C]: 2 = show the passport line */
#define PLR_HEALTH 0x758u          /* float [C] */
#define PLR_CREDITS 0x76Cu         /* int32 [C]: credits bought */
#define PLR_HEALTH_8A0 0x8A0u      /* int32 [C]: cleared by a purchase */
#define PLR_PLAYTIME_89C 0x89Cu    /* int32 [C] */
#define PLR_HEALTH_8B4 0x8B4u      /* float [C]: raised with the health */
#define PLR_TALLY_STAGE 0x944u     /* int32 [C]: tally line being counted (0..7) */

/* ---- strings ---- */
#define STR_BOSSTATS 0x80126498u   /* "bosstats" */
#define STR_TALBOARD 0x801264A4u   /* "TALBOARD%02d" */
#define STR_PCT_S 0x801264B4u      /* "%s" */
#define STR_NO_NAME_MARK 0x801264B8u /* "___" */
#define STR_NO_NAME 0x801264BCu    /* "NO NAME" */
#define STR_ENEMIES 0x801264C4u    /* "ENEMIES" */
#define STR_SS_PCT_D 0x801264CCu      /* "%d" */
#define STR_GENERATORS 0x801264D0u /* "GENERATORS" */
#define STR_TREASURES 0x801264DCu  /* "TREASURES" */
#define STR_CREDITS 0x801264E8u    /* "CREDITS" */
#define STR_PLAYTIME 0x801264F0u   /* "PLAYTIME" */
#define STR_HMS 0x801264FCu        /* "%3d:%02d:%02d" */
#define STR_FINAL_STATS 0x8012650Cu /* "FINAL STATS" */
#define STR_TEXTSCROLL 0x80126534u /* "TEXTSCROLL" */
#define STR_SHOP 0x80126540u       /* "SHOP" */
#define STR_STATS 0x80126548u      /* "STATS" */
#define STR_FREE 0x80126550u       /* "FREE" */
#define STR_PLAY 0x80126558u       /* "PLAY" */
#define STR_L 0x80126560u          /* "L" */
#define STR_CREDIT_FRAC 0x80126564u /* "%d %d/%d" */
#define STR_R 0x80126570u          /* "R" */
#define STR_PCT_1D 0x80126574u     /* "%1d" */
#define STR_SLASH 0x80126578u      /* "/" */

/* ---- messages (text.rom) ---- */
#define MSG_CONTINUE_COINS 0xA8    /* continue, one credit missing (count-down) */
#define MSG_CONTINUE_N_COINS 0xA9  /* continue, n coins missing */
#define MSG_CONTINUE_START 0xAA    /* continue: press start (free play or a credit) */
#define MSG_JOIN_HEALTH 0xAB       /* health per credit */
#define MSG_JOIN_START 0xAC        /* press start */
#define MSG_JOIN_COIN 0xAD         /* insert coin */
#define MSG_JOIN_N_COINS 0xAE      /* insert n coins */
#define MSG_PASSPORT_B 0xBA
#define MSG_GAME_OVER 0xBB
#define MSG_PLEASE_WAIT 0xBC

/* ---- original routines called through the bridge ---- */
#define FN_SPRINTF_SS 0x8011BA20u        /* int sprintf(char *, const char *, ...) */
#define FN_STRCMP_SS 0x8011BDC4u         /* int strcmp(const char *, const char *) */
#define FN_SHOW_STATIC_SCREEN 0x80015AFCu /* GameShowStaticScreen(a, b, c) */
#define FN_ATREE_FILE_LOAD 0x8004E708u   /* world_Anim_e708(name, 0, 1, -1): load an animation tree file */
#define FN_CAMERA_INIT_ALL 0x800551C8u   /* CameraInitAll(mode) */
#define FN_PLAYER_MODELS_LOAD 0x8001D5B8u /* PlayerModelsLoad(player, record, -1, character) */
#define FN_PLAYER_STATE_CODE 0x80021F94u /* int PlayerStateCode(character) */
#define FN_RUNESTONE_BK 0x80021FE0u      /* select_screens_BkRuneStone_1fe0(player, code) */
#define FN_SOUND_SHOP 0x800478A4u        /* game_sound_Shop_78a4(): the shop/tally music */
#define FN_SOUND_TALLY_TICK 0x8004895Cu  /* game_sound_8004895c(counting): tally tick sound on/off */
#define FN_SOUND_STOP_LOOP 0x80047990u   /* game_sound_80047990(): stop the tally loop */
#define FN_SOUND_CONTINUE 0x80048AACu    /* game_sound_80048aac(seconds): count-down voice */
#define FN_SOUND_STOP_ALL 0x800465F0u    /* game_sound_800465f0() */
#define FN_SOUND_STREAMS_OFF 0x8004B2FCu /* game_sound_D0AudioStreams_b2fc() */
#define FN_SOUND_GAME_OVER 0x80048B14u   /* game_sound_80048b14(): "game over" voice */
#define FN_SOUND_NO_CREDIT 0x8004B270u   /* game_sound_8004b270(player) */
#define FN_SOUND_HEALTH 0x8004B29Cu      /* game_sound_8004b29c(player) */
#define FN_PLAYER_IS_JOINING 0x8001FFA8u /* int PlayerIsJoining(player) */
#define FN_MISSILES_STATE 0x8008B8B8u    /* stub_missiles_8008b8b8(4) */
#define FN_HISCORE_PLAYER_OUT 0x80062158u /* hiscore_80062158(player) */
#define FN_ATTRACT_START 0x80080DB0u     /* attract_80080db0(state) */
#define FN_HEALTH_PER_CREDIT 0x80016888u /* float main_80016888(): health bought with one credit */
#define FN_PASSPORT_ACTIVE 0x80065048u   /* int passport_80065048(record) */
#define FN_PASSPORT_NAME 0x800650BCu     /* gaddr passport_800650bc(record) */
#define FN_IOASIC_SELECT 0x800D22A0u     /* ioasic_800d22a0(player mask): select the coin slots of the players */
#define FN_IOASIC_COIN_MODE 0x800D1C5Cu  /* int ioasic_800d1c5c(): 0 = free play */
#define FN_IOASIC_CREDITS 0x800D1D08u    /* uint32 ioasic_800d1d08(flag): whole << 16 | coins << 8 | coins per credit */
#define FN_IOASIC_USE_CREDIT 0x800D1E90u /* int ioasic_800d1e90(1): take one credit, 0 = none */
#define FN_MEMORY_TEST 0x800E75A8u       /* memory_tests_800e75a8() (hardware) */

/* ---- functions ---- */
void StatsLoadBoards(void);                 /* 0x80016D04 */
int32_t StatsCountTreasures(gaddr player);  /* 0x80016E84 */
int32_t StatsCountEnemies(gaddr player);    /* 0x80016F20 */
int32_t StatsCountGenerators(gaddr player); /* 0x80016FBC */
int32_t StatsCountCredits(gaddr player);    /* 0x80017058 */
int32_t StatsCountPlaytime(gaddr player);   /* 0x800170FC */
void StatsDrawName(gaddr player);           /* 0x800171A0 */
void StatsDrawEnemies(gaddr player);        /* 0x80017260 */
void StatsDrawGenerators(gaddr player);     /* 0x8001737C */
void StatsDrawTreasures(gaddr player);      /* 0x80017498 */
void StatsDrawCredits(gaddr player);        /* 0x800175B4 */
void StatsDrawPlaytime(gaddr player);       /* 0x800176D0 */
int32_t StatsDrawFinal(void);               /* 0x80017880 */
void ContinueTimerReset(void);              /* 0x80017D28 */
void ContinueDrawText(void);                /* 0x80017D44 */
void ContinueStart(void);                   /* 0x80017E78 */
void ContinueUpdate(void);                  /* 0x80017F90 */
void ContinueEnd(void);                     /* 0x800180EC */
void GameOverStart(void);                   /* 0x80018140 */
void GameOverUpdate(void);                  /* 0x80018244 */
void PlayersBuyHealth(void);                /* 0x8001833C */
int32_t CycleQuarter(int32_t time, uint32_t phase); /* 0x800184E0 */
void CreditsDraw(void);                     /* 0x80018530 */
void JoinPromptsDraw(void);                 /* 0x80018AE0 */
uint32_t PlayerCredits(int32_t player);     /* 0x80018E84 */
int32_t PlayerCoinsMissing(int32_t player); /* 0x80018EAC */
int32_t CreditsMax(void);                   /* 0x80018EE4 */
int32_t CreditsWhole(uint32_t credits);     /* 0x80018F30 */
uint32_t CreditsCoins(uint32_t credits);    /* 0x80018F38 */
uint32_t CreditsCoinsPerCredit(uint32_t credits); /* 0x80018F44 */
int32_t CreditsCoinsNeeded(uint32_t credits); /* 0x80018F4C */
int32_t FirstPlayerWithCredit(void);        /* 0x80018F90 */
uint32_t MemoryTestRun(void);               /* 0x80019018 */
void ComboProgressClear(int32_t player);    /* 0x80019034 */

#endif
