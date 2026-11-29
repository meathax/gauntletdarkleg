/* Dead stubs of the DCS driver range absent from docs/symbols/ghidra_functions.tsv (module unlisted). */
#ifndef GDL_UNLISTED_DCS_STUBS_H
#define GDL_UNLISTED_DCS_STUBS_H
#include <stdint.h>
#include "gdl_guest.h"

void DcsStubBreakReturn(void);                                                  /* 0x800DA0F0 */
__attribute__((noreturn)) void DcsStubBreakLoop(void);                          /* 0x800DA0FC */
int32_t DcsStubReturnZero(void);                                                /* 0x800DA114 */
int32_t DcsStubClearWord(uint32_t *p);                                          /* 0x800DA11C */
int32_t DcsStubHomeArgs4(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3);   /* 0x800DA12C */
int32_t DcsStubHomeArgs3(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3);   /* 0x800DA144 */
void DcsStubNop158(void);                                                       /* 0x800DA158 */
void DcsStubNop578(void);                                                       /* 0x800DA578 */
uint32_t DcsStubSwapWord(uint32_t value);                                       /* 0x800DA580 */
uint32_t DcsStubGetWord(void);                                                  /* 0x800DA590 */
void DcsStubSoftInt0(void);                                                     /* 0x800DA7D4 */

#endif
