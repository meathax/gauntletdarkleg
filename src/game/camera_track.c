/* Module "camera": the list of objects the gameplay camera keeps in view
 * (15 slots of 0x34 bytes at G_CAM_TRACKED).  See camera.h. */
#include <stdint.h>
#include "gdl_guest.h"
#include "gdl_fp.h"
#include "camera.h"
#include "libm/gdl_libm.h"

#define I32(a) GVAR(int32_t, a)
#define U32(a) GVAR(uint32_t, a)
#define F32(a) GVAR(float, a)
#define BIG_F gdl_bits_float(0x4B189680u) /* 1e7: empty box bound */

static gaddr trk(int32_t i) { return G_CAM_TRACKED + (uint32_t)i * TRK_STRIDE; }

/* 0x80056844  Empties the tracked-object list. */
void CameraTrackClear(void)
{
    for (int32_t i = 0; i < CAM_TRACKED_MAX; i++) {
        gaddr e = trk(i);
        U32(e + 0x00) = 0;
        U32(e + 0x04) = 0;
        U32(e + 0x08) = 0;
        U32(e + 0x0C) = 0;
        U32(e + 0x10) = 0;
    }
    I32(G_CAM_TRACKED_COUNT) = 0;
}

/* 0x80056970  (no caller) Stores `active` in the slot of `node`; does nothing
 * when `active` is 0, the list is empty or the node is not tracked. */
void CameraTrackSetActive(gaddr node, uint32_t active)
{
    if (I32(G_CAM_TRACKED_COUNT) == 0 || active == 0)
        return;
    for (int32_t i = 0; i < CAM_TRACKED_MAX; i++) {
        gaddr e = trk(i);
        if (U32(e + TRK_ACTIVE) != 0 && U32(e + TRK_NODE) == node) {
            U32(e + TRK_ACTIVE) = active;
            return;
        }
    }
}

/* the word at `ofs` of the slot of `node`, 0 when it is not tracked */
static float track_word(gaddr node, uint32_t ofs)
{
    if (I32(G_CAM_TRACKED_COUNT) != 0)
        for (int32_t i = 0; i < CAM_TRACKED_MAX; i++) {
            gaddr e = trk(i);
            if (U32(e + TRK_ACTIVE) != 0 && U32(e + TRK_NODE) == node)
                return F32(e + ofs);
        }
    return 0.0f;
}

/* 0x80056A5C  (no caller) The float at +0x14 of the slot of `node`, 0 when it is not tracked. */
float CameraTrackGet14(gaddr node) { return track_word(node, TRK_14); }

/* 0x80056AB8  (no caller) The float at +0x1C of the slot of `node`, 0 when it is not tracked. */
float CameraTrackGet1C(gaddr node) { return track_word(node, TRK_1C); }

static gaddr cam_rec(int32_t cam) { return G_GAME_CAMERAS + (uint32_t)cam * CAM_STRIDE; }

static void copy3(float *dst, const float *src)
{
    dst[0] = src[0];
    dst[1] = src[1];
    dst[2] = src[2];
}

/* the tail of CameraFocusPoint: both debug points become `out` */
static void focus_points(gaddr c, const float *out)
{
    F32(c + CAM_DBG_POINT_A) = out[0];
    F32(c + CAM_DBG_POINT_A + 4) = out[1];
    F32(c + CAM_DBG_POINT_A + 8) = out[2];
    F32(c + CAM_DBG_POINT_B) = out[0];
    F32(c + CAM_DBG_POINT_B + 4) = out[1];
    F32(c + CAM_DBG_POINT_B + 8) = out[2];
}

