/* Module "camera": the gameplay camera's yaw, steered by the transmitters
 * (camera points placed in the level) and by the scroll direction.
 * See camera.h. */
#include <stdint.h>
#include "gdl_guest.h"
#include "gdl_fp.h"
#include "camera.h"
#include "math/gdl_math.h"
#include "libm/gdl_libm.h"
#include "game/collision.h"   /* PointSegmentDistApprox */
#include "game/frame_misc.h"  /* CamWorldToScreen */
#include "game/level_logic.h" /* MilestoneFindNext */
#include "ui/text.h"          /* TextPrintf */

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

/* 0x8005C1CC  Picks the two transmitters that steer gameplay camera `cam`
 * and blends between them.  Usable transmitters have type 0 and a non-zero
 * word +2; each is scored by its distance from the debug point +0x128 plus
 * the height difference.  Without a current transmitter (G_TRANSMITTER_CT
 * < 0) the two best ones become G_TRANSMITTER_C1 / C2 (the split point is
 * then 0.5); with one, C2 is the current one and C1 the best other, swapped
 * when the current one scores better.  Camera 0 also uses the split 0.5 when
 * an offset was applied (G_CAM_OFS_USED) in mode 3, the edge blend is at
 * least 0.625 and neither of the last pair (G_CAM_LAST_C1 / C2) is C1 or C2;
 * that pair is then remembered.  The ratio of the look-at point's projection
 * on the segment C1..C2 (PointSegmentDistApprox) is kept in
 * G_TRANSMITTER_RATIO; at or below the split C1, above 1 - split C2 becomes
 * current: its yaw (+0x14) and pitch (+0x10) go to G_CAM_DEBUG_YAW /
 * G_CAM_PITCH_GOAL and a 120-field timer starts (a switch back to the
 * previous pair waits for it).  With two or more tracked objects (or a fixed
 * pace player count) the pitch goal is at least G_CAM_PITCH_MIN.  Sets the
 * turn directions of pitch and yaw toward the goals.  Returns 0 with fewer
 * than two transmitters or a zero score sum, -1 when the pitch is within one
 * degree of the goal's opposite (|pi - |wrap(goal - pitch)||), else 0. */
int32_t CameraTransmitterBlend(int32_t cam, float split)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    gaddr c = cam_rec(cam);
    float best = from_bits(0x47C35000u), second = best; /* 100000 */
    float best_yaw = 0.0f, best_pitch = 0.0f, second_yaw = 0.0f, second_pitch = 0.0f;
    int32_t found = 0, remember = 0;
    if (I32(G_TRANSMITTER_CT) < 0) {
        split = 0.5f;
    } else if (cam == 0 && I32(G_CAM_OFS_USED) != 0 && I32(c + CAM_MODE) == 3 && from_bits(0x3F200000u) <= F32(G_CAM_EDGE_T)) {
        int32_t c1 = I32(G_TRANSMITTER_C1), c2 = I32(G_TRANSMITTER_C2);
        if (I32(G_CAM_LAST_C1) != c1 && I32(G_CAM_LAST_C1) != c2 && I32(G_CAM_LAST_C2) != c1 && I32(G_CAM_LAST_C2) != c2) {
            split = 0.5f;
            remember = 1;
        }
    }
    for (int32_t i = 0; i < I32(G_TRANSMITTER_COUNT); i++) {
        gaddr t = transmitter(i);
        if (I16(t) != 0 || I16(t + 2) == 0)
            continue;
        const float *p = FV(t + 4), *q = FV(c + CAM_DBG_POINT_B);
        float dy = q[1] - p[1];
        float score = dist3(q, p) + __builtin_fabsf(dy);
        if (I32(G_TRANSMITTER_CT) < 0) {
            if (score < best) {
                second = best;
                second_yaw = best_yaw;
                second_pitch = best_pitch;
                best = score;
                best_yaw = F32(t + 0x14);
                best_pitch = F32(t + 0x10);
                found++;
                int32_t old = I32(G_TRANSMITTER_C1);
                I32(G_TRANSMITTER_C1) = i;
                I32(G_TRANSMITTER_C2) = old;
            } else if (score < second) {
                second = score;
                second_yaw = F32(t + 0x14);
                second_pitch = F32(t + 0x10);
                found++;
                I32(G_TRANSMITTER_C2) = i;
            }
        } else if (i == I32(G_TRANSMITTER_CT)) {
            second = score;
            second_yaw = F32(t + 0x14);
            second_pitch = F32(t + 0x10);
            found++;
            I32(G_TRANSMITTER_C2) = i;
        } else if (score < best) {
            best = score;
            best_yaw = F32(t + 0x14);
            best_pitch = F32(t + 0x10);
            found++;
            I32(G_TRANSMITTER_C1) = i;
        }
    }
    if (0 <= I32(G_TRANSMITTER_CT) && second < best) {
        float f = best; best = second; second = f;
        f = best_yaw; best_yaw = second_yaw; second_yaw = f;
        f = best_pitch; best_pitch = second_pitch; second_pitch = f;
        int32_t c1 = I32(G_TRANSMITTER_C1);
        I32(G_TRANSMITTER_C1) = I32(G_TRANSMITTER_C2);
        I32(G_TRANSMITTER_C2) = c1;
    }
    if (found == 1) {
        second = best;
        second_yaw = best_yaw;
        second_pitch = best_pitch;
        I32(G_TRANSMITTER_C2) = I32(G_TRANSMITTER_C1);
    }
    if (found == 0)
        return 0;
    float sum = best + second;
    gaddr t1 = transmitter(I32(G_TRANSMITTER_C1)), t2 = transmitter(I32(G_TRANSMITTER_C2));
    if (sum == 0.0f || found == 1)
        return 0;
    gaddr closest = gdl_guest_alloca(16);
    PointSegmentDistApprox(FV(c + CAM_TARGET), FV(t1 + 4), FV(t2 + 4), closest);
    float span = dist3(FV(t1 + 4), FV(t2 + 4));
    float ratio = dist3(FV(t1 + 4), FV(closest)) / span;
    int32_t timer = I32(G_CAM_TX_TIMER) - I32(G_FIELDS_THIS_FRAME);
    I32(G_CAM_TX_TIMER) = timer;
    F32(G_TRANSMITTER_RATIO) = ratio;
    if (timer < 0)
        I32(G_CAM_TX_TIMER) = 0;
    int pick = 0;
    if (ratio <= split) {
        if (I32(G_TRANSMITTER_CT) != I32(G_TRANSMITTER_C2) || I32(G_CAM_TX_PREV) != I32(G_TRANSMITTER_C1) ||
            I32(G_CAM_TX_TIMER) <= 0) {
            F32(G_CAM_DEBUG_YAW) = best_yaw;
            F32(G_CAM_PITCH_GOAL) = best_pitch;
            I32(G_CAM_TX_TIMER) = 0x78;
            I32(G_TRANSMITTER_CT) = I32(G_TRANSMITTER_C1);
        }
        pick = 1;
    } else if (1.0f - split < ratio) {
        if (I32(G_TRANSMITTER_CT) != I32(G_TRANSMITTER_C1) || I32(G_CAM_TX_PREV) != I32(G_TRANSMITTER_C2) ||
            I32(G_CAM_TX_TIMER) <= 0) {
            F32(G_CAM_DEBUG_YAW) = second_yaw;
            F32(G_CAM_PITCH_GOAL) = second_pitch;
            I32(G_CAM_TX_TIMER) = 0x78;
            I32(G_TRANSMITTER_CT) = I32(G_TRANSMITTER_C2);
        }
        pick = 1;
    }
    if (pick) {
        if (2 <= I32(G_CAM_TRACKED_COUNT) || 2 <= I32(G_PACE_FIXED))
            if (F32(G_CAM_PITCH_GOAL) < F32(G_CAM_PITCH_MIN))
                F32(G_CAM_PITCH_GOAL) = F32(G_CAM_PITCH_MIN);
        I32(G_CAM_PITCH_DIR) = F32(G_CAM_PITCH_CUR) < F32(G_CAM_PITCH_GOAL) ? 1 : -1;
    }
    float dyaw = F32(G_CAM_DEBUG_YAW) - F32(c + CAM_ANGLES + 4);
    int32_t dir;
    if (dyaw < NEG_PI_F)
        dir = 1;
    else if (dyaw < 0.0f)
        dir = -1;
    else if (dyaw < PI_F)
        dir = 1;
    else
        dir = -1;
    I32(G_CAM_TURN_DIR) = dir;
    float w = AngleWrap(F32(G_CAM_PITCH_GOAL) - F32(G_CAM_PITCH_CUR));
    w = __builtin_fabsf(PI_F - __builtin_fabsf(w));
    if (remember) {
        I32(G_CAM_LAST_C1) = I32(G_TRANSMITTER_C1);
        I32(G_CAM_LAST_C2) = I32(G_TRANSMITTER_C2);
    }
    return w < from_bits(0x3C8EFA36u) ? -1 : 0; /* 1 degree */
}

