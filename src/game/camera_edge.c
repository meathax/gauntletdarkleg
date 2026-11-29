/* Module "camera": keeping a player inside the camera's screen (PlayerScreenEdgeLimit).  See camera.h. */
#include <stdint.h>
#include "gdl_guest.h"
#include "gdl_fp.h"
#include "camera.h"
#include "libm/gdl_libm.h"
#include "game/frame_misc.h"  /* CamWorldToScreen */

#define I32(a) GVAR(int32_t, a)
#define F32(a) GVAR(float, a)
#define FV(a) GPTR(float, a)

void WorldAttachPointB(gaddr ctx, gaddr offset); /* 0x8004E544 (world.h) */

static float from_bits(uint32_t u) { return gdl_bits_float(u); }

/* sqrt.s, falling back to the library sqrtf when the instruction gives a NaN */
static float sqrt_or_lib(float x)
{
    float d = __builtin_sqrtf(x);
    if (d != d)
        d = gdl_sqrtf(x);
    return d;
}

#define PL_SCREEN_X 0x830u   /* float [C]: screen x of the player at the last frame (previous position) */
#define PL_SCREEN_Y 0x834u   /* float [C]: screen y */
#define PL_ATTACH_OFS 0x7C8u /* float[3] [C]: attachment offset (WorldAttachPointB) */
#define PL_NODE_WORD 0x00Cu  /* gaddr [C]: the player's node word; the tracked list refers to its address */
#define TRK_SIZE_A 0x28u     /* float [I] of a tracked entry: its screen extent is TRK_SIZE_A - TRK_SIZE_B */
#define TRK_SIZE_B 0x30u
#define G_MB_VIEW_E 0x8021D1F4u        /* gaddr: MBView, +8 / +0xC = offset of the screen centre */

/* the camera raises an edge event unless it is close in with a focus item */
static void notify_edge_far(void)
{
    if (!(F32(G_GAME_CAMERAS + CAM_DIST) < from_bits(0x42A00000u) && -1 < I32(G_CAMERA_FOCUS_ITEM)))
        CameraEdgeNotify(0x3C, 1);
}

/* 0x8005D7F8
 * Decides whether `player` can take the step `move` (a world vector, cleared when it must not be taken) and what the
 * camera must do about it.  The step is projected (CamWorldToScreen of the player's point plus the step) against
 * the play-area limits (30 from the sides, 40 / 20 from top and bottom).  The return value says where the player
 * ends up relative to the screen: 1 inside, 2 / 3 outside in y / x only and 4 in both, each while it moves closer to
 * the centre of the screen than it was; 5 otherwise (after the step is cleared when it would take the player farther
 * from the camera's look-at point, and after the probe camera CameraProbeFit has been asked).  CameraEdgeNotify(60, 1)
 * is raised when more than one object is tracked and the camera would have to follow out of range (not while it is
 * close in with a focus item).  With game flag 0x20 nothing is limited (0).  The original has a sixth case (return 6:
 * the probe camera asked about the stepped position) behind the very test of the first case, which always returns:
 * it is dead code (0x8005E25C .. 0x8005E2F8) and not written. */
