/* Module object_glue (0x8006720C .. 0x80067B70): game clock, the value
 * steppers of the debug viewers and the debug object-viewer menu pages.  FrameTimeUpdate of the same module is in
 * src/game/frame_time.c. */
#ifndef GDL_OBJECT_GLUE_H
#define GDL_OBJECT_GLUE_H
#include "gdl_engine.h"

#define G_STEP_REPEAT_TIMER 0x8019EAE4u /* u32: steppers are blocked while this is non-zero */
#define G_STEP_REPEAT_DELAY 0x8019EAE8u /* u32: value loaded into the timer after a step */
#define G_STEP_LOCK 0x80157BCCu         /* u32: non-zero blocks the steppers */
#define G_GAME_FLAGS 0x8021CCF0u        /* u32: bit 0 blocks the steppers */
#define G_PLAYER_SWITCHES 0x8021D6F0u   /* u32[]: held switches per player */

/* switch bits used by the steppers: (stick, button) pair for each direction */
#define SW_STEP_UP_A 0x80
#define SW_STEP_UP_B 0x08
#define SW_STEP_DOWN_A 0x20
#define SW_STEP_DOWN_B 0x02

/* state cleared by DebugViewersReset (meanings not established) */
#define G_VIEWER_EAD4 0x8019EAD4u        /* u32 */
#define G_VIEWER_ASSET 0x8019EAECu       /* u32: result of mb_assets_800a784c */
#define G_VIEWER_EAF0 0x8019EAF0u        /* u32 */
#define G_VIEWER_TABLE_A 0x8019EB00u     /* u32[16] */
#define G_VIEWER_TABLE_B 0x8019EB40u     /* u32[16] */
#define G_VIEWER_TABLE_C 0x8019EB80u     /* u32[20] */
#define G_VIEWER_TABLE_D 0x8019EBD0u     /* u32[20] */
#define G_VIEWER_EC3C 0x8019EC3Cu        /* u32 */
#define G_VIEWER_EC40 0x8019EC40u        /* u32 */
#define G_VIEWER_EC48 0x8019EC48u        /* u32 */
#define G_VIEWER_EC68 0x8019EC68u        /* passed to mb_assets_800a784c */
#define G_VIEWER_EC6C 0x8019EC6Cu        /* passed to mb_assets_800a784c */
#define G_VIEWER_EC70 0x8019EC70u        /* u32 */
#define FN_MB_ASSETS_800A784C 0x800A784Cu /* mb_assets_800a784c(a, b) */

/* game clock (GameClockTick / GameClockReset / GameInit_helper_73f0) */
#define OG_CLOCK_TIMER 0x8019EAA0u       /* timer record handed to FN_TIMER_REGISTER: +8 callback, +0xC 0, +0x10 period (1000) */
#define OG_CLOCK_COUNT_PREV 0x8019EAB4u  /* u32: CP0 Count at the previous GameClockTick */
#define OG_CLOCK_GAME_TIME 0x8021CF58u   /* float: game time in seconds */
#define OG_CLOCK_ANIM_TIME 0x8021CF4Cu   /* float: animation clock, cleared by GameClockReset */
#define OG_CLOCK_TIME_MS 0x8021CF60u     /* u32: game time in milliseconds */
#define OG_CLOCK_PREV_TIME 0x8019EAB8u   /* float: game time at the previous frame (FrameTimeUpdate), cleared by the reset */
#define OG_CLOCK_HZ 0x8021D300u          /* s32: CP0 Count ticks per second (the clock counts half of it) */
#define OG_FLAG_CLOCK_FROZEN 8u          /* game flags bit: the game clock does not advance */
#define FN_READ_CP0_COUNT 0x80010FBCu    /* u32 ReadCp0Count(void) */
#define FN_TIMER_REGISTER 0x800C918Cu    /* void f(timer record) */
#define FN_CLOCK_SLOW_A 0x80046634u      /* void f(void), called every 4th millisecond tick */
#define FN_CLOCK_SLOW_B 0x80046440u      /* void f(void): a short delay loop */
#define FN_CLOCK_SLOW_C 0x800879F0u      /* void f(void) */

