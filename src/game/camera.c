/* Module "camera" (0x80054254 .. 0x80060194): camera records, vector helpers,
 * the eye offsets and the look-at history.  See camera.h. */
#include <stdint.h>
#include "gdl_guest.h"
#include "gdl_fp.h"
#include "camera.h"
#include "math/gdl_math.h"
#include "libm/gdl_libm.h"
#include "engine/mb_tree.h"   /* MBFreeBlit */
#include "gdl_guest_fp_ops.h" /* precise FP (HeadingTo) */

void MissilesNop4(int32_t arg); /* 0x8008B8B8 (missiles.h; declared here: that header is not included with this one) */
void CamWorldToScreen(int32_t camera, float *x, float *y, const float *point); /* 0x800612DC (frame_misc.h) */

#define I32(a) GVAR(int32_t, a)
#define U32(a) GVAR(uint32_t, a)
#define F32(a) GVAR(float, a)
#define FV(a) GPTR(float, a)

static float from_bits(uint32_t u) { return gdl_bits_float(u); }
#define PI_F from_bits(0x40490FDBu)       /* pi */
#define TWO_PI_F from_bits(0x40C90FDBu)   /* 2 pi */
#define NEG_PI_F from_bits(0xC0490FDBu)   /* -pi */
#define HALF_PI_F from_bits(0x3FC90FDBu)  /* pi / 2 */
#define MIN_RUN_F from_bits(0x3A83126Fu)  /* 0.001: smallest horizontal run of PitchTo / HeadingTo */
#define TURN_SLOW_F from_bits(0x3C0EFA36u) /* 0.5 degree per field */
#define TURN_FAST_F from_bits(0x3DA0D97Cu) /* 4.6 degrees per field */
#define ONE_DEG_F from_bits(0x3C8EFA36u)  /* 1 degree */
#define TWO_DEG_F from_bits(0x3D0EFA36u)  /* 2 degrees */
#define EDGE_FULL_F from_bits(0x3F666666u) /* 0.9 */
#define BIG_F from_bits(0x4B189680u)      /* 1e7: empty box bound */

static gaddr cam_rec(int32_t cam) { return G_GAME_CAMERAS + (uint32_t)cam * CAM_STRIDE; }

/* an angle brought back into (-pi, pi] by one turn */
static float wrap_pi(float a)
{
    if (PI_F < a)
        return a - TWO_PI_F;
    if (a <= NEG_PI_F)
        return a + TWO_PI_F;
    return a;
}

/* sqrt.s, falling back to the library sqrtf when the instruction gives a NaN */
static float sqrt_or_lib(float x)
{
    float d = __builtin_sqrtf(x);
    if (d != d)
        d = gdl_sqrtf(x);
    return d;
}

/* 0x80054B28  Frees the camera's overlay blit (if any) and calls the empty
 * missiles routine 0x8008B8B8 with 4. */
void CameraOverlayClear(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr blit = U32(G_CAM_OVERLAY_BLIT);
    if (blit != 0) {
        MBFreeBlit(blit);
        U32(G_CAM_OVERLAY_BLIT) = 0;
    }
    MissilesNop4(4);
}

/* 0x80054B64  Puts `to` at distance `dist` from `from`, on the line from
 * `from` through `to`. */
void VecMoveToward(const float *from, float *to, float dist)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    float d[3];
    d[0] = to[0] - from[0];
    d[1] = to[1] - from[1];
    d[2] = to[2] - from[2];
    VecNormalize(d);
    to[0] = d[0] * dist + from[0];
    to[1] = d[1] * dist + from[1];
    to[2] = d[2] * dist + from[2];
}

/* 0x80054C04  Sets the mode and sub-mode of camera `cam`, keeping the old
 * value of each one that changes.  Returns bit 0 when the mode changed, bit 1
 * when the sub-mode changed. */
uint32_t CameraSetModes(int32_t cam, int32_t mode, int32_t submode)
{
    gaddr c = cam_rec(cam);
    uint32_t changed = 0;
    int32_t old = I32(c + CAM_MODE);
    if (mode != old) {
        changed = 1;
        I32(c + CAM_MODE_PREV) = old;
        I32(c + CAM_MODE) = mode;
    }
    old = I32(c + CAM_SUBMODE);
    if (submode != old) {
        changed |= 2;
        I32(c + CAM_SUBMODE_PREV) = old;
        I32(c + CAM_SUBMODE) = submode;
    }
    return changed;
}

/* 0x80054C54  One frame of camera `cam`: in sub-mode 0 (modes other than 4
 * and 5) the rotation is rebuilt from the angles; unless the game is paused
 * the two camera-space steps move the eye and the look-at point; then the
 * render position becomes the eye, or for camera 0 in mode 3 with
 * `to_render` set the fixed point G_CAM_FIXED_TARGET. */
void CameraIntegrate(int32_t cam, int32_t to_render)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    gaddr c = cam_rec(cam);
    float t[3];
    if (U32(c + CAM_ACTIVE) == 0)
        return;
    if (I32(c + CAM_SUBMODE) == 0 && (uint32_t)(I32(c + CAM_MODE) - 4) >= 2)
        MatFromAngles(FV(c + CAM_ROT), FV(c + CAM_ANGLES));
    if ((U32(G_PAUSED) | U32(G_HELP_PAUSE)) == 0) {
        float *eye = FV(c + CAM_EYE), *at = FV(c + CAM_TARGET);
        MatRotateVec(FV(c + CAM_VEL_A), t, FV(c + CAM_ROT));
        eye[0] = eye[0] + t[0];
        eye[1] = eye[1] + t[1];
        eye[2] = eye[2] + t[2];
        MatRotateVec(FV(c + CAM_VEL_B), t, FV(c + CAM_ROT));
        at[0] = at[0] + t[0];
        at[1] = at[1] + t[1];
        at[2] = at[2] + t[2];
    }
    const float *src = FV(c + CAM_EYE);
    if (to_render != 0 && cam == 0 && I32(c + CAM_MODE) == 3)
        src = FV(G_CAM_FIXED_TARGET);
    float *r = FV(c + CAM_RENDER_POS);
    r[0] = src[0];
    r[1] = src[1];
    r[2] = src[2];
}

