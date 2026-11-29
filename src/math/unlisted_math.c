/* Math library routines missing from docs/symbols/ghidra_functions.tsv (see unlisted_math.h).  Float rules:
 * gdl_fp.h (multiply-add is product first, then add; operand grouping as in the original). */
#include "gdl_fp.h"
#include "unlisted_math.h"
#include "gdl_math.h"

/* The FP routines below follow the precise FP contract (fp_precise_single.h): each FP instruction is reported at its
 * raw PC with its own causes, in the raw order, and the register lanes the original holds are kept so that an enabled
 * trap can be compared exactly.  The arithmetic is unchanged; the lane bookkeeping only names where the original keeps
 * each value. */
#include "fp_precise_single.h"

/* 0x800C6248  1 when the 3x3 matrix is exactly the identity (diagonal compares equal to 1.0, the others to 0.0;
 * -0.0 counts as 0.0), otherwise 0.  Returns at the first element that differs.  Registers: a2 row, v1 column,
 * a0 row base, a1 element, t0 and a3 the diagonal element, f1 = 0.0, f2 = 1.0, f0 the element. */
int32_t Mat3IsIdentity(const float *m)
{
    FpBank b;
    fpb_begin(&b, 0x5u, 0x1FCu);
    const uint32_t m0 = (uint32_t)b.g[4];
    fpb_f(&b, 2, 1.0f);
    fpb_f(&b, 1, 0.0f);
    for (int i = 0; i < 3; i++) {
        fpb_gw(&b, 6, (uint32_t)i);
        fpb_gw(&b, 4, m0 + 12u * (uint32_t)i);
        fpb_gw(&b, 8, m0 + 16u * (uint32_t)i);
        fpb_gw(&b, 7, m0 + 16u * (uint32_t)i);
        for (int j = 0; j < 3; j++) {
            fpb_gw(&b, 3, (uint32_t)j);
            fpb_gw(&b, 5, m0 + 12u * (uint32_t)i + 4u * (uint32_t)j);
            if (i | j) fpb_gw(&b, 2, 1u); /* the loop test (slti) of the previous step */
            const float e = m[i * 3 + j];
            fpb_f(&b, 0, e);
            const int same = i == j ? fpb_c_eq(&b, e, 1.0f, 0x800C6274u) : fpb_c_eq(&b, e, 0.0f, 0x800C6290u);
            if (!same) return 0;
        }
    }
    return 1;
}

/* 0x800C63E4  dst = src * s for the nine elements of a 3x3 matrix (each element is stored before the next is read).
 * Registers: t0 row, a3 column, a0/a1 row bases, v1/a2 element pointers, f1 = s, f0 the element. */
void Mat3Scale(const float *src, float *dst, float s)
{
    FpBank b;
    fpb_begin(&b, 0x1u, 0x1FCu);
    const uint32_t src0 = (uint32_t)b.g[4], dst0 = (uint32_t)b.g[5];
    fpb_f(&b, 1, s);
    for (int row = 0; row < 3; row++) {
        fpb_gw(&b, 8, (uint32_t)row);
        fpb_gw(&b, 4, src0 + 12u * (uint32_t)row);
        fpb_gw(&b, 5, dst0 + 12u * (uint32_t)row);
        for (int col = 0; col < 3; col++) {
            fpb_gw(&b, 7, (uint32_t)col);
            fpb_gw(&b, 3, src0 + 12u * (uint32_t)row + 4u * (uint32_t)col);
            fpb_gw(&b, 6, dst0 + 12u * (uint32_t)row + 4u * (uint32_t)col);
            if (row | col) fpb_gw(&b, 2, 1u);
            const float e = src[row * 3 + col];
            fpb_f(&b, 0, e);
            dst[row * 3 + col] = fpb_mul(&b, 0, e, s, 0x800C63FCu);
        }
    }
}

/* 0x800C648C  Like Mat3ScaleColumns (0x800C6434) but for the four rows of a 3x4 matrix: every row of src is multiplied
 * element by element with the vector scale; each product is stored before the next element is read.  Registers: t2 row,
 * t1 column, a0/a1 row bases, v1/t0 element pointers, a3 the scale pointer (already advanced at the multiply). */
