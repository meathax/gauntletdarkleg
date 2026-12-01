/* Module "camera": viewport, wall avoidance of the gameplay camera, the
 * level-title overlay and small debug helpers.  See camera.h. */
#include <stdint.h>
#include "gdl_guest.h"
#include "gdl_fp.h"
#include "camera.h"
#include "math/gdl_math.h"
#include "engine/mb_tree.h"   /* MBSetViewport, MBAddBlitByName */
#include "game/collision.h"   /* CollTraceCameraDebug */
#include "ui/text.h"          /* TextMessageWidth / Height, TextPrintfScaled, DrawStringText */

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
#define HALF_PI_F from_bits(0x3FC90FDBu)  /* pi / 2 */

/* DebugTextLine (0x800C41B8, guest code): col, row, format and up to three
 * argument words (a3, then `nstack` words from sp+0x10) */
static void debug_text(int32_t col, int32_t row, gaddr fmt, uint32_t a3, uint32_t s0, uint32_t s1, uint32_t nstack)
{
    gdl_guest_regs r = { { (uint32_t)col, (uint32_t)row, fmt, a3 } };
    r.stack[0] = s0;
    r.stack[1] = s1;
    r.stack_words = nstack;
    gdl_guest_call(FN_CAM_DEBUG_TEXT, &r);
}

/* 0x80055038  Sets the renderer viewport to the full play area
 * G_CAM_VP_FULL scaled about its centre by G_BOSS_CAM_CF18 (x) and
 * G_BOSS_CAM_CEB8 (y), the result (kept in G_CAM_VP) clipped to the full
 * area; the border G_CAM_VP_BORDER is passed on.  Half sizes and centres are
 * truncated to whole pixels before the scaling, the corners after it. */
void CameraApplyViewportRect(void)
{
    int32_t left = I32(G_CAM_VP_FULL), right = I32(G_CAM_VP_FULL + 4);
    int32_t top = I32(G_CAM_VP_FULL + 8), bottom = I32(G_CAM_VP_FULL + 0xC);
    float hw = (float)(int32_t)((float)(right - left) * 0.5f) * F32(G_BOSS_CAM_CF18);
    float cx = (float)(int32_t)((float)(right + left) * 0.5f);
    float hh = (float)(int32_t)((float)(top - bottom) * 0.5f) * F32(G_BOSS_CAM_CEB8);
    float cy = (float)(int32_t)((float)(top + bottom) * 0.5f);
    int32_t x0 = (int32_t)(cx - hw), x1 = (int32_t)(cx + hw);
    int32_t y0 = (int32_t)(cy + hh), y1 = (int32_t)(cy - hh);
    I32(G_CAM_VP) = x0;
    I32(G_CAM_VP + 4) = x1;
    I32(G_CAM_VP + 8) = y0;
    I32(G_CAM_VP + 0xC) = y1;
    if (x0 < left)
        I32(G_CAM_VP) = left;
    if (right < x1)
        I32(G_CAM_VP + 4) = right;
    if (top < y0)
        I32(G_CAM_VP + 8) = top;
    if (y1 < bottom)
        I32(G_CAM_VP + 0xC) = bottom;
    MBSetViewport((float)I32(G_CAM_VP), (float)I32(G_CAM_VP + 4), (float)I32(G_CAM_VP + 8), (float)I32(G_CAM_VP + 0xC),
                  (float)I32(G_CAM_VP_BORDER));
}

/* 0x80059F50  (no caller found) Camera 0 only: clears both steps, pulls the
 * eye distance in toward 10 by 1/12 of the excess (G_CAM_MOVED set); outside
 * the character select (G_CAM_D16C < 0 or G_CHARACTER_SELECT set) lowers the
 * eye step +0x68 by 0.1 per field while the eye is above the record's +0x138
 * and the pitch is not negative, and from attract stage 15 on (or in the
 * character select) shrinks both viewport scales by 0.01 per field down to 0,
 * then applies the viewport. */
