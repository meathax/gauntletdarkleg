/* Module "camera": the camera of the scripted fly-through (game state 0x8008), steered by the type 1 transmitters
 * (camera points placed in the level).  See camera.h. */
#include <stdint.h>
#include "gdl_guest.h"
#include "gdl_fp.h"
#include "camera.h"
#include "math/gdl_math.h"
#include "libm/gdl_libm.h"
#include "game/collision.h"   /* PointSegmentDistApprox */

#define I32(a) GVAR(int32_t, a)
#define I16(a) GVAR(int16_t, a)
#define U32(a) GVAR(uint32_t, a)
#define F32(a) GVAR(float, a)
#define FV(a) GPTR(float, a)

static float from_bits(uint32_t u) { return gdl_bits_float(u); }
static gaddr cam_rec(int32_t cam) { return G_GAME_CAMERAS + (uint32_t)cam * CAM_STRIDE; }
#define PI_F from_bits(0x40490FDBu)       /* pi */
#define TWO_PI_F from_bits(0x40C90FDBu)   /* 2 pi */
#define NEG_PI_F from_bits(0xC0490FDBu)   /* -pi */

/* abs.s: clears the sign bit (also of a zero) */
static float abs_s(float x) { return gdl_bits_float(gdl_fbits(x) & 0x7FFFFFFFu); }

/* sqrt.s, falling back to the library sqrtf when the instruction gives a NaN */
static float sqrt_or_lib(float x)
{
    float d = __builtin_sqrtf(x);
    if (d != d)
        d = gdl_sqrtf(x);
    return d;
}
/* |a - b| with the original's grouping: sqrt((dy * dy + dx * dx) + dz * dz) */
static float dist3(const float *a, const float *b)
{
    float dx = a[0] - b[0];
    float dy = a[1] - b[1];
    float dz = a[2] - b[2];
    return sqrt_or_lib(dy * dy + dx * dx + dz * dz);
}
static gaddr transmitter(int32_t i) { return G_TRANSMITTER_1 + (uint32_t)i * TRANSMITTER_STRIDE; }

/* 0x8005A1EC
 * Picks the two type 1 transmitters (word +2 non-zero) nearest to the eye of camera `cam` as G_TRANSMITTER_C1 /
 * G_TRANSMITTER_C2 (distance to the eye).  With fewer than two (or both at distance 0 together) only the idle
 * counter G_CAM_IDLE_FIELDS advances (unless game flag 4).  Otherwise: the blend of the two,
 * G_CAM_TX_BLEND (from the share of the nearest one in the sum of both distances: 1.0 from 0.3 up, 1 - 8 * (share
 * - 0.3) from 0.2 to 0.3, the share itself below 0.2); then, by where the projection of the eye on the
 * segment between them lies (nearer to the first or the second), the transmitter the camera follows (G_TRANSMITTER_CT)
 * with its yaw (+0x14 -> G_CAM_DEBUG_YAW) and pitch (+0x10 -> G_CAM_PITCH_GOAL), the pitch direction and the turn
 * direction; when the followed transmitter changed, the yaw and pitch rates (limited, and changing by at most a
 * small step per call) for reaching its yaw and pitch.  Last the transmitter that was C1 before and is C2 now is
 * switched off (word +2 cleared). */