/* 0x80054DD8  Copies camera record `src` to `dst` from +0x04 on (rotation,
 * position and every later field; +0x34..+0x4B are not copied).
 * The copy order of the original is kept (+0xA8 before +0x94). */
void CameraCopy(gaddr src, gaddr dst)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    static const uint16_t order[] = {
        0x4C, 0x50, 0x54, 0x58, 0x5C, 0x60, 0x64, 0x68, 0x6C, 0x70, 0x74, 0x78, 0x7C, 0x80, 0x84, 0x88, 0x8C, 0x90,
        0xA8, 0x94, 0x98, 0x9C, 0xA0, 0xA4,
    };
    MatCopy3x4(FV(src + CAM_ROT), FV(dst + CAM_ROT));
    for (unsigned k = 0; k < sizeof order / sizeof order[0]; k++)
        U32(dst + order[k]) = U32(src + order[k]);
    for (uint32_t o = 0xAC; o < CAM_STRIDE; o += 4)
        U32(dst + o) = U32(src + o);
}

/* 0x80054FF8  CameraCopy by camera index. */
void CameraCopyIndex(int32_t src, int32_t dst) { CameraCopy(cam_rec(src), cam_rec(dst)); }

/* 0x8005656C  Pitch of the line from `from` to `to`: atan2 of the height
 * difference over the horizontal distance (at least 0.001), negative when
 * `to` is not below `from`, wrapped into (-pi, pi]. */
float PitchTo(const float *to, const float *from)
{
    float dx = to[0] - from[0];
    float dy = to[1] - from[1];
    float dz = to[2] - from[2];
    float run = sqrt_or_lib(dx * dx + dz * dz);
    float x = MIN_RUN_F;
    if (x < run)
        x = run;
    float a = gdl_atan2f(__builtin_fabsf(dy), x);
    if (0.0f <= dy)
        a = -a;
    return AngleWrap(a);
}

/* 0x8005660C  Heading of the line from `from` to `to` (0 along +z, pi / 2
 * along +x), built from atan2(|dx|, max(|dz|, 0.001)) by quadrant and
 * wrapped into (-pi, pi].  Precise FP: every FP instruction at its raw PC; the
 * original also computes dy (SUB.S, spilled to its frame, never used). */
float HeadingTo(const float *to, const float *from)
{
    float dx = gfp_sub(to[0], from[0], 0x8005661Cu);
    (void)gfp_sub(to[1], from[1], 0x8005662Cu); /* dy */
    float dz = gfp_sub(to[2], from[2], 0x8005663Cu);
    float ax = gfp_abs(dx);
    float z = gfp_abs(dz);
    if (!gfp_lt(MIN_RUN_F, z, 0x80056654u))
        z = MIN_RUN_F;
    float a = gdl_atan2f(ax, z);
    if (gfp_le(0.0f, dz, 0x8005666Cu)) {
        if (!gfp_le(0.0f, dx, 0x8005667Cu))
            a = gfp_neg(a);
    } else if (gfp_le(0.0f, dx, 0x80056694u)) {
        a = gfp_sub(PI_F, a, 0x800566B0u);
    } else {
        a = gfp_add(a, PI_F, 0x800566C0u);
    }
    return AngleWrap(a);
}

/* 0x800566D8  Turns camera `cam` to look from its eye at `target`: pitch and
 * yaw of the line from the target to the eye. */
void CameraAimAt(int32_t cam, const float *target)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr c = cam_rec(cam);
    F32(c + CAM_ANGLES) = PitchTo(FV(c + CAM_EYE), target);
    F32(c + CAM_ANGLES + 4) = HeadingTo(FV(c + CAM_EYE), target);
}

/* 0x80056B14  Lets the sideways eye offset decay toward 0 by `step` (it
 * stops at 0 and is cleared once smaller than `step`); returns it. */
float CameraSideOffsetDecay(float step)
{
    float g = F32(G_CAM_SIDE_OFS);
    if (0.0f < g) {
        g = g - step;
        F32(G_CAM_SIDE_OFS) = g;
        if (g <= 0.0f)
            F32(G_CAM_SIDE_OFS) = 0.0f;
    } else if (g < 0.0f) {
        g = g + step;
        F32(G_CAM_SIDE_OFS) = g;
        if (0.0f <= g)
            F32(G_CAM_SIDE_OFS) = 0.0f;
    }
    if (__builtin_fabsf(F32(G_CAM_SIDE_OFS)) < step)
        U32(G_CAM_SIDE_OFS) = 0;
    return F32(G_CAM_SIDE_OFS);
}

/* 0x80056B80  Moves the eye sideways by the size of the sideways offset: to
 * the right of `yaw` (yaw - pi/2) while it is positive, else to the left. */
