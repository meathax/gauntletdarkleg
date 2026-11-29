/* Module selftest_menu (0x800C9314 .. 0x800CA84C): the self-test menu framework. */
#ifndef GDL_SELFTEST_MENU_H
#define GDL_SELFTEST_MENU_H
#include "debug/gdl_debug.h"

/* ---- selftest_menu ---- */
int32_t StShowVersions(int32_t line);                                  /* 0x800C9314 (reads the boot ROM word 0xBFC00030) */
int32_t StLineGet(void);                                               /* 0x800C9544 */
int32_t StPrompt(int32_t line, gaddr left, gaddr right, uint32_t attr);/* 0x800C9570 */
void StPressP2(uint32_t attr);                                         /* 0x800C96D4 */
void StDrawBorder(void);                                               /* 0x800C9748 */
void StRebootPreparation(void);                                        /* 0x800C988C (IOASIC switch reads; never returns) */
int64_t StMenuRun(gaddr menu, int32_t stride, uint32_t unused, uint32_t flags); /* 0x800C9A10 */
gaddr StMenuNextItem(gaddr item, int32_t stride, int32_t n);           /* 0x800CA110 */
uint32_t StMenuTitle(gaddr item, uint32_t attr_a, uint32_t attr_b, uint32_t flags); /* 0x800CA17C */
gaddr StHookFind(gaddr name, gaddr prev);                              /* 0x800CA394 */
void StMainMenu(void);                                                 /* 0x800CA47C */
int32_t StTestButtonPoll(void);                                        /* 0x800CA6EC */
int32_t StRoundUp(int32_t n);                                          /* 0x800CA7EC */
int32_t StRecordOffset(int32_t n);                                     /* 0x800CA818 */

#endif
