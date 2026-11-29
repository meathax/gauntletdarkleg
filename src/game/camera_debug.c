/* Module "camera": the camera shake and the debug controls of cameras 0 / 1.
 * See camera.h. */
#include <stdint.h>
#include "gdl_guest.h"
#include "gdl_fp.h"
#include "camera.h"
#include "math/gdl_math.h"
#include "libm/gdl_libm.h"

#define I32(a) GVAR(int32_t, a)
#define U32(a) GVAR(uint32_t, a)
#define F32(a) GVAR(float, a)

static float from_bits(uint32_t u) { return gdl_bits_float(u); }
static gaddr cam_rec(int32_t cam) { return G_GAME_CAMERAS + (uint32_t)cam * CAM_STRIDE; }

/* 0x8005CE4C  Starts a camera shake unless one of higher priority is running
 * (a running one is replaced when `prio` is at least its priority). */
void CameraShakeStart(int32_t kind, int32_t delay, int32_t frames, float amount, int32_t prio)
{
    if (I32(G_SHAKE_ON) != 0 && prio < I32(G_SHAKE_PRIO))
        return;
    I32(G_SHAKE_ON) = 1;
    I32(G_SHAKE_KIND) = kind;
    I32(G_SHAKE_DELAY) = delay;
    I32(G_SHAKE_FRAMES) = frames;
    F32(G_SHAKE_AMOUNT) = amount;
    I32(G_SHAKE_PRIO) = prio;
}

/* moves point p by the shake at phase `angle`: x by cos, z by sin, times the radius */
static void shake_point(float *p, float angle)
{
    p[0] = gdl_cosf(angle) * F32(G_SHAKE_AMOUNT) + p[0];
    p[2] = gdl_sinf(angle) * F32(G_SHAKE_AMOUNT) + p[2];
}

/* 0x8005CEAC  One frame of the camera shake (not while paused): counts the
 * frames and the delay down by the fields of this frame (the shake ends when
 * the frames go below 0, after this frame's move), and once the delay has run
 * out moves `b` (kind 0), `a` (kind 1) or both (kind 2) around a circle of
 * the shake radius at phase frames x 0.663. */
void CameraShake(float *a, float *b)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    if (I32(G_SHAKE_ON) == 0 || (U32(G_PAUSED) | U32(G_HELP_PAUSE)) != 0)
        return;
    int32_t fields = I32(G_FIELDS_THIS_FRAME);
    int32_t frames = I32(G_SHAKE_FRAMES) - fields;
    I32(G_SHAKE_FRAMES) = frames;
    if (frames < 0) {
        I32(G_SHAKE_ON) = 0;
        I32(G_SHAKE_PRIO) = 0;
    }
    int32_t delay = I32(G_SHAKE_DELAY) - fields;
    I32(G_SHAKE_DELAY) = delay;
    if (delay < 0)
        I32(G_SHAKE_DELAY) = 0;
    int32_t kind = I32(G_SHAKE_KIND);
    if (kind != 0 && kind != 1 && kind != 2)
        return;
    if (0 < I32(G_SHAKE_DELAY))
        return;
    float angle = AngleWrap((float)frames * from_bits(0x3F29C920u)); /* 0.663 */
    if (kind == 0 || kind == 2)
        shake_point(b, angle);
    if (kind == 1 || kind == 2)
        shake_point(a, angle);
}

/* the debug controls act on camera 0 outside game state 0x8008 and on camera 1 in it */
static int debug_camera(int32_t cam)
{
    if (cam == 0 && I32(G_GAME_STATE) != 0x8008)
        return 1;
    return cam == 1 && I32(G_GAME_STATE) == 0x8008;
}

/* 0x800596F8  Debug pan of camera 0 / 1 (see debug_camera) on the switches of
 * port 1: bits 0x02 / 0x08 change the eye step +0x68 up / down, 0x80 / 0x20
 * the step +0x64; one unit per field, a tenth without port 2 bit 0x400. */
void CameraDebugPan(int32_t cam)
{
    gaddr c = cam_rec(cam);
    if (!debug_camera(cam))
        return;
    float step = (float)I32(G_FIELDS_THIS_FRAME);
    if ((U32(G_PLAYER_SWITCHES + 8) & 0x400) == 0)
        step = step * from_bits(0x3DCCCCCDu); /* 0.1 */
    if (U32(G_PLAYER_SWITCHES + 4) & 0x02)
        F32(c + CAM_VEL_A + 4) = F32(c + CAM_VEL_A + 4) + step;
    if (U32(G_PLAYER_SWITCHES + 4) & 0x08)
        F32(c + CAM_VEL_A + 4) = F32(c + CAM_VEL_A + 4) - step;
    if (U32(G_PLAYER_SWITCHES + 4) & 0x80)
        F32(c + CAM_VEL_A) = F32(c + CAM_VEL_A) + step;
    if (U32(G_PLAYER_SWITCHES + 4) & 0x20)
        F32(c + CAM_VEL_A) = F32(c + CAM_VEL_A) - step;
}

/* 0x8005BEB0  Debug zoom of camera 0 / 1 on port 1: bit 0x400 brings the
 * distance in (while above 0.5), 0x200 moves it out, by 1% of the distance
 * per field; the distance stays at least 0.5.  G_CAM_MOVED is set on a move. */