void CameraSideOffsetApply(float yaw, float *eye)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    float a = 0.0f < F32(G_CAM_SIDE_OFS) ? yaw - HALF_PI_F : yaw + HALF_PI_F;
    a = wrap_pi(a);
    float s = gdl_sinf(a);
    eye[0] = s * __builtin_fabsf(F32(G_CAM_SIDE_OFS)) + eye[0];
    float c = gdl_cosf(a);
    eye[2] = c * __builtin_fabsf(F32(G_CAM_SIDE_OFS)) + eye[2];
    I32(G_CAM_OFS_USED) = 1;
}

/* 0x80056C88  As CameraSideOffsetDecay for the backwards offset. */
float CameraBackOffsetDecay(float step)
{
    float g = F32(G_CAM_BACK_OFS);
    if (0.0f < g) {
        g = g - step;
        F32(G_CAM_BACK_OFS) = g;
        if (g <= 0.0f)
            F32(G_CAM_BACK_OFS) = 0.0f;
    } else if (g < 0.0f) {
        g = g + step;
        F32(G_CAM_BACK_OFS) = g;
        if (0.0f <= g)
            F32(G_CAM_BACK_OFS) = 0.0f;
    }
    if (__builtin_fabsf(F32(G_CAM_BACK_OFS)) < step)
        U32(G_CAM_BACK_OFS) = 0;
    return F32(G_CAM_BACK_OFS);
}

/* 0x80056CF4  Moves the eye along `yaw` by the size of the backwards offset:
 * forward (yaw + 0) while it is positive, else backward (yaw + pi). */
void CameraBackOffsetApply(float yaw, float *eye)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    float a = 0.0f < F32(G_CAM_BACK_OFS) ? yaw + 0.0f : yaw + PI_F;
    a = wrap_pi(a);
    float s = gdl_sinf(a);
    eye[0] = s * __builtin_fabsf(F32(G_CAM_BACK_OFS)) + eye[0];
    float c = gdl_cosf(a);
    eye[2] = c * __builtin_fabsf(F32(G_CAM_BACK_OFS)) + eye[2];
    I32(G_CAM_OFS_USED) = 1;
}

/* 0x800588C4  Mean of the look-at history into `out` (nothing written while
 * the history is empty). */
void CameraTargetHistoryAverage(float *out)
{
    int32_t n = I32(G_CAM_TARGET_HIST_N);
    if (n <= 0)
        return;
    float sum[3] = { 0.0f, 0.0f, 0.0f };
    const float *h = FV(G_CAM_TARGET_HIST);
    for (int32_t i = 0; i < n; i++)
        for (int k = 0; k < 3; k++)
            sum[k] = sum[k] + h[3 * i + k];
    float inv = 1.0f / (float)I32(G_CAM_TARGET_HIST_N);
    out[0] = sum[0] * inv;
    out[1] = sum[1] * inv;
    out[2] = sum[2] * inv;
}

/* 0x80058990  Adds `point` to the look-at history and replaces it by the
 * history's mean.  A full history (6) drops its oldest entry and stores the
 * new point in slot 6, which the mean (slots 0..5) does not include until the
 * next call: the mean lags one frame once the history is full (original
 * behaviour, kept). */
void CameraTargetHistoryPush(float *point)
{
    float *h = FV(G_CAM_TARGET_HIST);
    if (I32(G_CAM_TARGET_HIST_N) == CAM_TARGET_HIST_MAX)
        for (int i = 0; i < CAM_TARGET_HIST_MAX; i++) {
            h[3 * i] = h[3 * i + 3];
            h[3 * i + 1] = h[3 * i + 4];
            h[3 * i + 2] = h[3 * i + 5];
        }
    int32_t n = I32(G_CAM_TARGET_HIST_N);
    h[3 * n] = point[0];
    h[3 * n + 1] = point[1];
    h[3 * n + 2] = point[2];
    if (n < CAM_TARGET_HIST_MAX)
        I32(G_CAM_TARGET_HIST_N) = n + 1;
    CameraTargetHistoryAverage(point);
}

/* one turn step of an angle: `target` when the wrapped difference `d` is
 * within `step`, else `cur` moved by `step` toward it; wrapped into (-pi, pi] */
static float turn_step(float cur, float target, float d, float step)
{
    int32_t within, dir;
    if (0.0f <= d) {
        dir = 1;
        within = !(step < d);
    } else {
        within = !(d < -step);
        dir = -1;
    }
    float r;
    if (within)
        r = target;
    else if (dir <= 0)
        r = cur - step;
    else
        r = cur + step;
    return wrap_pi(r);
}

/* 0x8005B5C0  Turns angle `cur` toward `target` by one degree per video
 * field; within one degree it snaps to `target`.  Wrapped into (-pi, pi]. */
float CameraTurnToward1(float cur, float target)
{
    float d = wrap_pi(target - cur);
    if (__builtin_fabsf(d) <= ONE_DEG_F)
        return wrap_pi(target);
    float step = (float)I32(G_FIELDS_THIS_FRAME) * ONE_DEG_F;
    return turn_step(cur, target, d, step);
}

/* 0x8005BB04  The yaw of camera record `c` (+0x80) turned toward `target` by
 * two degrees per video field (the record is not written). */
float CameraYawToward(gaddr c, float target)
{
    float cur = F32(c + CAM_ANGLES + 4);
    float d = wrap_pi(target - cur);
    float step = (float)I32(G_FIELDS_THIS_FRAME) * TWO_DEG_F;
    return turn_step(cur, target, d, step);
}

/* 0x8005F74C  (no caller found) Turns angle `cur` toward `target` by at most
 * 0.5 degree per video field (4.6 with G_CAMERA_FREEZE set): returns
 * `target` when it is within that step, else `cur` moved by the step; wrapped
 * into (-pi, pi]. */