void Mat3x4ScaleColumns(const float *src, float *dst, const float *scale)
{
    FpBank b;
    fpb_begin(&b, 0x1u, 0x7BCu);
    const uint32_t src0 = (uint32_t)b.g[4], dst0 = (uint32_t)b.g[5], scale0 = (uint32_t)gdl_guest_gpr_read64(6u);
    for (int row = 0; row < 4; row++) {
        fpb_gw(&b, 10, (uint32_t)row);
        fpb_gw(&b, 4, src0 + 12u * (uint32_t)row);
        fpb_gw(&b, 5, dst0 + 12u * (uint32_t)row);
        for (int col = 0; col < 3; col++) {
            fpb_gw(&b, 9, (uint32_t)col);
            fpb_gw(&b, 3, src0 + 12u * (uint32_t)row + 4u * (uint32_t)col);
            fpb_gw(&b, 8, dst0 + 12u * (uint32_t)row + 4u * (uint32_t)col);
            fpb_gw(&b, 7, scale0 + 4u * (uint32_t)col + 4u);
            if (row | col) fpb_gw(&b, 2, 1u);
            const float e = src[row * 3 + col], k = scale[col];
            fpb_f(&b, 0, e);
            fpb_f(&b, 1, k);
            dst[row * 3 + col] = fpb_mul(&b, 0, e, k, 0x800C64ACu);
        }
    }
}

/* 0x800C6CE0  out = a * b for 3x3 matrices (row vectors: out row i = a row i times b).  b is read completely first, then
 * each row of a is read and its three results are stored before the next row is read.  Each element is
 * (a[i][1] * b[1][j] + a[i][0] * b[0][j]) + a[i][2] * b[2][j]; the three products a[i][1] * b[1][j] come first, then
 * the multiply-adds, in this order.  fN names the register the original keeps the value in. */
void Mat3Mul(const float *a, const float *b, float *out)
{
    FpBank r;
    fpb_begin(&r, 0x1555u, 0u);
    float f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13;
    fpb_f(&r, 10, f10 = b[3]); fpb_f(&r, 4, f4 = a[1]); fpb_f(&r, 8, f8 = b[0]); fpb_f(&r, 3, f3 = a[0]);
    fpb_f(&r, 9, f9 = b[1]); fpb_f(&r, 13, f13 = b[2]);
    f2 = fpb_mul(&r, 2, f4, f10, 0x800C6CF8u);
    fpb_f(&r, 7, f7 = b[4]); fpb_f(&r, 11, f11 = b[5]); fpb_f(&r, 5, f5 = b[6]);
    f0 = fpb_mul(&r, 0, f4, f7, 0x800C6D08u);
    fpb_f(&r, 6, f6 = b[7]); fpb_f(&r, 1, f1 = a[2]); fpb_f(&r, 12, f12 = b[8]);
    f4 = fpb_mul(&r, 4, f4, f11, 0x800C6D18u);
    f2 = fpb_madd(&r, 2, f3, f8, f2, 0x800C6D1Cu);
    f2 = fpb_madd(&r, 2, f1, f5, f2, 0x800C6D20u);
    f0 = fpb_madd(&r, 0, f3, f9, f0, 0x800C6D24u);
    f0 = fpb_madd(&r, 0, f1, f6, f0, 0x800C6D28u);
    f3 = fpb_madd(&r, 3, f3, f13, f4, 0x800C6D2Cu);
    f1 = fpb_madd(&r, 1, f1, f12, f3, 0x800C6D30u);
    out[0] = f2; out[1] = f0; out[2] = f1;
    /* row 1 */
    fpb_f(&r, 4, f4 = a[4]);
    f0 = fpb_mul(&r, 0, f4, f10, 0x800C6D44u);
    f1 = fpb_mul(&r, 1, f4, f7, 0x800C6D48u);
    fpb_f(&r, 2, f2 = a[3]); fpb_f(&r, 3, f3 = a[5]);
    f4 = fpb_mul(&r, 4, f4, f11, 0x800C6D54u);
    f0 = fpb_madd(&r, 0, f2, f8, f0, 0x800C6D58u);
    f0 = fpb_madd(&r, 0, f3, f5, f0, 0x800C6D5Cu);
    f1 = fpb_madd(&r, 1, f2, f9, f1, 0x800C6D60u);
    f1 = fpb_madd(&r, 1, f3, f6, f1, 0x800C6D64u);
    f2 = fpb_madd(&r, 2, f2, f13, f4, 0x800C6D68u);
    f3 = fpb_madd(&r, 3, f3, f12, f2, 0x800C6D6Cu);
    out[3] = f0; out[4] = f1; out[5] = f3;
    /* row 2 */
    fpb_f(&r, 2, f2 = a[7]);
    f10 = fpb_mul(&r, 10, f2, f10, 0x800C6D80u);
    f7 = fpb_mul(&r, 7, f2, f7, 0x800C6D84u);
    fpb_f(&r, 0, f0 = a[6]); fpb_f(&r, 1, f1 = a[8]);
    f2 = fpb_mul(&r, 2, f2, f11, 0x800C6D90u);
    f8 = fpb_madd(&r, 8, f0, f8, f10, 0x800C6D94u);
    f5 = fpb_madd(&r, 5, f1, f5, f8, 0x800C6D98u);
    f9 = fpb_madd(&r, 9, f0, f9, f7, 0x800C6D9Cu);
    f6 = fpb_madd(&r, 6, f1, f6, f9, 0x800C6DA0u);
    f0 = fpb_madd(&r, 0, f0, f13, f2, 0x800C6DA4u);
    f1 = fpb_madd(&r, 1, f1, f12, f0, 0x800C6DA8u);
    out[6] = f5; out[7] = f6; out[8] = f1;
}