/* object viewer pages (menu of 6 pages: "Objects" ... ) */
#define OG_PAGE_TABLE 0x8012C058u        /* 6 records of 12 bytes: char name[8], pad, void (*page)(void) at +8 (a page returns 1 = done, 2 = leave) */
#define OG_PAGE_COUNT 6
#define OG_PAGE_SELECTED 0x8019EAD8u     /* s32: page highlighted in the menu */
#define OG_PAGE_ACTIVE 0x8019EADCu       /* s32: page that is running, -1 = menu shown */
#define OG_PAGE_PREV 0x8019EAE0u         /* s32: page that ran last (-2 at start) */
#define OG_PAGE_ENTER_LATCH 0x8019EAC0u  /* u32: the second button was seen last frame */
#define OG_PAGE_CYCLE 0x8019EAD4u        /* s32: 0..8 counter advanced by the second button */
#define OG_PAGE_CLEAR_A 0x8019EC20u      /* u32[3] cleared by the white-screen reset */
#define OG_PAGE_RECT 0x8019EC30u         /* u32[3] copied from OG_PAGE_RECT_SRC */
#define OG_PAGE_RECT_SRC 0x8012C04Cu     /* u32[3] constants */
#define OG_PAGE_TEXTURE 0x8019EACCu      /* gaddr: result of the texture lookup */
#define OG_PAGE_E0 0x8019EAD0u           /* u32 */
#define OG_PAGE_TEXTURE_NAME 0x8012C0A0u /* char[]: texture looked up by the white-screen reset */
#define OG_RELEASE_BUILD 0x8021CBB8u     /* s32: non-zero in the released build (the debug pages are disabled) */
#define OG_SWITCH_PLAYER0 0x8021D790u    /* u32: switches of player 0 (bit 0x400: select) */
#define OG_SWITCH_PLAYER1 0x8021D794u    /* u32: switches of player 1 (bit 0x400: cycle) */
#define OG_VIEWER_LIST_TABLE G_VIEWER_TABLE_A /* s32[]: highlighted row per list */
#define OG_VIEWER_LIST_SEL G_VIEWER_EAF0 /* s32: list in use */
#define OG_VIEWER_LIST_ARG5 0x8019EC74u  /* u32: extra argument of the debug printf for the marker text */
#define OG_VIEWER_MARKER_TEXT 0x8012C0ACu /* char[]: printed after the highlighted entry when it has a name index */
#define FN_DEBUG_TEXT_AT 0x800C4098u      /* void DebugPrintf(color, column, row, text, ...) (row -1 = next row) */
#define FN_VIDEO_RESET 0x800C3F34u       /* void f(void) */
#define FN_PAGE_RESET_DE48C 0x800DE48Cu  /* void f(void) */
#define FN_PAGE_RESET_551C8 0x800551C8u  /* void f(int) */

void GameClockTick(void);                                                                                  /* 0x80067294 */
void GameClockReset(void);                                                                                 /* 0x800673B8 */
void GameInit_helper_73f0(void);                                                                           /* 0x800673F0 */
void object_glue_Objects_75fc(void);                                                                       /* 0x800675FC */
void object_glue_Aaawhite_777c(void);                                                                      /* 0x8006777C */
int32_t GameStateUpdate_helper_783c(void);                                                                 /* 0x8006783C */
void DebugModelViewer_helper_79d0(const uint32_t *list);                                                   /* 0x800679D0 */
void DebugViewersReset(void);                                                                              /* 0x80067694 */
int32_t DebugStepInt(int32_t use_b, int32_t player, int32_t value, int32_t min, int32_t limit);           /* 0x80067430 */
float DebugStepFloat(int32_t use_b, int32_t player, float value, float step, float min, float max);        /* 0x8006751C */

#endif