/* 0x80055F80  The point camera `cam` should look at, into `out` (also into
 * the two debug points +0x11C / +0x128); the previous look-at point is saved
 * at +0x104.
 *   - G_LEVEL_MODE < 0: the origin (look-at point cleared), except in
 *     sub-mode 1, which keeps `out`;
 *   - sub-mode 1, or attract / demo (game state bit 0x4000) without players:
 *     the camera's own look-at point;
 *   - sub-modes 3, 5..9: the centre (+0x38) of the record at +0xE8, else the
 *     look-at point; sub-mode 10: the transmitter at the cursor +0xE4 when
 *     its word +2 is set, else the look-at point;
 *   - otherwise, once the camera has spent 180 fields on it, the node
 *     position of the object G_CAMERA_FOCUS_ITEM;
 *   - otherwise the centre of the box around the tracked objects (only player
 *     0 with game flag 4 or G_STEP_LOCK); camera mode 3 pushes it by a quarter
 *     of the box depth (G_TRANSMITTER_ALL clear) or by 3/8 of the box along
 *     the view; outside G_CAMERA_FREEZE and with G_CAM_CLAMP_STATE below 2 the
 *     point is clamped into the box G_CAM_CLAMP_LO .. HI (G_CAM_CLAMPED tells),
 *     and while G_CAM_CLAMP_STATE is set the unclamped point is used until
 *     clamping no longer moves it.  The field counter +0xA8 advances. */
