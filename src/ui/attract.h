/* Module "attract" (0x80080B70 .. 0x80082B50, link order): the attract
 * sequence.  A table of steps (G_ATR_SEQUENCE: game state 0x8000..0x8008 and
 * a parameter) is walked by AttractStart; each step starts one screen, whose
 * per-frame routine (called by GameStateUpdate for that game state) sets
 * G_LL_ATTRACT when the screen is over, and the next frame AttractStart(-1)
 * starts the next step.
 *
 *   0x8000  credits: "credits" animation, four CRED_ALL blits, scrolling names
 *           and the registered players / serial number / version lines
 *   0x8001  movie (row 0 of G_ATR_MOVIES) with the version screen text
 *   0x8002  movie of row `param`
 *   0x8003  recorded demo (a demo_record playback; never in the table)
 *   0x8004  picture screen: "warning" (param 0) or the group shot (param 1)
 *   0x8005  sweepstakes ("contest") pages, skipped unless enabled
 *   0x8006  recorded demo (never in the table)
 *   0x8007  high-score screen (HiscoreScreenLoad mode `param`)
 *   0x8008  attract demo: the game plays a level by itself
 *
 * Every screen asks for a world (G_ATR_WANT) and starts loading it
 * (G_ATR_LOADING); when LoadGauntWorld reports the load done the screen copies
 * them to G_ATR_LOADED / G_ATR_WANT_LOADED, so the next demo can start without
 * a load.  The demos cycle through the worlds with world_8004f3a4.
 *
 * [C] = used by the verified code of this module, [I] = inferred. */
#ifndef GDL_UI_ATTRACT_H
#define GDL_UI_ATTRACT_H
#include <stdint.h>
#include "gdl_guest.h"
#include "gdl_structs.h"

/* ---- one step of the attract sequence, 8 bytes ---- */
typedef struct AttractStep {
    int32_t state; /* +00 [C] game state of the screen (0x8000..0x8008); < 0 ends the table */
    int32_t param; /* +04 [C] movie row, picture set, contest page or hiscore mode */
} AttractStep;
GDL_OFFSET(AttractStep, param, 0x04);
GDL_SIZE(AttractStep, 0x08);

/* ---- one picture screen (state 0x8004), 0x50 bytes ---- */
typedef struct AttractPicture {
    char tree[0x20];      /* +00 [C] animation tree file ("warning", "group1", ...) */
    char blit[0x14];      /* +20 [C] blit name prefix: "%s%02d" makes the four texture names */
    int32_t fields;       /* +34 [C] video fields the screen stays (60) */
    int32_t font;         /* +38 [C] >= 0: load "gaunt_font" */
    char stream[0x10];    /* +3C [C] sound stream started with the screen ("" = none) */
    int32_t stream_loop;  /* +4C [C] second argument of the sound stream */
} AttractPicture;
GDL_OFFSET(AttractPicture, blit, 0x20); GDL_OFFSET(AttractPicture, fields, 0x34);
GDL_OFFSET(AttractPicture, font, 0x38); GDL_OFFSET(AttractPicture, stream, 0x3C);
GDL_OFFSET(AttractPicture, stream_loop, 0x4C);
GDL_SIZE(AttractPicture, 0x50);

#define ATR_STEPS 17          /* steps before the terminator */
#define ATR_PICTURE_SETS 2    /* rows of G_ATR_PICTURES used */

/* game states of the screens */
#define ATR_CREDITS 0x8000
#define ATR_MOVIE 0x8001
#define ATR_MOVIE_ROW 0x8002
#define ATR_PLAYBACK 0x8003
#define ATR_PICTURE 0x8004
#define ATR_CONTEST 0x8005
#define ATR_RECORDED 0x8006
#define ATR_HISCORE 0x8007
#define ATR_DEMO 0x8008