/* an angle brought back into (-pi, pi] by one turn */
static float wrap_once(float v)
{
    if (PI_F < v)
        return v - TWO_PI_F;
    if (v <= NEG_PI_F)
        return v + TWO_PI_F;
    return v;
}

/* 0x8005C8B0  Turns gameplay camera `cam` toward its yaw goal
 * G_CAM_DEBUG_YAW.  Without G_TRANSMITTER_ALL (and only while the debug
 * camera flag is set and the camera is not frozen) the goal itself turns by
 * 3 degrees per field in G_CAM_TURN_DIR toward the base yaw of the scroll
 * direction, and the flag clears once it is reached (direction 2 turning
 * down: once it passes -pi, then the goal is the direction-2 yaw).  With
 * G_TRANSMITTER_ALL (not frozen, not G_CAM_FAST_ZOOM) the last three
 * starting yaws are kept in G_CAM_YAW_HIST, CameraTransmitterBlend picks the
 * goal (split 1/3) and the yaw turns toward it by 1.25% of the remaining
 * angle per field (at least 0.25 degree); it snaps to the goal (and the turn
 * direction clears) when it passes it, when it is already there, when the
 * turn direction is 0, or when its sign flipped against the two previous
 * frames. */
void CameraYawFollow(int32_t cam)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    const float k = from_bits(0x3D567750u); /* 3 degrees */
    if (I32(G_TRANSMITTER_ALL) == 0) {
        float y = F32(G_CAM_DEBUG_YAW);
        if (I32(G_DEBUG_CAMERA) == 0 || I32(G_CAMERA_FREEZE) != 0)
            return;
        if (0 < I32(G_CAM_TURN_DIR)) {
            float goal = GPTR(float, G_CAM_DIRECTION_YAW)[I32(G_CAM_DIRECTION)];
            float v = (float)I32(G_FIELDS_THIS_FRAME) * k + y;
            F32(G_CAM_DEBUG_YAW) = v;
            if (y < goal && goal <= v) {
                F32(G_CAM_DEBUG_YAW) = goal;
                I32(G_DEBUG_CAMERA) = 0;
            }
        } else {
            float v = -((float)I32(G_FIELDS_THIS_FRAME) * k - y);
            F32(G_CAM_DEBUG_YAW) = v;
            int32_t dir = I32(G_CAM_DIRECTION);
            if (dir == 2) {
                if (NEG_PI_F < y && v <= NEG_PI_F) {
                    I32(G_DEBUG_CAMERA) = 0;
                    F32(G_CAM_DEBUG_YAW) = GPTR(float, G_CAM_DIRECTION_YAW)[2];
                }
            } else {
                float goal = GPTR(float, G_CAM_DIRECTION_YAW)[dir];
                if (goal < y && v <= goal) {
                    F32(G_CAM_DEBUG_YAW) = goal;
                    I32(G_DEBUG_CAMERA) = 0;
                }
            }
        }
        F32(G_CAM_DEBUG_YAW) = AngleWrap(F32(G_CAM_DEBUG_YAW));
        return;
    }
    gaddr c = cam_rec(cam);
    float *yaw = FV(c + CAM_ANGLES + 4);
    float start = *yaw;
    if (I32(G_CAMERA_FREEZE) != 0 || I32(G_CAM_FAST_ZOOM) != 0)
        return;
    float *h = FV(G_CAM_YAW_HIST);
    float h1 = h[1], h0 = h[0];
    h[0] = start;
    h[2] = h1;
    h[1] = h0;
    CameraTransmitterBlend(cam, from_bits(0x3EAAAAABu)); /* 1/3 */
    float goal = F32(G_CAM_DEBUG_YAW), cur = *yaw;
    float d = __builtin_fabsf(goal - cur);
    if (PI_F < d)
        d = TWO_PI_F - d;
    float step = d * from_bits(0x3C4CCCCDu); /* 0.0125 */
    if (!(from_bits(0x3B8EFA36u) <= step))  /* 0.25 degree */
        step = from_bits(0x3B8EFA36u);
    step = step * (float)I32(G_FIELDS_THIS_FRAME);
    int snap = 0;
    float to = 0.0f;
    if (0 < I32(G_CAM_TURN_DIR) && !(cur == goal)) {
        float v = cur + step;
        *yaw = v;
        float w = wrap_once(v);
        *yaw = w;
        if (w < start) {
            float g = F32(G_CAM_DEBUG_YAW);
            if (start < g || g <= w) {
                snap = 1;
                to = g;
            }
        } else {
            float g = F32(G_CAM_DEBUG_YAW);
            if (w - g < PI_F && g <= w) {
                snap = 1;
                to = g;
            }
        }
    } else if (0 <= I32(G_CAM_TURN_DIR)) {
        snap = 1;
        to = F32(G_CAM_DEBUG_YAW);
    } else if (*yaw == F32(G_CAM_DEBUG_YAW)) {
        snap = 1;
        to = F32(G_CAM_DEBUG_YAW);
    } else {
        float v = *yaw - step;
        *yaw = v;
        float w = wrap_once(v);
        *yaw = w;
        if (start < w) {
            float g = F32(G_CAM_DEBUG_YAW);
            if (g < start || w <= g) {
                snap = 1;
                to = g;
            }
        } else {
            float g = F32(G_CAM_DEBUG_YAW);
            if (g - w < PI_F && w <= g) {
                snap = 1;
                to = g;
            }
        }
    }
    if (snap) {
        *yaw = to;
        I32(G_CAM_TURN_DIR) = 0;
    }
    float y = *yaw;
    if ((0.0f < y && 0.0f < h[1] && h[0] < 0.0f) || (y < 0.0f && h[1] < 0.0f && 0.0f < h[0])) {
        I32(G_CAM_TURN_DIR) = 0;
        *yaw = F32(G_CAM_DEBUG_YAW);
    }
}

