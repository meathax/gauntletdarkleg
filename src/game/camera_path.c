/* Module "camera": the scripted path camera of game state 0x8008 (the attract fly-through).  See camera.h. */
#include <stdint.h>
#include "gdl_guest.h"
#include "gdl_fp.h"
#include "camera.h"
#include "math/gdl_math.h"
#include "libm/gdl_libm.h"

#define I32(a) GVAR(int32_t, a)
#define F32(a) GVAR(float, a)
#define FV(a) GPTR(float, a)

static float from_bits(uint32_t u) { return gdl_bits_float(u); }
#define PI_F from_bits(0x40490FDBu)
#define TWO_PI_F from_bits(0x40C90FDBu)
#define NEG_PI_F from_bits(0xC0490FDBu)
#define STEP_MAX from_bits(0x3C0EFA36u)  /* 0.5 degree per field: the fastest turn rate */
#define STEP_ADD from_bits(0x3A64C389u)  /* 0.05 degree per field: the rate changes by this each field */

#define G_PATH_MODE 0x8019256Cu        /* int32 [C]: 0 look at the level, 1 orbit the eye, else follow the transmitters (set by CameraInitAll) */
#define G_PATH_TIME 0x80192570u        /* int32 [C]: fields of the path left (CameraInitAll sets 0x708 / 0x5DC) */
#define G_PATH_PITCH_RATE 0x80192574u  /* float [C]: pitch turn rate toward the destination pitch */
#define G_PATH_YAW_RATE 0x80192578u    /* float [C]: yaw turn rate toward the destination heading */
#define G_PATH_PITCH 0x8019257Cu       /* float [C]: pitch of the path (copy of G_CAM_DEST_PITCH at the start) */
#define G_PATH_YAW 0x80192580u         /* float [C]: heading of the path */
#define G_PATH_DIRECT 0x8021D498u      /* int32 [C]: non-zero: the camera takes the path pitch and heading directly */
#define CAM_ANGLE_ZERO 0x088u          /* float[3] (CAM_ANGLE_OFS): cleared */
#define CAM_STEP_LIMIT 0x0B0u          /* float [C]: distance the eye distance settles to (mode 0) */
#define CAM_EYE_Y_LOW 0x0B4u           /* float [C]: lowest eye height without a downward step */
#define CAM_EYE_Y_HIGH 0x0B8u          /* float [C]: highest eye height */

/* sqrt.s, falling back to the library sqrtf when the instruction gives a NaN */
static float sqrt_or_lib(float x)
{
    float d = __builtin_sqrtf(x);
    if (d != d)
        d = gdl_sqrtf(x);
    return d;
}

/* an angle brought into -pi < a <= pi (one turn at most off) */
static float wrap_pi(float a)
{
    if (PI_F < a)
        return a - TWO_PI_F;
    if (a <= NEG_PI_F)
        return a + TWO_PI_F;
    return a;
}

/* a turn rate gives up 0.05 degree per field toward zero */
static void rate_toward_zero(gaddr rate)
{
    float r = F32(rate);

    if (0.0f < r)
        F32(rate) = r - STEP_ADD;
    else if (r < 0.0f)
        F32(rate) = r + STEP_ADD;
}

/* eye = eye + the vector (0, 0, dist) turned by the matrix of the angles; leaves that vector in out */
static void rotate_dist(float *mat, float dist, float *out)
{
    float v[3];

    v[0] = 0.0f;
    v[1] = 0.0f;
    v[2] = dist;
    MatRotateVec(v, out, mat);
}

/* 0x8005AB98
 * The camera of the fly-through (game state 0x8008) for camera 0 (another camera does nothing).  The steps of the
 * camera are cleared; with fewer than two milestones (record +0xA0) that is all.  By G_PATH_MODE: 0 lets the eye
 * sink and settle (distance toward the record's +0xB0, eye y between +0xB4 and +0xB8, a downward step of 0.2 per
 * field), 1 turns the camera round its look-at point (0.15 degree per field), any other follows the transmitters:
 * CameraYawTurn and CameraDebugDestination run, the pitch and heading turn toward those of the destination
 * transmitter at a rate that grows by 0.05 degree per field up to 0.5 degree, the eye steps along the new view
 * toward the blend of the two transmitters (G_TRANSMITTER_C1 / C2 with the weight G_CAM_TX_BLEND), and the look-at
 * point is placed in front of the eye.  Modes 0 and 1 count the path time (G_PATH_TIME) down unless game flag 4 is
 * set, and count the idle fields once it has run out. */
