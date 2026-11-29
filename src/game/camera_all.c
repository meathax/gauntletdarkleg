/* Module "camera": the initialisation of every camera record (CameraInitAll).  See camera.h. */
#include <stdint.h>
#include "gdl_guest.h"
#include "gdl_fp.h"
#include "camera.h"
#include "math/gdl_math.h"

#define I32(a) GVAR(int32_t, a)
#define I16(a) GVAR(int16_t, a)
#define U32(a) GVAR(uint32_t, a)
#define F32(a) GVAR(float, a)
#define FV(a) GPTR(float, a)

float CollFloorHeight(gaddr pos, float fallback, float radius, uint32_t kind);  /* 0x800779D0 (collision.h) */
int32_t MilestoneNearest(const float *pos);                                      /* 0x80024F80 (level_logic.h) */
void MBSetFov(float fov);                                                        /* 0x800AA938 (gdl_engine.h) */

static float from_bits(uint32_t u) { return gdl_bits_float(u); }

/* globals that only this routine names */
#define G_CIA_MAT_IDENTITY 0x80158D60u /* float[12]: identity 3x4 (G_MB_IDENTITY_MATRIX) */
#define G_CIA_FLOOR_FALLBACK 0x8021CE60u /* float [C]: level floor height (G_FLOOR_DEFAULT_Y) */
#define G_CIA_MBVIEW 0x8021D1F4u       /* gaddr [C]: MBView (G_MB_CUR_VIEW): +8 / +0xC offset, +0x14 / +0x18 size */
#define G_CIA_C18 0x80192518u          /* int32 [I]: cleared */
#define G_CIA_C8 0x801925C8u           /* int32 [I]: cleared */
#define G_CIA_EF8 0x8021CEF8u          /* int32 [I]: cleared */
#define G_CIA_CBF0 0x8021CBF0u         /* float [C]: set from the level's word at +0xC */
#define G_CIA_CBC4 0x8021CBC4u         /* float [C]: copy of G_CIA_CBF0 */
#define G_CIA_CBD4 0x8021CBD4u         /* int32 [I]: 18000 in a normal level */
#define G_CIA_PATH_NODE 0x8021CDB8u    /* gaddr [C]: record (+4 position, +0x10 pitch, +0x14 heading, +0x18 roll) of the path camera */
#define G_CIA_PATH_MODE 0x8019256Cu    /* int32 [C]: 0, 1 or the level's path kind (word +0x26 of the level box) */
#define G_CIA_PATH_TIME 0x80192570u    /* int32 [C]: frames of the path (0x708 / 0x5DC) */
#define G_CIA_P574 0x80192574u         /* float [I] */
#define G_CIA_P578 0x80192578u         /* float [I] */
#define G_CIA_P57C 0x8019257Cu         /* float [I]: copy of G_CAM_DEST_PITCH */
#define G_CIA_P580 0x80192580u         /* float [I]: copy of G_CAM_DEST_HEADING */
#define G_CIA_P588 0x80192588u         /* float [I] */
#define G_CIA_P58C 0x8019258Cu         /* float [I] */
#define G_CIA_P590 0x80192590u         /* float [I]: camera pitch */
#define G_CIA_P594 0x80192594u         /* float [I]: camera yaw */
#define G_CIA_LOCATOR7 0x80220A60u     /* float[3] [C] (G_LOCATOR7_POS_A) */
#define G_CIA_WB_LOC 0x8022BFF0u       /* world bounds (G_WORLD_BOUNDS) */

#define LEVEL_CAMREC 0x50u             /* gaddr [C]: level box record of the level (LEVEL_BOX) */

static gaddr cam_rec(int32_t cam) { return G_GAME_CAMERAS + (uint32_t)cam * CAM_STRIDE; }

/* position = base + rot(0, 0, dist): the look-at point of a camera at `eye` with the angles in its record */
static void look_ahead(gaddr c0, float *mat, float dist, float *out)
{
    float v[3];

    MatFromAngles(mat, FV(c0 + CAM_ANGLES));
    v[0] = 0.0f;
    v[1] = 0.0f;
    v[2] = dist;
    MatRotateVec(v, out, mat);
}