/* 0x8005E880  Camera that follows player 0's node (CameraFocusPlayerNext(0),
 * kept in +0xC4; nothing happens without one).  The yaw goal is the heading
 * of the node's facing (atan2 of its +0x1C / +0x24).  State +0x98 (cleared
 * when +0xC4 was empty): 0 sets the angles (roll and pitch 0, yaw the goal)
 * and becomes 1; 1 moves the eye toward the node's centre by up to 1 / 15 of
 * the distance per frame, aiming at it, and once closer than 1 turns the yaw
 * round and becomes 2 with distance 15; 2 turns pitch toward 0 (0.05 per
 * field) and yaw toward the goal (2 degrees per field), -1 once both are
 * there; any other state holds the yaw at the goal (debug turning with game
 * flag 4).  From state 2 on, the eye sits at the node's centre and the
 * look-at point at the distance along the view (moved to that distance when
 * G_CAM_MOVED), and the camera is placed (CameraPlace). */
void CameraPlayerView(int32_t cam)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr c = cam_rec(cam);
    float m[9], v[3], out[3];
    int32_t first = U32(c + CAM_FOLLOW_NODE) == 0;
    gaddr node = CameraFocusPlayerNext(0);
    U32(c + CAM_FOLLOW_NODE) = node;
    if (node == 0 || U32(node) == 0)
        return;
    if (first)
        I32(c + CAM_VIEW_STATE) = 0;
    node = U32(c + CAM_FOLLOW_NODE);
    float goal = gdl_atan2f(F32(node + 0x1C), F32(node + 0x24));
    int32_t st = I32(c + CAM_VIEW_STATE);
    float *ang = FV(c + CAM_ANGLES), *eye = FV(c + CAM_EYE), *at = FV(c + CAM_TARGET);
    if (st == 0 || st == 1) {
        if (st == 0) {
            U32(c + CAM_ANGLES) = 0;
            ang[1] = goal;
            U32(c + CAM_ANGLES + 8) = 0;
            I32(c + CAM_VIEW_STATE) = I32(c + CAM_VIEW_STATE) + 1;
        }
        node = U32(c + CAM_FOLLOW_NODE);
        at[0] = F32(node + 0x38);
        at[1] = F32(node + 0x3C);
        at[2] = F32(node + 0x40);
        float dx = at[0] - eye[0];
        float dy = at[1] - eye[1];
        float dz = at[2] - eye[2];
        float len = sqrt_or_lib(dy * dy + dx * dx + dz * dz);
        if (1.0f <= len) {
            float lim = 15.0f;
            if (len < lim)
                lim = len;
            float s = 1.0f / lim;
            dx = dx * s;
            dy = dy * s;
            dz = dz * s;
            eye[0] = eye[0] + dx;
            eye[1] = eye[1] + dy;
            eye[2] = eye[2] + dz;
            F32(c + CAM_DIST) = dist3(eye, at);
            CameraAimAt(cam, at);
            CameraPlace(cam, at);
        } else {
            ang[1] = AngleSum(ang[1], PI_F);
            I32(G_CAM_MOVED) = 1;
            F32(c + CAM_DIST) = 15.0f;
            I32(c + CAM_VIEW_STATE) = I32(c + CAM_VIEW_STATE) + 1;
        }
    } else if (st == 2) {
        float p = ang[0];
        if (!(p == 0.0f)) {
            float step = (float)I32(G_FIELDS_THIS_FRAME) * from_bits(0x3D4CCCCDu); /* 0.05 */
            if (p < 0.0f) {
                float r = AngleSum(p, step);
                ang[0] = r;
                if (0.0f <= r)
                    ang[0] = 0.0f;
            } else {
                float r = AngleDiff(p, step);
                ang[0] = r;
                if (r <= 0.0f)
                    ang[0] = 0.0f;
            }
        }
        float w = AngleWrap(ang[1] - goal);
        if (!(w == 0.0f)) {
            float step = (float)I32(G_FIELDS_THIS_FRAME) * from_bits(0x3D0EFA36u); /* 2 degrees */
            if (w < 0.0f) {
                float r = AngleSum(ang[1], step);
                ang[1] = r;
                if (0.0f <= AngleWrap(r - goal))
                    ang[1] = goal;
            } else {
                float r = AngleDiff(ang[1], step);
                ang[1] = r;
                if (AngleWrap(r - goal) <= 0.0f)
                    ang[1] = goal;
            }
        }
        if (ang[0] == 0.0f && ang[1] == goal)
            I32(c + CAM_VIEW_STATE) = -1;
    } else {
        if (U32(G_GAME_FLAGS) & 4)
            CameraDebugTurn(cam);
        ang[1] = goal;
        U32(c + CAM_ANGLES + 8) = 0;
    }
    if (I32(c + CAM_VIEW_STATE) == 1)
        return;
    node = U32(c + CAM_FOLLOW_NODE);
    eye[0] = F32(node + 0x38);
    eye[1] = F32(node + 0x3C);
    eye[2] = F32(node + 0x40);
    MatFromAngles(m, FV(c + CAM_ANGLES));
    v[0] = 0.0f;
    v[1] = 0.0f;
    v[2] = F32(c + CAM_DIST);
    MatRotateVec(v, out, m);
    at[0] = eye[0] + out[0];
    at[1] = eye[1] + out[1];
    at[2] = eye[2] + out[2];
    if (I32(G_CAM_MOVED) != 0)
        VecMoveToward(eye, at, F32(c + CAM_DIST));
    CameraPlace(cam, at);
}

/* zero both camera-space steps */
static void clear_steps(gaddr c)
{
    for (uint32_t k = 0; k < 24; k += 4)
        U32(c + CAM_VEL_A + k) = 0;
}
/* look-at velocity and angle offsets cleared (held camera) */
static void clear_motion(gaddr c)
{
    U32(c + CAM_TARGET_VEL) = 0;
    U32(c + CAM_TARGET_VEL + 4) = 0;
    U32(c + CAM_TARGET_VEL + 8) = 0;
    U32(c + CAM_ANGLE_OFS) = 0;
    U32(c + CAM_ANGLE_OFS + 4) = 0;
    U32(c + CAM_ANGLE_OFS + 8) = 0;
}

/* 0x8005ECF8  The gameplay camera (mode 3).  While an edge event holds it
 * (G_CAM_EDGE_KIND set; G_CAM_EDGE_MAX counts down) or nothing is tracked it
 * only keeps its place.  Camera 0 left alone (state +0x98 < 0, no hold, no
 * offset) for 90 fields starts again (state 1, empty look-at history,
 * G_CAM_CED8 = 4, no current transmitter).  With G_TRANSMITTER_ALL the
 * record is saved to camera 5 first (with the turn direction, pitch goal
 * and yaw goal).  CameraYawFollow turns the yaw.  States: 0 puts the look-at
 * point on the eye at distance 1 and settles like state 2; 1 eases in: the
 * look-at point and the eye each move a tenth of the way to where the
 * normal update puts them, until both moved less than 0.3 (then state -1;
 * a frozen camera also ends its hold); with the debug camera above 1 it
 * counts that down instead (a player pressing a button while it is below 45
 * sets it to 1); 2 and up recentre on the focus point (or the drop point
 * without tracked objects), settle the eye and become -1.  State -1, the
 * normal update: the focus point goes through the look-at history, the
 * velocity toward it is limited to the zoom rate (which moves by at most 0.6
 * a frame, or follows the edge blend without a focus item) and capped at
 * the zoom goal 10, the angles, walls and zoom follow, and the camera is
 * placed.  Afterwards, with edge events enabled and G_TRANSMITTER_ALL, when
 * the camera is at its farthest distance (or 80 with a focus item) and a
 * player in state 1 is near the screen border (30 / 30 / 20 / 40 units in),
 * the copy in camera 5 is put back; camera 5 is then switched off. */