float CameraTurnToward(float cur, float target)
{
    float d = wrap_pi(target - cur);
    float step = (I32(G_CAMERA_FREEZE) == 0 ? TURN_SLOW_F : TURN_FAST_F);
    step = (float)I32(G_FIELDS_THIS_FRAME) * step;
    return turn_step(cur, target, d, step);
}

/* 0x8005D790  Records an edge event of the gameplay camera (callers:
 * PlayerScreenEdgeLimit and 0x80098280): with G_CAM_EDGE_ENABLE set, keeps
 * `kind`, raises the flag G_CAM_EDGE_HIT and the largest `amount` seen; kinds
 * 0 and 1 clear that maximum while the edge blend G_CAM_EDGE_T is below 0.9. */
void CameraEdgeNotify(int32_t amount, int32_t kind)
{
    if (U32(G_CAM_EDGE_ENABLE) == 0)
        return;
    I32(G_CAM_EDGE_KIND) = kind;
    int32_t more = I32(G_CAM_EDGE_MAX) < amount;
    I32(G_CAM_EDGE_HIT) = 1;
    if (more)
        I32(G_CAM_EDGE_MAX) = amount;
    if (kind < 2 && F32(G_CAM_EDGE_T) < EDGE_FULL_F)
        I32(G_CAM_EDGE_MAX) = 0;
}

/* 0x8005E328  Sets the zoom goal G_CAM_ZOOM_GOAL and its rate G_CAM_ZOOM_RATE
 * from the edge blend G_CAM_EDGE_T: below 0.6 the goal is `near` at 0.7 per
 * field, from 0.9 on `far` at 0.25 per field, in between a blend toward `far`
 * with a rate of 0.25 + 1.5 x (0.9 - t) (not scaled by the fields). */
void CameraSetZoomGoal(float near, float far)
{
    float t = F32(G_CAM_EDGE_T);
    if (t < from_bits(0x3F19999Au)) { /* 0.6 */
        float rate = (float)I32(G_FIELDS_THIS_FRAME) * from_bits(0x3F333333u); /* 0.7 */
        F32(G_CAM_ZOOM_GOAL) = near;
        F32(G_CAM_ZOOM_RATE) = rate;
        return;
    }
    if (EDGE_FULL_F <= t) {
        float rate = (float)I32(G_FIELDS_THIS_FRAME) * 0.25f;
        F32(G_CAM_ZOOM_GOAL) = far;
        F32(G_CAM_ZOOM_RATE) = rate;
        return;
    }
    float u = EDGE_FULL_F - t;
    float span = far - near;
    F32(G_CAM_ZOOM_RATE) = u * from_bits(0x3FC00002u) + 0.25f;          /* 1.5000002 */
    F32(G_CAM_ZOOM_GOAL) = -((u * span) * from_bits(0x40555555u) - far); /* 3.3333333, NMSUB */
}

/* 0x8005CD24  (no caller found) Index of the object of definition type 9 that
 * is nearest to G_LOCATOR7_POS_A (closer than 100000), -1 when there is none. */
int32_t CameraNearestType9(void)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    float best = from_bits(0x47C35000u); /* 100000 */
    int32_t found = -1;
    gaddr o = U32(G_ITEMS);
    const float *at = FV(G_LOCATOR7_POS_A);
    for (int32_t i = 0; i < I32(G_OBJECT_COUNT); i++, o += OBJECT_STRIDE) {
        if (I32(U32(o + OBJ_DEF)) != 9)
            continue;
        float dx = at[0] - F32(o + OBJ_POS);
        float dy = at[1] - F32(o + OBJ_POS + 4);
        float dz = at[2] - F32(o + OBJ_POS + 8);
        float d = sqrt_or_lib(dz * dz + (dx * dx + dy * dy));
        if (d < best) {
            found = i;
            best = d;
        }
    }
    return found;
}

/* 0x80058688  Pitch and yaw of gameplay camera `cam` (roll cleared; `reset`
 * also clears the angle offsets +0x88..+0x90).  Without a level the camera
 * looks down at 0.7.  With G_TRANSMITTER_ALL set only the pitch moves, toward
 * G_CAM_PITCH_GOAL by 2% of the difference per frame (at least 0.12 degree
 * per field).  Otherwise the yaw follows the look-at point across the level:
 * the base yaw of the scroll direction G_CAM_DIRECTION (or the debug yaw)
 * plus the look-at point's offset from the level's reference line, divided by
 * ten times the level's depth; then the offsets are added, the pitch kept
 * below 1.5674 (89.8 degrees). */