void CameraViewportShrink(int32_t cam)
{
    gaddr c = cam_rec(cam);
    if (cam != 0)
        return;
    float d = F32(c + CAM_DIST);
    for (uint32_t k = 0; k < 24; k += 4)
        U32(c + CAM_VEL_A + k) = 0;
    if (10.0f < d) {
        I32(G_CAM_MOVED) = 1;
        F32(c + CAM_DIST) = -((d - 10.0f) * from_bits(0x3DAAAAABu) - d); /* 1/12, NMSUB */
    }
    if (0 <= I32(G_CAM_D16C) && I32(G_CHARACTER_SELECT) == 0)
        return;
    if (F32(c + CAM_EYE_LIMIT_Y) < F32(c + CAM_EYE + 4) && 0.0f <= F32(c + CAM_ANGLES))
        F32(c + CAM_VEL_A + 4) = -((float)I32(G_FIELDS_THIS_FRAME) * from_bits(0x3DCCCCCDu) - F32(c + CAM_VEL_A + 4)); /* 0.1 */
    if (I32(G_ATTRACT_STAGE) < 15 && I32(G_CHARACTER_SELECT) == 0)
        return;
    float sx = F32(G_BOSS_CAM_CF18);
    if (!(0.0f < sx))
        return;
    float step = (float)I32(G_FIELDS_THIS_FRAME) * from_bits(0x3C23D70Au); /* 0.01 */
    sx = sx - step;
    float sy = F32(G_BOSS_CAM_CEB8) - step;
    F32(G_BOSS_CAM_CF18) = sx;
    F32(G_BOSS_CAM_CEB8) = sy;
    if (sx < 0.0f) {
        F32(G_BOSS_CAM_CEB8) = 0.0f;
        F32(G_BOSS_CAM_CF18) = 0.0f;
    }
    CameraApplyViewportRect();
}

/* 0x8005A0B4  While transmitter G_TRANSMITTER_C2 is not G_TRANSMITTER_C1:
 * pitch and heading from camera `cam`'s eye to that transmitter (kept in
 * G_CAM_DEST_PITCH / G_CAM_DEST_HEADING) and, unless G_COMBO_BLOCK is set,
 * the debug line "DEST P=..., Y=..." in degrees (the heading measured the
 * other way round and brought into 0 .. 359.95, else 0). */
void CameraDebugDestination(int32_t cam)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr c = cam_rec(cam);
    int32_t t = I32(G_TRANSMITTER_C2);
    if (I32(G_TRANSMITTER_C1) == t)
        return;
    F32(G_CAM_DEST_PITCH) = PitchTo(FV(c + CAM_EYE), FV(G_TRANSMITTER_POS + (uint32_t)t * TRANSMITTER_STRIDE));
    float h = HeadingTo(FV(c + CAM_EYE), FV(G_TRANSMITTER_POS + (uint32_t)I32(G_TRANSMITTER_C2) * TRANSMITTER_STRIDE));
    F32(G_CAM_DEST_HEADING) = h;
    float deg = AngleWrap(TWO_PI_F - h) * 180.0f * from_bits(0x3EA2F983u); /* 1 / pi */
    if (deg < 0.0f)
        deg = deg + 360.0f;
    int within = deg <= from_bits(0x43B3F99Au); /* 359.95 */
    if (I32(G_COMBO_BLOCK) != 0)
        return;
    if (!within)
        deg = 0.0f;
    float p = F32(G_CAM_DEST_PITCH) * 180.0f * from_bits(0x3EA2F983u);
    debug_text(2, 3, STR_CAM_DEST, gdl_fbits(p), gdl_fbits(deg), 0, 1);
}

/* 0x8005BFA4  Debug turning of camera 0 / 1 (camera 0 outside game state
 * 0x8008, camera 1 in it) on port 1: bits 0x80 / 0x20 turn the yaw (not in
 * mode 4), 0x08 / 0x02 the pitch, by 0.01 radian per field (AngleSum /
 * AngleDiff). */
void CameraDebugTurn(int32_t cam)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr c = cam_rec(cam);
    if (!(cam == 0 && I32(G_GAME_STATE) != 0x8008) && !(cam == 1 && I32(G_GAME_STATE) == 0x8008))
        return;
    float step = (float)I32(G_FIELDS_THIS_FRAME) * from_bits(0x3C23D70Au); /* 0.01 */
    if (I32(c + CAM_MODE) != 4) {
        if (U32(G_PLAYER_SWITCHES + 4) & 0x80)
            F32(c + CAM_ANGLES + 4) = AngleSum(F32(c + CAM_ANGLES + 4), step);
        if (U32(G_PLAYER_SWITCHES + 4) & 0x20)
            F32(c + CAM_ANGLES + 4) = AngleDiff(F32(c + CAM_ANGLES + 4), step);
    }
    if (U32(G_PLAYER_SWITCHES + 4) & 0x08)
        F32(c + CAM_ANGLES) = AngleSum(F32(c + CAM_ANGLES), step);
    if (U32(G_PLAYER_SWITCHES + 4) & 0x02)
        F32(c + CAM_ANGLES) = AngleDiff(F32(c + CAM_ANGLES), step);
}

