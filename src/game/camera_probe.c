/* Module "camera": the probe camera (camera 5), which lets the gameplay camera look one step ahead.  See camera.h. */
#include <stdint.h>
#include "gdl_guest.h"
#include "gdl_fp.h"
#include "camera.h"
#include "math/gdl_math.h"
#include "libm/gdl_libm.h"
#include "game/frame_misc.h"  /* CamWorldToScreen */

#define I32(a) GVAR(int32_t, a)
#define U32(a) GVAR(uint32_t, a)
#define F32(a) GVAR(float, a)
#define FV(a) GPTR(float, a)

static float from_bits(uint32_t u) { return gdl_bits_float(u); }

#define STR_PROBE_CAM 0x8012BD58u    /* "PRE CAM=(%3d,%3d,%3d)" */
#define STR_PROBE_ATN 0x8012BD70u    /* "PRE ATN=(%3d,%3d,%3d)" */
#define STR_PROBE_OUT 0x8012BD88u    /* "PLR %d WILL BE OUT" */
#define STR_PROBE_BLANK 0x8012BD9Cu  /* 17 blanks */
#define STR_PROBE_XY 0x8012BDB0u     /* "X=%3d, Y=%3d, C=%d  " */

/* DebugTextLine (0x800C41B8, guest code): col, row, format, then a3 and `nstack` words from sp+0x10 */
static void probe_text(int32_t col, int32_t row, gaddr fmt, uint32_t a3, uint32_t s0, uint32_t s1, uint32_t nstack)
{
    gdl_guest_regs r = { { (uint32_t)col, (uint32_t)row, fmt, a3 } };
    r.stack[0] = s0;
    r.stack[1] = s1;
    r.stack_words = nstack;
    gdl_guest_call(FN_CAM_DEBUG_TEXT, &r);
}
static uint32_t trunc_w(float f) { return (uint32_t)(int32_t)f; } /* trunc.w.s */

/* 0x8005E3F0
 * Runs the gameplay camera one step ahead on the probe camera (record 5): it takes a copy of camera 0, the look-at
 * point it would move to (CameraFocusPoint) is approached by at most the zoom rate per frame, then the angles,
 * wall avoidance, eye placement and integration run for it.  The players 0..last_player that are in play (state 1)
 * are projected through it; one that would land outside the play area (30 units in from the left / right, 20 from
 * the bottom, 40 from the top) clears G_CAMERA_CEE8 and makes the result 1.  The camera record is switched off
 * again (but keeps its mode).  Result: 1 when a player would be out of view (and the eye distance is not already at
 * its maximum, or between the maximum and 80 without a focus item), else 0. */