void CameraUpdateAngles(int32_t cam, int32_t reset)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr c = cam_rec(cam);
    U32(c + CAM_ANGLES + 8) = 0;
    if (reset != 0) {
        U32(c + CAM_ANGLE_OFS) = 0;
        U32(c + CAM_ANGLE_OFS + 4) = 0;
        U32(c + CAM_ANGLE_OFS + 8) = 0;
    }
    if (U32(G_WORLD_BOUNDS) == 0) {
        U32(c + CAM_ANGLES + 4) = 0;
        U32(c + CAM_ANGLES + 8) = 0;
        F32(c + CAM_ANGLES) = from_bits(0x3F333333u); /* 0.7 */
    } else {
        if (I32(G_TRANSMITTER_ALL) != 0) {
            float goal = F32(G_CAM_PITCH_GOAL), cur = F32(G_CAM_PITCH_CUR);
            float step = __builtin_fabsf(goal - cur) * from_bits(0x3CA3D70Au); /* 0.02 */
            float least = (float)I32(G_FIELDS_THIS_FRAME) * from_bits(0x3B09421Fu); /* 0.12 degree */
            if (!(least <= step))
                step = least;
            if (cur < goal) {
                float v = cur + step;
                F32(G_CAM_PITCH_CUR) = v;
                if (goal <= v)
                    F32(G_CAM_PITCH_CUR) = goal;
            } else {
                float v = cur - step;
                F32(G_CAM_PITCH_CUR) = v;
                if (v <= goal)
                    F32(G_CAM_PITCH_CUR) = goal;
            }
        }
        F32(c + CAM_ANGLES) = F32(G_CAM_PITCH_CUR);
        if (I32(G_TRANSMITTER_ALL) != 0)
            return;
        float depth = F32(G_WORLD_BOUNDS + 0x2C);
        float ref_x = F32(G_WORLD_BOUNDS + 0x38), ref_z = F32(G_WORLD_BOUNDS + 0x40);
        float depth_z = F32(G_WORLD_BOUNDS + 0x34);
        int32_t dir = I32(G_CAM_DIRECTION);
        float num;
        if (dir == 1) {
            depth = depth_z;
            num = ref_z - F32(c + CAM_TARGET + 8);
        } else if (dir < 2) {
            num = F32(c + CAM_TARGET) - ref_x;
        } else if (dir == 2) {
            num = ref_x - F32(c + CAM_TARGET);
        } else if (dir == 3) {
            depth = depth_z;
            num = F32(c + CAM_TARGET + 8) - ref_z;
        } else {
            num = F32(c + CAM_TARGET) - ref_x;
        }
        float base;
        if (I32(G_DEBUG_CAMERA) != 0)
            base = F32(G_CAM_DEBUG_YAW);
        else
            base = GPTR(float, G_CAM_DIRECTION_YAW)[I32(G_CAM_DIRECTION)];
        F32(c + CAM_ANGLES + 4) = AngleWrap(num / (depth * 10.0f) + base);
    }
    if (I32(G_TRANSMITTER_ALL) != 0)
        return;
    float limit = from_bits(0x3FC89D7Bu); /* 1.5674 */
    if (limit <= F32(c + CAM_ANGLES) + F32(c + CAM_ANGLE_OFS))
        F32(c + CAM_ANGLES) = limit - F32(c + CAM_ANGLE_OFS);
    float p = F32(c + CAM_ANGLES) + F32(c + CAM_ANGLE_OFS);
    float y = F32(c + CAM_ANGLES + 4) + F32(c + CAM_ANGLE_OFS + 4);
    float r = F32(c + CAM_ANGLES + 8) + F32(c + CAM_ANGLE_OFS + 8);
    F32(c + CAM_ANGLES) = p;
    F32(c + CAM_ANGLES + 4) = y;
    F32(c + CAM_ANGLES + 8) = r;
}

/* 0x80059D54  The orbiting attract camera (camera 3 while G_TRANSMITTER_ALL
 * is set, not while frozen): the yaw turns 0.1 degree a frame, the distance
 * shrinks by 2% a frame with game flags 0x40 and 0x80 both set (else grows
 * by 1 / 0.98), kept within 4 .. 80; the steps are cleared, the look-at point
 * is camera 0's and the eye sits at the distance behind it along the view.
 * Without game flags 4 and 0x80 the current camera goes back to 0. */
void CameraOrbitView(int32_t cam)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr c = cam_rec(cam);
    float m[9], back[3], out[3];
    if (I32(G_CAMERA_FREEZE) != 0 || I32(G_CAMERA_FREEZE2) != 0 || I32(G_TRANSMITTER_ALL) == 0 || cam != 3)
        return;
    float yaw = F32(c + CAM_ANGLES + 4) + from_bits(0x3AE4C389u); /* 0.1 degree */
    F32(c + CAM_ANGLES + 4) = yaw;
    F32(c + CAM_ANGLES + 4) = wrap_pi(yaw);
    float d;
    if ((U32(G_GAME_FLAGS) & 0xC0) == 0xC0)
        d = F32(c + CAM_DIST) * from_bits(0x3F7AE148u); /* 0.98 */
    else
        d = F32(c + CAM_DIST) / from_bits(0x3F7AE148u);
    F32(c + CAM_DIST) = d;
    if (F32(c + CAM_DIST) < 4.0f)
        F32(c + CAM_DIST) = 4.0f;
    else if (80.0f < F32(c + CAM_DIST))
        F32(c + CAM_DIST) = 80.0f;
    for (uint32_t k = 0; k < 24; k += 4)
        U32(c + CAM_VEL_A + k) = 0;
    F32(c + CAM_TARGET) = F32(G_GAME_CAMERAS + CAM_TARGET);
    F32(c + CAM_TARGET + 4) = F32(G_GAME_CAMERAS + CAM_TARGET + 4);
    F32(c + CAM_TARGET + 8) = F32(G_GAME_CAMERAS + CAM_TARGET + 8);
    MatFromAngles(m, FV(c + CAM_ANGLES));
    back[0] = 0.0f;
    back[1] = 0.0f;
    back[2] = F32(c + CAM_DIST);
    MatRotateVec(back, out, m);
    F32(c + CAM_EYE) = F32(c + CAM_TARGET) + out[0];
    F32(c + CAM_EYE + 4) = F32(c + CAM_TARGET + 4) + out[1];
    F32(c + CAM_EYE + 8) = F32(c + CAM_TARGET + 8) + out[2];
    uint32_t flags = U32(G_GAME_FLAGS);
    if ((flags & 4) == 0 && (flags & 0x80) == 0)
        I32(G_CUR_CAMERA) = 0;
}