void CameraDebugZoom(int32_t cam)
{
    gaddr c = cam_rec(cam);
    if (!debug_camera(cam))
        return;
    float d = F32(c + CAM_DIST);
    float step = d * from_bits(0x3C23D70Au) * (float)I32(G_FIELDS_THIS_FRAME); /* 0.01 */
    if ((U32(G_PLAYER_SWITCHES + 4) & 0x400) && 0.5f < d) {
        I32(G_CAM_MOVED) = 1;
        F32(c + CAM_DIST) = d - step;
    }
    if (U32(G_PLAYER_SWITCHES + 4) & 0x200) {
        I32(G_CAM_MOVED) = 1;
        F32(c + CAM_DIST) = F32(c + CAM_DIST) + step;
    }
    if (F32(c + CAM_DIST) < 0.5f) {
        F32(c + CAM_DIST) = 0.5f;
        I32(G_CAM_MOVED) = 1;
    }
}

/* 0x8005C0D0  Debug roll of camera 0 / 1 on port 1: while bit 0x200 or 0x400
 * is held the speed G_CAM_DBG_SPEED grows by 0.02 a frame up to 1 (else it and
 * the step +0x6C are cleared); 0x200 sets the step to speed x fields, 0x400 to
 * its negative. */
void CameraDebugRoll(int32_t cam)
{
    gaddr c = cam_rec(cam);
    if (!debug_camera(cam))
        return;
    if ((U32(G_PLAYER_SWITCHES + 4) & 0x600) == 0) {
        F32(G_CAM_DBG_SPEED) = 0.0f;
        F32(c + CAM_VEL_A + 8) = 0.0f;
    } else {
        float v = F32(G_CAM_DBG_SPEED) + from_bits(0x3CA3D70Au); /* 0.02 */
        F32(G_CAM_DBG_SPEED) = v;
        if (1.0f < v)
            F32(G_CAM_DBG_SPEED) = 1.0f;
    }
    if (U32(G_PLAYER_SWITCHES + 4) & 0x200)
        F32(c + CAM_VEL_A + 8) = F32(G_CAM_DBG_SPEED) * (float)I32(G_FIELDS_THIS_FRAME);
    if (U32(G_PLAYER_SWITCHES + 4) & 0x400)
        F32(c + CAM_VEL_A + 8) = -F32(G_CAM_DBG_SPEED) * (float)I32(G_FIELDS_THIS_FRAME);
}

/* 0x80059550  Debug walk of camera 0 / 1 (as CameraDebugPan) on ports 2 and
 * 3: the look-at step +0x70 is cleared; port 2 bits 0x80 / 0x20 move both x
 * steps (+0x64, +0x70) up / down, 0x02 / 0x08 move the eye back / forward
 * along the yaw, port 3 bits 0x02 / 0x08 move the eye up / down; one unit per
 * field, a tenth without port 2 bit 0x400. */
void CameraDebugWalk(int32_t cam)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr c = cam_rec(cam);
    if (!(cam == 0 && I32(G_GAME_STATE) != 0x8008) && !(cam == 1 && I32(G_GAME_STATE) == 0x8008))
        return;
    float step = (float)I32(G_FIELDS_THIS_FRAME);
    if ((U32(G_PLAYER_SWITCHES + 8) & 0x400) == 0)
        step = step * from_bits(0x3DCCCCCDu); /* 0.1 */
    float fs = step * gdl_sinf(F32(c + CAM_ANGLES + 4));
    float fc = step * gdl_cosf(F32(c + CAM_ANGLES + 4));
    U32(c + CAM_VEL_B) = 0;
    U32(c + CAM_VEL_B + 4) = 0;
    U32(c + CAM_VEL_B + 8) = 0;
    if (U32(G_PLAYER_SWITCHES + 8) & 0x80) {
        float a = F32(c + CAM_VEL_A) + step, b = F32(c + CAM_VEL_B) + step;
        F32(c + CAM_VEL_A) = a;
        F32(c + CAM_VEL_B) = b;
    }
    if (U32(G_PLAYER_SWITCHES + 8) & 0x20) {
        float a = F32(c + CAM_VEL_A) - step, b = F32(c + CAM_VEL_B) - step;
        F32(c + CAM_VEL_A) = a;
        F32(c + CAM_VEL_B) = b;
    }
    if (U32(G_PLAYER_SWITCHES + 8) & 0x02) {
        float x = F32(c + CAM_EYE) - fs, z = F32(c + CAM_EYE + 8) - fc;
        F32(c + CAM_EYE) = x;
        F32(c + CAM_EYE + 8) = z;
    }
    if (U32(G_PLAYER_SWITCHES + 8) & 0x08) {
        float x = F32(c + CAM_EYE) + fs, z = F32(c + CAM_EYE + 8) + fc;
        F32(c + CAM_EYE) = x;
        F32(c + CAM_EYE + 8) = z;
    }
    if (U32(G_PLAYER_SWITCHES + 0xC) & 0x02)
        F32(c + CAM_EYE + 4) = F32(c + CAM_EYE + 4) + step;
    if (U32(G_PLAYER_SWITCHES + 0xC) & 0x08)
        F32(c + CAM_EYE + 4) = F32(c + CAM_EYE + 4) - step;
}
