/* Game routines missing from docs/symbols/ghidra_functions.tsv (see unlisted_game.h).  Float rules: gdl_fp.h. */
#include "gdl_fp.h"
#include "unlisted_game.h"
#include "collision.h"

static float from_bits(uint32_t u) { float f; __builtin_memcpy(&f, &u, 4); return f; }

#define G_GS_STREAM_BUSY_ 0x801540C8u /* int32: a stream or bank is playing (game_sound.h G_GS_STREAM_BUSY) */
#define G_GS_STREAM_FLAG_ 0x801540CCu /* int32: set by the loop callback (G_GS_STREAM_FLAG) */
#define G_GS_STREAM_PART_ 0x8018E534u /* int32: index of the stream part being played (G_GS_STREAM_PART) */
#define FN_SQRTF 0x801170E4u          /* library sqrtf: called only when the sqrt instruction returned a NaN */

/* 0x80020060  -1 (true) when each of the three components of a and b differs by at most 0.1, otherwise 0 (the first
 * component that differs by more ends the loop). */
int32_t Vec3WithinTenth(const float *a, const float *b)
{
    float tol = from_bits(0x3DCCCCCDu); /* 0.1 */
    for (int i = 0; i < 3; i++) {
        float d = a[i] - b[i];
        if (tol < __builtin_fabsf(d)) return 0;
    }
    return -1;
}

/* 0x80021F68  Advance pos by rate * 0.001 times the span of range[8]..range[9], at most up to range[9]. */
float LimitedAdvance(float pos, float rate, const float *range)
{
    float limit = range[9];
    float span = range[9] - range[8];
    float scaled = rate * from_bits(0x3A83126Fu); /* 0.001 */
    float v = scaled * span + pos;
    return v <= limit ? v : limit;
}

/* 0x800453C4  Stream-done callback (stored by AudioStreamStart): the board is no longer busy, the loop flag is cleared and
 * the part counter advances. */
void AudioStreamDoneCount(void)
{
    GVAR(int32_t, G_GS_STREAM_BUSY_) = 0;
    int32_t part = GVAR(int32_t, G_GS_STREAM_PART_);
    GVAR(int32_t, G_GS_STREAM_FLAG_) = 0;
    GVAR(int32_t, G_GS_STREAM_PART_) = part + 1;
}

/* 0x800453E8  Stream-done callback for a looping stream: the board is no longer busy and the loop flag is set. */
void AudioStreamDoneLoop(void)
{
    GVAR(int32_t, G_GS_STREAM_BUSY_) = 0;
    GVAR(int32_t, G_GS_STREAM_FLAG_) = 1;
}

/* 0x8004AE98  Empty. */
void AudioNopAE98(void) {}

/* 0x8004B294  Empty. */
void AudioNopB294(void) {}

/* 0x80078788
 * Closest points of the segments (x1, z1)-(x2, z2) and (cx, cz)-(dx, dz) in the XZ plane: the point of the first segment
 * that is closest to the second goes to *out_x, *out_z and the result is the SQUARED distance between the two points
 * (the clamped parameters t, u of both segments).  Parallel segments: the closest point of the first segment to
 * (cx, cz) and its distance to that point; a first segment of zero length is measured with PointSegmentDistSqXZ
 * (which returns the plain distance when the second one has zero length too).  A variant of SegmentSegmentDistSq
 * (0x80078334) with no caller. */
float SegmentSegmentDistSqXZ(float x1, float z1, float x2, float z2, float *out_x, float *out_z,
                             float cx, float cz, float dx, float dz)
{
    float ex = x2 - x1;
    float ez = z2 - z1;
    float fx = cx - x1;
    float gx = dx - cx;
    float gz = dz - cz;
    float fz = cz - z1;
    float num = ez * gx;
    float den = ex * gz - num;
    float dxx, dzz, r;

    if (den == 0.0f) {
        float sum = ez * ez;
        float len;

        sum = ex * ex + sum;
        len = __builtin_sqrtf(sum);
        if (len != len)
            len = gdl_call_f1(FN_SQRTF, sum);
        if (len == 0.0f) {
            float lx, lz;
            float dist = PointSegmentDistSqXZ(x1, z1, cx, cz, gx, gz, &lx, &lz);

            *out_x = x1;
            *out_z = z1;
            return dist;
        } else {
            float inv = 1.0f / len;
            float ux = ex * inv;
            float uz = ez * inv;
            float proj = fz * uz;

            proj = fx * ux + proj;
            if (len <= proj) {
                *out_x = x2;
                *out_z = z2;
            } else if (!(0.0f <= proj)) {
                *out_x = x1;
                *out_z = z1;
            } else {
                *out_x = proj * ux + x1;
                *out_z = proj * uz + z1;
            }
            dxx = *out_x - cx;
            dzz = *out_z - cz;
        }
    } else {
        float inv = 1.0f / den;
        float t = fz * gx;
        float u = fz * ex;
        float px, pz, qz, qx;

        t = fx * gz - t;
        t = t * inv;
        u = fx * ez - u;
        u = u * inv;
        if (!(0.0f <= t)) t = 0.0f;
        if (!(t <= 1.0f)) t = 1.0f;
        if (!(0.0f <= u)) u = 0.0f;
        if (!(u <= 1.0f)) u = 1.0f;
        px = t * ex + x1;
        pz = t * ez + z1;
        *out_x = px;
        qz = u * gz + cz;
        dzz = pz - qz;
        *out_z = pz;
        dxx = *out_x;
        qx = u * gx + cx;
        dxx = dxx - qx;
    }
    r = dzz * dzz;
    return dxx * dxx + r;
}