void CameraTransmitterTrack(int32_t cam)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    gaddr c = cam_rec(cam);
    int32_t old_ct = I32(G_TRANSMITTER_CT);
    int32_t old_c1 = I32(G_TRANSMITTER_C1);
    float best = from_bits(0x47C35000u), second = best; /* 100000.0: distances of the nearest two */
    float best_yaw = 0.0f, second_yaw = 0.0f, best_pitch = 0.0f, second_pitch = 0.0f;
    int32_t found = 0, i;

    for (i = 0; i < I32(G_TRANSMITTER_COUNT); i++) {
        gaddr t = transmitter(i);

        if (I16(t) == 1 && I16(t + 2) != 0) {
            float dx = F32(c + 0x4C) - F32(t + 4);
            float dy = F32(c + 0x50) - F32(t + 8);
            float dz = F32(c + 0x54) - F32(t + 0xC);
            float d = sqrt_or_lib(dy * dy + dx * dx + dz * dz);

            if (d < best) {
                second = best;
                second_yaw = best_yaw;
                second_pitch = best_pitch;
                best = d;
                best_yaw = F32(t + 0x14);
                best_pitch = F32(t + 0x10);
                I32(G_TRANSMITTER_C2) = I32(G_TRANSMITTER_C1);
                I32(G_TRANSMITTER_C1) = i;
                found++;
            } else if (d < second) {
                second = d;
                second_yaw = F32(t + 0x14);
                second_pitch = F32(t + 0x10);
                I32(G_TRANSMITTER_C2) = i;
                found++;
            }
        }
    }
    if (found == 1) {
        second = best;
        second_yaw = best_yaw;
        second_pitch = best_pitch;
        I32(G_TRANSMITTER_C2) = I32(G_TRANSMITTER_C1);
    }
    if (found != 0) {
        gaddr t1 = transmitter(I32(G_TRANSMITTER_C1));
        gaddr t2 = transmitter(I32(G_TRANSMITTER_C2));
        float sum = best + second;
        float span, along, share, dyaw;
        gaddr closest;

        if (found == 1 || sum == 0.0f) {
            if ((U32(G_GAME_FLAGS) & 4) == 0)
                I32(G_CAM_IDLE_FIELDS) = I32(G_CAM_IDLE_FIELDS) + I32(G_FIELDS_THIS_FRAME);
            return;
        }
        closest = gdl_guest_alloca(16);
        PointSegmentDistApprox(FV(c + 0x4C), FV(t1 + 4), FV(t2 + 4), closest);
        span = dist3(FV(t1 + 4), FV(t2 + 4));
        along = dist3(FV(t1 + 4), FV(closest));
        share = best / (best + second);
        along = along / span;
        F32(G_CAM_TX_BLEND) = share;
        if (from_bits(0x3E99999Au) <= share) {
            F32(G_CAM_TX_BLEND) = from_bits(0x3F800000u);
        } else if (from_bits(0x3E4CCCCDu) <= share) {
            share = share - from_bits(0x3E99999Au);
            F32(G_CAM_TX_BLEND) = -(share * from_bits(0x41000000u) - from_bits(0x3F800000u));
        }
        if (along <= from_bits(0x3F000000u)) {
            F32(G_CAM_DEBUG_YAW) = best_yaw;
            F32(G_CAM_PITCH_GOAL) = best_pitch;
            I32(G_TRANSMITTER_CT) = I32(G_TRANSMITTER_C1);
            I32(G_CAM_PITCH_DIR) = F32(G_CAM_PITCH_CUR) < best_pitch ? 1 : -1;
        } else if (from_bits(0x3F000000u) < along) {
            F32(G_CAM_DEBUG_YAW) = second_yaw;
            F32(G_CAM_PITCH_GOAL) = second_pitch;
            I32(G_TRANSMITTER_CT) = I32(G_TRANSMITTER_C2);
            I32(G_CAM_PITCH_DIR) = F32(G_CAM_PITCH_CUR) < second_pitch ? 1 : -1;
        }
        dyaw = F32(G_CAM_DEBUG_YAW) - F32(c + 0x80);
        if (dyaw < NEG_PI_F)
            I32(G_CAM_TURN_DIR) = 1;
        else if (dyaw < 0.0f)
            I32(G_CAM_TURN_DIR) = -1;
        else if (dyaw < PI_F)
            I32(G_CAM_TURN_DIR) = 1;
        else
            I32(G_CAM_TURN_DIR) = -1;
        if (old_ct != I32(G_TRANSMITTER_CT)) {
            gaddr t = transmitter(I32(G_TRANSMITTER_CT));
            float dist = dist3(FV(c + 0x4C), FV(t + 4)) * from_bits(0x40A00000u);

            if (dist == 0.0f) {
                F32(G_CAM_YAW_RATE) = 0.0f;
                F32(G_CAM_YAW_RATE_PREV) = 0.0f;
                F32(G_CAM_PITCH_RATE) = 0.0f;
                F32(G_CAM_PITCH_RATE_PREV) = 0.0f;
            } else {
                float turn = F32(G_CAM_DEBUG_YAW) - F32(c + 0x80);
                float r, prev, step;

                if (!(from_bits(0x3F800000u) <= dist))
                    dist = from_bits(0x3F800000u);
                if (!(PI_F < turn))
                    r = turn / dist;
                else
                    r = (TWO_PI_F - turn) / dist;
                r = abs_s(r);
                F32(G_CAM_YAW_RATE) = r;
                if (from_bits(0x3C2B92A7u) <= r)
                    F32(G_CAM_YAW_RATE) = from_bits(0x3C2B92A7u);
                r = F32(G_CAM_YAW_RATE);
                prev = F32(G_CAM_YAW_RATE_PREV);
                step = r - prev;
                step = abs_s(step);
                if (from_bits(0x3A64C389u) <= step) {
                    if (prev < r)
                        F32(G_CAM_YAW_RATE) = prev + from_bits(0x3A64C389u);
                    else
                        F32(G_CAM_YAW_RATE) = prev - from_bits(0x3A64C389u);
                }
                r = (F32(G_CAM_PITCH_GOAL) - F32(G_CAM_PITCH_CUR)) / dist;
                r = abs_s(r);
                F32(G_CAM_PITCH_RATE) = r;
                if (from_bits(0x3BCDE32Fu) <= r)
                    F32(G_CAM_PITCH_RATE) = from_bits(0x3BCDE32Fu);
                r = F32(G_CAM_PITCH_RATE);
                prev = F32(G_CAM_PITCH_RATE_PREV);
                step = r - prev;
                step = abs_s(step);
                if (from_bits(0x3A09421Fu) <= step) {
                    if (prev < r)
                        F32(G_CAM_PITCH_RATE) = prev + from_bits(0x3A09421Fu);
                    else
                        F32(G_CAM_PITCH_RATE) = prev - from_bits(0x3A09421Fu);
                }
                F32(G_CAM_YAW_RATE_PREV) = F32(G_CAM_YAW_RATE);
                F32(G_CAM_PITCH_RATE_PREV) = F32(G_CAM_PITCH_RATE);
            }
        }
    }
    if (old_c1 >= 0 && old_c1 == I32(G_TRANSMITTER_C2))
        I16(transmitter(old_c1) + 2) = 0;
}