int32_t CameraProbeFit(int32_t last_player)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x60);
    gaddr c = G_GAME_CAMERAS + 5u * CAM_STRIDE;
    gaddr focus = frame + 0x18;
    int32_t result = 0, p;
    float len, pitch;
    float *vel = 0;

    CameraCopyIndex(0, 5);
    CameraFocusPoint(5, FV(focus));
    I32(G_CAM_MOVED) = 0;
    CameraZoomStep(5);
    {
        float dy = F32(focus + 4) - F32(c + 0xFC);
        float dx = F32(focus + 0) - F32(c + 0xF8);
        float dz = F32(focus + 8) - F32(c + 0x100);

        len = dy * dy + dx * dx + dz * dz;
        F32(c + 0x114) = dy;
        F32(c + 0x118) = dz;
        F32(c + 0x110) = dx;
    }
    {
        float d = __builtin_sqrtf(len);
        if (d != d)
            d = gdl_sqrtf(len);
        len = d;
    }
    CameraSetZoomGoal(from_bits(0x41800000u), from_bits(0x41C40000u));
    if (I32(G_CAMERA_FOCUS_ITEM) < 0) {
        float t = F32(G_CAM_EDGE_T);

        if (from_bits(0x3F800000u) <= t) {
            float rate = t * (float)I32(G_FIELDS_THIS_FRAME);

            F32(G_CAM_ZOOM_GOAL) = from_bits(0x41200000u);
            F32(G_CAM_ZOOM_RATE) = rate;
        }
    }
    {
        float rate = F32(G_CAM_ZOOM_RATE);

        if (rate <= len) {
            float goal = F32(G_CAM_ZOOM_GOAL);
            float f;

            if (!(len <= goal))
                len = goal;
            f = rate / len;
            vel = FV(c + 0x110);
            {
                float vx = vel[0] * f, vy = vel[1] * f, vz = vel[2] * f;

                vel[0] = vx;
                vel[1] = vy;
                vel[2] = vz;
            }
        }
    }
    {
        float x = F32(c + 0xF8) + F32(c + 0x110);
        float y = F32(c + 0xFC) + F32(c + 0x114);
        float z = F32(c + 0x100) + F32(c + 0x118);

        pitch = F32(G_CAM_PITCH_CUR);
        F32(c + 0xF8) = x;
        F32(c + 0xFC) = y;
        F32(c + 0x100) = z;
    }
    CameraUpdateAngles(5, 0);
    F32(G_CAM_PITCH_CUR) = pitch;
    CameraAvoidWalls(5);
    {
        uint32_t k;

        for (k = 0x64; k <= 0x78; k += 4)
            I32(c + k) = 0;
    }
    if (I32(G_CAM_MOVED) != 0)
        VecMoveToward(FV(c + 0xF8), FV(c + 0x4C), F32(c + 0x94));
    CameraPlace(5, FV(c + 0xF8));
    CameraIntegrate(5, 0);
    if (I32(G_COMBO_BLOCK) == 0) {
        probe_text(0x28, 9, STR_PROBE_CAM, trunc_w(F32(c + 0x4C)), trunc_w(F32(c + 0x50)), trunc_w(F32(c + 0x54)), 2);
        probe_text(0x28, 10, STR_PROBE_ATN, trunc_w(F32(c + 0xF8)), trunc_w(F32(c + 0xFC)), trunc_w(F32(c + 0x100)), 2);
    }
    if (0 <= last_player) {
        int32_t row = 0xB;

        for (p = 0; p <= last_player; p++) {
            gaddr rec = G_PLAYERS + (uint32_t)p * PLAYER_STRIDE;

            if (I32(rec + PL_STATE) == 1) {
                gaddr xy = frame + 0x28;
                int32_t out = 0;

                CamWorldToScreen(5, FV(xy), FV(xy + 4), FV(rec + PL_SCREEN_POINT));
                if (F32(xy) < (float)(I32(G_SCREEN_LEFT) + 0x1E))
                    out = 1;
                else if ((float)(I32(G_SCREEN_RIGHT) - 0x1E) < F32(xy))
                    out = 1;
                else if ((float)(I32(G_SCREEN_BOTTOM) - 0x14) < F32(xy + 4))
                    out = 1;
                else if (F32(xy + 4) < (float)(I32(G_SCREEN_TOP) + 0x28))
                    out = 1;
                if (out) {
                    result = 1;
                    I32(G_CAMERA_CEE8) = 0;
                }
                if (I32(G_COMBO_BLOCK) == 0) {
                    if (out)
                        probe_text(10, row, STR_PROBE_OUT, (uint32_t)p, 0, 0, 0);
                    else
                        probe_text(10, row, STR_PROBE_BLANK, 0, 0, 0, 0);
                    /* the last value is the result so far, not this player's */
                    probe_text(0x28, row, STR_PROBE_XY, trunc_w(F32(xy)), trunc_w(F32(xy + 4)), (uint32_t)result, 2);
                }
            }
            row++;
        }
    }
    CameraSetModes(5, 0, I32(c + CAM_SUBMODE));
    I32(c + CAM_ACTIVE) = 0;
    if (F32(c + 0x94) < F32(G_CAM_DIST_MAX)) {
        result = 0;
    } else if (F32(c + 0x94) < from_bits(0x42A00000u)) {
        if (I32(G_CAMERA_FOCUS_ITEM) != 0)
            result = 0;
    }
    gdl_guest_frame_release();
    return result;
}