void CameraFocusPoint(int32_t cam, float *out)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr c = cam_rec(cam);
    float *target = GPTR(float, c + CAM_TARGET);
    float *prev = GPTR(float, c + CAM_TARGET_PREV);
    prev[1] = target[1];
    prev[0] = target[0];
    prev[2] = target[2];
    int32_t sub = I32(c + CAM_SUBMODE);

    if (I32(G_LEVEL_MODE) < 0) {
        if (sub != 1) {
            target[0] = 0.0f;
            target[1] = 0.0f;
            target[2] = 0.0f;
            out[0] = 0.0f;
            out[1] = target[1];
            out[2] = target[2];
        }
        focus_points(c, out);
        return;
    }
    if (sub == 1 || ((I32(G_GAME_STATE) & 0x4000) != 0 && I32(G_PLAYERS_IN_GAME) == 0)) {
        copy3(out, target);
        focus_points(c, out);
        return;
    }
    if (sub == 3 || sub == 5 || sub == 6 || sub == 7 || sub == 8 || sub == 9) {
        if (U32(c + CAM_FOCUS_REC) != 0) {
            out[0] = F32(U32(c + CAM_FOCUS_REC) + 0x38);
            out[1] = F32(U32(c + CAM_FOCUS_REC) + 0x3C);
            out[2] = F32(U32(c + CAM_FOCUS_REC) + 0x40);
        } else {
            copy3(out, target);
        }
        focus_points(c, out);
        return;
    }
    if (sub == 10) {
        gaddr t = G_TRANSMITTER_1 + (uint32_t)I32(c + CAM_CUR_TRANSMITTER) * TRANSMITTER_STRIDE;
        if (GVAR(int16_t, t + 2) != 0) {
            out[0] = F32(t + 4);
            out[1] = F32(G_TRANSMITTER_1 + (uint32_t)I32(c + CAM_CUR_TRANSMITTER) * TRANSMITTER_STRIDE + 8);
            out[2] = F32(G_TRANSMITTER_1 + (uint32_t)I32(c + CAM_CUR_TRANSMITTER) * TRANSMITTER_STRIDE + 0xC);
        } else {
            copy3(out, target);
        }
        focus_points(c, out);
        return;
    }
    if (I32(G_CAMERA_CEE8) == 0)
        I32(c + CAM_FOCUS_TIME) = 0;
    if (!(I32(c + CAM_FOCUS_TIME) < 180) && 0 <= I32(G_CAMERA_FOCUS_ITEM)) {
        gaddr o = U32(G_ITEMS) + (uint32_t)I32(G_CAMERA_FOCUS_ITEM) * OBJECT_STRIDE;
        out[0] = F32(U32(U32(o + 0xC4) + 0x28) + 0x60);
        o = U32(G_ITEMS) + (uint32_t)I32(G_CAMERA_FOCUS_ITEM) * OBJECT_STRIDE;
        out[1] = F32(U32(U32(o + 0xC4) + 0x28) + 0x64);
        float x = out[0];
        out[2] = F32(U32(U32(o + 0xC4) + 0x28) + 0x68);
        F32(c + CAM_DBG_POINT_A) = x;
        F32(c + CAM_DBG_POINT_A + 4) = out[1];
        F32(c + CAM_DBG_POINT_A + 8) = out[2];
        F32(c + CAM_DBG_POINT_B) = out[0];
        F32(c + CAM_DBG_POINT_B + 4) = out[1];
        F32(c + CAM_DBG_POINT_B + 8) = out[2];
        return;
    }

    /* box around the tracked objects */
    float min_x = BIG_F, min_y = BIG_F, min_z = BIG_F;
    float max_x = -BIG_F, max_y = -BIG_F, max_z = -BIG_F;
    uint32_t only_p0 = I32(G_GAME_FLAGS) & 4;
    uint32_t lock = U32(G_STEP_LOCK);
    for (int32_t i = 0; i < CAM_TRACKED_MAX; i++) {
        gaddr e = trk(i);
        if (I32(e + TRK_ACTIVE) <= 0)
            continue;
        if ((only_p0 != 0 || lock != 0) && U32(e + TRK_NODE) != G_PLAYERS + PL_POS_PTR)
            continue;
        const float *p = GPTR(float, U32(e + TRK_NODE) + 0x38);
        float x = p[0], y = p[1], z = p[2];
        if (!(min_x <= x)) min_x = x;
        if (max_x < x) max_x = x;
        if (!(min_y <= y)) min_y = y;
        if (!(y <= max_y)) max_y = y;
        if (!(min_z <= z)) min_z = z;
        if (!(z <= max_z)) max_z = z;
    }
    out[0] = (min_x + max_x) * 0.5f;
    out[1] = (min_y + max_y) * 0.5f;
    out[2] = (min_z + max_z) * 0.5f;
    F32(c + CAM_DBG_POINT_B) = out[0];
    F32(c + CAM_DBG_POINT_B + 4) = out[1];
    F32(c + CAM_DBG_POINT_B + 8) = out[2];
    if (I32(c + CAM_MODE) == 3) {
        if (I32(G_TRANSMITTER_ALL) == 0) {
            float d = (max_z - min_z) * 0.5f;
            d = d * gdl_cosf(F32(c + CAM_ANGLES));
            out[2] = d * 0.5f + out[2];
        } else {
            float dx = (max_x - min_x) * 0.5f;
            float dz = (max_z - min_z) * 0.5f;
            dx = dx * 0.75f;
            float cp = gdl_cos(F32(c + CAM_ANGLES));
            dz = dz * 0.75f;
            dx = dx * cp;
            out[0] = dx * gdl_sin(F32(c + CAM_ANGLES + 4)) + out[0];
            cp = gdl_cos(F32(c + CAM_ANGLES));
            dz = dz * cp;
            out[2] = dz * gdl_cos(F32(c + CAM_ANGLES + 4)) + out[2];
        }
    }
    int32_t freeze = I32(G_CAMERA_FREEZE);
    F32(c + CAM_DBG_POINT_A) = out[0];
    F32(c + CAM_DBG_POINT_A + 4) = out[1];
    F32(c + CAM_DBG_POINT_A + 8) = out[2];
    float raw[3];
    copy3(raw, out);
    I32(G_CAM_CLAMPED) = 0;
    if (freeze == 0 && I32(G_CAM_CLAMP_STATE) < 2) {
        const float *lo = GPTR(float, G_CAM_CLAMP_LO), *hi = GPTR(float, G_CAM_CLAMP_HI);
        for (int k = 0; k < 3; k++) {
            if (out[k] < lo[k]) {
                out[k] = lo[k];
                I32(G_CAM_CLAMPED) = 1;
            } else if (hi[k] < out[k]) {
                out[k] = hi[k];
                I32(G_CAM_CLAMPED) = 1;
            }
        }
    }
    if (I32(G_CAM_CLAMP_STATE) != 0) {
        float dx = raw[0] - out[0], dy = raw[1] - out[1], dz = raw[2] - out[2];
        if (dx == 0.0f && dy == 0.0f && dz == 0.0f)
            I32(G_CAM_CLAMP_STATE) = 0;
        else
            copy3(out, raw);
    }
    I32(c + CAM_FOCUS_TIME) = I32(c + CAM_FOCUS_TIME) + I32(G_FIELDS_THIS_FRAME);
}

