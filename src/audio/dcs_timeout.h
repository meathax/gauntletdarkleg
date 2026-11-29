#ifndef GDL_DCS_TIMEOUT_H
#define GDL_DCS_TIMEOUT_H
#include "audio/dcs_core9.h"
#define DCS_STATE 0x8020E24Cu
#define DCS_Q_PEND_H 0x8020E4D0u
#define DCS_Q_PEND_T 0x8020E4D4u
#define DCS_Q_PARK_H 0x8020FCE0u
#define DCS_Q_PARK_T 0x8020FCE4u
#define FN_FATAL 0x800116D0u
#define STR_FAILED_TO_Q 0x8013F3CCu
void DcsTimeout(gaddr transaction);
#endif
