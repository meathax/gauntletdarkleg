/* Game logic (0x80012228 .. 0x800A0898). */
#ifndef GDL_GAME_H
#define GDL_GAME_H
#include <stdint.h>
#include "gdl_guest.h"

/* frame time (docs/render_pipeline.md, section 1) */
#define G_GAME_TIME 0x8021CF58u      /* float: seconds, advanced by GameClockTick */
#define G_GAME_TIME_PREV 0x8019EAB8u /* float: G_GAME_TIME at the previous FrameTimeUpdate */
#define G_DT 0x8021CF5Cu             /* float: seconds per logic frame */
#define G_INV_DT 0x8021CF50u         /* float: 1 / G_DT */

void FrameTimeUpdate(void); /* 0x8006720C */

#endif