static void gameplay_follow(int32_t cam, gaddr frame);
void CameraGameplayFollow(int32_t cam)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    /* the original's frame: when CameraFocusPoint leaves its output unwritten (no level, sub-mode 1) the
     * look-at history receives what that frame holds at sp+0x10 */
    gaddr frame = gdl_guest_frame(0xA8);
    gameplay_follow(cam, frame);
    gdl_guest_frame_release();
}
static void gameplay_follow(int32_t cam, gaddr frame)
{
    gaddr c = cam_rec(cam);
    float *eye = FV(c + CAM_EYE), *at = FV(c + CAM_TARGET), *vel = FV(c + CAM_TARGET_VEL);
    if (I32(G_CAM_EDGE_KIND) != 0) {
        clear_motion(c);
        I32(G_CAM_EDGE_MAX) = I32(G_CAM_EDGE_MAX) - I32(G_FIELDS_THIS_FRAME);
        CameraPlace(cam, at);
        return;
    }
    if (I32(G_CAM_TRACKED_COUNT) == 0) {
        clear_motion(c);
        CameraPlace(cam, at);
        return;
    }
    if (I32(G_CAMERA_CEE8) == 0 && I32(G_CAMERA_FREEZE) == 0 && I32(G_CAMERA_FREEZE2) == 0 && cam == 0 &&
        I32(c + CAM_VIEW_STATE) < 0 && I32(G_CAM_OFS_USED) == 0) {
        int32_t t = I32(G_CAM_IDLE_TIME) + I32(G_FIELDS_THIS_FRAME);
        I32(G_CAM_IDLE_TIME) = t;
        if (!(t < 0x5A)) {
            I32(c + CAM_VIEW_STATE) = 1;
            I32(G_CAM_TARGET_HIST_N) = 0;
            I32(G_CAM_CED8) = 4;
            I32(G_TRANSMITTER_CT) = -1;
            I32(G_CAM_IDLE_TIME) = 0;
        }
    } else {
        I32(G_CAM_IDLE_TIME) = 0;
    }
    float saved_yaw = 0.0f, saved_pitch = 0.0f, saved_dir = 0.0f;
    if (I32(G_TRANSMITTER_ALL) != 0) {
        CameraCopyIndex(cam, 5);
        saved_dir = (float)I32(G_CAM_TURN_DIR);
        saved_pitch = F32(G_CAM_PITCH_GOAL);
        saved_yaw = F32(G_CAM_DEBUG_YAW);
    }
    CameraYawFollow(cam);
    int32_t st = I32(c + CAM_VIEW_STATE);
    if (0 <= st) {
        int32_t moving = 2;
        if (st == 1) {
            int32_t dbg = I32(G_DEBUG_CAMERA);
            if (dbg < 2) {
                float e0[3] = { eye[0], eye[1], eye[2] };
                float t0[3] = { at[0], at[1], at[2] };
                CameraUpdateAngles(cam, 1);
                CameraFocusPoint(cam, at);
                int32_t frozen = I32(G_CAMERA_FREEZE);
                U32(c + CAM_TARGET_VEL) = 0;
                U32(c + CAM_TARGET_VEL + 4) = 0;
                U32(c + CAM_TARGET_VEL + 8) = 0;
                if (frozen == 0)
                    CameraAvoidWalls(cam);
                if (CameraZoomStep(cam) == 0)
                    return;
                if (I32(G_CAM_MOVED) != 0)
                    VecMoveToward(at, eye, F32(c + CAM_DIST));
                clear_steps(c);
                float dx = at[0] - t0[0];
                float dy = at[1] - t0[1];
                float dz = at[2] - t0[2];
                float len_at = sqrt_or_lib(dy * dy + dx * dx + dz * dz);
                const float tenth = from_bits(0x3DCCCCCDu); /* 0.1 */
                dx = dx * tenth;
                dy = dy * tenth;
                dz = dz * tenth;
                at[0] = t0[0] + dx;
                at[1] = t0[1] + dy;
                at[2] = t0[2] + dz;
                dx = eye[0] - e0[0];
                dy = eye[1] - e0[1];
                dz = eye[2] - e0[2];
                float len_eye = sqrt_or_lib(dy * dy + dx * dx + dz * dz);
                const float small = from_bits(0x3E99999Au); /* 0.3 */
                if (!(small <= len_at))
                    moving = st;
                if (len_eye < small)
                    moving = moving - 1;
                dx = dx * tenth;
                dy = dy * tenth;
                dz = dz * tenth;
                eye[0] = e0[0] + dx;
                eye[1] = e0[1] + dy;
                eye[2] = e0[2] + dz;
                CameraPlace(cam, at);
            } else {
                int32_t v = dbg - I32(G_FIELDS_THIS_FRAME);
                I32(G_DEBUG_CAMERA) = v;
                if (v < 2)
                    I32(G_DEBUG_CAMERA) = st;
                if (I32(G_DEBUG_CAMERA) < 0x2D)
                    for (int32_t i = 0; i < 4; i++) {
                        int32_t s = I32(G_PLAYERS + (uint32_t)i * PLAYER_STRIDE + PL_STATE);
                        if (s == 1 && (U32(G_PLAYER_SWITCHES_RAW + 4u * (uint32_t)i) & 0x4AA) != 0)
                            I32(G_DEBUG_CAMERA) = s;
                    }
            }
            if (moving == 0) {
                I32(c + CAM_VIEW_STATE) = -1;
                if (I32(G_CAMERA_FREEZE) != 0) {
                    CameraOverlayClear();
                    I32(G_CAMERA_FREEZE) = 0;
                    I32(G_DEBUG_CAMERA) = 0;
                    for (int32_t i = 0; i < 4; i++) {
                        gaddr p = G_PLAYERS + (uint32_t)i * PLAYER_STRIDE;
                        if (I32(p + PL_STATE) == 1)
                            I32(p + PL_HOLD_STATE) = 4;
                    }
                }
            }
        } else {
            if (st == 0) {
                at[0] = eye[0];
                at[1] = eye[1];
                at[2] = eye[2];
                F32(c + CAM_DIST) = 1.0f;
            } else {
                CameraUpdateAngles(cam, 1);
                if (0 < I32(G_CAM_TRACKED_COUNT)) {
                    CameraFocusPoint(cam, at);
                } else {
                    const float *d = FV(G_LOCATOR7_POS_A);
                    float x, y, z;
                    at[0] = d[0];
                    x = at[0];
                    at[1] = d[1];
                    y = at[1];
                    F32(c + CAM_DBG_POINT_A) = x;
                    z = d[2];
                    at[2] = z;
                    F32(c + CAM_DBG_POINT_B) = x;
                    F32(c + CAM_DBG_POINT_A + 4) = y;
                    F32(c + CAM_DBG_POINT_B + 4) = y;
                    F32(c + CAM_DBG_POINT_A + 8) = z;
                    F32(c + CAM_DBG_POINT_B + 8) = z;
                }
                U32(c + CAM_TARGET_VEL) = 0;
                U32(c + CAM_TARGET_VEL + 4) = 0;
                U32(c + CAM_TARGET_VEL + 8) = 0;
            }
            CameraUpdateAngles(cam, 1);
            CameraAvoidWalls(cam);
            clear_steps(c);
            VecMoveToward(at, eye, F32(c + CAM_DIST));
            CameraPlace(cam, at);
            CameraIntegrate(cam, 0);
            I32(G_CAM_ZOOM_STATE) = 0;
            I32(c + CAM_VIEW_STATE) = -1;
        }
        if (0 <= I32(c + CAM_VIEW_STATE))
            return;
    }
    /* state -1: the normal update */
    int32_t near_edge = 0;
    float *p = FV(frame + 0x10);
    CameraFocusPoint(cam, p);
    CameraTargetHistoryPush(p);
    vel[0] = p[0] - at[0];
    vel[1] = p[1] - at[1];
    vel[2] = p[2] - at[2];
    if (CameraZoomStep(cam) == 0)
        return;
    float speed = sqrt_or_lib(vel[1] * vel[1] + vel[0] * vel[0] + vel[2] * vel[2]);
    F32(G_CAM_ZOOM_RATE_PREV) = F32(G_CAM_ZOOM_RATE);
    CameraSetZoomGoal(16.0f, 24.5f);
    if (I32(G_CAMERA_FOCUS_ITEM) < 0 && 1.0f <= F32(G_CAM_EDGE_T)) {
        float r = F32(G_CAM_EDGE_T) * (float)I32(G_FIELDS_THIS_FRAME);
        F32(G_CAM_ZOOM_GOAL) = 10.0f;
        F32(G_CAM_ZOOM_RATE) = r;
    } else {
        float old = F32(G_CAM_ZOOM_RATE_PREV), rate = F32(G_CAM_ZOOM_RATE);
        const float most = from_bits(0x3F19999Au); /* 0.6 */
        if (old < rate) {
            if (most < rate - old)
                F32(G_CAM_ZOOM_RATE) = old + most;
        } else if (most < old - rate) {
            F32(G_CAM_ZOOM_RATE) = old - most;
        }
    }
    float rate = F32(G_CAM_ZOOM_RATE);
    if (rate <= speed) {
        float cap = F32(G_CAM_ZOOM_GOAL);
        if (!(speed <= cap))
            speed = cap;
        float s = rate / speed;
        vel[0] = vel[0] * s;
        vel[1] = vel[1] * s;
        vel[2] = vel[2] * s;
    }
    float nx = at[0] + vel[0], ny = at[1] + vel[1], nz = at[2] + vel[2];
    at[0] = nx;
    at[1] = ny;
    at[2] = nz;
    CameraUpdateAngles(cam, 0);
    CameraAvoidWalls(cam);
    int32_t moved = I32(G_CAM_MOVED);
    clear_steps(c);
    if (moved != 0)
        VecMoveToward(at, eye, F32(c + CAM_DIST));
    CameraPlace(cam, at);
    if (U32(G_CAM_EDGE_ENABLE) == 0 || (U32(G_GAME_FLAGS) & 0x20) != 0 || I32(G_TRANSMITTER_ALL) == 0)
        return;
    float d = F32(c + CAM_DIST);
    if (!(F32(G_CAM_DIST_MAX) <= d && I32(G_CAMERA_FOCUS_ITEM) < 0)) {
        if (!(80.0f <= d) || I32(G_CAMERA_FOCUS_ITEM) < 0)
            return;
    }
    if (I32(G_CAMERA_CEE8) != 0 && F32(G_CAM_DEBUG_YAW) == saved_yaw)
        return;
    for (int32_t i = 0; i < 4; i++) {
        gaddr pl = G_PLAYERS + (uint32_t)i * PLAYER_STRIDE;
        float sx, sy;
        if (I32(pl + PL_STATE) != 1)
            continue;
        CamWorldToScreen(0, &sx, &sy, FV(pl + PL_SCREEN_POINT));
        if (sx < (float)(I32(G_SCREEN_LEFT) + 0x1E) || (float)(I32(G_SCREEN_RIGHT) - 0x1E) < sx ||
            (float)(I32(G_SCREEN_BOTTOM) - 0x14) < sy || sy < (float)(I32(G_SCREEN_TOP) + 0x28))
            near_edge = 1;
    }
    if (near_edge) {
        CameraCopyIndex(5, cam);
        I32(G_CAM_TURN_DIR) = (int32_t)saved_dir;
        F32(G_CAM_PITCH_GOAL) = saved_pitch;
        F32(G_CAM_DEBUG_YAW) = saved_yaw;
    }
    gaddr c5 = cam_rec(5);
    CameraSetModes(5, 0, I32(c5 + CAM_SUBMODE));
    U32(c5 + CAM_ACTIVE) = 0;
}