/* sqrt.s, falling back to the library sqrtf when the instruction gives a NaN */
static float sqrt_or_lib(float x)
{
    float d = __builtin_sqrtf(x);
    if (d != d)
        d = gdl_sqrtf(x);
    return d;
}

/* 0x80056740  Re-aims camera `cam` (sub-modes 2, 3 and from 5 on) at the
 * point CameraFocusPoint gives; with `reset` the look-at point jumps there
 * (history emptied, smoothing state cleared) and the eye distance becomes the
 * distance to it. */
void CameraTrackRecenter(int32_t cam, int32_t reset)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr c = cam_rec(cam);
    int32_t sub = I32(c + CAM_SUBMODE);
    float p[3];
    if ((uint32_t)sub < 2 || sub == 4)
        return;
    CameraFocusPoint(cam, p);
    if (reset != 0) {
        I32(G_CAM_TARGET_HIST_N) = 0;
        I32(G_CAM_CED8) = 2;
        F32(c + CAM_TARGET) = p[0];
        F32(c + CAM_TARGET + 4) = p[1];
        I32(G_TRANSMITTER_CT) = -1;
        U32(c + CAM_TARGET_VEL) = 0;
        U32(c + CAM_TARGET_VEL + 4) = 0;
        U32(c + CAM_TARGET_VEL + 8) = 0;
        F32(c + CAM_TARGET + 8) = p[2];
    }
    float dx = F32(c + CAM_EYE) - p[0];
    float dy = F32(c + CAM_EYE + 4) - p[1];
    float dz = F32(c + CAM_EYE + 8) - p[2];
    if (reset != 0)
        F32(c + CAM_DIST) = sqrt_or_lib(dz * dz + (dx * dx + dy * dy));
}

/* 0x80056888  Adds `node` (the address of an object node word) to the
 * tracked objects unless it is there already or the list is full; a new entry
 * empties the look-at history and re-aims camera 0 (jumping when it is the
 * only tracked object). */
void CameraTrackAdd(gaddr node)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    int32_t added = 0;
    if (!(I32(G_CAM_TRACKED_COUNT) < CAM_TRACKED_MAX))
        return;
    if (I32(G_CAM_TRACKED_COUNT) == 0)
        CameraTrackClear();
    for (int32_t i = 0; i < CAM_TRACKED_MAX; i++)
        if (U32(trk(i) + TRK_NODE) == node)
            return;
    for (int32_t i = 0; i < CAM_TRACKED_MAX; i++) {
        gaddr e = trk(i);
        if (U32(e + TRK_ACTIVE) == 0) {
            added = 1;
            U32(e + TRK_ACTIVE) = 1;
            U32(e + TRK_NODE) = node;
            I32(G_CAM_TRACKED_COUNT) = I32(G_CAM_TRACKED_COUNT) + added;
            break;
        }
    }
    if (added == 0)
        return;
    I32(G_CAM_TARGET_HIST_N) = 0;
    I32(G_CAM_CED8) = 3;
    CameraTrackRecenter(0, I32(G_CAM_TRACKED_COUNT) == 1);
}

/* 0x800569C4  Removes `node` from the tracked objects and re-aims camera 0
 * (without a jump). */
void CameraTrackRemove(gaddr node)
{
    int32_t removed = 0;
    if (I32(G_CAM_TRACKED_COUNT) == 0)
        return;
    for (int32_t i = 0; i < CAM_TRACKED_MAX; i++) {
        gaddr e = trk(i);
        if (U32(e + TRK_ACTIVE) != 0 && U32(e + TRK_NODE) == node) {
            int32_t n = I32(G_CAM_TRACKED_COUNT);
            removed = 1;
            U32(e + 0x00) = 0;
            U32(e + 0x04) = 0;
            U32(e + 0x08) = 0;
            U32(e + 0x0C) = 0;
            U32(e + 0x10) = 0;
            I32(G_CAM_TRACKED_COUNT) = n - 1;
            break;
        }
    }
    if (removed != 0)
        CameraTrackRecenter(0, 0);
}