/* 0x8005A8B4
 * Turns the yaw of camera `cam` toward G_CAM_DEBUG_YAW, in the direction G_CAM_TURN_DIR (+1 / -1, 0 = arrived)
 * and by the yaw rate times the fields of the frame, after CameraTransmitterTrack has chosen the goal.  The yaw
 * stays within +-pi; reaching or passing the goal (also across the wrap) sets it exactly to the goal and clears the
 * direction.  The last three yaws are kept in G_CAM_YAW_HIST; a sign change of the yaw that the history shows to
 * have been a wrap also ends the turn at the goal. */
void CameraYawTurn(int32_t cam)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr c = cam_rec(cam);
    float old = F32(c + 0x80);
    float target, yaw, step, y, w;
    int32_t dir;

    F32(G_CAM_YAW_HIST + 8) = F32(G_CAM_YAW_HIST + 4);
    F32(G_CAM_YAW_HIST + 4) = F32(G_CAM_YAW_HIST);
    F32(G_CAM_YAW_HIST) = old;
    CameraTransmitterTrack(cam);
    target = F32(G_CAM_DEBUG_YAW);
    yaw = F32(c + 0x80);
    step = F32(G_CAM_YAW_RATE) * (float)I32(G_FIELDS_THIS_FRAME);
    dir = I32(G_CAM_TURN_DIR);
    if (dir > 0) {
        if (yaw == target)
            goto reset;
        y = yaw + step;
        F32(c + 0x80) = y;
        if (PI_F < y) {
            w = y - TWO_PI_F;
        } else {
            w = y;
            if (y <= NEG_PI_F)
                w = y + TWO_PI_F;
        }
        F32(c + 0x80) = w;
        if (w < old) {
            target = F32(G_CAM_DEBUG_YAW);
            if (old < target)
                goto snap;
            if (!(target <= w))
                goto done;
            goto snap;
        }
        target = F32(G_CAM_DEBUG_YAW);
        if (!(w - target < PI_F))
            goto done;
        if (target <= w)
            goto snap;
        goto done;
    }
    if (dir >= 0)
        goto reset;
    yaw = F32(c + 0x80);
    target = F32(G_CAM_DEBUG_YAW);
    if (yaw == target)
        goto reset;
    y = yaw - step;
    F32(c + 0x80) = y;
    if (PI_F < y) {
        w = y - TWO_PI_F;
    } else {
        w = y;
        if (y <= NEG_PI_F)
            w = y + TWO_PI_F;
    }
    F32(c + 0x80) = w;
    if (old < w) {
        target = F32(G_CAM_DEBUG_YAW);
        if (target < old)
            goto snap;
        if (!(w <= target))
            goto done;
        goto snap;
    }
    target = F32(G_CAM_DEBUG_YAW);
    if (!(target - w < PI_F))
        goto done;
    if (w <= target)
        goto snap;
    goto done;

reset:
    target = F32(G_CAM_DEBUG_YAW);
    I32(G_CAM_TURN_DIR) = 0;
    F32(c + 0x80) = target;
    goto done;
snap:
    F32(c + 0x80) = target;
    I32(G_CAM_TURN_DIR) = 0;
done:
    y = F32(c + 0x80);
    if (0.0f < y) {
        if (0.0f < F32(G_CAM_YAW_HIST + 4) && F32(G_CAM_YAW_HIST) < 0.0f)
            goto snap_again;
        y = F32(c + 0x80);
    }
    if (!(y < 0.0f))
        return;
    if (!(F32(G_CAM_YAW_HIST + 4) < 0.0f))
        return;
    if (!(0.0f < F32(G_CAM_YAW_HIST)))
        return;
snap_again:
    target = F32(G_CAM_DEBUG_YAW);
    I32(G_CAM_TURN_DIR) = 0;
    F32(c + 0x80) = target;
}
