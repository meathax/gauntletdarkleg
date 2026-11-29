/* Module "camera": the cameras at the start of a level.  See camera.h. */
#include <stdint.h>
#include "gdl_guest.h"
#include "gdl_fp.h"
#include "camera.h"
#include "math/gdl_math.h"
#include "libm/gdl_libm.h"

void PlayerFloorAttach(gaddr player, int32_t offset); /* 0x80019B90 (pickups_hud.h) */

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

/* an angle plus pi, wrapped into -pi < a <= pi */
static float wrapped_plus_pi(float angle)
{
    float f = angle + PI_F;

    if (PI_F < f)
        return f - TWO_PI_F;
    if (f <= NEG_PI_F)
        return f + TWO_PI_F;
    return f;
}

/* 0x8005D0B8
 * Sets up the cameras of a level.  The level box (level record +0x50) gets its limits from the level bounds
 * unless it has its own (byte +0x24), the look-at clamp box is taken from it, and camera 0 becomes the gameplay
 * camera (mode 3, sub-mode 2) with the look-at point at the tracked objects or at the first locator 7 position,
 * its yaw the scroll direction yaw and, with G_TRANSMITTER_ALL, the one of the transmitter blend.  Camera 1 is a
 * camera that follows a player (mode 4); camera 2 (unless the game state is 0x8006 or 0x8003, `force` is set or
 * there is no transmitter G_TRANSMITTER_A) looks from that transmitter at the first locator (the level title
 * camera, with the title overlay started); camera 3 (mode 5) looks down from 80 units above camera 0's look-at
 * point.  Every camera is integrated once and its previous render position set. */