/* 0x80057890  The eye distance gameplay camera `cam` wants (0 = leave it).
 * The tracked objects span a part of the screen (screen x at +0x14, top and
 * bottom at +0x18 / +0x20 of each tracked entry, over the play area inside a
 * 60-unit border); the larger of the two fractions, t, is kept in
 * G_CAM_EDGE_T.  Zoom state G_CAM_ZOOM_STATE: 0 idle, -1 zooming in, 1 out.
 * Small spans (below 0.5, raised by 0.3 while G_CAM_D16C is set) start a zoom
 * in by a factor of 0.93 .. 0.98, large ones (above 0.6 + ..., or when the
 * camera is nearer than the limit) a zoom out by 1.02 .. 1.07 (3 with
 * G_CAM_FAST_ZOOM); a running zoom stops once t is back in its band.  The
 * result is kept at least G_CAM_DIST_MIN; beyond G_CAM_DIST_MAX (80 while a
 * focus item is shown) it closes in on the limit by 10% (5%). */
float CameraZoomGoal(int32_t cam)
{
    gaddr c = cam_rec(cam);
    float bias = 0.0f;
    if (0 <= I32(G_CAM_D16C))
        bias = from_bits(0x3E99999Au); /* 0.3 */
    int32_t item = I32(G_CAMERA_FOCUS_ITEM);
    float in_stop = bias + from_bits(0x3F0CCCCDu); /* 0.55 */
    if (0 <= item)
        in_stop = in_stop + from_bits(0x3E99999Au);
    float out_start = bias + from_bits(0x3F19999Au); /* 0.6 */
    if (0 <= item)
        out_start = out_start + from_bits(0x3E99999Au);
    if (I32(G_LEVEL_MODE) < 0 || I32(G_CAM_TRACKED_COUNT) == 0)
        return 0.0f;
    if (I32(G_CAM_TRACKED_COUNT) == 1) {
        float d = F32(G_CAM_DIST_MIN);
        F32(G_CAM_EDGE_T) = from_bits(0x3F0CCCCDu); /* 0.55 */
        return d;
    }

    float min_x = BIG_F, max_x = -BIG_F, min_y = BIG_F, max_y = -BIG_F;
    float dist = F32(c + CAM_DIST);
    uint32_t only_p0 = U32(G_GAME_FLAGS) & 4;
    uint32_t lock = U32(G_STEP_LOCK);
    for (int32_t i = 0; i < CAM_TRACKED_MAX; i++) {
        gaddr e = G_CAM_TRACKED + (uint32_t)i * TRK_STRIDE;
        if (I32(e + TRK_ACTIVE) <= 0)
            continue;
        if ((only_p0 != 0 || lock != 0) && U32(e + TRK_NODE) != G_PLAYERS + PL_POS_PTR)
            continue;
        float x = F32(e + TRK_SCREEN_X);
        if (!(min_x <= x)) min_x = x;
        if (!(x <= max_x)) max_x = x;
        float top = F32(e + TRK_SCREEN_TOP), bottom = F32(e + TRK_SCREEN_BOTTOM);
        if (!(min_y <= top)) min_y = top;
        if (!(bottom <= max_y)) max_y = bottom;
    }
    float tx = (max_x - min_x) / (float)(I32(G_SCREEN_RIGHT) - (I32(G_SCREEN_LEFT) + 0x3C));
    float ty = (max_y - min_y) / (float)(I32(G_SCREEN_BOTTOM) - (I32(G_SCREEN_TOP) + 0x3C));
    float t = tx;
    if (!(ty <= t))
        t = ty;

    float zoom_in, zoom_out;
    if (t < from_bits(0x3ECCCCCDu)) { /* 0.4 */
        zoom_in = from_bits(0x3F6E147Bu); /* 0.93 */
    } else {
        float lim = bias + 0.5f;
        if (lim <= t)
            zoom_in = from_bits(0x3F7AE148u); /* 0.98 */
        else
            zoom_in = (lim - t) / from_bits(0x409FFFFEu) + from_bits(0x3F6E147Bu); /* / 4.999999 + 0.93 */
    }
    if (from_bits(0x3F4CCCCDu) < t) { /* 0.8 */
        zoom_out = from_bits(0x3F88F5C3u); /* 1.07 */
        if (I32(G_CAM_FAST_ZOOM) != 0)
            zoom_out = 3.0f;
    } else {
        float lim = bias + from_bits(0x3F19999Au); /* 0.6 */
        if (t <= lim)
            zoom_out = from_bits(0x3F828F5Cu); /* 1.02 */
        else
            zoom_out = from_bits(0x3F88F5C3u) - (t - lim) / from_bits(0x407FFFE7u); /* 1.07 - ... / 3.999994 */
    }

    int32_t fast = I32(G_CAM_FAST_ZOOM);
    F32(G_CAM_EDGE_T) = t;
    if (fast != 0 && 0 <= I32(G_CAM_ZOOM_STATE))
        I32(G_CAM_CLAMPED) = 0;
    float goal = dist;
    int32_t state;
    if (I32(G_CAM_CLAMPED) != 0 && I32(G_CAM_ZOOM_STATE) < 0) {
        I32(G_CAM_ZOOM_STATE) = 0;
        goto done;
    }
    state = I32(G_CAM_ZOOM_STATE);
    if (state != 0) {
        if (state < 0) {
            if (bias + from_bits(0x3F0CCCCDu) <= t)
                I32(G_CAM_ZOOM_STATE) = 0;
            else
                goal = F32(c + CAM_DIST) * zoom_in;
        } else if (t <= in_stop) {
            I32(G_CAM_ZOOM_STATE) = 0;
        } else {
            goal = F32(c + CAM_DIST) * zoom_out;
        }
        goto done;
    }
    if (t < bias + 0.5f && I32(G_CAM_CLAMPED) == 0) {
        float d = F32(c + CAM_DIST);
        I32(G_CAM_ZOOM_STATE) = -1;
        goal = d * zoom_in;
    }
    if (!(out_start < t)) {
        if (I32(G_CAMERA_CEE8) != 0)
            goto done;
        if (I32(G_CAMERA_FOCUS_ITEM) < 0) {
            if (!(F32(c + CAM_DIST) < F32(G_CAM_DIST_MAX)))
                goto done;
        } else if (!(F32(c + CAM_DIST) < 80.0f)) {
            goto done;
        }
    }
    {
        float d = F32(c + CAM_DIST);
        I32(G_CAM_ZOOM_STATE) = 1;
        goal = d * zoom_out;
    }
done:
    if (goal < F32(G_CAM_DIST_MIN))
        return F32(G_CAM_DIST_MIN);
    if (I32(G_CAMERA_FOCUS_ITEM) < 0) {
        float mx = F32(G_CAM_DIST_MAX);
        if (mx < goal && I32(G_CAM_FAST_ZOOM) == 0)
            return -((goal - mx) * from_bits(0x3DCCCCCDu) - goal); /* 0.1, NMSUB */
        return goal;
    }
    if (80.0f < goal)
        return (80.0f - F32(c + CAM_DIST)) * from_bits(0x3D4CCCCDu) + F32(c + CAM_DIST); /* 0.05 */
    return goal;
}