/* 0x80059C5C  Ends a camera hold of G_CAM_HOLD_KIND 1 once no player in state
 * 1 still has +0x224 other than 1 (any other kind ends at once): the hold and
 * the debug camera are switched off, camera `cam` goes back to mode 0 and is
 * marked unused, game flag bit 0 is copied into G_GAME_FLAGS_RAW.  Returns 1
 * while the hold goes on, 0 when it ended. */
int32_t CameraHoldEnd(int32_t cam)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr c = cam_rec(cam);
    int32_t done = 1;
    if (I32(G_CAM_HOLD_KIND) == 1)
        for (int32_t i = 0; i < 4; i++) {
            gaddr p = G_PLAYERS + (uint32_t)i * PLAYER_STRIDE;
            if (I32(p + PL_STATE) == 1 && I32(p + PL_HOLD_READY) != 1)
                done = 0;
        }
    if (done) {
        I32(G_CAM_HOLD_KIND) = -1;
        I32(G_CAM_CF0C) = -1;
        I32(G_CAMERA_FREEZE) = 0;
        I32(G_DEBUG_CAMERA) = 0;
        I32(G_CUR_CAMERA) = 0;
        CameraSetModes(cam, 0, I32(c + CAM_SUBMODE));
        uint32_t f = U32(G_GAME_FLAGS) & 1;
        U32(c + CAM_ACTIVE) = 0;
        if (f != 0)
            U32(G_GAME_FLAGS_RAW) = U32(G_GAME_FLAGS_RAW) | 1;
    }
    return done == 0;
}

/* 0x80057ECC  Does the line from camera `cam`'s eye to a tracked object's
 * centre hit a wall (CollTraceCameraDebug)?  The first hit ends the search;
 * with game flags 4 or G_STEP_LOCK only player 0 counts.  With game flag 2 the
 * result is shown in two debug lines (surface name and hit point, or blanks).
 * Returns 1 on a hit. */
static int32_t collision_debug(int32_t cam);
int32_t CameraCollisionDebug(int32_t cam)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    /* the original's frame: the stack arguments of the guest trace (CollTraceCameraDebug) and of the debug
     * lines land in it, not in a caller's frame (CameraGameplayFollow reads its own frame) */
    gdl_guest_frame(0x50);
    int32_t hit = collision_debug(cam);
    gdl_guest_frame_release();
    return hit;
}
static int32_t collision_debug(int32_t cam)
{
    gaddr c = cam_rec(cam);
    int32_t hit = 0;
    for (int32_t i = 0; i < CAM_TRACKED_MAX; i++) {
        gaddr e = G_CAM_TRACKED + (uint32_t)i * TRK_STRIDE;
        if (I32(e + TRK_ACTIVE) <= 0)
            continue;
        if (((U32(G_GAME_FLAGS) & 4) != 0 || U32(G_STEP_LOCK) != 0) && U32(e + TRK_NODE) != G_PLAYERS + PL_POS_PTR)
            continue;
        if (CollTraceCameraDebug(c + CAM_EYE, U32(e + TRK_NODE) + 0x38) != 0) {
            hit = 1;
            break;
        }
    }
    if ((U32(G_GAME_FLAGS) & 2) == 0)
        return hit;
    gdl_call_i4(FN_CAM_DEBUG_TEXT_COLOUR, 0x800, 0, 0, 0);
    if (hit) {
        gaddr r = G_COLL_DEBUG_RESULT;
        debug_text(2, 2, STR_CAM_COL, U32(r + 0x34), 0, 0, 0);
        debug_text(2, 3, STR_CAM_COL_POS, U32(r + 0x24), U32(r + 0x28), U32(r + 0x2C), 2);
    } else {
        debug_text(2, 2, STR_CAM_COL_BLANK1, 0, 0, 0, 0);
        debug_text(2, 3, STR_CAM_COL_BLANK2, 0, 0, 0, 0);
    }
    gdl_call_i4(FN_CAM_DEBUG_TEXT_COLOUR, (uint32_t)-1, 0, 0, 0);
    return hit;
}

