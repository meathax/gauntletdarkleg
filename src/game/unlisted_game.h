/* Game routines (modules player, collision, game_sound) that docs/symbols/ghidra_functions.tsv does not list.  Found by the
 * sweep of docs/symbols/unlisted_code.md.  AudioStreamDoneCount / AudioStreamDoneLoop are called through the pointer that
 * AudioStreamStart stores (G_GS_STREAM_CB); the others have no caller in the executable (dead code).
 * Pointers are host pointers into guest memory. */
#ifndef GDL_UNLISTED_GAME_H
#define GDL_UNLISTED_GAME_H
#include <stdint.h>
#include "gdl_guest.h"

/* ---- player ---- */
int32_t Vec3WithinTenth(const float *a, const float *b);                 /* 0x80020060  -1 when every component differs by at most 0.1, else 0 */
float LimitedAdvance(float pos, float rate, const float *range);         /* 0x80021F68  min(pos + rate * 0.001 * (range[9] - range[8]), range[9]) */
/* ---- game_sound ---- */
void AudioStreamDoneCount(void);                                         /* 0x800453C4  stream done: not busy, flag 0, part + 1 */
void AudioStreamDoneLoop(void);                                          /* 0x800453E8  stream done: not busy, flag 1 */
void AudioNopAE98(void);                                                 /* 0x8004AE98  empty */
void AudioNopB294(void);                                                 /* 0x8004B294  empty */
/* ---- collision ---- */
float SegmentSegmentDistSqXZ(float x1, float z1, float x2, float z2, float *out_x, float *out_z,
                             float cx, float cz, float dx, float dz);    /* 0x80078788 */

#endif