void CameraPathStep(int32_t cam)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr c0 = G_GAME_CAMERAS;
    float mat[12], out[3];
    int32_t mode, fields;

    if (cam != 0)
        return;
    gdl_guest_frame(0x80);
    F32(c0 + CAM_VEL_A + 0) = 0.0f;
    F32(c0 + CAM_VEL_A + 4) = 0.0f;
    F32(c0 + CAM_VEL_A + 8) = 0.0f;
    F32(c0 + CAM_VEL_B + 0) = 0.0f;
    F32(c0 + CAM_VEL_B + 4) = 0.0f;
    F32(c0 + CAM_VEL_B + 8) = 0.0f;
    if (I32(c0 + CAM_WALK_MILESTONE) < 2) {
        gdl_guest_frame_release();
        return;
    }
    mode = I32(G_PATH_MODE);
    fields = I32(G_FIELDS_THIS_FRAME);
    if (mode == 0) {
        float f6 = (float)fields * from_bits(0x3E4CCCCDu); /* 0.2 */
        float dist = F32(c0 + CAM_DIST);
        float diff = (dist - F32(c0 + CAM_STEP_LIMIT)) * from_bits(0x3C088885u); /* 1 / 120 */
        float down = -f6;

        I32(G_CAM_MOVED) = 1;
        F32(c0 + CAM_VEL_A) = down;
        F32(c0 + CAM_DIST) = -(diff * (float)fields - dist);
        if (F32(c0 + CAM_EYE + 4) < F32(c0 + CAM_EYE_Y_LOW))
            F32(c0 + CAM_VEL_A + 4) = f6 * from_bits(0x3DCCCCCDu);
        else if (F32(c0 + CAM_EYE_Y_HIGH) < F32(c0 + CAM_EYE + 4))
            F32(c0 + CAM_VEL_A + 4) = down * from_bits(0x3DCCCCCDu);
    } else if (mode > 0 && mode == 1) {
        float yaw = F32(c0 + CAM_ANGLES + 4) + (float)fields * from_bits(0x3B2B92A7u); /* 0.15 degree */

        F32(c0 + CAM_ANGLES + 4) = wrap_pi(yaw);
        MatFromAngles(mat, FV(c0 + CAM_ANGLES));
        rotate_dist(mat, F32(c0 + CAM_DIST), out);
        F32(c0 + CAM_TARGET + 0) = F32(c0 + CAM_EYE + 0) + out[0];
        F32(c0 + CAM_TARGET + 4) = F32(c0 + CAM_EYE + 4) + out[1];
        F32(c0 + CAM_TARGET + 8) = F32(c0 + CAM_EYE + 8) + out[2];
        VecMoveToward(FV(c0 + CAM_EYE), FV(c0 + CAM_TARGET), F32(c0 + CAM_DIST));
    } else {
        float step, v[3], len, ang[3];
        int32_t c1, c2;

        F32(c0 + CAM_ANGLES) = -F32(c0 + CAM_ANGLES);
        step = (float)fields * from_bits(0x3E4CCCCDu);
        CameraYawTurn(0);
        F32(c0 + CAM_ANGLES) = -F32(c0 + CAM_ANGLES);
        CameraDebugDestination(0);
        c1 = I32(G_TRANSMITTER_C1);
        c2 = I32(G_TRANSMITTER_C2);
        if (c1 == c2) {
            v[0] = 0.0f;
            v[1] = 0.0f;
            v[2] = 0.0f;
            I32(G_CAM_IDLE_FIELDS) = I32(G_CAM_IDLE_FIELDS) + fields;
        } else {
            gaddr t1 = G_TRANSMITTER_POS + (uint32_t)c1 * TRANSMITTER_STRIDE;
            gaddr t2 = G_TRANSMITTER_POS + (uint32_t)c2 * TRANSMITTER_STRIDE;
            float blend = F32(G_CAM_TX_BLEND);
            float rest = from_bits(0x3F800000u) - blend;

            v[0] = (F32(t1 + 0) - F32(c0 + CAM_EYE + 0)) * blend + (F32(t2 + 0) - F32(c0 + CAM_EYE + 0)) * rest;
            v[1] = (F32(t1 + 4) - F32(c0 + CAM_EYE + 4)) * blend + (F32(t2 + 4) - F32(c0 + CAM_EYE + 4)) * rest;
            v[2] = (F32(t1 + 8) - F32(c0 + CAM_EYE + 8)) * blend + (F32(t2 + 8) - F32(c0 + CAM_EYE + 8)) * rest;
        }
        len = sqrt_or_lib(v[1] * v[1] + v[0] * v[0] + v[2] * v[2]);
        if (from_bits(0x40800000u) <= len || I32(G_TRANSMITTER_C1) != I32(G_TRANSMITTER_C2)) {
            float cur = F32(G_PATH_PITCH), dest = F32(G_CAM_DEST_PITCH);
            float diff, turn;
            int flag = 0;

            if (cur < dest) {
                if (F32(G_PATH_PITCH_RATE) < STEP_MAX)
                    F32(G_PATH_PITCH_RATE) = F32(G_PATH_PITCH_RATE) + STEP_ADD;
                cur = cur + F32(G_PATH_PITCH_RATE) * (float)fields;
                flag = !(cur < dest);
                F32(G_PATH_PITCH) = cur;
            } else if (dest < cur) {
                if (-STEP_MAX < F32(G_PATH_PITCH_RATE))
                    F32(G_PATH_PITCH_RATE) = F32(G_PATH_PITCH_RATE) - STEP_ADD;
                cur = cur + F32(G_PATH_PITCH_RATE) * (float)fields;
                flag = !(dest < cur);
                F32(G_PATH_PITCH) = cur;
            } else {
                flag = 1;
            }
            if (flag)
                rate_toward_zero(G_PATH_PITCH_RATE);
            flag = 0;
            diff = wrap_pi(F32(G_CAM_DEST_HEADING) - F32(G_PATH_YAW));
            turn = F32(G_PATH_YAW_RATE) * (float)fields;
            if (0.0f < diff) {
                if (F32(G_PATH_YAW_RATE) < STEP_MAX)
                    F32(G_PATH_YAW_RATE) = F32(G_PATH_YAW_RATE) + STEP_ADD;
                if (0.0f <= turn)
                    flag = !(turn < diff);
            } else if (diff < 0.0f) {
                if (-STEP_MAX < F32(G_PATH_YAW_RATE))
                    F32(G_PATH_YAW_RATE) = F32(G_PATH_YAW_RATE) - STEP_ADD;
                if (turn <= 0.0f)
                    flag = !(diff < turn);
            } else {
                rate_toward_zero(G_PATH_YAW_RATE);
            }
            if (flag)
                rate_toward_zero(G_PATH_YAW_RATE);
            F32(G_PATH_YAW) = wrap_pi(F32(G_PATH_YAW) + turn);
            ang[0] = F32(G_PATH_PITCH);
            ang[1] = wrap_pi(F32(G_PATH_YAW) + PI_F);
            ang[2] = 0.0f;
            MatFromAngles(mat, ang);
            rotate_dist(mat, step, out);
            F32(c0 + CAM_EYE + 0) = F32(c0 + CAM_EYE + 0) + out[0];
            F32(c0 + CAM_EYE + 4) = F32(c0 + CAM_EYE + 4) + out[1];
            F32(c0 + CAM_EYE + 8) = F32(c0 + CAM_EYE + 8) + out[2];
        }
        F32(c0 + CAM_ANGLE_ZERO + 0) = 0.0f;
        F32(c0 + CAM_ANGLE_ZERO + 4) = 0.0f;
        F32(c0 + CAM_ANGLE_ZERO + 8) = 0.0f;
        if (I32(G_PATH_DIRECT) != 0) {
            F32(c0 + CAM_ANGLES) = F32(G_PATH_PITCH);
            F32(c0 + CAM_ANGLES + 4) = wrap_pi(F32(G_PATH_YAW) + PI_F);
        } else {
            float goal = F32(G_CAM_PITCH_GOAL), cur = F32(G_CAM_PITCH_CUR);
            float f5 = goal - cur;
            float change = F32(G_CAM_PITCH_RATE) * (float)fields;
            int reached;

            if (F32(c0 + CAM_ANGLE_ZERO + 8) < f5) {
                cur = cur + change;
                F32(G_CAM_PITCH_CUR) = cur;
                reached = goal <= cur;
            } else {
                cur = cur - change;
                F32(G_CAM_PITCH_CUR) = cur;
                reached = cur <= goal;
            }
            if (reached)
                F32(G_CAM_PITCH_CUR) = goal;
            F32(c0 + CAM_ANGLES) = F32(G_CAM_PITCH_CUR);
        }
        MatFromAngles(mat, FV(c0 + CAM_ANGLES));
        rotate_dist(mat, F32(c0 + CAM_DIST), out);
        F32(c0 + CAM_TARGET + 0) = F32(c0 + CAM_EYE + 0) + out[0];
        F32(c0 + CAM_TARGET + 4) = F32(c0 + CAM_EYE + 4) + out[1];
        F32(c0 + CAM_TARGET + 8) = F32(c0 + CAM_EYE + 8) + out[2];
        VecMoveToward(FV(c0 + CAM_EYE), FV(c0 + CAM_TARGET), F32(c0 + CAM_DIST));
        gdl_guest_frame_release();
        return;
    }
    if ((I32(G_GAME_FLAGS) & 4) == 0) {
        I32(G_PATH_TIME) = I32(G_PATH_TIME) - fields;
        if (I32(G_PATH_TIME) < 1)
            I32(G_CAM_IDLE_FIELDS) = I32(G_CAM_IDLE_FIELDS) + fields;
    }
    gdl_guest_frame_release();
}