/* 0x800C6E20 / 6E48 / 6E70  Dot product of the vector v with row 0, 1 or 2 of the 3x3 matrix m, and
 * 0x800C6EFC / 6F24 / 6F4C  with column 0, 1 or 2: (v[1] * m[y] + v[0] * m[x]) + v[2] * m[z], where x, y, z are the
 * matrix elements of the row or column.  The six routines are the same ten instructions (multiply at +0x0C,
 * multiply-adds at +0x1C and +0x24). */
static float vec3_dot_elements(const float *v, const float *m, int x, int y, int z, uint32_t fn)
{
    FpBank b;
    fpb_begin(&b, 0x15u, 0u);
    float f0, f1, f2, f3, f4;
    fpb_f(&b, 1, f1 = v[1]); fpb_f(&b, 0, f0 = m[y]); fpb_f(&b, 3, f3 = m[x]);
    f1 = fpb_mul(&b, 1, f1, f0, fn + 0x0Cu);
    fpb_f(&b, 4, f4 = v[2]); fpb_f(&b, 0, f0 = v[0]); fpb_f(&b, 2, f2 = m[z]);
    f0 = fpb_madd(&b, 0, f0, f3, f1, fn + 0x1Cu);
    return fpb_madd(&b, 0, f4, f2, f0, fn + 0x24u);
}
float Vec3DotMatRow0(const float *v, const float *m) { return vec3_dot_elements(v, m, 0, 1, 2, 0x800C6E20u); }
float Vec3DotMatRow1(const float *v, const float *m) { return vec3_dot_elements(v, m, 3, 4, 5, 0x800C6E48u); }
float Vec3DotMatRow2(const float *v, const float *m) { return vec3_dot_elements(v, m, 6, 7, 8, 0x800C6E70u); }
float Vec3DotMatCol0(const float *v, const float *m) { return vec3_dot_elements(v, m, 0, 3, 6, 0x800C6EFCu); }
float Vec3DotMatCol1(const float *v, const float *m) { return vec3_dot_elements(v, m, 1, 4, 7, 0x800C6F24u); }
float Vec3DotMatCol2(const float *v, const float *m) { return vec3_dot_elements(v, m, 2, 5, 8, 0x800C6F4Cu); }

/* 0x800C8594  1 / length of the vector (x, y, z) by the table-lookup inverse square root: InvSqrtLookup(x*x + y*y + z*z),
 * summed as (x*x + y*y) + z*z. */
float InvLength3(float x, float y, float z) { return InvSqrtLookup(x * x + y * y + z * z); }