/* 0x800551C8
 * Resets every camera (the six records, the shake, the tracked list's counters, the zoom limits and the edge
 * events) and sets camera 0 up for the game state: 0x400A (fixed viewpoint), 0x400C / 0x4012 / 0x4017 (eye and
 * look-at offsets of CameraFromOffsets), 0x8007 (fixed viewpoint), 0x8008 (the scripted fly-through: from the
 * floor below the first locator, a level path record, or the first milestone), any other game state with a level
 * (a camera from the level's settings: direction, pitch, distance limits and screen size) and, when `fixed` is
 * not 0, a camera looking along -z from the origin.  Then the render positions, the screen box and the field of
 * view are set, the tracked list is cleared and camera 0 integrated once. */
void CameraInitAll(int32_t fixed)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    gaddr c0 = cam_rec(0);
    float mat[12], out[3];
    int32_t i;
    int32_t extra = 0; /* G_CAM_VP_FULL + 0xC: 0x40 (0x2A for a 256-wide display) once a level is set */

    I32(G_CAM_TITLE_C3) = 0;
    I32(G_CAM_OFS_USED) = 0;
    I32(G_CAM_OFS_COUNTER) = 0;
    I32(G_CAMERA_FOCUS_ITEM) = -1;
    I32(G_CAM_HOLD_KIND) = -1;
    I32(G_CUR_CAMERA) = 0;
    I32(G_CAMERA_CF20) = 0;
    I32(G_CAM_EDGE_KIND) = 0;
    I32(G_CAM_EDGE_MAX) = 0;
    I32(G_CAMERA_CEE8) = 1;
    I32(G_CAM_FAST_ZOOM) = 0;
    I32(G_CAM_TX_TIMER) = 0;
    I32(G_CIA_C8) = 0;
    I32(G_CAM_TARGET_HIST_N) = 0;
    I32(G_CAM_CED8) = 0;
    I32(G_TRANSMITTER_CT) = -1;
    I32(G_CAM_TX_PREV) = -1;
    I32(G_CAM_IDLE_TIME) = 0;
    I32(G_CIA_C18) = 0;
    I32(G_CAM_TURN_HOLD) = 600;
    I32(G_CAM_DIRECTION) = 0;
    I32(G_CAM_TURN_DIR) = 1;
    I32(G_DEBUG_CAMERA) = 0;
    I32(G_CAM_PITCH_DIR) = 1;
    I32(G_CAMERA_FREEZE2) = 0;
    I32(G_CAM_BACK_OFS) = 0;
    I32(G_CAM_SIDE_OFS) = 0;
    I32(G_CAM_ZOOM_RATE_PREV) = 0;
    I32(G_CAM_ZOOM_RATE) = 0;
    U32(G_CAM_DIST_MIN) = 0x41D00000u;
    U32(G_CAM_DIST_MAX) = 0x42000000u;
    U32(G_CAM_PITCH_CUR) = 0x3F333333u;
    U32(G_CAM_PITCH_GOAL) = 0x3F333333u;
    I32(G_CAMERA_FREEZE) = 0;
    I32(G_CIA_EF8) = 0;
    I32(G_SHAKE_KIND) = 0;
    I32(G_SHAKE_ON) = 0;
    I32(G_SHAKE_DELAY) = 0;
    I32(G_SHAKE_FRAMES) = 0;
    I32(G_SHAKE_AMOUNT) = 0;
    I32(G_SHAKE_PRIO) = 0;
    for (i = 0; i < 6; i++) {
        gaddr c = cam_rec(i);
        uint32_t k;

        I32(c + CAM_ACTIVE) = 0;
        MatCopy3x4(FV(G_CIA_MAT_IDENTITY), FV(c + CAM_ROT));
        for (k = 0x34; k <= 0x90; k += 4)
            I32(c + k) = 0;
        for (k = 0xEC; k <= 0x13C; k += 4)
            I32(c + k) = 0;
        I32(c + 0xA8) = 0;
        I32(c + 0x98) = -1;
        I32(c + 0xA4) = 0;
        I32(c + 0xA0) = 0;
        I32(c + 0x9C) = 0;
        I32(c + 0xB8) = 0;
        I32(c + 0xB4) = 0;
        I32(c + 0xB0) = 0;
        I32(c + 0xAC) = 0;
        I32(c + 0xC0) = -1;
        I32(c + 0xBC) = -1;
        I32(c + 0xC4) = 0;
        I32(c + 0xCC) = -1;
        I32(c + 0xC8) = -1;
        I32(c + 0xE8) = 0;
        I32(c + 0xE4) = 0;
        I32(c + 0xE0) = 0;
        I32(c + 0xDC) = 0;
        I32(c + 0xD8) = 0;
        I32(c + 0xD4) = 0;
        I32(c + 0xD0) = 0;
        U32(c + CAM_DIST) = 0x42480000u;
    }
    if (fixed == 0) {
        int32_t state = I32(G_GAME_STATE);

        if (state == 0x400A) {
            CameraSetModes(0, 2, 1);
            I32(c0 + CAM_EYE + 0) = 0;
            F32(c0 + CAM_EYE + 4) = from_bits(0x40C00000u);
            F32(c0 + CAM_EYE + 8) = from_bits(0x41A00000u);
            I32(c0 + CAM_TARGET + 0) = 0;
            F32(c0 + CAM_TARGET + 4) = from_bits(0x40000000u);
            I32(c0 + CAM_TARGET + 8) = 0;
            I32(c0 + CAM_ACTIVE) = 1;
        } else if (state == 0x400C || state == 0x4012 || state == 0x4017) {
            float pi = from_bits(0x40490FDBu);

            CameraSetModes(0, 2, 1);
            F32(c0 + 0xB0) = pi;
            F32(c0 + CAM_ANGLES + 4) = pi;
            I32(c0 + 0xB4) = 0;
            F32(G_CAM_EYE_OFS + 0) = from_bits(0xC1B4CCCDu);
            F32(G_CAM_EYE_OFS + 8) = from_bits(0xC1B4CCCDu);
            F32(G_CAM_EYE_OFS + 4) = from_bits(0x41033333u);
            F32(G_CAM_AT_OFS + 0) = from_bits(0x42033333u);
            F32(G_CAM_AT_OFS + 8) = from_bits(0x42033333u);
            F32(G_CAM_AT_OFS + 4) = from_bits(0x3F8CCCCDu);
            CameraFromOffsets();
            I32(c0 + 0xA0) = 0;
            I32(c0 + 0x9C) = 0;
            I32(c0 + CAM_ACTIVE) = 1;
        } else if (state == 0x8007) {
            CameraSetModes(0, 2, 1);
            F32(c0 + CAM_EYE + 0) = from_bits(0xC1E5EB85u);
            F32(c0 + CAM_EYE + 4) = from_bits(0x42540A3Du);
            F32(c0 + CAM_EYE + 8) = from_bits(0x429E0000u);
            F32(c0 + CAM_TARGET + 0) = from_bits(0xC1D7AE14u);
            F32(c0 + CAM_TARGET + 4) = from_bits(0x42423D71u);
            F32(c0 + CAM_TARGET + 8) = from_bits(0x42814CCDu);
            I32(c0 + CAM_ACTIVE) = 1;
        } else if (state == 0x8008) {
            if (I32(G_ATR_DEMO_MARKERS) == 0) {
                gaddr box = GVAR(gaddr, GVAR(gaddr, G_LEVEL_INFO) + LEVEL_CAMREC);
                int32_t mode;

                I32(G_CREATURE_COUNT) = 10;
                mode = (int32_t)I16(box + 0x26);
                I32(G_CIA_PATH_MODE) = mode;
                if (I16(box + 0x26) < 0 && GVAR(gaddr, G_CIA_PATH_NODE) == 0) {
                    I32(G_CIA_PATH_MODE) = 0;
                    I16(box + 0x26) = 0;
                }
                mode = I32(G_CIA_PATH_MODE);
                if (mode == 0) {
                    gaddr wb = G_CIA_WB_LOC;
                    float f, dist;

                    CameraSetModes(0, 5, 1);
                    U32(c0 + CAM_TARGET + 0) = U32(wb + 0x38);
                    U32(c0 + CAM_TARGET + 4) = U32(wb + 0x3C);
                    U32(c0 + CAM_TARGET + 8) = U32(wb + 0x40);
                    U32(c0 + CAM_TARGET + 4) = U32(wb + 0x24);
                    for (;;) {
                        f = CollFloorHeight(c0 + CAM_TARGET, F32(G_CIA_FLOOR_FALLBACK), from_bits(0x3DCCCCCDu), 0);
                        if (!(f == F32(G_CIA_FLOOR_FALLBACK) && F32(wb + 0x18) < f))
                            break;
                        F32(c0 + CAM_TARGET + 4) = F32(c0 + CAM_TARGET + 4) - from_bits(0x41200000u);
                    }
                    if (f == F32(G_CIA_FLOOR_FALLBACK))
                        F32(c0 + CAM_TARGET + 4) = F32(wb + 0x3C);
                    else
                        F32(c0 + CAM_TARGET + 4) = f + from_bits(0x40A00000u);
                    if (F32(c0 + CAM_TARGET + 4) < F32(G_CIA_LOCATOR7 + 4))
                        F32(c0 + CAM_TARGET + 4) = F32(G_CIA_LOCATOR7 + 4);
                    dist = F32(box + 0x28);
                    F32(c0 + CAM_DIST) = dist;
                    I32(c0 + CAM_ANGLES + 4) = 0;
                    I32(c0 + CAM_ANGLES + 8) = 0;
                    F32(c0 + 0xB0) = dist * from_bits(0x3F2AAAB0u);
                    F32(c0 + 0xB4) = F32(wb + 0x3C) + from_bits(0x41200000u);
                    F32(c0 + 0xB8) = F32(c0 + 0xB4) + from_bits(0x3F800000u);
                    U32(c0 + CAM_ANGLES) = 0x3F685697u;
                    look_ahead(c0, mat, F32(c0 + CAM_DIST), out);
                    F32(c0 + CAM_EYE + 0) = F32(c0 + CAM_TARGET + 0) + out[0];
                    F32(c0 + CAM_EYE + 4) = F32(c0 + CAM_TARGET + 4) + out[1];
                    F32(c0 + CAM_EYE + 8) = F32(c0 + CAM_TARGET + 8) + out[2];
                    VecMoveToward(FV(c0 + CAM_TARGET), FV(c0 + CAM_EYE), F32(c0 + CAM_DIST));
                    I32(c0 + CAM_ACTIVE) = 1;
                    I32(G_CIA_PATH_TIME) = 0x708;
                } else if (mode != 1) {
                    gaddr n = GVAR(gaddr, G_CIA_PATH_NODE);

                    U32(c0 + CAM_EYE + 0) = U32(n + 4);
                    U32(c0 + CAM_EYE + 4) = U32(n + 8);
                    U32(c0 + CAM_EYE + 8) = U32(n + 0xC);
                    U32(c0 + CAM_ANGLES + 0) = U32(n + 0x10);
                    U32(c0 + CAM_ANGLES + 4) = U32(n + 0x14);
                    U32(c0 + CAM_ANGLES + 8) = U32(n + 0x18);
                    F32(c0 + CAM_DIST) = from_bits(0x41A00000u);
                    look_ahead(c0, mat, F32(c0 + CAM_DIST), out);
                    F32(c0 + CAM_TARGET + 0) = F32(c0 + CAM_EYE + 0) + out[0];
                    F32(c0 + CAM_TARGET + 4) = F32(c0 + CAM_EYE + 4) + out[1];
                    F32(c0 + CAM_TARGET + 8) = F32(c0 + CAM_EYE + 8) + out[2];
                    CameraSetModes(0, 2, 1);
                    I32(c0 + 0x98) = 0;
                    CameraPlace(0, FV(c0 + CAM_TARGET));
                    I32(c0 + CAM_ACTIVE) = 1;
                    I32(G_CIA_P578) = 0;
                    I32(G_CIA_P574) = 0;
                    I32(G_CIA_P58C) = 0;
                    I32(G_CIA_P588) = 0;
                    I32(G_CAM_YAW_RATE_PREV) = 0;
                    I32(G_CAM_YAW_RATE) = 0;
                    I32(G_CAM_PITCH_RATE_PREV) = 0;
                    I32(G_CAM_PITCH_RATE) = 0;
                    CameraTransmitterTrack(0);
                    CameraDebugDestination(0);
                    U32(G_CIA_P57C) = U32(G_CAM_DEST_PITCH);
                    U32(G_CIA_P580) = U32(G_CAM_DEST_HEADING);
                    U32(G_CAM_PITCH_GOAL) = U32(c0 + CAM_ANGLES + 0);
                    U32(G_CIA_P590) = U32(c0 + CAM_ANGLES + 0);
                    U32(G_CIA_P594) = U32(c0 + CAM_ANGLES + 4);
                    U32(G_CAM_PITCH_CUR) = U32(c0 + CAM_ANGLES + 0);
                } else {
                    CameraSetModes(0, 2, 1);
                    U32(c0 + CAM_EYE + 0) = U32(G_CIA_WB_LOC + 0x38);
                    F32(c0 + CAM_EYE + 4) = F32(G_CIA_LOCATOR7 + 4) + from_bits(0x41C80000u);
                    F32(c0 + CAM_DIST) = from_bits(0x42C80000u);
                    U32(c0 + CAM_EYE + 8) = U32(G_CIA_WB_LOC + 0x40);
                    U32(c0 + CAM_ANGLES + 0) = U32(box + 0x28);
                    I32(c0 + CAM_ANGLES + 4) = 0;
                    I32(c0 + CAM_ANGLES + 8) = 0;
                    look_ahead(c0, mat, F32(c0 + CAM_DIST), out);
                    F32(c0 + CAM_TARGET + 0) = F32(c0 + CAM_EYE + 0) + out[0];
                    F32(c0 + CAM_TARGET + 4) = F32(c0 + CAM_EYE + 4) + out[1];
                    F32(c0 + CAM_TARGET + 8) = F32(c0 + CAM_EYE + 8) + out[2];
                    VecMoveToward(FV(c0 + CAM_EYE), FV(c0 + CAM_TARGET), F32(c0 + CAM_DIST));
                    I32(c0 + CAM_ACTIVE) = mode;
                    I32(G_CIA_PATH_TIME) = 0x5DC;
                }
            } else {
                CameraSetModes(0, 2, 0);
                F32(c0 + CAM_EYE + 0) = F32(G_CIA_LOCATOR7 + 0);
                F32(c0 + CAM_EYE + 4) = F32(G_CIA_LOCATOR7 + 4);
                F32(c0 + CAM_EYE + 8) = F32(G_CIA_LOCATOR7 + 8);
                F32(c0 + CAM_EYE + 4) = CollFloorHeight(c0 + CAM_EYE, F32(G_CIA_FLOOR_FALLBACK), from_bits(0x3DCCCCCDu), 0);
                F32(c0 + CAM_EYE + 4) = F32(c0 + CAM_EYE + 4) + from_bits(0x40900000u);
                I32(c0 + 0xA0) = MilestoneNearest(FV(c0 + CAM_EYE));
                I32(c0 + CAM_ANGLES + 0) = 0;
                F32(c0 + CAM_ANGLES + 4) = HeadingTo(FV(G_MILESTONES + (uint32_t)I32(c0 + 0xA0) * MILESTONE_STRIDE + 0x28), FV(c0 + CAM_EYE));
                I32(c0 + CAM_ANGLES + 8) = 0;
                F32(c0 + CAM_DIST) = from_bits(0x41700000u);
                U32(c0 + 0xB0) = U32(c0 + CAM_ANGLES + 4);
                look_ahead(c0, mat, F32(c0 + CAM_DIST), out);
                F32(c0 + CAM_TARGET + 0) = F32(c0 + CAM_EYE + 0) + out[0];
                F32(c0 + CAM_TARGET + 4) = F32(c0 + CAM_EYE + 4) + out[1];
                F32(c0 + CAM_TARGET + 8) = F32(c0 + CAM_EYE + 8) + out[2];
                VecMoveToward(FV(c0 + CAM_EYE), FV(c0 + CAM_TARGET), F32(c0 + CAM_DIST));
                CameraPlace(0, FV(c0 + CAM_TARGET));
                I32(c0 + 0x98) = -1;
                I32(c0 + CAM_ACTIVE) = 1;
            }
        } else if (GVAR(gaddr, G_LEVEL_INFO) != 0) {
            gaddr level = GVAR(gaddr, G_LEVEL_INFO);
            gaddr box = GVAR(gaddr, level + LEVEL_CAMREC);

            CameraSetModes(0, 1, 0);
            I32(c0 + CAM_TARGET + 0) = 0;
            I32(c0 + CAM_TARGET + 4) = 0;
            I32(c0 + CAM_TARGET + 8) = 0;
            I32(c0 + CAM_EYE + 0) = 0;
            I32(c0 + CAM_EYE + 4) = 0;
            I32(c0 + CAM_EYE + 8) = 0;
            F32(c0 + CAM_DIST) = from_bits(0x420C0000u);
            I32(G_CAM_DIRECTION) = (int32_t)I16(box + 0);
            U32(G_CAM_PITCH_CUR) = U32(box + 4);
            U32(G_CAM_PITCH_MIN) = U32(box + 8);
            I32(G_CAM_PITCH_DIR) = (int32_t)I16(box + 2);
            U32(G_CAM_DIST_MIN) = U32(box + 0x2C);
            U32(G_CAM_DIST_MAX) = U32(box + 0x30);
            if ((U32(level) & 4u) != 0) {
                if (I32(G_CAM_PRINT_MODE) < 2)
                    F32(G_CIA_CBF0) = (float)(int32_t)I16(level + 0xC) + from_bits(0x3F7D70A4u);
                else
                    U32(G_CIA_CBF0) = 0x4348FD71u;
                U32(G_CIA_CBC4) = U32(G_CIA_CBF0);
            }
            extra = 0x40;
            I32(G_CIA_CBD4) = 0x4650;
            I32(c0 + CAM_ACTIVE) = 1;
            if (I32(G_SCREEN_HEIGHT) == 0x100)
                extra = 0x2A;
            I32(G_CREATURE_COUNT) = (int32_t)I16(box + 0x34);
            U32(G_CAM_PITCH_GOAL) = U32(G_CAM_PITCH_CUR);
        }
    } else {
        CameraSetModes(0, 2, 1);
        I32(c0 + CAM_EYE + 0) = 0;
        I32(c0 + CAM_EYE + 4) = 0;
        I32(c0 + CAM_EYE + 8) = 0;
        I32(c0 + CAM_TARGET + 0) = 0;
        I32(c0 + CAM_TARGET + 4) = 0;
        F32(c0 + CAM_TARGET + 8) = from_bits(0xBF800000u);
        I32(c0 + CAM_ACTIVE) = 1;
    }
    U32(G_CAM_DEBUG_YAW) = GPTR(uint32_t, G_CAM_DIRECTION_YAW)[I32(G_CAM_DIRECTION)];
    for (i = 0; i < 6; i++) {
        gaddr c = cam_rec(i);

        U32(c + CAM_RENDER_POS + 0) = U32(c + CAM_EYE + 0);
        U32(c + CAM_RENDER_POS + 4) = U32(c + CAM_EYE + 4);
        U32(c + CAM_RENDER_POS + 8) = U32(c + CAM_EYE + 8);
    }
    for (i = 2; i >= 0; i--)
        I32(G_CAM_YAW_HIST + (uint32_t)i * 4) = 0;
    I32(G_CAM_VP_FULL) = 0;
    I32(G_CAM_VP_BORDER) = 0;
    I32(G_CAM_VP_FULL + 4) = I32(G_SCREEN_WIDTH);
    I32(G_CAM_VP_FULL + 8) = I32(G_SCREEN_HEIGHT);
    F32(G_BOSS_CAM_CEB8) = from_bits(0x3F800000u);
    F32(G_BOSS_CAM_CF18) = from_bits(0x3F800000u);
    I32(G_CAM_VP_FULL + 0xC) = extra;
    CameraApplyViewportRect();
    MBSetFov(from_bits(0x3F860A92u));
    {
        gaddr v = GVAR(gaddr, G_CIA_MBVIEW);
        float half = from_bits(0x3F000000u);

        I32(G_SCREEN_LEFT) = (int32_t)(-(F32(v + 0x14) * half - F32(v + 8)));
        I32(G_SCREEN_RIGHT) = (int32_t)(F32(v + 8) + F32(v + 0x14) * half);
        I32(G_SCREEN_BOTTOM) = (int32_t)(F32(v + 0xC) + F32(v + 0x18) * half);
        I32(G_SCREEN_TOP) = (int32_t)(-(F32(v + 0x18) * half - F32(v + 0xC)));
    }
    CameraTrackClear();
    CameraIntegrate(0, 0);
    for (i = 0; i < 6; i++) {
        gaddr c = cam_rec(i);

        I32(c + 0x40) = 0;
        I32(c + 0x44) = 0;
        I32(c + 0x48) = 0;
        U32(c + 0x34) = U32(c + 0x28);
        U32(c + 0x38) = U32(c + 0x2C);
        U32(c + 0x3C) = U32(c + 0x30);
    }
}