/* the eye at the camera distance from the look-at point along the view */
static void eye_from_angles(gaddr c)
{
    float m[9], v[3], out[3];
    MatFromAngles(m, FV(c + CAM_ANGLES));
    v[0] = 0.0f;
    v[1] = 0.0f;
    v[2] = F32(c + CAM_DIST);
    MatRotateVec(v, out, m);
    F32(c + CAM_EYE) = F32(c + CAM_TARGET) + out[0];
    F32(c + CAM_EYE + 4) = F32(c + CAM_TARGET + 4) + out[1];
    F32(c + CAM_EYE + 8) = F32(c + CAM_TARGET + 8) + out[2];
}

/* 0x80058064  Keeps gameplay camera `cam`'s view of the tracked objects clear
 * of walls.  The eye is first saved in +0x58.  Unless G_TRANSMITTER_ALL is set
 * or a turn is being held (G_CAM_TURN_HOLD > 0), the four quarter turns of the
 * yaw are tried, starting at the scroll direction, and the wall test of each
 * is kept in G_CAM_WALL_HIT (the index runs (i & 3) + 1, so one test lands in
 * the word after the four, which is G_CAM_YAW_HIST[0]: original behaviour).  When the scroll direction is
 * blocked and another one is clear, the debug camera is switched on and the
 * direction turns one step toward it (G_CAM_TURN_DIR +1 / -1, the old
 * direction's yaw kept in G_CAM_DEBUG_YAW; a turn by one quarter holds for 360
 * fields).  Then the eye is placed from the angles; outside G_TRANSMITTER_ALL:
 * while the wall test hits, the hit time +0x9C counts up (to 180) and the
 * pitch (and its offset) moves by 0.02 away from the wall in the direction
 * G_CAM_PITCH_DIR, within 0.02 .. 1.5674 - 0.02; while it is clear, once the
 * hit time has run out, the pitch offset moves back toward 0 by 0.02, undone
 * when that brings the wall back. */