/* 0x8005B700  Camera 0 walks along the milestones (attract view): the eye
 * moves 0.1 per field along the heading +0xB0, its height then follows the
 * floor (4.5 above it); within 1.5 of milestone +0xA0 (2-D distance) the next
 * one is picked (MilestoneFindNext, at most 10 degrees off); when there is
 * none (the same index back) G_CAM_WALK_END counts the fields.  While that
 * is non-zero the eye stays where it was; otherwise the heading turns toward
 * the milestone, the yaw follows by one degree per field and the look-at
 * point is put at the distance along the view.  Then the camera is placed. */
void CameraMilestoneWalk(int32_t cam)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gaddr c = cam_rec(cam);
    float m[9], v[3], out[3];
    if (cam != 0)
        return;
    float *eye = FV(c + CAM_EYE), *at = FV(c + CAM_TARGET);
    float saved[3] = { eye[0], eye[1], eye[2] };
    float dx = gdl_sinf(F32(c + CAM_WALK_HEADING));
    float dy = 0.0f;
    float dz = gdl_cosf(F32(c + CAM_WALK_HEADING));
    const float tenth = from_bits(0x3DCCCCCDu); /* 0.1 */
    float k = (float)I32(G_FIELDS_THIS_FRAME) * tenth;
    dx = dx * k;
    dy = dy * k;
    dz = dz * k;
    eye[0] = eye[0] + dx;
    eye[1] = eye[1] + dy;
    eye[2] = eye[2] + dz;
    eye[1] = CollFloorHeight(c + CAM_EYE, eye[1] - 4.5f, tenth, 0) + 4.5f;
    gaddr ms = G_MILESTONES + (uint32_t)I32(c + CAM_WALK_MILESTONE) * MILESTONE_STRIDE;
    float mx = F32(ms + 0x28) - eye[0];
    float my = F32(ms + 0x2C) - eye[1];
    (void)my;
    float mz = F32(ms + 0x30) - eye[2];
    if (ApproxLength2D(mx, mz) <= 1.5f) {
        int32_t old = I32(c + CAM_WALK_MILESTONE);
        int32_t next = MilestoneFindNext(old, from_bits(0x3E32B8C3u)); /* 10 degrees */
        I32(c + CAM_WALK_MILESTONE) = next;
        if (old == next)
            I32(G_CAM_WALK_END) = I32(G_CAM_WALK_END) + I32(G_FIELDS_THIS_FRAME);
    }
    if (I32(G_CAM_WALK_END) != 0) {
        eye[0] = saved[0];
        eye[1] = saved[1];
        eye[2] = saved[2];
    } else {
        ms = G_MILESTONES + (uint32_t)I32(c + CAM_WALK_MILESTONE) * MILESTONE_STRIDE;
        float h = HeadingTo(FV(ms + 0x28), eye);
        F32(c + CAM_WALK_HEADING) = h;
        F32(c + CAM_ANGLES + 4) = CameraTurnToward1(F32(c + CAM_ANGLES + 4), h);
        MatFromAngles(m, FV(c + CAM_ANGLES));
        v[0] = 0.0f;
        v[1] = 0.0f;
        v[2] = F32(c + CAM_DIST);
        MatRotateVec(v, out, m);
        at[0] = eye[0] + out[0];
        at[1] = eye[1] + out[1];
        at[2] = eye[2] + out[2];
        VecMoveToward(eye, at, F32(c + CAM_DIST));
    }
    CameraPlace(cam, at);
}

