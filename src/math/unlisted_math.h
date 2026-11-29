/* Math library routines that the Ghidra function list does not contain (module math, 0x800C5EB0 .. 0x800C86F0).
 * Found by the sweep of docs/symbols/unlisted_code.md; none of them has a caller in the executable (dead code), so they
 * are verified on generated cases only.  Same conventions as gdl_math.h: matrices are row-major floats, vectors
 * are rows, pointers are host pointers into guest memory, inputs and outputs may alias (the order of loads and stores
 * is the original's). */
#ifndef GDL_UNLISTED_MATH_H
#define GDL_UNLISTED_MATH_H
#include <stdint.h>
#include "gdl_guest.h"

int32_t Mat3IsIdentity(const float *m);                                  /* 0x800C6248 */
void Mat3Scale(const float *src, float *dst, float s);                   /* 0x800C63E4 */
void Mat3x4ScaleColumns(const float *src, float *dst, const float *scale); /* 0x800C648C */
void Mat3Mul(const float *a, const float *b, float *out);               /* 0x800C6CE0 */
float Vec3DotMatRow0(const float *v, const float *m);                    /* 0x800C6E20 */
float Vec3DotMatRow1(const float *v, const float *m);                    /* 0x800C6E48 */
float Vec3DotMatRow2(const float *v, const float *m);                    /* 0x800C6E70 */
float Vec3DotMatCol0(const float *v, const float *m);                    /* 0x800C6EFC */
float Vec3DotMatCol1(const float *v, const float *m);                    /* 0x800C6F24 */
float Vec3DotMatCol2(const float *v, const float *m);                    /* 0x800C6F4C */
float InvLength3(float x, float y, float z);                             /* 0x800C8594 */

#endif