void CameraAvoidWalls(int32_t cam)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    gaddr c = cam_rec(cam);
    const float k = from_bits(0x3CA3D70Au); /* 0.02 */
    F32(c + CAM_EYE_PREV) = F32(c + CAM_EYE);
    F32(c + CAM_EYE_PREV + 4) = F32(c + CAM_EYE + 4);
    F32(c + CAM_EYE_PREV + 8) = F32(c + CAM_EYE + 8);
    if (I32(G_TRANSMITTER_ALL) == 0 && I32(G_CAM_TURN_HOLD) <= 0) {
        for (int32_t i = 3; i >= 0; i--)
            I32(G_CAM_WALL_HIT + 4u * (uint32_t)i) = 0;
        int32_t idx = I32(G_CAM_DIRECTION);
        for (int32_t n = 0; n < 4; n++) {
            eye_from_angles(c);
            I32(G_CAM_WALL_HIT + 4u * (uint32_t)idx) = CameraCollisionDebug(cam);
            float y = F32(c + CAM_ANGLES + 4) + HALF_PI_F;
            F32(c + CAM_ANGLES + 4) = y;
            if (PI_F < y)
                y = y - TWO_PI_F;
            else if (y <= NEG_PI_F)
                y = y + TWO_PI_F;
            F32(c + CAM_ANGLES + 4) = y;
            idx = (idx & 3) + 1;
        }
        int32_t dir = I32(G_CAM_DIRECTION);
        if (I32(G_CAM_WALL_HIT + 4u * (uint32_t)dir) != 0) {
            int32_t s = (dir - 1) & 3, found = 0;
            for (int32_t n = 0; n < 4; n++) {
                if (s != dir && I32(G_CAM_WALL_HIT + 4u * (uint32_t)s) == 0) {
                    found = 1;
                    break;
                }
                s = (s & 3) + 1;
            }
            if (found) {
                int32_t old = I32(G_CAM_DIRECTION);
                int32_t diff = s - old;
                I32(G_DEBUG_CAMERA) = 1;
                if (diff == 1 || diff == -3)
                    I32(G_CAM_TURN_DIR) = 1;
                else
                    I32(G_CAM_TURN_DIR) = -1;
                I32(G_CAM_DIRECTION) = (old + I32(G_CAM_TURN_DIR)) & 3;
                F32(G_CAM_DEBUG_YAW) = GPTR(float, G_CAM_DIRECTION_YAW)[old];
                if (diff == 2 || diff == -2)
                    I32(G_CAM_TURN_HOLD) = 0;
                else
                    I32(G_CAM_TURN_HOLD) = 360;
            }
        }
    }
    eye_from_angles(c);
    float saved[3] = { F32(c + CAM_EYE), F32(c + CAM_EYE + 4), F32(c + CAM_EYE + 8) };
    float ofs = F32(c + CAM_ANGLE_OFS);
    if (I32(G_TRANSMITTER_ALL) != 0)
        return;
    if (CameraCollisionDebug(cam) != 0) {
        int32_t t = I32(c + CAM_WALL_TIME) + I32(G_FIELDS_THIS_FRAME);
        I32(c + CAM_WALL_TIME) = t;
        if (!(t < 0xB5))
            I32(c + CAM_WALL_TIME) = 0xB4;
        if (0 < I32(G_CAM_PITCH_DIR)) {
            if (!(F32(c + CAM_ANGLES) <= from_bits(0x3FC89D7Bu) - k)) /* 1.5674 */
                return;
            F32(c + CAM_ANGLE_OFS) = F32(c + CAM_ANGLE_OFS) + k;
            F32(c + CAM_ANGLES) = F32(c + CAM_ANGLES) + k;
        } else {
            if (!(k + 0.0f <= F32(c + CAM_ANGLES)))
                return;
            F32(c + CAM_ANGLE_OFS) = F32(c + CAM_ANGLE_OFS) - k;
            F32(c + CAM_ANGLES) = F32(c + CAM_ANGLES) - k;
        }
        eye_from_angles(c);
        return;
    }
    int32_t t = I32(c + CAM_WALL_TIME);
    if (0 <= t) {
        t = t - I32(G_FIELDS_THIS_FRAME);
        I32(c + CAM_WALL_TIME) = t;
        if (0 <= t)
            return;
    }
    if (0 < I32(G_CAM_PITCH_DIR)) {
        float a = F32(c + CAM_ANGLE_OFS);
        if (!(0.0f < a)) {
            F32(c + CAM_ANGLE_OFS) = 0.0f;
            return;
        }
        a = a - k;
        F32(c + CAM_ANGLE_OFS) = a;
        if (a < 0.0f)
            F32(c + CAM_ANGLE_OFS) = 0.0f;
        F32(c + CAM_ANGLES) = F32(c + CAM_ANGLES) - k;
    } else {
        float a = F32(c + CAM_ANGLE_OFS);
        if (!(a < 0.0f)) {
            F32(c + CAM_ANGLE_OFS) = 0.0f;
            return;
        }
        a = a + k;
        F32(c + CAM_ANGLE_OFS) = a;
        if (0.0f < a)
            F32(c + CAM_ANGLE_OFS) = 0.0f;
        F32(c + CAM_ANGLES) = F32(c + CAM_ANGLES) + k;
    }
    eye_from_angles(c);
    if (CameraCollisionDebug(cam) != 0) {
        F32(c + CAM_ANGLE_OFS) = ofs;
        F32(c + CAM_EYE) = saved[0];
        F32(c + CAM_EYE + 4) = saved[1];
        F32(c + CAM_EYE + 8) = saved[2];
    }
}

/* 0x800591A4  Starts the level-title overlay: G_CAM_TITLE_TIME = 91, scale
 * 0.025; the panel is sized after message 0xC1 (level word 0 bit 0), 0xC2
 * (bit 2) or, outside G_WORLD_CE58 and when some player in state 1 has +0x7C0
 * clear (G_CAM_TITLE_C3 = 1), 0xC3; the "TEXTSCROLL" blit (G_CAM_OVERLAY_BLIT)
 * gets the text size plus 60 x 16, centred at x 256. */