/* ---- data (initialised) ---- */
#define G_ATR_SEQUENCE 0x8012F7A4u  /* AttractStep[18] [C]: the sequence, terminated by state -1 */
#define G_ATR_PICTURES 0x8012F918u  /* AttractPicture[][4] [C]: row 0 "warning", row 1 the group shots; index G_ATR_PIC_SET */
#define G_ATR_WORLD 0x80155618u     /* int32 [C]: world of the demos (world_8004f3a4 picks the next); -1 at start */
#define G_ATR_LOADING 0x8015561Cu   /* int32 [C]: world whose load the screen started (WorldLoadStart / MovieStart), -1 none */
#define G_ATR_LOADED 0x80155620u    /* int32 [C]: G_ATR_LOADING once LoadGauntWorld reported it done; GameShowStaticScreen arg 3 */
#define G_ATR_WANT 0x80155624u      /* int32 [C]: world the screen asked for, -1 none */
#define G_ATR_WANT_LOADED 0x80155628u /* int32 [C]: G_ATR_WANT once the load is done; -1 forces a new load */
#define G_ATR_AUDIO_RESET 0x8015562Cu /* int32 [C]: argument of the next AudioReset (cleared after it) */
#define G_ATR_CYCLE 0x80155630u     /* int32 [C]: 0..3, advanced each time the sequence wraps; picks the movie and pictures */
#define G_ATR_CREDITS_ENDED 0x80155634u /* int32 [C]: set when the credits screen ends */
#define G_ATR_LOGO 0x80155638u      /* gaddr [C]: "LOGO_B" blit of the demos (freed by game_debug_80080b34) */
#define G_ATR_MOVIES 0x8015564Cu    /* int32[4][4] [C]: movie of each row (AttractMovieStart) and cycle */
#define G_ATR_CONTEST_SET 0x801556BCu /* int32 [C]: 0 = "contest", 1 = "contest2" */
#define G_ATR_CREDITS_A 0x801556C0u /* gaddr[28] [C]: credits, first part (descending from "Lead Programmer") */
#define G_ATR_CREDITS_B 0x80155730u /* gaddr[54] [C]: credits, "SPECIAL THANKS" */
#define G_ATR_CREDITS_C 0x80155808u /* gaddr[14] [C]: credits, "GAME TESTING" */
#define G_ATR_BORDER_X 0x80155840u  /* int32[4] [C]: x of the border blit columns */
#define G_AUDIO_RESET_COUNT 0x801540B8u /* int32 [I]: sound board resets, shown on the credits screen with switch 0x800 of player 4 */

/* ---- bss ---- */
#define G_ATR_STEP 0x80201708u      /* uint32 [C]: index of the next step in G_ATR_SEQUENCE */
#define G_ATR_STATE 0x8020170Cu     /* int32 [C]: game state of the current step */
#define G_ATR_LOOPS 0x80201710u     /* int32 [C]: times the sequence wrapped; every 4th wrap restarts at step 0 */
#define G_ATR_PLAYERS 0x80201714u   /* int32 [C]: registered players (passport_8006386c), credits screen */
#define G_ATR_MOVIE 0x80201718u     /* int32 [C]: movie of the movie screen */
#define G_ATR_LINE3_FIELD 0x8020171Cu /* int32 [C]: version screen: field count when the second line was complete */
#define G_ATR_HS_DELAY 0x80201720u  /* int32 [C]: hiscore screen: frames before LoadGauntWorld is polled */
#define G_ATR_HS_READY 0x80201724u  /* int32 [C]: hiscore screen: world load done */
#define G_ATR_PIC_BLITS 0x80201728u /* gaddr[4] [C]: picture screen blits */
#define G_ATR_PIC_TREE 0x80201738u  /* int32 [C]: AtreeFileLoad result of the picture screen */
#define G_ATR_PIC_TIME 0x8020173Cu  /* int32 [C]: picture screen: fields left */
#define G_ATR_PIC_FIELDS 0x80201740u /* int32 [C]: picture screen: fields shown */
#define G_ATR_PIC_DELAY 0x80201748u /* int32 [C]: picture screen: frames before LoadGauntWorld is polled */
#define G_ATR_PIC_READY 0x8020174Cu /* int32 [C]: picture screen: world load done */
#define G_ATR_PIC_SET 0x80201750u   /* int32 [C]: picture index (G_ATR_CYCLE at the start) */
#define G_ATR_CONTEST_BLITS 0x80201758u /* gaddr[4] [C]: sweepstakes page blits */
#define G_ATR_CONTEST_TREE 0x80201768u /* int32 [C]: AtreeFileLoad result of the sweepstakes screen */
#define G_ATR_CONTEST_TIME 0x8020176Cu /* float [C]: seconds left on the page (7, then 30) */
#define G_ATR_CONTEST_MIN 0x80201770u  /* float [C]: seconds before the page can change (2) */
#define G_ATR_CONTEST_INPUT 0x80201774u /* float [C]: seconds before switch 0x800 is read (0.5) */
#define G_ATR_CONTEST_PAGE 0x80201778u /* int32 [C]: page shown (0 = A, then 1..5) */
#define G_ATR_CONTEST_NEXT 0x8020177Cu /* int32 [C]: switch 0x800 pressed: show the next page */
#define G_ATR_CREDITS_TREE 0x80201780u /* int32 [C]: AtreeFileLoad result of the credits screen */
#define G_ATR_CREDITS_POS 0x80201784u  /* int32 [C]: scroll position of the credits text */
#define G_TRANSITION_BLIT 0x8021CC50u  /* gaddr [C]: "TRANSITION_SCREEN" blit (0 = none) */
#define G_ATR_CLEAR_D040 0x8021D040u   /* int32 [C]: cleared by AttractEnter; >= 31 lets the demo end on G_GAME_FLAGS bit 0 clear [I] */
#define G_CAM_WALK_END 0x8021D044u   /* int32 [C]: fields since the last milestone was reached (camera.h); cleared by AttractEnter */
#define G_ATR_WORLD_RESET 0x8021D024u  /* int32 [C]: non-zero: the demos restart at G_DEFAULT_WORLD */
#define G_DEFAULT_WORLD 0x8021D450u    /* int32 [C]: g_main_8021d450, world the demos start from */
#define G_ATR_DEMO_MARKERS 0x8021D03Cu /* int32 [C]: the demo shows the markers (G_MARKERS_SHOW set); else G_LOCATOR_DEBUG = 1 */
#define G_BORDER_BLITS 0x80234140u     /* gaddr[4][4] [C]: border blits made by ScreenBorderBlits */