/* 0x80057D3C  Moves the eye distance of gameplay camera `cam` toward
 * CameraZoomGoal: a zoom against the running direction is dropped; without a
 * focus item a goal beyond G_CAM_DIST_MAX is kept at the current distance
 * when moving out from there; within 0.2 the distance snaps, else it moves by
 * 0.2 + 20% of the excess (at most 2 unless G_CAM_FAST_ZOOM).  Moving in is
 * skipped while the look-at point is clamped and the level box word +0x36 is
 * 0.  Returns 0 when there is no goal, else -1. */
int32_t CameraZoomStep(int32_t cam)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr c = cam_rec(cam);
    float goal = CameraZoomGoal(cam);
    gaddr box = U32(U32(G_LEVEL_INFO) + LEVEL_BOX);
    if (goal == 0.0f)
        return 0;
    float d = F32(c + CAM_DIST);
    if (goal < d && 0 < I32(G_CAM_ZOOM_STATE)) {
        goal = d;
        I32(G_CAM_ZOOM_STATE) = 0;
        d = F32(c + CAM_DIST);
    }
    if (d < goal && I32(G_CAM_ZOOM_STATE) < 0) {
        goal = d;
        I32(G_CAM_ZOOM_STATE) = 0;
    }
    if (I32(G_CAMERA_FOCUS_ITEM) < 0) {
        float cur = F32(c + CAM_DIST);
        if (cur < goal && !(cur <= F32(G_CAM_DIST_MAX)))
            goal = cur;
    }
    float cur = F32(c + CAM_DIST);
    float diff = __builtin_fabsf(goal - cur);
    if (diff < 0.2f) {
        F32(c + CAM_DIST) = goal;
        I32(G_CAM_MOVED) = 1;
        return -1;
    }
    float step = (diff - 0.2f) * 0.2f + 0.2f;
    if (2.0f < step && I32(G_CAM_FAST_ZOOM) == 0)
        step = 2.0f;
    float nd;
    if (cur < goal) {
        nd = cur + step;
    } else if (goal < cur) {
        if (I32(G_CAM_CLAMPED) != 0 && GVAR(int16_t, box + 0x36) == 0)
            return -1;
        nd = cur - step;
    } else {
        return -1;
    }
    I32(G_CAM_MOVED) = 1;
    F32(c + CAM_DIST) = nd;
    return -1;
}

/* 0x80056DF0  How far the tracked objects reach toward the screen edges with
 * camera `cam` drawn from `pos`: every tracked object's centre (+0x38) and
 * node point (+0x28) is projected (CamWorldToScreen, the render position
 * temporarily set to `pos`); returns the larger of the horizontal reach (the
 * farthest x from the centre over half the width) and the vertical reach (the
 * farthest y from the play-area centre line over its half height). */
