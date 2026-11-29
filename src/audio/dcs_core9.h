#ifndef DCS_CORE9_H
#define DCS_CORE9_H

#include <stdint.h>
#include "gdl_guest.h"

#define DCS_BUSY       0x8020E254u
#define DCS_ALLOC_CNT  0x8020E258u
#define DCS_ALLOC_MAX  0x8020E25Cu
#define DCS_CKSUM      0x8020E28Cu
#define DCS_Q_FREE_H   0x8020E4C8u
#define DCS_Q_FREE_T   0x8020E4CCu
#define DCS_Q_SENT_H   0x8020E4D8u
#define DCS_Q_SENT_T   0x8020E4DCu
#define DCS_Q2_FREE_H  0x8020FCE8u
#define DCS_Q2_FREE_T  0x8020FCECu
#define DCS_TICK       0x80158E20u
#define DCS_TICK_PREV  0x80158E24u

#define FN_DCS_AST     0x800DAA2Cu
#define FN_INTR_SWAP   0x800111C8u
#define FN_COUNT_READ  0x80010FBCu
#define FN_TIMER_STOP  0x800C9270u
#define FN_OS_MEMSET   0x800CD8D0u

void DcsMonDone(gaddr t);
void DcsConvertLong(gaddr src, gaddr t);
void DcsConvertShort(gaddr src, gaddr t);
void DcsNbDone(gaddr t);
gaddr DcsAlloc(void);
uint64_t DcsFree(gaddr t);
uint64_t DcsPushSent(gaddr t);
gaddr DcsPop2(void);
uint64_t DcsPush2(gaddr t);

#endif