/* existing names (same values as in the headers that define them) */
#define G_GAME_STATE 0x8021CC00u
#define G_PAUSED 0x8021CBB4u
#define G_CHARACTER_SELECT 0x8021CC08u /* int32 */
#define G_ATTRACT_STAGE 0x8021CBC0u    /* int32 */
#define G_ITEM_ICON_TIMER 0x8021CD20u    /* int32 */
#define G_CREDITS_TIMER 0x8021CCC4u    /* uint16 */
#define G_PLAYERS_IN_GAME 0x8021CC44u   /* u32: players in the game */
#define G_COUNTDOWN 0x8021CCACu        /* int32: attract screens: fields shown */
#define G_COUNTDOWN_FIELDS 0x8021CBD8u /* int32: version screen: field count when the first line was complete */
#define G_PACE_SPEED 0x8021CCBCu
#define G_PACE_RATE 0x8021CCA4u
#define G_PACE_SKILL 0x8021CC54u
#define G_PLAYER_SWITCHES 0x8021D6F0u  /* u32[4]: held switches per player */
#define G_ANY_SWITCHES 0x8021CCF8u     /* u32: OR of G_PLAYER_SWITCHES */
#define G_ANY_SWITCHES_RAW 0x8021CCF4u /* u32: OR of the raw switches */
#define G_GAME_FLAGS 0x8021CCF0u       /* u32: switch combinations; bit 0 holds the screens, bit 2 stops the field count */
#define G_GAME_FLAGS_RAW 0x8021CCE4u
#define G_MAIN_OPTIONS 0x8021CBC8u     /* u32: bit 21 = sweepstakes pages enabled */
#define G_TEXT_LANGUAGE 0x8021CBFCu    /* int32: 1 = a language without the sweepstakes / warning picture */
#define G_DEMO_LEVEL 0x8021D120u       /* int32: demo_record level of the recorded demos (-1 none) */
#define G_MARKERS_SHOW 0x8021D474u
#define G_LOCATOR_DEBUG 0x8021D034u
#define G_VBL_AT_LAST_FRAME 0x8021CBF4u
#define G_FIELDS_THIS_FRAME 0x8021CC98u /* int32: video fields of this logic frame (2 or 3) */
#define G_MOVIE_DEMO_STEP 0x8021D038u
#define G_LL_ATTRACT 0x8021D048u       /* int32: the attract screen is over (AttractStart(-1) next) */
#define G_DT 0x8021CF5Cu               /* float: seconds per logic frame */
#define G_MOVIE 0x8021CEA0u            /* int32: index of the movie playing */
#define G_LOWRES 0x8021CC7Cu    /* int32: non-zero = low-resolution display (text font flag 0x200) */
#define G_GAME_MODE 0x8021D494u        /* int32: 3 = test mode (alphabet lines, switch 0x800 skips the recorded demo) */
#define G_INPUT_MASK_BIT3 0x8021CBB8u  /* int32: non-zero in the released build ("Version", not "Development Version") */