void CameraTitleStart(void)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    int32_t w = 0, h = 0, msg;
    I32(G_CAM_TITLE_TIME) = 0x5B;
    uint32_t flags = U32(U32(G_LEVEL_INFO));
    F32(G_CAM_TITLE_SCALE) = from_bits(0x3CCCCCCDu); /* 0.025 */
    if (flags & 1) {
        msg = 0xC1;
    } else if (flags & 4) {
        msg = 0xC2;
    } else {
        if (I32(G_WORLD_CE58) != 0)
            return;
        U32(G_CAM_TITLE_C3) = 0;
        for (int32_t i = 0; i < 4; i++) {
            gaddr p = G_PLAYERS + (uint32_t)i * PLAYER_STRIDE;
            int32_t s = I32(p + PL_STATE);
            if (s == 1 && I32(p + PL_7C0) == 0)
                U32(G_CAM_TITLE_C3) = (uint32_t)s;
        }
        if (U32(G_CAM_TITLE_C3) == 0)
            return;
        msg = 0xC3;
    }
    w = TextMessageWidth(msg, -1, 1.0f);
    h = TextMessageHeight(msg, -1, 0, 1.0f);
    if (w <= 0)
        return;
    w = w + 0x3C;
    h = h + 0x16;
    gaddr b = MBAddBlitByName(STR_TEXTSCROLL, (int16_t)(0x100 - w / 2), h / 2 + 0x114);
    U32(G_CAM_OVERLAY_BLIT) = b;
    I16(b + 0xC) = (int16_t)w;
    I16(b + 0xE) = (int16_t)h;
}

/* 0x80059338  One frame of the level-title overlay: the scale grows by 0.025
 * per field up to 2 (at once 2 while G_CAM_TITLE_TIME is below 2); with the
 * time run out the overlay is removed (CameraOverlayClear).  Else the level
 * name is printed at that scale and the message of CameraTitleStart drawn;
 * the frame the scale reaches 2 plays the message's sound. */
static void title_scroll(gaddr frame);
void CameraTitleScroll(void)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    /* the original's frame: TextPrintfScaled and DrawStringText take printf arguments from it (none are
     * passed, so a format character in the level name reads what the frame holds) */
    gaddr frame = gdl_guest_frame(0x30);
    title_scroll(frame);
    gdl_guest_frame_release();
}
static void title_scroll(gaddr frame)
{
    float old = F32(G_CAM_TITLE_SCALE);
    float s = (float)I32(G_FIELDS_THIS_FRAME) * from_bits(0x3CCCCCCDu) + old;
    F32(G_CAM_TITLE_SCALE) = s;
    if (I32(G_CAM_TITLE_TIME) < 2 || 2.0f < s)
        F32(G_CAM_TITLE_SCALE) = 2.0f;
    if (I32(G_CAM_TITLE_TIME) <= 0) {
        CameraOverlayClear();
        return;
    }
    s = F32(G_CAM_TITLE_SCALE);
    gaddr title = U32(G_LEVEL_INFO) + 0x14;
    /* Preserve the Gothic title's proportions when a long realm name grows in. */
    int32_t title_width = TextStringWidth(title, 6, s);
    if (title_width > 464)
        s *= 464.0f / (float)title_width;
    F32(frame + 0x10) = s;
    U32(frame + 0x14) = title;
    TextPrintfScaled(-0x100, 0x30 - (int32_t)(s * 16.0f), 6, 0xFFFFFF, s, title);
    uint32_t flags = U32(U32(G_LEVEL_INFO));
    int32_t msg;
    gaddr sound;
    if (flags & 1) {
        msg = 0xC1;
        sound = FN_CAM_TITLE_SOUND_C1;
    } else if (flags & 4) {
        msg = 0xC2;
        sound = FN_CAM_TITLE_SOUND_C2;
    } else {
        if (U32(G_CAM_TITLE_C3) == 0 || I32(G_WORLD_CE58) != 0)
            return;
        msg = 0xC3;
        sound = FN_CAM_TITLE_SOUND_C3;
    }
    I32(frame + 0x10) = msg;
    I32(frame + 0x14) = 0;
    DrawStringText(-0x100, 0x106C, -1, 0x160C03, msg, 0);
    if (old == F32(G_CAM_TITLE_SCALE))
        return;
    if (!(F32(G_CAM_TITLE_SCALE) == 2.0f))
        return;
    gdl_call_i4(sound, 0, 0, 0, 0);
}