/* 0x8005BC30  Camera 0 in game states 0x400C / 0x4012 / 0x4017: the yaw
 * turns toward +0xB0 (CameraYawToward); with game flag 4 the two offsets of
 * CameraFromOffsets are shown and edited on the switch edges of ports 1 (eye
 * offset) and 2 (look-at offset): 0x02 / 0x08 add / subtract 0.1 to x and
 * set z to the same value, 0x400 / 0x200 add / subtract 0.1 to y (only an
 * exact match of the bits 0x60A counts).  Then CameraFromOffsets. */
void CameraOffsetsEdit(int32_t cam)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr c = cam_rec(cam);
    if (cam != 0)
        return;
    int32_t gs = I32(G_GAME_STATE);
    if (gs != 0x400C && gs != 0x4012 && gs != 0x4017)
        return;
    F32(c + CAM_ANGLES + 4) = CameraYawToward(c, F32(c + CAM_WALK_HEADING));
    if (U32(G_GAME_FLAGS) & 4) {
        const float tenth = from_bits(0x3DCCCCCDu); /* 0.1 */
        gaddr frame = gdl_guest_frame(0x30);
        float *e = FV(G_CAM_EYE_OFS), *a = FV(G_CAM_AT_OFS);
        U32(frame + 0x10) = STR_CAM_EYE_OFS;
        F32(frame + 0x14) = e[0];
        F32(frame + 0x18) = e[1];
        TextPrintf(0x28, 0x46, 1, 0xFFFFFF, STR_CAM_EYE_OFS);
        U32(frame + 0x10) = STR_CAM_AT_OFS;
        F32(frame + 0x14) = a[0];
        F32(frame + 0x18) = a[1];
        TextPrintf(0x28, 0x50, 1, 0xFFFFFF, STR_CAM_AT_OFS);
        gdl_guest_frame_release();
        switch (U32(G_PLAYER_REPEAT + 4) & 0x60A) {
        case 2: e[0] = e[0] + tenth; e[2] = e[0]; break;
        case 8: e[0] = e[0] - tenth; e[2] = e[0]; break;
        case 0x400: e[1] = e[1] + tenth; break;
        case 0x200: e[1] = e[1] - tenth; break;
        default: break;
        }
        switch (U32(G_PLAYER_REPEAT + 8) & 0x60A) {
        case 2: a[0] = a[0] + tenth; a[2] = a[0]; break;
        case 8: a[0] = a[0] - tenth; a[2] = a[0]; break;
        case 0x400: a[1] = a[1] + tenth; break;
        case 0x200: a[1] = a[1] - tenth; break;
        default: break;
        }
    }
    CameraFromOffsets();
}

/* moves p toward goal: by the whole difference scaled by fields / min(len, 20) (at most 1) once the
 * difference is at least 0.3, else by the whole difference; returns 1 when it was at least 0.3 */
static int ease_toward(float *p, const float *goal)
{
    float d[3];
    d[0] = goal[0] - p[0];
    d[1] = goal[1] - p[1];
    d[2] = goal[2] - p[2];
    float len = sqrt_or_lib(d[1] * d[1] + d[0] * d[0] + d[2] * d[2]);
    int far = from_bits(0x3E99999Au) <= len; /* 0.3 */
    if (far) {
        if (!(len <= 20.0f))
            len = 20.0f;
        float t = (float)I32(G_FIELDS_THIS_FRAME) / len;
        if (!(t <= 1.0f))
            t = 1.0f;
        d[0] = d[0] * t;
        d[1] = d[1] * t;
        d[2] = d[2] * t;
    }
    p[0] = p[0] + d[0];
    p[1] = p[1] + d[1];
    p[2] = p[2] + d[2];
    return far;
}

/* 0x800597EC  The level-title hold of camera 2 (cameras other than 2 keep
 * holding: -1).  The debug-camera counter G_DEBUG_CAMERA, from 3 up, counts
 * down by the fields (not below 2), and a player in state 1 pressing a button
 * (latched bits 0x4AA) below 45 sets it to 2; it drives the title overlay
 * (G_CAM_TITLE_TIME, CameraTitleScroll).  At 2 any player in state 1 sets it
 * to 1; when it was at least 2 it must now be 1 (else the hold goes on), and
 * the players in state 1 get +0x8C8 = 4.  At 1 the eye and the look-at point
 * ease toward camera 0's; once both are within 0.3 the overlay is removed and
 * the hold kind becomes the level box byte +0x25: not negative, camera 2 goes
 * to mode / sub-mode 2 and the freeze to 2 (-1: the hold goes on); negative,
 * the hold ends: +0x8EE of every player cleared, the freeze, the debug camera
 * and the drawn camera back to 0, camera 2 to mode 0 and unused (game flag
 * bit 0 copied into G_GAME_FLAGS_RAW), and 0 is returned. */
