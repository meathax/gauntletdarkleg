/* The engine's vector / matrix helpers (0x800C6184 .. 0x800C8658).
 *
 * Matrices are 12 floats: a 3x3 rotation stored row by row (m[0..8]) followed
 * by a translation (m[9..11]).  Vectors are rows: v' = v * M.
 * Functions take host pointers into guest memory.  Input and output may
 * alias; the order of loads and stores in the source is the original order,
 * so the result is the same as the original even when they overlap. */
#ifndef GDL_MATH_H
#define GDL_MATH_H
#include <stdint.h>
#include "gdl_guest.h"

int32_t RoundToInt(float x);                                               /* 0x800C6184 */
void MatCopy3x4(const float *src, float *dst);                             /* 0x800C61B8 */
void MatCopy3x3(const float *src, float *dst);                             /* 0x800C6200 */
void Mat3TransposeInPlace(float *m);                                       /* 0x800C62BC */
void Mat3Transpose(const float *src, float *dst);                          /* 0x800C62F0 */
void Mat3ScaleColumns(const float *src, float *dst, const float *scale);   /* 0x800C6434 */
void MatConcat3x4(const float *parent, const float *local, float *out);    /* 0x800C698C */
void MatConcat3x4Scaled(const float *parent, const float *local, float *out, const float *scale); /* 0x800C6ABC */
void MatRotateVecInverse(const float *v, float *out, const float *m);      /* 0x800C6DBC */
void MatRotateVec(const float *v, float *out, const float *m);             /* 0x800C6E98 */
void MatTransformPoint(const float *v, float *out, const float *m);        /* 0x800C7090 */
void MatRotateVec2(const float *v, float *out, const float *m);            /* 0x800C710C (second copy of MatRotateVec) */
void MatInverseTransformPoint(const float *v, float *out, const float *m); /* 0x800C7170 */
void VecReflect(const float *v, const float *n, float *out);               /* 0x800C7400 */
void VecReflectXZ(const float *v, const float *n, float *out);             /* 0x800C7454 */
float VecTripleProduct(const float *a, const float *b, const float *c);    /* 0x800C7624 */
float AngleWrap(float a);                                                  /* 0x800C7744 */
float AngleDiff(float a, float b);                                         /* 0x800C77B8 */
float AngleSum(float a, float b);                                          /* 0x800C77D4 */
float ApproxLength2D(float x, float y);                                    /* 0x800C7E90 */
float ApproxSqrt01(float x);                                               /* 0x800C8044 */
float FastSinKernel(float x);                                              /* 0x800C8114 */
float InvSqrtLookup(float x);                                              /* 0x800C8488 */


/* src/math/rotation.c */
void MatRotateYPost(float angle, float *m);                                /* 0x800C6614 */
void MatRotateXPost(float angle, float *m);                                /* 0x800C66A8 */
void MatRotateZPost(float angle, float *m);                                /* 0x800C673C */
void MatRotateY(float angle, float *m);                                    /* 0x800C67D0 */
void MatRotateX(float angle, float *m);                                    /* 0x800C6864 */
void MatRotateZ(float angle, float *m);                                    /* 0x800C68F8 */
void MatRotateYXZ(const float *angles, float *m);                          /* 0x800C6598 */
void MatOrthonormalize(float *m);                                          /* 0x800C64E4 */
void MatOrthonormalizeColumns(float *m);                                   /* 0x800C6564 */
void MatLookAlong(float *m, const float *dir, const float *up);            /* 0x800C748C (up may be null) */
void VecToYawPitch(const float *v, float *yaw, float *pitch);              /* 0x800C767C */
void VecToAnglesYZ(const float *v, float *a, float *b);                    /* 0x800C76E0 */
void MatFromAngles2(float *m, const float *angles);                        /* 0x800C77F0 */
void MatFromAngles3(float *m, const float *angles);                        /* 0x800C78F8 */
void MatFromAngles(float *m, const float *angles);                         /* 0x800C79F4 */
void MatToAngles3(const float *m, float *out);                             /* 0x800C7AF8 */
void MatToAngles(const float *m, float *out);                              /* 0x800C7C6C */
void MatColumnLengths(const float *m, float *out);                         /* 0x800C6C1C */
float VecNormalizeApprox(float *v);                                        /* 0x800C71EC */
float VecNormalize(float *v);                                              /* 0x800C726C */
float VecNormalizeXZApprox(float *v);                                      /* 0x800C7308 */
float VecNormalizeXZ(float *v);                                            /* 0x800C7374 */
void VecRotateY(const float *v, float *out, float angle);                  /* 0x800C6F74 */
void VecTilt(const float *v, float *out, float angle);                     /* 0x800C6FF8 */

/* src/math/matrix.c */
void MatInverseRigid(const float *m, float *out);                          /* 0x800C633C */
void MatProjectPoint(const float *m, const float *point, int16_t *out_xy); /* 0x800C85C0 */

/* src/math/approx.c */
float FastSin(float x);                                                    /* 0x800C8160 */
float FastCos(float x);                                                    /* 0x800C8280 */
void InvSqrtTableInit(void);                                               /* 0x800C82A8 */

/* src/math/random.c */
void RandSeed(int32_t seed);                                               /* 0x800C7DD0 */
float RandFloat(float range);                                              /* 0x800C7DEC */
int32_t RandInt(int32_t n);                                                /* 0x800C7E38 */
#define G_LAST_RANDOM 0x8021D28Cu /* uint32_t: raw value of the last RandFloat / RandInt draw */

/* src/math/resdir.c: resource directory */
typedef struct ResDirHeader { /* head of a resource block */
    gaddr entries;            /* +0 [C] offset of the entry table in the file; its address once bound (bit 31 set) */
    int32_t count;            /* +4 [C] number of entries */
} ResDirHeader;
typedef struct ResDirEntry {
    uint32_t key;             /* +0 [C] */
    gaddr data;               /* +4 [C] offset in the file; address once bound */
    uint32_t value;           /* +8 [C] returned through the third argument of ResDirGet */
} ResDirEntry;
typedef struct ResDir {       /* handle kept by the user of a block */
    gaddr block;              /* +0 [C] */
    int32_t count;            /* +4 [C] copy of the count in the header */
    gaddr entries;            /* +8 [C] address of the entry table */
} ResDir;
void ResDirBind(gaddr handle, gaddr block);                                /* 0x800C5EB0 */
gaddr ResDirFind(gaddr handle, uint32_t key);                              /* 0x800C5FF0 */
gaddr ResDirGet(gaddr handle, uint32_t key, gaddr value_out);              /* 0x800C60D0 */

#define G_MAT_IDENTITY3 0x80158D60u /* const float[9]: 3x3 identity */

/* 1/sqrt table filled by InvSqrtTableInit (0x800C82A8): five bands of 200
 * entries plus a final guard value. */
#define G_INV_SQRT_TABLE 0x80257040u

#endif