int32_t PlayerScreenEdgeLimit(int32_t player, float *move)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gaddr p = G_PLAYERS + (uint32_t)player * PLAYER_STRIDE;
    gaddr e;
    gaddr frame;
    float *pos, *pos2, *scr; /* in the original's frame: the point goes to guest code (MBWorldToScreen) */
    float sx, sy, sx2, sy2;
    float prev_x, prev_y;
    float d[3], m[3];
    int32_t i;
    float fl, fr, ft, fb;

    if ((I32(G_GAME_FLAGS) & 0x20) != 0)
        return 0;
    frame = gdl_guest_frame(0xA0);
    pos = GPTR(float, frame + 0x10);
    pos2 = GPTR(float, frame + 0x20);
    scr = GPTR(float, frame + 0x50);
    pos[0] = F32(p + 0x44) + move[0];
    prev_x = F32(p + PL_SCREEN_X);
    prev_y = F32(p + PL_SCREEN_Y);
    pos[1] = F32(p + 0x48) + move[1];
    pos[2] = F32(p + 0x4C) + move[2];
    CamWorldToScreen(0, &scr[0], &scr[1], pos);
    sx = scr[0];
    sy = scr[1];
    e = G_CAM_TRACKED;
    for (i = 0; i < CAM_TRACKED_MAX; i++, e += TRK_STRIDE)
        if (GVAR(gaddr, e + TRK_NODE) == p + PL_NODE_WORD)
            break;
    if (i < CAM_TRACKED_MAX &&
        (float)(I32(G_SCREEN_BOTTOM) - (I32(G_SCREEN_TOP) + 0x3C)) * from_bits(0x3F19999Au) <=
            F32(e + TRK_SIZE_A) - F32(e + TRK_SIZE_B)) {
        pos2[0] = F32(p + 0x34) + move[0];
        pos2[1] = F32(p + 0x38) + move[1];
        pos2[2] = F32(p + 0x3C) + move[2];
        CamWorldToScreen(0, &scr[2], &scr[3], pos2);
        sx2 = scr[2];
        sy2 = scr[3];
        if (F32(e + TRK_SIZE_A) - F32(e + TRK_SIZE_B) <= sy - sy2) {
            move[0] = 0.0f;
            move[1] = 0.0f;
            move[2] = 0.0f;
        }
    }
    fl = (float)(I32(G_SCREEN_LEFT) + 0x1E);
    fr = (float)(I32(G_SCREEN_RIGHT) - 0x1E);
    ft = (float)(I32(G_SCREEN_TOP) + 0x28);
    fb = (float)(I32(G_SCREEN_BOTTOM) - 0x14);
    if (fl < sx && sx < fr && ft < sy && sy < fb) { /* the step ends on screen */
        if (I32(G_CAM_TRACKED_COUNT) >= 2 && !(fl < prev_x && prev_x < fr && ft < prev_y && prev_y < fb))
            notify_edge_far();
        gdl_guest_frame_release();
        return 1;
    }
    {
        gaddr view = GVAR(gaddr, G_MB_VIEW_E);

        if (fl < prev_x && prev_x < fr && fl < sx && sx < fr && __builtin_fabsf(sy - F32(view + 0xC)) < __builtin_fabsf(prev_y - F32(view + 0xC))) {
            if (I32(G_CAM_TRACKED_COUNT) >= 2 && (prev_y <= ft || fb <= prev_y))
                notify_edge_far();
            gdl_guest_frame_release();
            return 2;
        }
        if (ft < prev_y && prev_y < fb && ft < sy && sy < fb && __builtin_fabsf(sx - F32(view + 8)) < __builtin_fabsf(prev_x - F32(view + 8))) {
            if (I32(G_CAM_TRACKED_COUNT) >= 2 && (prev_x <= fl || fr <= prev_x))
                notify_edge_far();
            gdl_guest_frame_release();
            return 3;
        }
        if (__builtin_fabsf(sy - F32(view + 0xC)) < __builtin_fabsf(prev_y - F32(view + 0xC)) &&
            __builtin_fabsf(sx - F32(view + 8)) < __builtin_fabsf(prev_x - F32(view + 8))) {
            if (I32(G_CAM_TRACKED_COUNT) >= 2 && (prev_x <= fl || fr <= prev_x || prev_y <= ft || fb <= prev_y))
                notify_edge_far();
            gdl_guest_frame_release();
            return 4;
        }
    }
    /* not closer to the centre: is the step taking the player (or the camera's target) farther away? */
    {
        float fvar8 = prev_x - (float)(I32(G_SCREEN_WIDTH) / 2);
        float fvar6 = prev_y - (float)(I32(G_SCREEN_HEIGHT) - 0x40);
        float fvar7, fvar9;
        int closer = 0, check = 0;
        gaddr c0 = G_GAME_CAMERAS;

        d[0] = (F32(p + 0x34) + F32(p + PL_ATTACH_OFS)) - F32(c0 + CAM_TARGET);
        d[1] = (F32(p + 0x38) + F32(p + PL_ATTACH_OFS + 4)) - F32(c0 + CAM_TARGET + 4);
        d[2] = (F32(p + 0x3C) + F32(p + PL_ATTACH_OFS + 8)) - F32(c0 + CAM_TARGET + 8);
        m[0] = d[0] + move[0];
        fvar7 = sy - (float)(I32(G_SCREEN_HEIGHT) - 0x40);
        m[1] = d[1] + move[1];
        fvar9 = sx - (float)(I32(G_SCREEN_WIDTH) / 2);
        m[2] = d[2] + move[2];
        if (I32(G_CAM_D16C) < 0) {
            float a = sqrt_or_lib(d[1] * d[1] + d[0] * d[0] + d[2] * d[2]);
            float b = sqrt_or_lib(m[1] * m[1] + m[0] * m[0] + m[2] * m[2]);

            check = 1;
            closer = a < b;
        } else if (fvar6 * fvar6 + fvar8 * fvar8 < fvar7 * fvar7 + fvar9 * fvar9) {
            float tx = F32(c0 + CAM_TARGET) - F32(p + 0x44);
            float tz = F32(c0 + CAM_TARGET + 8) - F32(p + 0x4C);
            float sx3 = tx - move[0];
            float sz3 = tz - move[2];

            check = 1;
            closer = tx * tx + tz * tz < sx3 * sx3 + sz3 * sz3; /* (the y part is computed and not used) */
        }
        if (check && closer && ((int32_t)sx != (int32_t)prev_x || sy <= ft || fb <= sy)) {
            if (!((int32_t)sy == (int32_t)prev_y && fl < sx && sx < fr)) {
                move[0] = 0.0f;
                move[1] = 0.0f;
                move[2] = 0.0f;
            }
        }
    }
    if (prev_x <= fl || fr <= prev_x || prev_y <= ft || fb <= prev_y) {
        I32(G_CAM_FAST_ZOOM) = 1;
        if (I32(G_CAM_D16C) < 0)
            CameraProbeFit(player);
    } else {
        CameraProbeFit(player);
    }
    if (I32(G_CAMERA_FOCUS_ITEM) < 0) {
        if (F32(G_GAME_CAMERAS + CAM_DIST) < F32(G_CAM_DIST_MAX)) {
            gdl_guest_frame_release();
            return 5;
        }
    } else if (F32(G_GAME_CAMERAS + CAM_DIST) < from_bits(0x42A00000u)) {
        gdl_guest_frame_release();
        return 5;
    }
    if (from_bits(0x3F59999Au) <= F32(G_CAM_EDGE_T)) {
        if (I32(G_CAM_D16C) < 0) {
            if (I32(G_CAM_TRACKED_COUNT) < 2) {
                gdl_guest_frame_release();
                return 5;
            }
        } else {
            if (I32(G_CAM_TRACKED_COUNT) < 2) {
                gdl_guest_frame_release();
                return 5;
            }
            if (I32(G_CAM_FAST_ZOOM) != 0) {
                I32(G_CAM_EDGE_HIT) = 0;
                I32(G_CAM_EDGE_KIND) = 0;
                I32(G_CAM_EDGE_MAX) = 0;
                gdl_guest_frame_release();
                return 5;
            }
        }
        CameraEdgeNotify(0x3C, 1);
    }
    gdl_guest_frame_release();
    return 5;
}
