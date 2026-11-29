/* Module "operator_stats" (0x8008DA64 .. 0x8008F69C, link order): the operator-menu pages that show and clear the
 * game audits kept in the EEPROM image (histograms of the levels, the play percentage, the average time per coin,
 * the "more stats" and "messages" pages), the confirmation screens of the clear commands, and a few small string
 * helpers of the operator menu.  These pages are reached only from the service (operator) menu; they run on the
 * text routines of module video (0x800DF8A8 text, 0x800DF69C and 0x800DF6FC numbers) and the menu title / list
 * routines of module selftest_menu (0x800C9544, 0x800C9570, 0x800CA17C, 0x800C9A10), which keep their original code.
 *
 * Operator menu entry (12 bytes, built on the stack of the menu functions and walked by 0x800C9A10):
 *   +00 text (gaddr of the line), +04 handler (gaddr of a function taking the entry), +08 argument.
 * Handlers read their argument at entry +8 (the histogram number or the level), and the title at +0.
 *
 * [C] = used by the verified code of this module. */
#ifndef GDL_DEBUG_OPERATOR_STATS_H
#define GDL_DEBUG_OPERATOR_STATS_H
#include <stdint.h>
#include "gdl_guest.h"

typedef struct OpMenuEntry {
    gaddr text;      /* +00 [C] */
    gaddr handler;   /* +04 [C] */
    int32_t arg;     /* +08 [C] */
} OpMenuEntry;

/* ---- original routines called (kept as guest code) ---- */
#define FN_OP_TEXT          0x800DF8A8u /* (x, y, string, flags): draw a text; the variadic arguments follow in the frame */
#define FN_OP_NUMBER        0x800DF69Cu  /* (x, y, value, digits; stack: 1, flags): draw a number */
#define FN_OP_NUMBER_SMALL  0x800DF6FCu /* (value, digits, decimals, flags): number at the cursor */
#define FN_OP_TEXT_CURSOR   0x800DF4D4u /* (string, flags): text at the cursor */
#define FN_OP_TEXT_CLEAR    0x800DF4FCu /* (x, y, string, flags): erase a text */
#define FN_OP_BOX_CLEAR     0x800DF334u /* (flags, y, x1): clear a text row */
#define FN_OP_TIME_DELAY    0x800DD944u /* (frames) */
#define FN_OP_WAIT_FRAME    0x800DD9B4u /* () */
#define FN_OP_SWITCHES      0x800E7DD4u /* (mask) -> the switch word */
#define FN_OP_VIDEO_RESET   0x800DE48Cu /* () */
#define FN_OP_MENU_TITLE0   0x800C9544u /* () -> line number of the first menu row */
#define FN_OP_MENU_TITLE    0x800C9570u /* (line, text, text2, flags) -> next line */
#define FN_OP_MENU_LIST     0x800CA17Cu /* (list, flags, flags, mode) -> next line */
#define FN_OP_MENU_RUN      0x800C9A10u /* (entries, 0xC, 0, 0): run the menu */
#define FN_OP_AUDIT_GET     0x800CAF68u /* (index) -> audit counter (module eeprom) */
#define FN_OP_AUDIT_SET     0x800CB050u /* (index, value) */
#define FN_OP_AUDIT_BUSY    0x800CAB34u /* () */
#define FN_OP_AUDIT_CLEAR   0x800CB53Cu /* (n) */
#define FN_OP_HIST_TEXT     0x800CB6E0u /* (index, buffer, size, &a, &b; stack: text) */
#define FN_OP_HIST_LINE     0x800CBA50u /* (index, buffer, size) -> value */
#define FN_OP_HIST_BUCKET   0x800CC3C8u /* (histogram, bucket) */
#define FN_OP_HIST_TOTAL    0x800CC488u /* (histogram, bucket) */
#define FN_OP_HIST_CLEAR    0x800CC348u /* (histogram, bucket) */
#define FN_OP_MSG_FIND      0x800CBF90u /* (index, &length) -> record */
#define FN_OP_MSG_DROP      0x800CC094u /* (index) */
#define FN_OP_MSG_CLEAR     0x800CBFFCu /* (index) */
#define FN_OP_COINS         0x800D1364u /* () -> coins per credit */
#define FN_OP_DRAW_MINSEC   0x8008D6B8u /* (value, 6, flags) */
#define FN_OP_STRCHR        0x8011BD6Cu
#define FN_OP_SPRINTF       0x8011BA20u
#define FN_OP_STRLEN        0x8011C110u
#define FN_OP_STRCPY        0x8011BE04u
#define FN_OP_FCLOSE          0x80118C74u
#define FN_OP_FOPEN        0x801193E0u
#define FN_OP_LANG_FIND     0x800E5C58u
#define FN_OP_LANG_DEFAULT  0x800E5D30u

/* ---- the screens (names after what they show; the originals are named by address) ---- */
uint32_t OpHistogramMedian(gaddr entry);                  /* 0x8008DA64 */
uint32_t OpHoldToClear(void);                             /* 0x8008DBF4 */
uint32_t OpClearAllHistograms(void);                      /* 0x8008DE1C */
uint32_t OpHistogramMenuBack(uint32_t pressed);           /* 0x8008DF0C */
uint32_t OpHistogramMenu(int32_t first, int32_t last, int32_t extra); /* 0x8008DFE4 */
uint32_t OpClearLevelHistograms(void);                    /* 0x8008E1D0 */
uint32_t OpLevelHistograms(gaddr entry);                  /* 0x8008E2D4 */
void OpLevelMenu(uint32_t pressed);                       /* 0x8008E618 */
void OpHistogramMenuRun(uint32_t pressed);                /* 0x8008E6EC */
uint32_t OpAuditWeightedSum(void);                        /* 0x8008E734 */
uint32_t OpAuditPerCoin(void);                            /* 0x8008E7BC */
void OpPercentagePlay(int32_t x, int32_t y);              /* 0x8008E84C */
void OpMoreStats(uint32_t pressed);                       /* 0x8008EAA8 */
void OpHistograms(uint32_t pressed);                      /* 0x8008EDC8 */
void OpMessages(uint32_t pressed);                        /* 0x8008F0D8 */
void OpStatsPages(uint32_t pressed);                      /* 0x8008F510 */
void OpLanguageSync(gaddr table);                         /* 0x8008F54C */
uint32_t OpNextName(gaddr player);                        /* 0x8008F5C4 */
uint32_t OpFileOpen(gaddr s, uint32_t n);                /* 0x8008F614 */
void OpFileClose(void);                                  /* 0x8008F66C */

#endif
