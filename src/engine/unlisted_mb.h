/* MB renderer routines (modules mb_core, mb_assets, mb_draw, mb_psys) that docs/symbols/ghidra_functions.tsv does not
 * list.  Found by the sweep of docs/symbols/unlisted_code.md.  None has a caller in the executable (dead code), except
 * MBCompareField30 (a sort callback, address stored by 0x800A13C0) and ExpFloorZero (called by MBFogTableBuildExp).
 * Pointers are host pointers into guest memory. */
#ifndef GDL_UNLISTED_MB_H
#define GDL_UNLISTED_MB_H
#include <stdint.h>
#include "gdl_guest.h"

/* ---- mb_core ---- */
void MBViewSetDepthBiasBits(uint32_t bits);                 /* 0x800A108C  current view +0xC8 (depth_bias) = the raw word */
void MBViewSetWScale(float v);                              /* 0x800A109C  current view +0x10 (wscale) = v */
int32_t MBCompareField30(const uint8_t *a, const uint8_t *b); /* 0x800A1164  sort callback: sign of b+0x30 minus a+0x30 */
void MBNodeSetFlagBits24(uint8_t *node, uint32_t bits);     /* 0x800A2620  node flags (+4) bits 24..27 replaced by `bits` */
uint32_t MBTmemCursor0(void);                               /* 0x800A317C  G_MB_TMEM word 0 */
uint32_t MBTmemCounter(void);                               /* 0x800A31A8  G_MB_TMEM word 8 */
void MBTmemRaiseCursors(uint32_t v);                        /* 0x800A31B4  words 0..3 of G_MB_TMEM raised to at least v */
int32_t MBTmemAllocRange(int32_t start, uint32_t size);     /* 0x800A3204  place `size` bytes of texture memory */
int32_t MBTextureEntrySetWord6(uint32_t id, int32_t sub, int32_t sel, uint16_t value); /* 0x800A57B4 */
uint32_t MBTextureEntryGetWord6(uint32_t id, int32_t sub, int32_t index);              /* 0x800A587C */
/* ---- mb_assets ---- */
int32_t MBTextureIdCompare(const uint8_t *a, const uint8_t *b); /* 0x800A6C1C  bsearch comparison of texture-name indices (+0x1E) */
void MBSetFlagA754(void);                                   /* 0x800A7B4C  word 0x8024A754 = 1 */
void MBBGObjectStreamCallback(uint8_t *s);                  /* 0x800A8550  objects.rom stream callback: destination += size */
float MBXformCopyScreen(uint8_t *dst, const uint8_t *src);   /* 0x800A9260  copy sx, sy, w of a transformed vertex */
void MBNopA8AB4(void);                                      /* 0x800A8AB4  empty */
uint32_t MBTextureLevelInfo(uint32_t id, uint32_t *out_a, uint32_t *out_b); /* 0x800A8ABC */
float ExpFloorZero(float x);                                /* 0x800A8B14  0 below -50, else expf(x) */
float Pow2Quarter(int32_t n);                               /* 0x800A8B4C  powf(2, n / 4) */
void MBFogTableBuildExp(uint8_t *table, float density);     /* 0x800A8B80  the 64-entry exponential fog table */
void MBNopA9224(void);                                      /* 0x800A9224  empty */
/* ---- mb_draw ---- */
void MBNopB3FFC(void);                                      /* 0x800B3FFC  empty */
void MBMeshStorePosScreen(const uint8_t *v);                /* 0x800B9430  position cache entry <- v +0x1C, +0x20, +0x28 */
void MBMeshStoreShadeA(const uint8_t *v);                   /* 0x800B9474  shade cache entry <- v +0x00 */
void MBMeshStoreUv(const uint8_t *v);                       /* 0x800B9490  uv cache entry <- v +0x34, +0x38 */
void MBMeshStoreShadeB(const uint8_t *v);                   /* 0x800B94C0  shade cache entry <- v +0x44, +0x48 */
/* ---- mb_psys ---- */
void MBEmitTriangleWords(gaddr v0, gaddr v1, gaddr v2);     /* 0x800C1508  copy of MBEmitTriangle with word stores only */
void mb_psys_800be4a4_hang(void);                                 /* 0x800BE4A4  spins for ever when word 0x80158CDC is 0 */
uint32_t mb_psys_800be4d8_hang(const volatile uint32_t *p);         /* 0x800BE4D8  spins until *p is non-zero */

#endif