/* ---- strings ---- */
#define STR_LOGO_B 0x8012F788u        /* "LOGO_B" */
#define STR_TRANSITION 0x8012F790u    /* "TRANSITION_SCREEN" */
#define STR_FONT_STORY 0x8012F854u    /* "font_story" */
#define STR_ALPHABET_LOWER 0x8012F860u /* "abcdefghijklmnopqrstuvwxyz!@#$%^&*()" */
#define STR_ALPHABET_UPPER 0x8012F888u /* "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789" */
#define STR_VERSION 0x8012F8B0u       /* " Version %s " */
#define STR_DEV_VERSION 0x8012F8C0u   /* " Development Version %s " */
#define STR_EMAIL 0x8012F8DCu         /* "Email: gauntlet@agames.com" */
#define STR_WEB 0x8012F8F8u           /* "Web: www.midway.com" */
#define STR_NULLOBJ 0x8012F90Cu       /* "AAANULLOBJ" */
#define STR_GAUNT_FONT 0x8012FB98u    /* "gaunt_font" */
#define STR_PIC_FMT 0x8012FBA4u       /* "%s%02d" */
#define STR_CONTEST2 0x8012FBACu      /* "contest2" */
#define STR_CONTEST_TREE 0x8012FBB8u  /* "contest" */
#define STR_SWEEP_FIRST 0x8012FBC0u   /* "sweepstakes_pgA%02d" */
#define STR_SWEEP_PAGE 0x8012FBD4u    /* "sweepstakes_pg%d%02d" */
#define STR_CREDITS_TREE 0x8012FBECu  /* "credits" */
#define STR_CREDITS_FONT 0x8012FBF4u  /* "credits_font" */
#define STR_CRED_ALL00 0x8012FC04u    /* "CRED_ALL00", 01 at +0xC, 02 at +0x18, 03 at +0x24 */
#define STR_AUDRESET 0x8013019Cu      /* "AudReset:%d" */
#define STR_REGISTERED 0x801301A8u    /* "Registered %d players " */
#define STR_SERIAL 0x801301C0u        /* "Serial#: %s " */
#define STR_VERSION_INFO 0x801301D0u  /* "Version %s " */
#define STR_DEV_VERSION_INFO 0x801301DCu /* "Development Version %s " */
#define STR_GAME_VERSION 0x8012657Cu  /* "DL 2.52" */