int32_t CameraTitleHold(int32_t cam)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    gaddr c = cam_rec(cam);
    if (cam != 2)
        return -1;
    int32_t old = I32(G_DEBUG_CAMERA);
    if (3 <= old) {
        int32_t v = old - I32(G_FIELDS_THIS_FRAME);
        I32(G_DEBUG_CAMERA) = v;
        if (v < 2)
            I32(G_DEBUG_CAMERA) = cam;
        if (I32(G_DEBUG_CAMERA) < 0x2D)
            for (int32_t i = 0; i < 4; i++)
                if (I32(G_PLAYERS + (uint32_t)i * PLAYER_STRIDE + PL_STATE) == 1 &&
                    (U32(G_PLAYER_SWITCHES_RAW + 4u * (uint32_t)i) & 0x4AA) != 0)
                    I32(G_DEBUG_CAMERA) = 2;
    }
    I32(G_CAM_TITLE_TIME) = I32(G_DEBUG_CAMERA);
    CameraTitleScroll();
    if (I32(G_DEBUG_CAMERA) == 2)
        for (int32_t i = 0; i < 4; i++) {
            int32_t s = I32(G_PLAYERS + (uint32_t)i * PLAYER_STRIDE + PL_STATE);
            if (s == 1)
                I32(G_DEBUG_CAMERA) = s;
        }
    if (2 <= old) {
        if (I32(G_DEBUG_CAMERA) != 1)
            return -1;
        for (int32_t i = 0; i < 4; i++) {
            gaddr p = G_PLAYERS + (uint32_t)i * PLAYER_STRIDE;
            if (I32(p + PL_STATE) == 1)
                I32(p + PL_HOLD_STATE) = 4;
        }
    }
    if (I32(G_DEBUG_CAMERA) != 1)
        return -1;
    int moving = ease_toward(FV(c + CAM_EYE), FV(G_GAME_CAMERAS + CAM_EYE));
    moving += ease_toward(FV(c + CAM_TARGET), FV(G_GAME_CAMERAS + CAM_TARGET));
    if (0 < moving)
        return -1;
    gaddr box = U32(U32(G_LEVEL_INFO) + LEVEL_BOX);
    CameraOverlayClear();
    int32_t kind = GVAR(int8_t, box + 0x25);
    I32(G_CAM_HOLD_KIND) = kind;
    if (0 <= kind) {
        I32(G_CAM_CF0C) = 0;
        I32(G_CAMERA_FREEZE) = 2;
        CameraSetModes(cam, 2, 2);
        I32(G_CUR_CAMERA) = 0;
        return -1;
    }
    for (int32_t i = 3; i >= 0; i--)
        GVAR(int16_t, G_PLAYERS + (uint32_t)i * PLAYER_STRIDE + PL_8EE) = 0;
    I32(G_CAMERA_FREEZE) = 0;
    I32(G_DEBUG_CAMERA) = 0;
    I32(G_CUR_CAMERA) = 0;
    CameraSetModes(cam, 0, I32(c + CAM_SUBMODE));
    uint32_t f = U32(G_GAME_FLAGS) & 1;
    U32(c + CAM_ACTIVE) = 0;
    if (f != 0)
        U32(G_GAME_FLAGS_RAW) = U32(G_GAME_FLAGS_RAW) | 1;
    return 0;
}

/* the debug pan and zoom of the follow tail (game flag 4, not G_STEP_LOCK) */
static int debug_flags(void) { return (U32(G_GAME_FLAGS) & 4) != 0 && U32(G_STEP_LOCK) == 0; }

/* look at the look-at point from the eye (pulled to the distance when moved), pitch mirrored, and place */
static void follow_tail(int32_t cam, gaddr c)
{
    if (I32(G_CAM_MOVED) != 0)
        VecMoveToward(FV(c + CAM_TARGET), FV(c + CAM_EYE), F32(c + CAM_DIST));
    CameraAimAt(cam, FV(c + CAM_TARGET));
    F32(c + CAM_ANGLES) = -F32(c + CAM_ANGLES);
    CameraPlace(cam, FV(c + CAM_TARGET));
}

/* the eye distance becomes the distance from the look-at point */
static void dist_from_eye(gaddr c)
{
    float dx = F32(c + CAM_EYE) - F32(c + CAM_TARGET);
    float dy = F32(c + CAM_EYE + 4) - F32(c + CAM_TARGET + 4);
    float dz = F32(c + CAM_EYE + 8) - F32(c + CAM_TARGET + 8);
    F32(c + CAM_DIST) = sqrt_or_lib(dy * dy + dx * dx + dz * dz);
}

static void follow_apply(int32_t cam, gaddr frame);

/* 0x8005F88C  One frame of camera `cam` by mode (+0xBC) and sub-mode
 * (+0xC8).  Dead links in +0xC4 / +0xE8 (pointing at a zero word) are
 * cleared first.  Mode 0 switches the camera off.
 * Sub-mode 0: modes 1, 2, 6 aim once (state +0x98 0: turned round, then -1)
 * and take the debug controls (turn, and walk / roll outside mode 2), with
 * the milestone walk in game state 0x8008 while G_ATR_DEMO_MARKERS is set;
 * mode 4 is CameraPlayerView; mode 5 moves the look-at point with the eye
 * under the debug walk (orbit path in 0x8008, debug pan / zoom) and aims.
 * Sub-modes 1 .. 10: mode 3 and 7 .. 12 are CameraGameplayFollow; modes 1,
 * 2, 6 run the scripted views of the game state (orbit path 0x8008, back
 * off 0x8007, offsets 0x400C / 0x4012 / 0x4017), then a hold (freeze: hold
 * end or the title hold, which may end the frame) or the focus point, and
 * except in mode 2 of the scripted states recompute the distance and aim
 * (pitch mirrored); mode 4 puts the eye on player 0's node and looks at the
 * focus record (sub-modes 3, 5 .. 9) or the focus point (2), turned round;
 * mode 5 zooms out to 15 (state 0), follows the focus point at most
 * 0.3 x fields per frame (capped by distance 12), runs the orbit path
 * (0x8008) or orbit view (0x400F) and aims.  Other sub-modes do nothing. */