float CameraFitExtent(int32_t cam, const float *pos)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    gaddr c = cam_rec(cam);
    float *render = FV(c + CAM_RENDER_POS);
    float saved[3], sx, sy;
    float min_x = 1000.0f, max_y = -1000.0f, max_x = -1000.0f, min_y = 1000.0f;
    saved[0] = render[0];
    saved[1] = render[1];
    saved[2] = render[2];
    render[0] = pos[0];
    render[1] = pos[1];
    render[2] = pos[2];
    for (int32_t i = 0; i < CAM_TRACKED_MAX; i++) {
        gaddr e = G_CAM_TRACKED + (uint32_t)i * TRK_STRIDE;
        if (U32(e + TRK_ACTIVE) == 0)
            continue;
        for (int k = 0; k < 2; k++) {
            CamWorldToScreen(cam, &sx, &sy, FV(U32(e + TRK_NODE) + (k == 0 ? 0x38u : 0x28u)));
            if (!(min_x <= sx)) min_x = sx;
            if (!(sx <= max_x)) max_x = sx;
            if (!(min_y <= sy)) min_y = sy;
            if (!(sy <= max_y)) max_y = sy;
        }
    }
    int32_t w = I32(G_SCREEN_WIDTH);
    float half = (float)(w / 2);
    float ex = __builtin_fabsf(min_x - half);
    float ex2 = __builtin_fabsf(max_x - half);
    if (!(ex2 <= ex))
        ex = ex2;
    ex = ex / half;
    int32_t h = I32(G_SCREEN_HEIGHT);
    int32_t half_h = (h - 0x40) / 2;
    float mid = (float)(h - half_h);
    float ey = __builtin_fabsf(min_y - mid);
    float ey2 = __builtin_fabsf(max_y - mid);
    if (!(ey2 <= ey))
        ey = ey2;
    ey = ey / (float)half_h;
    render = FV(c + CAM_RENDER_POS);
    render[0] = saved[0];
    render[1] = saved[1];
    render[2] = saved[2];
    return ey <= ex ? ex : ey;
}

/* 0x800577E0  Places camera `cam` to look at `target`: the per-frame
 * placement (0x80057028, still guest code) moves the eye; the camera shake is
 * applied to copies of the eye and the target taken before it, and the
 * rotation is rebuilt from the direction between those copies
 * (frame_misc_80061134). */
void CameraPlace(int32_t cam, const float *target)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr c = cam_rec(cam);
    gaddr frame = gdl_guest_frame(0x48);
    float *dir = FV(frame + 0x10), *eye = FV(frame + 0x20), *at = FV(frame + 0x30);
    eye[0] = F32(c + CAM_EYE);
    eye[1] = F32(c + CAM_EYE + 4);
    eye[2] = F32(c + CAM_EYE + 8);
    at[0] = target[0];
    at[1] = target[1];
    at[2] = target[2];
    gdl_guest_regs r = { { (uint32_t)cam, gdl_guest(target) } };
    gdl_guest_call(FN_CAMERA_PLACE_EYE, &r);
    CameraShake(eye, at);
    dir[0] = at[0] - eye[0];
    dir[1] = at[1] - eye[1];
    dir[2] = at[2] - eye[2];
    gdl_guest_regs r2 = { { frame + 0x10, c + CAM_ROT } };
    gdl_guest_call(FN_MATRIX_FROM_DIR, &r2);
    gdl_guest_frame_release();
}


/* 0x8005B510  Camera 0 only: the eye distance becomes the distance from the
 * look-at point to the eye plus twice G_DT, and the eye is put at that
 * distance on the same line. */
void CameraBackOff(int32_t cam)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr c = cam_rec(cam);
    if (cam != 0)
        return;
    float dx = F32(c + CAM_EYE) - F32(c + CAM_TARGET);
    float dy = F32(c + CAM_EYE + 4) - F32(c + CAM_TARGET + 4);
    float dz = F32(c + CAM_EYE + 8) - F32(c + CAM_TARGET + 8);
    float len = sqrt_or_lib(dz * dz + (dx * dx + dy * dy));
    float d = len + (F32(G_DT) + F32(G_DT));
    F32(c + CAM_DIST) = d;
    VecMoveToward(FV(c + CAM_TARGET), FV(c + CAM_EYE), d);
}

/* 0x8005B9C0  Sets camera 0 from the two offsets G_CAM_EYE_OFS / G_CAM_AT_OFS
 * turned by its yaw (x by sin, z by cos, y as is): eye and look-at point,
 * the distance between them, then both moved by the radius +0xB4 along the
 * yaw (the y coordinates get + 0). */
void CameraFromOffsets(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr c = G_GAME_CAMERAS;
    float yaw = F32(c + CAM_ANGLES + 4);
    float s = gdl_sinf(yaw);
    float co = gdl_cosf(yaw);
    const float *e = FV(G_CAM_EYE_OFS), *a = FV(G_CAM_AT_OFS);
    float ex = s * e[0], ez = co * e[2], ey = e[1];
    float ax = s * a[0], ay = a[1], az = co * a[2];
    float dy = ey - ay, dx = ex - ax, dz = ez - az;
    float len = __builtin_sqrtf(dz * dz + (dx * dx + dy * dy));
    F32(c + CAM_EYE + 4) = ey;
    F32(c + CAM_TARGET + 4) = ay;
    F32(c + CAM_EYE) = ex;
    F32(c + CAM_EYE + 8) = ez;
    F32(c + CAM_TARGET) = ax;
    F32(c + CAM_TARGET + 8) = az;
    if (len != len)
        len = gdl_sqrtf(dz * dz + (dx * dx + dy * dy));
    float r = F32(c + CAM_RADIUS);
    float zero = 0.0f;
    float y1 = F32(c + CAM_EYE + 4) + zero;
    float y2 = F32(c + CAM_TARGET + 4) + zero;
    float mx = s * r, mz = co * r;
    F32(c + CAM_DIST) = len;
    float x1 = F32(c + CAM_EYE) + mx;
    float z1 = F32(c + CAM_EYE + 8) + mz;
    float x2 = F32(c + CAM_TARGET) + mx;
    float z2 = F32(c + CAM_TARGET + 8) + mz;
    F32(c + CAM_EYE + 4) = y1;
    F32(c + CAM_TARGET + 4) = y2;
    F32(c + CAM_EYE) = x1;
    F32(c + CAM_EYE + 8) = z1;
    F32(c + CAM_TARGET) = x2;
    F32(c + CAM_TARGET + 8) = z2;
}