/* ---- guest routines that have no C version yet ---- */
#define FN_GAME_CLOCK_RESET 0x800673B8u /* void GameClockReset(void) */
#define FN_VIDEO_RESET 0x800C3F34u      /* void game_services_800c3f34(void) */
#define FN_LIGHTS_RESET 0x8007A598u     /* void game_debug_8007a598(int): lights and timed effects reset */
#define FN_DEBUG_TEXT_RESET 0x800C4998u /* void game_services_800c4998(int, int): debug text area */
#define FN_PLAYERS_CLEAR 0x80016454u    /* void main_80016454(int): clears the player and creature slots */
#define FN_SHOW_STATIC_SCREEN 0x80015AFCu /* void GameShowStaticScreen(int, int, int) */
#define FN_NEXT_WORLD 0x8004F3A4u       /* int world_8004f3a4(int world): the next demo world */
#define FN_AUDIO_RESET 0x80044C44u      /* void AudioReset(int) (sound board) */
#define FN_SOUND_IDLE 0x80044AD8u       /* void game_sound_80044ad8(void) (sound board) */
#define FN_DEBUG_TEXT_CLEAR 0x800C496Cu /* void game_services_800c496c(void) */
#define FN_SET_FRAME_RATE 0x800136ECu   /* int SetFrameRate(int images_per_second) */
#define FN_DEMO_LEVEL_A 0x800916F8u     /* int demo_record_800916f8(void): returns -1 */
#define FN_DEMO_LEVEL_B 0x80091708u     /* int return_minus1_demo_record_1708(void): returns -1 */
#define FN_PLAY_TIME_TICK 0x8008D74Cu   /* void missiles_8008d74c(int): play-time statistics */
#define FN_RTC_ATTRACT 0x800DCFCCu      /* void timekeeper_800dcfcc(int) (hardware register 0xA4A00010) */
#define FN_LOAD_GAUNT_WORLD 0x80051000u /* int LoadGauntWorld(void): one step of the world load, non-zero = done */
#define FN_ATREE_FILE_LOAD 0x8004E708u  /* int world_Anim_e708(name, gaddr *tree, int, int) */
#define FN_WORLD_START_LOAD 0x80050C38u /* int world_Chimera_0c38(int world): start loading a world */
#define FN_DEMO_WORLD_INIT 0x8004FD44u  /* void world_CanFindWorldobj_fd44(void): sets up the loaded world for play */
#define FN_CAMERA_INIT_ALL 0x800551C8u  /* void CameraInitAll(int) */
#define FN_MISSILES_RESET 0x8008A864u   /* void missiles_8008a864(void) */
#define FN_DEMO_PLAYBACK 0x80092664u    /* void demo_record_80092664(void): starts a recorded demo */
#define FN_LOGO_FREE 0x80080B34u        /* void game_debug_80080b34(void): camera reset, frees G_ATR_LOGO */
#define FN_MISSILES_STUB 0x8008B8B8u    /* void stub_missiles_8008b8b8(int): empty */
#define FN_SOUND_STOP_ALL 0x800465F0u   /* void game_sound_800465f0(void) (sound board) */
#define FN_AUDIO_DEBUG_DRAW 0x8004444Cu /* void AudioDebugDraw(void) */
#define FN_DEMO_STEP 0x80080AC8u        /* int game_debug_80080ac8(void): non-zero = play the screen music */
#define FN_SOUND_LEVEL 0x800475B0u      /* void game_sound_Levels_75b0(int): music of a screen (sound board) */
#define FN_SOUND_STREAM_NAMED 0x80047AA0u /* void game_sound_D0AudioStreams_7aa0(name, int) */
#define FN_SPRINTF 0x8011BA20u          /* int sprintf(char *, const char *, ...) */
#define FN_REGISTERED_PLAYERS 0x8006386Cu /* int passport_8006386c(void) */
#define FN_SERIAL_NUMBER 0x800F7124u    /* gaddr *pic_serial_SerialNumber_7124(void) */
#define FN_AUDIO_WAIT_LOAD 0x80044E8Cu  /* int AudioWaitLoad(int): non-zero = the sound board is reloading */

/* ---- functions ---- */
void AttractLogoShow(int32_t high);              /* 0x80080B70 */
void AttractEnter(int32_t state, int32_t screen); /* 0x80080BA8 */
uint32_t AttractSwitchesPressed(uint32_t ignore); /* 0x80080CAC */
void AttractInit(void);                          /* 0x80080CC4 */
void TransitionScreenShow(void);                 /* 0x80080D1C */
void AttractNextWorld(void);                     /* 0x80080D80 */
void AttractStart(int32_t state);                /* 0x80080DB0 */
void AttractWorldWait(void);                     /* 0x80081284 */
void AttractMovieStart(int32_t world, int32_t row); /* 0x80081304 */
void AttractMovieUpdate(void);                   /* 0x800813C4 */
void AttractDemoStart(void);                     /* 0x800817C8 */
void AttractDemoUpdate(void);                    /* 0x80081890 */
void AttractRecordedStart(void);                 /* 0x80081990 */
int32_t AttractRecordedUpdate(void);             /* 0x80081A10 */
void AttractPlaybackStart(void);                 /* 0x80081B10 */
int32_t AttractRecordedUpdate2(void);            /* 0x80081B90 */
int32_t AttractHiscoreStart(int32_t world, int32_t mode); /* 0x80081BAC */
void AttractHiscoreUpdate(void);                 /* 0x80081C80 */
int32_t AttractPictureStart(int32_t world, int32_t set); /* 0x80081D6C */
void AttractPictureUpdate(void);                 /* 0x80081FF0 */
int32_t AttractContestStart(int32_t set);        /* 0x8008210C */
void AttractContestUpdate(void);                 /* 0x80082280 */
void AttractCreditsStart(void);                  /* 0x8008243C */
int32_t AttractCreditsScroll(void);               /* 0x80082590 */
void AttractCreditsUpdate(void);                 /* 0x80082854 */
void ScreenBorderBlits(void);                    /* 0x80082A44 */

#endif