void CameraFollowApply(int32_t cam)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    /* the original's frame: CameraFocusPoint may leave the point at sp+0x20 unwritten (sub-mode 1) */
    gaddr frame = gdl_guest_frame(0x40);
    follow_apply(cam, frame);
    gdl_guest_frame_release();
}
static void follow_apply(int32_t cam, gaddr frame)
{
    gaddr c = cam_rec(cam);
    float *eye = FV(c + CAM_EYE), *at = FV(c + CAM_TARGET);
    int32_t sub = I32(c + CAM_SUBMODE);
    if (U32(c + CAM_FOLLOW_NODE) != 0 && U32(U32(c + CAM_FOLLOW_NODE)) == 0)
        U32(c + CAM_FOLLOW_NODE) = 0;
    if (U32(c + CAM_FOCUS_REC) != 0 && U32(U32(c + CAM_FOCUS_REC)) == 0)
        U32(c + CAM_FOCUS_REC) = 0;
    int32_t gs;
    if (sub == 0) {
        uint32_t mode = U32(c + CAM_MODE);
        if (mode >= 12)
            return;
        switch (mode) {
        case 0:
            U32(c + CAM_ACTIVE) = 0;
            return;
        case 1: case 2: case 6:
            if (I32(c + CAM_VIEW_STATE) == 0) {
                CameraAimAt(cam, at);
                F32(c + CAM_ANGLES + 4) = AngleSum(F32(c + CAM_ANGLES + 4), PI_F);
                I32(c + CAM_VIEW_STATE) = -1;
            }
            if ((U32(G_GAME_FLAGS) & 4) != 0 && U32(G_STEP_LOCK) == 0) {
                CameraDebugTurn(cam);
                if (I32(c + CAM_MODE) != 2) {
                    U32(c + CAM_VEL_A) = 0;
                    U32(c + CAM_VEL_A + 4) = 0;
                    U32(c + CAM_VEL_A + 8) = 0;
                    CameraDebugWalk(cam);
                    CameraDebugRoll(cam);
                }
            }
            if (I32(G_GAME_STATE) == 0x8008 && I32(G_ATR_DEMO_MARKERS) != 0)
                CameraMilestoneWalk(cam);
            return;
        case 4:
            CameraPlayerView(cam);
            return;
        case 5: {
            if (I32(c + CAM_VIEW_STATE) == 0)
                I32(c + CAM_VIEW_STATE) = -1;
            float s0 = eye[0], s1 = eye[1], s2 = eye[2];
            if (debug_flags()) {
                U32(c + CAM_VEL_A) = 0;
                U32(c + CAM_VEL_A + 4) = 0;
                U32(c + CAM_VEL_A + 8) = 0;
                CameraDebugWalk(cam);
            }
            float dx = eye[0] - s0;
            float dy = eye[1] - s1;
            float dz = eye[2] - s2;
            at[0] = at[0] + dx;
            at[1] = at[1] + dy;
            at[2] = at[2] + dz;
            if (I32(G_GAME_STATE) == 0x8008)
                gdl_call_i4(FN_CAM_ORBIT_PATH, (uint32_t)cam, 0, 0, 0);
            if (debug_flags()) {
                CameraDebugPan(cam);
                CameraDebugZoom(cam);
            }
            follow_tail(cam, c);
            return;
        }
        default:
            return;
        }
    }
    if (sub < 0 || 11 <= sub)
        return;
    uint32_t mode = U32(c + CAM_MODE);
    if (mode >= 13)
        return;
    switch (mode) {
    case 0:
        U32(c + CAM_ACTIVE) = 0;
        return;
    case 3: case 7: case 8: case 9: case 10: case 11: case 12:
        CameraGameplayFollow(cam);
        return;
    case 5: {
        if (I32(c + CAM_VIEW_STATE) == 0) {
            float d = F32(c + CAM_DIST);
            if (d < 15.0f) {
                float g = (15.0f - d) * from_bits(0x3DAAAAAAu); /* 1/12 */
                if (!(from_bits(0x3E19999Au) <= g))             /* 0.15 */
                    g = from_bits(0x3E19999Au);
                float nd = g * (float)I32(G_FIELDS_THIS_FRAME) + d;
                F32(c + CAM_DIST) = nd;
                if (15.0f <= nd)
                    F32(c + CAM_DIST) = 15.0f;
                I32(G_CAM_MOVED) = 1;
            }
            if (15.0f <= F32(c + CAM_DIST))
                I32(c + CAM_VIEW_STATE) = -1;
        }
        float *p = FV(frame + 0x20), *vel = FV(c + CAM_TARGET_VEL);
        CameraFocusPoint(cam, p);
        vel[0] = p[0] - at[0];
        vel[1] = p[1] - at[1];
        vel[2] = p[2] - at[2];
        float len = sqrt_or_lib(vel[1] * vel[1] + vel[0] * vel[0] + vel[2] * vel[2]);
        float lim = (float)I32(G_FIELDS_THIS_FRAME) * from_bits(0x3E99999Au); /* 0.3 */
        if (lim <= len) {
            float s = 12.0f;
            if (len <= s)
                s = len;
            float k = lim / s;
            float vx = vel[0] * k, vy = vel[1] * k;
            float ex = eye[0] + vx;
            vel[0] = vx;
            vel[1] = vy;
            float ey = eye[1] + vel[1];
            float vz = vel[2] * k;
            float ez = eye[2] + vz;
            vel[2] = vz;
            float tx = at[0] + vel[0], ty = at[1] + vel[1], tz = at[2] + vel[2];
            eye[0] = ex;
            eye[1] = ey;
            eye[2] = ez;
            at[0] = tx;
            at[1] = ty;
            at[2] = tz;
        } else {
            float ex = eye[0] + vel[0], ey = eye[1] + vel[1], ez = eye[2] + vel[2];
            eye[0] = ex;
            eye[1] = ey;
            eye[2] = ez;
            at[0] = p[0];
            at[1] = p[1];
            at[2] = p[2];
        }
        gs = I32(G_GAME_STATE);
        if (gs == 0x8008)
            gdl_call_i4(FN_CAM_ORBIT_PATH, (uint32_t)cam, 0, 0, 0);
        else if (gs == 0x400F)
            CameraOrbitView(cam);
        if (debug_flags()) {
            U32(c + CAM_VEL_A) = 0;
            U32(c + CAM_VEL_A + 4) = 0;
            U32(c + CAM_VEL_A + 8) = 0;
            CameraDebugPan(cam);
            CameraDebugZoom(cam);
        }
        follow_tail(cam, c);
        return;
    }
    case 4: {
        if (I32(c + CAM_VIEW_STATE) == 0)
            I32(c + CAM_VIEW_STATE) = -1;
        gaddr node = CameraFocusPlayerNext(0);
        U32(c + CAM_FOLLOW_NODE) = node;
        if (node != 0 && U32(node) != 0) {
            eye[0] = F32(node + 0x38);
            eye[1] = F32(node + 0x3C);
            eye[2] = F32(node + 0x40);
        }
        if (sub == 3 || sub == 5 || sub == 6 || sub == 7 || sub == 8 || sub == 9) {
            gaddr f = U32(c + CAM_FOCUS_REC);
            if (f != 0) {
                at[0] = F32(f + 0x38);
                at[1] = F32(f + 0x3C);
                at[2] = F32(f + 0x40);
            }
        } else if (sub == 2) {
            CameraFocusPoint(cam, at);
        }
        CameraAimAt(cam, at);
        F32(c + CAM_ANGLES + 4) = AngleSum(F32(c + CAM_ANGLES + 4), PI_F);
        dist_from_eye(c);
        CameraPlace(cam, at);
        return;
    }
    case 1: case 2: case 6:
        break;
    default:
        return;
    }
    /* modes 1, 2, 6 */
    if (I32(c + CAM_VIEW_STATE) == 0)
        I32(c + CAM_VIEW_STATE) = -1;
    gs = I32(G_GAME_STATE);
    if (gs == 0x8008)
        gdl_call_i4(FN_CAM_ORBIT_PATH, (uint32_t)cam, 0, 0, 0);
    else if (gs == 0x8007)
        CameraBackOff(cam);
    else if (gs == 0x400C || gs == 0x4012 || gs == 0x4017)
        CameraOffsetsEdit(cam);
    int skip_scripted_check = 0;
    if (I32(G_CAMERA_FREEZE) != 0) {
        if (0 <= I32(G_CAM_HOLD_KIND)) {
            if (CameraHoldEnd(cam) == 0)
                return;
        } else if (CameraTitleHold(cam) == 0) {
            return;
        }
    } else {
        CameraFocusPoint(cam, at);
        if ((U32(G_GAME_FLAGS) & 4) != 0 && U32(G_STEP_LOCK) == 0) {
            if (I32(G_GAME_STATE) == 0x8008) {
                skip_scripted_check = 1;
            } else if (I32(c + CAM_MODE) == 1) {
                U32(c + CAM_VEL_A) = 0;
                U32(c + CAM_VEL_A + 4) = 0;
                U32(c + CAM_VEL_A + 8) = 0;
                CameraDebugWalk(cam);
                CameraDebugPan(cam);
            }
        }
    }
    gs = I32(G_GAME_STATE);
    if (skip_scripted_check || gs == 0x8008 || gs == 0x400C || gs == 0x4012 || gs == 0x4017) {
        if (I32(c + CAM_MODE) == 2) {
            CameraPlace(cam, at);
            return;
        }
    }
    dist_from_eye(c);
    I32(G_CAM_MOVED) = 1;
    if ((U32(G_GAME_FLAGS) & 4) != 0 && U32(G_STEP_LOCK) == 0) {
        gs = I32(G_GAME_STATE);
        if (gs != 0x8008 && gs != 0x8007 && gs != 0x400A)
            CameraDebugZoom(cam);
    }
    if (I32(G_CAM_MOVED) != 0)
        VecMoveToward(at, eye, F32(c + CAM_DIST));
    CameraAimAt(cam, at);
    F32(c + CAM_ANGLES) = -F32(c + CAM_ANGLES);
    CameraPlace(cam, at);
}
