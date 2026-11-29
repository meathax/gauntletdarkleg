/* Module memory_tests (0x800E1A50 .. 0x800E7CE0): the operator RAM / BRAM / scope-loop tests, the option-menu widgets they
 * use (a column of editable values, a list of choices) and the DIP switch display. */
#ifndef GDL_MEMORY_TESTS_H
#define GDL_MEMORY_TESTS_H
#include "debug/gdl_debug.h"

/* An option record of the option menus (10 words): label, value, x/y (int16), flags (u16: low 7 bits = digits, 0x800
 * = no label, 0x100 = hidden, 0x1000 = changed, 0x2000 = BCD, 0x4000 = signed, 0x8000 = hexadecimal), digit cursor
 * (int16), names (gaddr), ..., +0x1C input handler, +0x20 draw routine. */
#define OPT_STRIDE 0x28u
#define OPT_LABEL 0x00u
#define OPT_VALUE 0x04u
#define OPT_X 0x08u
#define OPT_Y 0x0Au
#define OPT_FLAGS 0x0Cu
#define OPT_CURSOR 0x0Eu
#define OPT_NAMES 0x10u
#define OPT_HANDLER 0x1Cu
#define OPT_DRAW 0x20u

/* a test context (6 words): +8 region {address, size, mask}, +0x14 flags (1 interrupts off, 2 video reset, 4/8 reset after,
 * 8 loop, 0x10 draw lock, 0x20 pattern test) */
#define CTX_REGION 0x08u
#define CTX_SIZE 0x0Cu
#define CTX_MASK 0x10u
#define CTX_FLAGS 0x14u

int32_t StBramEraseTest(gaddr ctx);                                 /* 0x800E1A50 */
int32_t StBramOptionSet(gaddr item, int32_t idx, gaddr ctx);        /* 0x800E2164 */
int32_t StBramMenu(gaddr ctx);                                      /* 0x800E2254 */
int64_t StMemDumpOptionSet(gaddr item, uint32_t idx, gaddr ctx);    /* 0x800E239C: jump table, 5 entries */
int32_t StMemoryDump(gaddr ctx);                                    /* 0x800E250C */
int32_t StMemoryDumpMenu(gaddr ctx);                                /* 0x800E2B10 */
int32_t StRamTestRun(gaddr ctx);                                    /* 0x800E2CB4 */
int32_t StRamTestOptionSet(gaddr item, int32_t idx, gaddr ctx);     /* 0x800E30A0 */
int32_t StRamTestMenu(gaddr ctx);                                   /* 0x800E3144 */
void StRamTestReport(gaddr region, gaddr result, gaddr ctx, int32_t pass, int32_t flag); /* 0x800E3364 */
void StMemoryTestsMenu(void);                                       /* 0x800E35F8 */
void StMemTestProgress(int32_t step);                               /* 0x800E3624: empty */
uint32_t StRamWalkTest(gaddr region, gaddr result);                 /* 0x800E362C */
void StRamWalkTestWords(uint32_t addr, uint32_t size, uint32_t mask, gaddr result); /* 0x800E3C1C */
uint32_t StRamPatternTest(gaddr region, gaddr result);              /* 0x800E3C48 */
void StScopeLoop(gaddr ctx);                                        /* 0x800E3E90 */
int64_t StScopeOptionSet(gaddr item, uint32_t idx, gaddr ctx);      /* 0x800E4274: jump table, 5 entries */
int32_t StScopeLoopMenu(gaddr ctx);                                 /* 0x800E439C */
void StScopeLoopsMenu(void);                                        /* 0x800E457C */
void StOptionDraw(gaddr item, int32_t idx, gaddr ctx);              /* 0x800E45A8 */
uint64_t StOptionMenu(gaddr options, gaddr callback, gaddr ctx);    /* 0x800E47A8 */
void StChoiceShow(gaddr spec, uint32_t value, int32_t mode);        /* 0x800E4F30 */
void StChoiceError(int32_t line, uint32_t code);                    /* 0x800E4F80 */
int32_t StChoiceParse(gaddr spec, gaddr out);                       /* 0x800E5034 */
uint32_t StChoiceDraw(gaddr menu, uint32_t mode);                   /* 0x800E5178 */
int32_t StChoiceScroll(gaddr menu);                                 /* 0x800E552C */
uint32_t StChoiceInput(gaddr menu);                                 /* 0x800E55CC */
gaddr StChoiceInputFn(void);                                        /* 0x800E5704 */
uint32_t StChoiceMenu(gaddr spec, uint32_t value, int32_t top, int32_t bottom, gaddr input); /* 0x800E5710 */
int32_t StChoicePrompt(gaddr item);                               /* 0x800E5B28 */
void StChoiceMenuDefault(gaddr spec, uint32_t value);               /* 0x800E5C58 */
gaddr StChoiceItem(gaddr spec, int32_t n);                          /* 0x800E5CA8 */
uint32_t StChoiceMarked(gaddr spec);                                /* 0x800E5D30 */
void StDipRow(int32_t x, int32_t y, uint32_t buttons, gaddr state, uint32_t value); /* 0x800E5DBC */
void StDipLabels(gaddr table, uint32_t sel, int32_t x);             /* 0x800E5F2C */
int32_t StDipSwitchTest(void);                                      /* 0x800E71FC */
uint32_t StSwitchDebounce(gaddr state, uint32_t now);               /* 0x800E750C */
int32_t StSwitchScan(void);                                         /* 0x800E75A8: reads the cabinet switches (hardware) */

#endif