void CameraInitLevel(int32_t force)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    gaddr level = GVAR(gaddr, GVAR(gaddr, G_LEVEL_INFO) + LEVEL_BOX);
    gaddr wb = G_WORLD_BOUNDS;
    gaddr c0 = cam_rec(0), c1 = cam_rec(1), c2 = cam_rec(2), c3 = cam_rec(3);
    float mat[9], tmp[3], out[3];
    int32_t i;

    I32(G_CAM_HOLD_KIND) = -1;
    I32(G_CAM_CF0C) = -1;
    I32(G_CAMERA_FOCUS_ITEM) = -1;
    for (i = 0; i < 4; i++) {
        gaddr player = G_PLAYERS + (uint32_t)i * PLAYER_STRIDE;

        if (I32(player + PL_STATE) == 1)
            PlayerFloorAttach(player, 1);
    }
    I32(G_CREATURE_COUNT) = (int32_t)I16(level + 0x34);
    if (I32(G_GAME_STATE) == 0x8008)
        I32(G_CREATURE_COUNT) = 10;
    if (GVAR(int8_t, level + 0x24) == 0) {
        F32(level + 0x0C) = F32(wb + 0x14) + from_bits(0x41000000u);
        F32(level + 0x10) = F32(wb + 0x18) + 0.0f;
        F32(level + 0x14) = F32(wb + 0x1C) + from_bits(0x41000000u);
        F32(level + 0x18) = F32(wb + 0x20) + from_bits(0xC1000000u);
        F32(level + 0x1C) = F32(wb + 0x24) + from_bits(0x40800000u);
        F32(level + 0x20) = F32(wb + 0x28) + from_bits(0xC1000000u);
    }
    U32(G_CAM_CLAMP_LO + 0) = U32(level + 0x0C);
    U32(G_CAM_CLAMP_LO + 4) = U32(level + 0x10);
    U32(G_CAM_CLAMP_LO + 8) = U32(level + 0x14);
    U32(G_CAM_CLAMP_HI + 0) = U32(level + 0x18);
    U32(G_CAM_CLAMP_HI + 4) = U32(level + 0x1C);
    U32(G_CAM_CLAMP_HI + 8) = U32(level + 0x20);
    I32(G_CAM_CLAMP_STATE) = 2;
    CameraSetModes(0, 3, 2);
    I32(c0 + CAM_VIEW_STATE) = 3;
    I32(G_CAM_TARGET_HIST_N) = 0;
    I32(G_TRANSMITTER_CT) = -1;
    I32(G_CAM_IDLE_TIME) = 0;
    I32(G_DEBUG_CAMERA) = 0;
    for (i = 0x64; i <= 0x78; i += 4)
        I32(c0 + (uint32_t)i) = 0;
    I32(G_CAMERA_CF20) = 0;
    if (I32(G_CAM_TRACKED_COUNT) == 0) {
        uint32_t x = U32(G_LOCATOR7_POS_A), y = U32(G_LOCATOR7_POS_A + 4), z = U32(G_LOCATOR7_POS_A + 8);

        U32(c0 + 0xF8) = x;
        U32(c0 + 0xFC) = y;
        U32(c0 + 0x11C) = x;
        U32(c0 + 0x120) = y;
        U32(c0 + 0x128) = x;
        U32(c0 + 0x12C) = y;
        U32(c0 + 0x100) = z;
        U32(c0 + 0x124) = z;
        U32(c0 + 0x130) = z;
    } else {
        CameraFocusPoint(0, FV(c0 + 0xF8));
    }
    U32(G_CAM_DEBUG_YAW) = GPTR(uint32_t, G_CAM_DIRECTION_YAW)[I32(G_CAM_DIRECTION)];
    if (I32(G_TRANSMITTER_ALL) != 0) {
        I16(GVAR(gaddr, G_TRANSMITTER_A) + 2) = 0;
        CameraTransmitterBlend(0, from_bits(0x3F000000u));
        F32(G_CAM_PITCH_CUR) = F32(G_CAM_PITCH_GOAL);
        F32(c0 + 0x7C) = F32(G_CAM_PITCH_GOAL);
        F32(c0 + 0x80) = F32(G_CAM_DEBUG_YAW);
    }
    CameraUpdateAngles(0, 1);
    CameraAvoidWalls(0);
    if (I32(G_CAM_MOVED) != 0)
        VecMoveToward(FV(c0 + 0xF8), FV(c0 + 0x4C), F32(c0 + 0x94));
    U32(c0 + 0x134) = U32(c0 + 0x4C);
    U32(c0 + 0x138) = U32(c0 + 0x50);
    U32(c0 + 0x13C) = U32(c0 + 0x54);
    U32(c0 + 0x11C) = U32(c0 + 0xF8);
    U32(c0 + 0x120) = U32(c0 + 0xFC);
    U32(c0 + 0x124) = U32(c0 + 0x100);
    CameraPlace(0, FV(c0 + 0xF8));
    I32(c0 + CAM_ACTIVE) = 1;

    CameraSetModes(1, 4, 0);
    I32(c1 + CAM_VIEW_STATE) = 0;
    GVAR(gaddr, c1 + CAM_FOLLOW_NODE) = CameraFocusPlayerNext(0);
    I32(c1 + CAM_ACTIVE) = 1;

    if (I32(G_GAME_STATE) == 0x8006 || I32(G_GAME_STATE) == 0x8003 || force != 0 || GVAR(gaddr, G_TRANSMITTER_A) == 0) {
        I32(c2 + CAM_ACTIVE) = 0;
        I32(G_CUR_CAMERA) = 0;
    } else {
        gaddr t = GVAR(gaddr, G_TRANSMITTER_A);
        float pitch, dx, dy, dz, len, f, z;

        U32(c2 + 0x4C) = U32(t + 4);
        U32(c2 + 0x50) = U32(t + 8);
        U32(c2 + 0x54) = U32(t + 0xC);
        pitch = F32(t + 0x10);
        F32(c2 + 0x7C) = -pitch;
        U32(c2 + 0x84) = U32(t + 0x18);
        F32(c2 + 0x80) = wrapped_plus_pi(F32(t + 0x14));
        MatFromAngles(mat, FV(c2 + 0x7C));
        dx = F32(c2 + 0x4C) - F32(G_LOCATOR7_POS_A);
        dy = F32(c2 + 0x50) - F32(G_LOCATOR7_POS_A + 4);
        dz = F32(c2 + 0x54) - F32(G_LOCATOR7_POS_A + 8);
        len = dy * dy + dx * dx + dz * dz;
        f = __builtin_sqrtf(len);
        if (f != f)
            f = gdl_sqrtf(len);
        F32(c2 + 0x94) = f;
        tmp[0] = 0.0f;
        tmp[1] = 0.0f;
        tmp[2] = F32(c2 + 0x94);
        MatRotateVec(tmp, out, mat);
        F32(c2 + 0xF8) = F32(c2 + 0x4C) + out[0];
        F32(c2 + 0xFC) = F32(c2 + 0x50) + out[1];
        f = F32(c2 + 0x80) + PI_F;
        z = F32(c2 + 0x54) + out[2];
        F32(c2 + 0x80) = f;
        F32(c2 + 0x100) = z;
        if (PI_F < f)
            f = f - TWO_PI_F;
        else if (f <= NEG_PI_F)
            f = f + TWO_PI_F;
        F32(c2 + 0x80) = f;
        CameraSetModes(2, 2, 1);
        I32(c2 + CAM_VIEW_STATE) = 0;
        CameraPlace(2, FV(c2 + 0xF8));
        I32(G_DEBUG_CAMERA) = 0x5B;
        I32(G_CAMERA_FREEZE) = 1;
        CameraTitleStart();
        I32(G_CUR_CAMERA) = 2;
        I32(c2 + CAM_ACTIVE) = 1;
    }

    CameraSetModes(3, 5, 2);
    I32(c3 + CAM_VIEW_STATE) = 0;
    for (i = 0x64; i <= 0x78; i += 4)
        I32(c3 + (uint32_t)i) = 0;
    U32(c3 + 0xF8) = U32(c0 + 0xF8);
    U32(c3 + 0xFC) = U32(c0 + 0xFC);
    {
        uint32_t z = U32(c0 + 0x100);

        F32(c3 + 0x7C) = from_bits(0x3F91361Eu);
        I32(c3 + 0x80) = 0;
        I32(c3 + 0x84) = 0;
        F32(c3 + 0x94) = from_bits(0x42A00000u);
        U32(c3 + 0x100) = z;
    }
    MatFromAngles(mat, FV(c3 + 0x7C));
    tmp[0] = 0.0f;
    tmp[1] = 0.0f;
    tmp[2] = F32(c3 + 0x94);
    MatRotateVec(tmp, out, mat);
    F32(c3 + 0x4C) = F32(c3 + 0xF8) + out[0];
    F32(c3 + 0x50) = F32(c3 + 0xFC) + out[1];
    F32(c3 + 0x54) = F32(c3 + 0x100) + out[2];
    CameraPlace(3, FV(c3 + 0xF8));
    I32(c3 + CAM_ACTIVE) = 1;
    for (i = 0; i < 4; i++) {
        gaddr c = cam_rec(i);

        CameraIntegrate(i, 0);
        I32(c + 0x40) = 0;
        I32(c + 0x44) = 0;
        I32(c + 0x48) = 0;
        U32(c + 0x34) = U32(c + 0x28);
        U32(c + 0x38) = U32(c + 0x2C);
        U32(c + 0x3C) = U32(c + 0x30);
    }
}
