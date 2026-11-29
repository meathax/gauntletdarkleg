/* Module "boss_camera" (0x8009E820 .. 0x800A0C68): the camera of the boss
 * levels.  See boss_camera.h for the state block and the parameter record. */
#include "gdl_guest_fp_ops.h" /* precise FP: every FP instruction that can trap reports at its original address */
#include "game/saved_width.h" /* registers saved by a child on some paths only (save width) */
#include <stdint.h>
#include "gdl_guest.h"
#include "gdl_fp.h"
#include "game/camera.h" /* camera module called as C (harness owner round 5) */
#include "boss_camera.h"
#include "math/gdl_math.h"
#include "libm/gdl_libm.h"
#include "libc/gdl_libc.h"
#include "os/gdl_os.h"
#include "engine/mb_core.h"
#include "game/boss_hud.h" /* BossCamApproach(Sym), PlayersBounds, BossCamPickTransmitter (called as C since boss_hud is decompiled) */

#define I32(a) GVAR(int32_t, a)
#define U32(a) GVAR(uint32_t, a)
#define U16(a) GVAR(uint16_t, a)
#define F32(a) GVAR(float, a)
#define FV(a) GPTR(float, a)

static float from_bits(uint32_t u) { return gdl_bits_float(u); }
#define PI_F from_bits(0x40490FDBu)       /* pi */
#define TWO_PI_F from_bits(0x40C90FDBu)   /* 2 pi */
#define NEG_PI_F from_bits(0xC0490FDBu)   /* -pi */
#define INV_PI_F from_bits(0x3EA2F983u)   /* 1 / pi */
#define BIG_F from_bits(0x60AD78ECu)      /* 1e20 */

/* an angle brought back into (-pi, pi] by one turn */
static float wrap_pi(float a)
{
    if (PI_F < a)
        return a - TWO_PI_F;
    if (a <= NEG_PI_F)
        return a + TWO_PI_F;
    return a;
}

/* radians to degrees as the debug lines print them: times 180, then times 1/pi */
static float degrees(float a) { return a * 180.0f * INV_PI_F; }

/* sqrt.s, falling back to the library sqrtf when the instruction gives a NaN (a sum of squares never does) */
static float sqrt_sum(float sum)
{
    float d = __builtin_sqrtf(sum);
    if (d != d)
        d = gdl_sqrtf(sum);
    return d;
}

/* game_services_800c4310(0x1800, column, row, fmt, words...): one debug text line; the float
 * arguments travel as words on the stack (double is 32 bits in this program) */
static void debug_line(uint32_t column, uint32_t row, gaddr fmt, const float *w, unsigned n)
{
    gdl_guest_regs r = { { 0x1800u, column, row, fmt } };
    for (unsigned k = 0; k < n; k++)
        r.stack[k] = gdl_fbits(w[k]);
    r.stack_words = n;
    gdl_guest_call(FN_DEBUG_TEXT_4310, &r);
}

/* boss_hud_8009e238: one smoothing step of `cur` toward `target` (velocity at `vel`) */
static float smooth(float cur, float target, gaddr vel, uint32_t k, float a, uint32_t wrap, float b)
{
    return BossCamApproachSym(cur, target, GPTR(float, vel), gdl_bits_float(k), a, (int32_t)wrap, b);
}

/* boss_hud_8009e614(out, lo, hi, 1): the look-at point of the fight (players' box centre), the box
 * corners; returns 1 / number of players */
static float hud_target(gaddr out, gaddr lo, gaddr hi)
{
    return PlayersBounds(GPTR(float, out), lo ? GPTR(float, lo) : 0, hi ? GPTR(float, hi) : 0, 1);
}

static void copy3(float *dst, const float *src)
{
    dst[0] = src[0];
    dst[1] = src[1];
    dst[2] = src[2];
}

/* 0x8009E820  Yaw that looks at the players (and the boss when `with_boss`)
 * from `at`: of the horizontal directions from each of them to `at`, the
 * longest one, or the bisector of the two longest; `out` gets the unit view
 * direction (-sin yaw, 0, -cos yaw).  Returns the number of candidates (as a
 * float), 0 (out untouched) when no direction has a positive length. */
float BossCamPlayersYaw(float *out, const float *at, uint32_t with_boss)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x98);
    float *cur = FV(frame + 0x20), *v1 = FV(frame + 0x30), *v2 = FV(frame + 0x40);
    float best1 = 0.0f, best2 = 0.0f, count = 0.0f, yaw;
    int32_t longer = 0;

    for (int32_t i = -1; i < 4; i++) {
        gaddr from;
        if (i < 0) {
            if (with_boss == 0)
                continue;
            from = U32(G_BOSS_FIGHT) + BOSS_POS;
        } else {
            gaddr pl = G_PLAYERS + (uint32_t)i * PLAYER_STRIDE;
            if (I32(pl + PL_STATE) != 1)
                continue;
            from = (U16(pl + PL_FLAGS) & 0x20) ? pl + PL_POS_RIDE : pl + PL_POS;
        }
        cur[0] = at[0] - F32(from);
        cur[1] = at[1] - F32(from + 4);
        cur[2] = at[2] - F32(from + 8);
        float len = VecNormalizeXZApprox(cur);
        if (best1 < len) {
            if (0.0f < best1) {
                best2 = best1;
                copy3(v2, v1);
            }
            best1 = len;
            longer++;
            copy3(v1, cur);
        } else if (best2 < len) {
            best2 = len;
            longer++;
            copy3(v2, cur);
        }
        count = count + 1.0f;
    }
    if (longer == 0) {
        gdl_guest_frame_release();
        return 0.0f;
    }
    if (longer == 1) {
        yaw = gdl_atan2f(v1[0], v1[2]);
        if (U32(G_GAME_FLAGS) & 2) {
            float w[4] = { degrees(yaw), v1[0], v1[1], v1[2] };
            debug_line(1, 0x22, STR_BCAM_YAW1, w, 4);
        }
    } else {
        float yaw1 = gdl_atan2f(v1[0], v1[2]);
        float yaw2 = gdl_atan2f(v2[0], v2[2]);
        yaw = wrap_pi((yaw1 + yaw2) * 0.5f);
        if (U32(G_GAME_FLAGS) & 2) {
            float w1[4] = { degrees(yaw1), v1[0], v1[1], v1[2] };
            debug_line(1, 0x22, STR_BCAM_YAW1, w1, 4);
            float w2[4] = { degrees(yaw2), v2[0], v2[1], v2[2] };
            debug_line(1, 0x23, STR_BCAM_YAW2, w2, 4);
        }
    }
    out[0] = -gdl_sinf(yaw);
    out[1] = 0.0f;
    out[2] = -gdl_cosf(yaw);
    gdl_guest_frame_release();
    return count;
}

/* 0x8009EBFC  Look-at point from the boss position.  t <= 0: the boss
 * position.  Without `bounds`: `out` moves 1/(t+1) of the way to the boss.
 * With `bounds`: the centre of the box spanned by the boss and the corners
 * lo / hi (as boss_hud_8009e614 gives them; either may be absent: +1e20 /
 * -1e20), per axis. */
void BossCamBoundsCenter(float *out, const float *lo, const float *hi, float t, int32_t bounds)
{
    const float *boss = FV(U32(G_BOSS_FIGHT) + BOSS_POS);

    if (t <= 0.0f) {
        out[0] = boss[0];
        out[1] = boss[1];
        out[2] = boss[2];
        return;
    }
    if (bounds == 0) {
        float t1 = t + 1.0f;
        float share = 1.0f / t1, keep = (t1 - 1.0f) * share;
        float x = out[0] * keep, y = out[1] * keep, z = out[2] * keep;
        out[0] = x;
        out[1] = y;
        out[2] = z;
        out[0] = boss[0] * share + x;
        out[1] = boss[1] * share + y;
        out[2] = boss[2] * share + out[2];
        return;
    }
    float mn[3], mx[3];
    if (hi)
        copy3(mx, hi);
    else
        mx[0] = mx[1] = mx[2] = -BIG_F;
    if (lo)
        copy3(mn, lo);
    else
        mn[0] = mn[1] = mn[2] = BIG_F;
    for (int k = 0; k < 3; k++) {
        mn[k] = boss[k] <= mn[k] ? boss[k] : mn[k];
        mx[k] = mx[k] <= boss[k] ? boss[k] : mx[k];
        out[k] = (mn[k] + mx[k]) * 0.5f;
    }
}

/* 0x8009ED9C  Smallest frustum distance (MBWorldSphereFrustumDistance) of
 * the players in play, each a sphere of its radius around its centre point;
 * 1e20 when nobody plays. */
float BossCamPlayersEdge(const float *cam_matrix)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    float best = BIG_F;
    for (uint32_t i = 0; i < 4; i++) {
        gaddr pl = G_PLAYERS + i * PLAYER_STRIDE;
        if (I32(pl + PL_STATE) != 1)
            continue;
        float c[3];
        c[0] = F32(pl + PL_CENTER) + F32(pl + PL_CENTER_OFS);
        c[1] = F32(pl + PL_CENTER + 4) + F32(pl + PL_CENTER_OFS + 4);
        c[2] = F32(pl + PL_CENTER + 8) + F32(pl + PL_CENTER_OFS + 8);
        float d = MBWorldSphereFrustumDistance(c, F32(pl + PL_RADIUS), cam_matrix);
        if (!(best <= d))
            best = d;
    }
    return best;
}

/* 0x8009EE60  The smaller of the players' frustum distance and that of the
 * sphere (pos, radius). */
float BossCamEdge(const float *cam_matrix, const float *pos, float radius)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    float players = BossCamPlayersEdge(cam_matrix);
    float sphere = MBWorldSphereFrustumDistance(pos, radius, cam_matrix);
    return players <= sphere ? players : sphere;
}

/* 0x8009EEC0  Take the level's boss camera record (G_BCAM_REC), complete it
 * (cosine of the cone angle, the fixed camera's distance, the far offset) and
 * clear the smoothing state. */
void BossCamInit(void)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr rec = U32(U32(G_LEVEL_INFO) + LEVEL_BCAM);
    U32(G_BCAM_REC) = rec;
    if (rec != 0) {
        F32(rec + BCR_ANGLE_COS) = gdl_cosf(F32(rec + BCR_ANGLE));
        rec = U32(G_BCAM_REC);
        if (gfp_eq(F32(rec + BCR_DIST_NEAR), 0.0f, 0x8009EF04u))
            F32(rec + BCR_DIST_NEAR) = F32(rec + BCR_DIST_MAX);
        rec = U32(G_BCAM_REC);
        if (gfp_le(999998.0f, F32(rec + BCR_OFFSET_FAR + 4), 0x8009EF2Cu)) {
            float x = F32(rec + BCR_OFFSET_NEAR), y = F32(rec + BCR_OFFSET_NEAR + 4), z = F32(rec + BCR_OFFSET_NEAR + 8);
            F32(rec + BCR_OFFSET_FAR) = x;
            F32(rec + BCR_OFFSET_FAR + 4) = y;
            F32(rec + BCR_OFFSET_FAR + 8) = z;
        }
        rec = U32(G_BCAM_REC);
        F32(G_BCAM_NEAR) = gfp_mul(F32(rec + BCR_DIST_NEAR), 1.5f, 0x8009EF60u);
    }
    U32(G_BCAM_YAW_V) = 0;
    U32(G_BCAM_DIST_V) = 0;
    U32(G_BCAM_PITCH_V) = 0;
    U32(G_BCAM_APPROACH) = 0;
    U32(G_BCAM_APPROACH + 4) = 0;
    U32(G_BCAM_APPROACH + 8) = 0;
    U32(G_BCAM_APPROACH_V) = 0;
    U32(G_BCAM_APPROACH_V + 4) = 0;
    U32(G_BCAM_APPROACH_V + 8) = 0;
    U32(G_BCAM_TRAVEL) = 0;
    U32(G_BCAM_TRAVEL_V) = 0;
    U32(G_BCAM_EDGE) = 0;
}

/* 0x8009EFB8  Debug free camera (game flag 4): the switches of port 1 change
 * distance (0x400 / 0x200), yaw (0x80 / 0x20) and pitch (8 / 2); port 2 moves
 * the look-at point in the view plane (0x80 / 0x20 sideways, twice each,
 * 2 / 8 forward and back) and doubles the speed (0x400, 0x200); port 3 moves
 * it up (2) and down (8).  The step is the frame time, at least 0.0333 s. */
void BossCamFreeFly(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    float dt = F32(G_DT);
    if (!(from_bits(0x3D086595u) < dt)) /* 0.0333 */
        dt = from_bits(0x3D086595u);
    float c = gdl_cosf(F32(G_BCAM_YAW));
    float s = gdl_sinf(F32(G_BCAM_YAW));
    const float turn = from_bits(0x3EB2B8C3u); /* 20 degrees per second */
    uint32_t move = U32(G_PLAYER_SWITCHES + 8);
    if (move & 0x400)
        dt = dt + dt;
    if (move & 0x200)
        dt = dt + dt;
    uint32_t aim = U32(G_PLAYER_SWITCHES + 4);
    if (aim & 0x400)
        F32(G_BCAM_DIST) = -(dt * 20.0f - F32(G_BCAM_DIST));
    if (aim & 0x200)
        F32(G_BCAM_DIST) = dt * 20.0f + F32(G_BCAM_DIST);
    if (aim & 0x80)
        F32(G_BCAM_YAW) = -(dt * turn - F32(G_BCAM_YAW));
    if (aim & 0x20)
        F32(G_BCAM_YAW) = dt * turn + F32(G_BCAM_YAW);
    if (aim & 0x8)
        F32(G_BCAM_PITCH) = dt * turn + F32(G_BCAM_PITCH);
    if (aim & 0x2)
        F32(G_BCAM_PITCH) = -(dt * turn - F32(G_BCAM_PITCH));

    float *pos = FV(G_BCAM_POS);
    for (int pass = 0; pass < 2; pass++) {
        /* the sideways block appears twice in the original (both copies apply) */
        if (pass == 1) {
            if (U32(G_PLAYER_SWITCHES + 8) & 0x2) {
                float x = pos[0], z = pos[2];
                pos[2] = c * 10.0f * dt + z;
                pos[0] = s * 10.0f * dt + x;
            }
            if (U32(G_PLAYER_SWITCHES + 8) & 0x8) {
                float x = pos[0], z = pos[2];
                pos[2] = -(c * 10.0f * dt - z);
                pos[0] = -(s * 10.0f * dt - x);
            }
        }
        if (U32(G_PLAYER_SWITCHES + 8) & 0x80) {
            float x = pos[0], z = pos[2];
            pos[0] = c * 10.0f * dt + x;
            pos[2] = -(s * 10.0f * dt - z);
        }
        if (U32(G_PLAYER_SWITCHES + 8) & 0x20) {
            float x = pos[0], z = pos[2];
            pos[0] = -(c * 10.0f * dt - x);
            pos[2] = s * 10.0f * dt + z;
        }
    }
    if (U32(G_PLAYER_SWITCHES + 12) & 0x2)
        pos[1] = dt * 10.0f + pos[1];
    if (U32(G_PLAYER_SWITCHES + 12) & 0x8)
        pos[1] = -(dt * 10.0f - pos[1]);
    copy3(FV(G_BCAM_FROM), pos);
}

/* 0x8009F2C4  Distance, yaw and pitch of the current view's eye seen from the
 * look-at point. */
void BossCamFromView(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr view = U32(G_MB_CUR_VIEW);
    float d[3];
    d[0] = F32(G_BCAM_POS) - F32(view + 0x88);
    d[1] = F32(G_BCAM_POS + 4) - F32(view + 0x8C);
    d[2] = F32(G_BCAM_POS + 8) - F32(view + 0x90);
    F32(G_BCAM_DIST) = sqrt_sum(d[1] * d[1] + d[0] * d[0] + d[2] * d[2]);
    VecToYawPitch(d, FV(G_BCAM_YAW), FV(G_BCAM_PITCH));
}

/* 0x8009F354  Move the look-at point toward `target`: along a straight
 * approach from G_BCAM_FROM whose length and direction are smoothed (tuning
 * words 4..5 and 8..9); a turn of more than about 15 degrees restarts the
 * approach from the current point; within 0.001 the point jumps to the
 * target.  Debug text: the target and the approach start. */
void BossCamTrack(const float *target)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x78);
    gaddr text = frame + 0x20;
    float *dir = FV(frame + 0x40);
    float *pos = FV(G_BCAM_POS), *from = FV(G_BCAM_FROM), *ap = FV(G_BCAM_APPROACH);

    dir[0] = target[0] - from[0];
    dir[1] = target[1] - from[1];
    dir[2] = target[2] - from[2];
    float len = VecNormalizeApprox(dir);
    if (len <= from_bits(0x3A83126Fu)) { /* 0.001 */
        U32(G_BCAM_TRAVEL) = 0;
        U32(G_BCAM_TRAVEL_V) = 0;
        U32(G_BCAM_APPROACH) = 0;
        U32(G_BCAM_APPROACH + 4) = 0;
        U32(G_BCAM_APPROACH + 8) = 0;
        U32(G_BCAM_APPROACH_V) = 0;
        U32(G_BCAM_APPROACH_V + 4) = 0;
        U32(G_BCAM_APPROACH_V + 8) = 0;
        pos[0] = target[0];
        pos[1] = target[1];
        pos[2] = target[2];
        from[0] = target[0];
        from[1] = target[1];
        from[2] = target[2];
    } else if (F32(G_BCAM_TRAVEL) <= 0.0f) {
        float t = smooth(F32(G_BCAM_TRAVEL), len, G_BCAM_TRAVEL_V, U32(G_BCAM_TUNE + 0x10), F32(G_BCAM_TUNE + 0x14), 0, 0.0f);
        float dx = dir[0], dy = dir[1], dz = dir[2];
        ap[0] = dx;
        pos[0] = dx * t + from[0];
        F32(G_BCAM_TRAVEL) = t;
        F32(G_BCAM_APPROACH_V) = 0.0f;
        F32(G_BCAM_APPROACH_V + 4) = 0.0f;
        F32(G_BCAM_APPROACH_V + 8) = 0.0f;
        ap[1] = dy;
        ap[2] = dz;
        pos[1] = dy * t + from[1];
        pos[2] = dz * t + from[2];
    } else {
        if (dir[1] * ap[1] + dir[0] * ap[0] + dir[2] * ap[2] < from_bits(0x3F770A3Du)) { /* 0.965 */
            F32(G_BCAM_TRAVEL) = 0.0f;
            copy3(from, pos);
        } else {
            F32(G_BCAM_TRAVEL) = smooth(F32(G_BCAM_TRAVEL), len, G_BCAM_TRAVEL_V, U32(G_BCAM_TUNE + 0x10), F32(G_BCAM_TUNE + 0x14), 0, 0.0f);
        }
        for (uint32_t k = 0; k < 3; k++)
            ap[k] = smooth(ap[k], dir[k], G_BCAM_APPROACH_V + 4 * k, U32(G_BCAM_TUNE + 0x20), F32(G_BCAM_TUNE + 0x24), 0, 0.0f);
        float t = F32(G_BCAM_TRAVEL);
        pos[0] = ap[0] * t + from[0];
        pos[1] = ap[1] * t + from[1];
        pos[2] = ap[2] * t + from[2];
    }
    if (I32(G_GAME_MODE) >= 2) {
        gdl_guest_regs r = { { text, STR_BCAM_ATN, gdl_fbits(target[0]), gdl_fbits(target[1]) } };
        r.stack[0] = gdl_fbits(target[2]);
        r.stack_words = 1;
        gdl_guest_call(FN_SPRINTF_BC, &r);
        int32_t n = (int32_t)gdl_strlen(GPTR(const char, text));
        if (U32(G_GAME_FLAGS) & 2) {
            uint32_t column = (uint32_t)(0x3F - (n + 2));
            debug_line(column, 0x22, STR_BCAM_REF, from, 3);
            debug_line(column, 0x23, text, from, 0);
        }
    }
    gdl_guest_frame_release();
}

/* 0x8009F6A4  Smooth yaw, distance and pitch toward their targets (tuning
 * words 0..5); debug text: the yaw and pitch targets in degrees and the
 * distance. */
void BossCamSmoothAngles(float yaw, float dist, float pitch)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gdl_guest_frame(0x50);
    F32(G_BCAM_YAW) = smooth(F32(G_BCAM_YAW), yaw, G_BCAM_YAW_V, U32(G_BCAM_TUNE), F32(G_BCAM_TUNE + 4), 1, 0.1f);

    float k = F32(G_BCAM_TUNE + 0x10);
    F32(G_BCAM_DIST) = BossCamApproach(F32(G_BCAM_DIST), dist, GPTR(float, G_BCAM_DIST_V), -k * 0.25f, k, F32(G_BCAM_TUNE + 0x14), 0, 0.1f);

    F32(G_BCAM_PITCH) = smooth(F32(G_BCAM_PITCH), pitch, G_BCAM_PITCH_V, U32(G_BCAM_TUNE + 8), F32(G_BCAM_TUNE + 0xC), 1, 0.1f);
    if ((U32(G_GAME_FLAGS) & 2) && I32(G_GAME_MODE) >= 2) {
        float w[3] = { degrees(yaw), dist, degrees(pitch) };
        debug_line(1, 0x21, STR_BCAM_DY, w, 3);
    }
    gdl_guest_frame_release();
}

/* 0x8009F81C  Start of a boss fight: the camera freezes (G_CAMERA_FREEZE)
 * and takes the look-at point of boss_hud_8009e614 with the distance, yaw
 * and pitch of the transmitter seen from it. */
void BossCamStartCalc(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x48);
    float *at = FV(frame + 0x10), *d = FV(frame + 0x20);
    float *yaw = FV(frame + 0x30), *pitch = FV(frame + 0x34);

    if (U32(G_BOSS_FIGHT) == 0)
        gdl_call_i4(FN_FATAL_ERROR, STR_BCAM_NO_BOSS, 0, 0, 0);
    I32(G_CAMERA_FREEZE) = 1;
    gaddr tr = U32(G_TRANSMITTER_A);
    hud_target(frame + 0x10, 0, 0);
    d[0] = at[0] - F32(tr + 4);
    d[1] = at[1] - F32(tr + 8);
    d[2] = at[2] - F32(tr + 0xC);
    float dist = sqrt_sum(d[1] * d[1] + d[0] * d[0] + d[2] * d[2]);
    VecToYawPitch(d, yaw, pitch);
    F32(G_BCAM_DIST) = dist;
    copy3(FV(G_BCAM_POS), at);
    copy3(FV(G_BCAM_FROM), at);
    F32(G_BCAM_YAW) = *yaw;
    F32(G_BCAM_PITCH) = *pitch;
    gdl_guest_frame_release();
}

/* 0x8009F928  Boss camera in the menu states (0x4012, 0x400C, 0x4017): the
 * first call only marks the camera initialised; later calls run the free
 * camera when game flag 4 is set. */
void BossCamMenuStep(void)
{
    saved_width sw; /* s0 comes back sign-extended iff BossCamFreeFly (it saves s0) ran */
    saved_width_begin(&sw, 0x00010000u);
    if (U32(G_BOSS_CAM_ACTIVE) == 0) {
        U32(G_BOSS_CAM_ACTIVE) = 1;
    } else if (U32(G_GAME_FLAGS) & 4) {
        BossCamFreeFly();
        saved_width_sext(&sw, 0x00010000u);
    }
    saved_width_end(&sw);
}

/* 0x8009F970  Fixed boss camera: look-at point from boss_hud_8009e614,
 * clamped to the level box; yaw and pitch from the transmitter (the nearest
 * one, or the type-1 transmitter while the camera is frozen); the distance
 * backs off by up to 10 while a player is near or outside the view edge
 * (state 0x200) and closes in by twice the excess beyond 2.5 (state 0x100),
 * between record +0x10 and twice G_BCAM_NEAR. */
void BossCamUpdateFixed(void)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x48);
    float *at = FV(frame + 0x10);
    gaddr rec = U32(G_BCAM_REC);
    float near = F32(rec + BCR_DIST_NEAR) * 1.5f;

    I32(G_CAMERA_CF20) = 0;
    F32(G_BCAM_NEAR) = near;
    hud_target(frame + 0x10, 0, 0);
    gaddr level = U32(G_LEVEL_INFO);
    if (level != 0 && U32(level + LEVEL_BOX) != 0) {
        for (uint32_t k = 0; k < 3; k++) {
            gaddr box = U32(level + LEVEL_BOX) + 4 * k;
            float v = at[k], lo = F32(box + 0xC);
            if (v < lo) {
                at[k] = lo;
            } else {
                float hi = F32(box + 0x18);
                at[k] = v <= hi ? v : hi;
            }
        }
    }
    gaddr tr = I32(G_CAMERA_FREEZE) != 0 ? U32(G_TRANSMITTER_A) : BossCamPickTransmitter(GPTR(const float, frame + 0x10));
    float yaw = 0.0f, pitch = 0.0f;
    if (tr != 0) {
        yaw = wrap_pi(F32(tr + 0x14) - PI_F);
        pitch = -F32(tr + 0x10);
    }

    uint32_t state = U32(U32(G_BCAM_REC)) & ~0x300u;
    float edge = BossCamPlayersEdge(FV(G_BCAM_MATRIX));
    float dist = F32(G_BCAM_DIST);
    F32(G_BCAM_EDGE) = edge;
    if (edge < 0.0f) {
        state |= 0x200;
        dist = dist + 10.0f;
    } else if ((edge < 2.0f && dist < near) ||
               (edge < 2.25f && dist < near && (U32(U32(G_BCAM_REC)) & 0x200))) {
        float d = 2.5f - edge;
        state |= 0x200;
        dist = dist + (d + d);
    } else if (2.5f < edge) {
        float d = edge - 2.5f;
        state |= 0x100;
        dist = dist - (d + d);
    } else if (2.25f < edge && (U32(U32(G_BCAM_REC)) & 0x100)) {
        float d = edge - 2.25f;
        state |= 0x100;
        dist = dist - (d + d);
    }
    rec = U32(G_BCAM_REC);
    float lo = F32(rec + BCR_DIST_MIN_FIXED);
    U32(rec) = state;
    if (dist < lo) {
        dist = lo;
    } else {
        float hi = near + near;
        if (!(dist <= hi))
            dist = hi;
    }
    if (I32(G_CAMERA_FREEZE) != 0 && __builtin_fabsf(dist - F32(G_BCAM_DIST)) < 5.0f)
        I32(G_CAMERA_FREEZE) = 0;

    if (U32(G_BOSS_CAM_ACTIVE) == 0) {
        copy3(FV(G_BCAM_POS), at);
        copy3(FV(G_BCAM_FROM), at);
        BossCamFromView();
    } else if (U32(G_GAME_FLAGS) & 4) {
        BossCamFreeFly();
    } else {
        copy3(FV(G_BCAM_POS), at);
        copy3(FV(G_BCAM_FROM), at);
        BossCamSmoothAngles(yaw, dist, pitch);
    }
    gdl_guest_frame_release();
}

/* 0x8009FD10  Follow boss camera.  The look-at point is the character-select
 * origin, a followed effect, the held point, or the boss (its position, body
 * centre or the bounds centre), plus the record's offset blended by the zoom.
 * The yaw looks at the players (BossCamPlayersYaw) or along the bounds
 * direction; the boss's facing cone (record +4 / +8) turns the camera to the
 * side of the boss, and the reverse direction is taken when it sees the boss
 * better.  The distance backs off by up to 10 while a player or the target is
 * near or outside the view edge and closes in by the excess beyond 2.5, within
 * record +0x0C .. twice +0x14 (doubled with G_WORLD_CE9C); the pitch follows the
 * zoom.  When the look-at point moves faster than tuning word 4 per second the
 * camera chases it directly. */
void BossCamUpdateFollow(void)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0xE8);
    float *dir = FV(frame + 0x20), *rev = FV(frame + 0x30), *v = FV(frame + 0x40);
    float *target = FV(frame + 0x50), *ofs = FV(frame + 0x60);
    float *yaw = FV(frame + 0xB0), *pitch = FV(frame + 0xB4);
    float *pos = FV(G_BCAM_POS);
    int32_t chase = 0;
    gaddr at;
    float radius, want;

    I32(G_CAMERA_FREEZE) = 0;
    gaddr boss = U32(G_BOSS_FIGHT);
    gaddr rec = U32(G_BCAM_REC);
    F32(G_BCAM_NEAR) = F32(rec + BCR_DIST_MAX);
    for (uint32_t k = 0; k < 3; k++) {
        float near = F32(rec + BCR_OFFSET_NEAR + 4 * k);
        ofs[k] = F32(G_BCAM_ZOOM) * (F32(rec + BCR_OFFSET_FAR + 4 * k) - near) + near;
    }

    if (U32(G_BOSS_CAM_ACTIVE) == 0) {
        gaddr b = U32(G_BOSS_FIGHT);
        target[0] = F32(b + BOSS_POS_ALT) + ofs[0];
        target[1] = F32(b + BOSS_POS_ALT + 4) + ofs[1];
        target[2] = F32(b + BOSS_POS_ALT + 8) + ofs[2];
        at = frame + 0x50;
        radius = F32(U32(b + BOSS_KIND) + BOSS_KIND_RADIUS);
    } else {
        int32_t speed_mode = 1;
        if (I32(G_WORLD_CE9C) != 0 && I32(G_SELECT_ORIGIN) != 0) {
            gaddr origin = G_SELECT_ORIGIN + 0x38;
            rec = U32(G_BCAM_REC);
            target[0] = F32(origin) + F32(rec + BCR_OFFSET_SELECT);
            target[1] = F32(origin + 4) + F32(rec + BCR_OFFSET_SELECT + 4);
            target[2] = F32(origin + 8) + F32(rec + BCR_OFFSET_SELECT + 8);
            at = origin;
            radius = 4.0f;
            speed_mode = 2;
        } else if (I32(G_BCAM_EFFECT) >= 0) {
            gaddr node = U32(G_EFFECTS + (uint32_t)I32(G_BCAM_EFFECT) * 0xD8u);
            rec = U32(G_BCAM_REC);
            target[0] = F32(node + 0x60) + F32(rec + BCR_OFFSET_EFFECT);
            target[1] = F32(node + 0x64) + F32(rec + BCR_OFFSET_EFFECT + 4);
            target[2] = F32(node + 0x68) + F32(rec + BCR_OFFSET_EFFECT + 8);
            at = node + 0x60;
            radius = 5.0f;
            speed_mode = 2;
        } else if (I32(G_WORLD_CE9C) != 0 || I32(G_BCAM_HOLD) != 0) {
            radius = 5.0f;
            copy3(target, pos);
            at = frame + 0x50;
        } else {
            gaddr b = U32(G_BOSS_FIGHT);
            if (b != 0 && U32(b + BOSS_KIND) != 0) {
                uint32_t flags = U32(U32(G_BCAM_REC));
                gaddr src;
                if (flags & 0x10) {
                    float t = hud_target(frame + 0x20, frame + 0x70, frame + 0x80);
                    BossCamBoundsCenter(dir, FV(frame + 0x70), FV(frame + 0x80), t, 1);
                    src = frame + 0x20;
                } else {
                    src = (flags & 1) ? b + BOSS_POS : b + BOSS_POS_ALT;
                }
                target[0] = F32(src) + ofs[0];
                target[1] = F32(src + 4) + ofs[1];
                target[2] = F32(src + 8) + ofs[2];
                b = U32(G_BOSS_FIGHT);
                radius = F32(U32(b + BOSS_KIND) + BOSS_KIND_RADIUS);
                at = b + BOSS_POS;
            } else {
                b = U32(G_BOSS_FIGHT);
                target[0] = F32(b + BOSS_POS_ALT) + ofs[0];
                target[1] = F32(b + BOSS_POS_ALT + 4) + ofs[1];
                target[2] = F32(b + BOSS_POS_ALT + 8) + ofs[2];
                radius = 5.0f;
                at = frame + 0x50;
            }
        }
        v[0] = pos[0] - target[0];
        v[1] = pos[1] - target[1];
        v[2] = pos[2] - target[2];
        float moved = sqrt_sum(v[1] * v[1] + v[0] * v[0] + v[2] * v[2]);
        float dt = F32(G_DT);
        if (0.0f < dt && !(moved <= F32(G_BCAM_TUNE + 0x10) * dt))
            chase = speed_mode;
    }

    /* the yaw */
    uint32_t flags = U32(U32(G_BCAM_REC));
    float have;
    if (flags & 0x20) {
        have = hud_target(frame + 0x20, frame + 0x90, frame + 0xA0);
        if (U32(U32(G_BCAM_REC)) & 8)
            BossCamBoundsCenter(dir, FV(frame + 0x90), FV(frame + 0xA0), have, 1);
        dir[0] = pos[0] - dir[0];
        dir[1] = pos[1] - dir[1];
        dir[2] = pos[2] - dir[2];
        if (VecNormalizeXZApprox(dir) < 1.0f)
            have = 0.0f;
    } else {
        have = BossCamPlayersYaw(dir, pos, flags & 8);
    }
    if (have == 0.0f) {
        *yaw = F32(G_BCAM_YAW);
    } else {
        float fx = F32(boss + BOSS_FACING_X), fz = F32(boss + BOSS_FACING_Z);
        float facing;
        if (U32(G_BOSS_CAM_ACTIVE) == 0) {
            facing = dir[2] * fz + dir[0] * fx;
        } else {
            float back;
            v[0] = F32(G_BCAM_EYE) - pos[0];
            v[1] = 0.0f;
            v[2] = F32(G_BCAM_EYE + 8) - pos[2];
            VecNormalizeXZ(v);
            rec = U32(G_BCAM_REC);
            if (U32(rec) & 4) {
                facing = -1.0f;
                back = -1.0f;
            } else {
                facing = dir[2] * fz + dir[0] * fx;
                if (F32(rec + BCR_ANGLE_COS) <= facing)
                    back = v[2] * dir[2] + v[0] * dir[0];
                else
                    back = -1.0f;
            }
            rec = U32(G_BCAM_REC);
            if (!(U32(rec) & 2)) {
                rev[0] = -dir[0];
                rev[1] = -dir[1];
                rev[2] = -dir[2];
                float rfacing = rev[2] * fz + rev[0] * fx;
                float rback = F32(rec + BCR_ANGLE_COS) <= rfacing ? v[2] * rev[2] + v[0] * rev[0] : -1.0f;
                if (back < rback) {
                    facing = rfacing;
                    copy3(dir, rev);
                }
            }
        }
        if (facing < F32(U32(G_BCAM_REC) + BCR_ANGLE_COS)) {
            /* outside the facing cone: look from the edge of the cone on the players' side */
            float a = gdl_atan2f(F32(boss + BOSS_FACING_X), F32(boss + BOSS_FACING_Z));
            float side = dir[2] * F32(boss + BOSS_FACING_X) - dir[0] * F32(boss + BOSS_FACING_Z);
            if (0.0f <= side)
                *yaw = a - F32(U32(G_BCAM_REC) + BCR_ANGLE);
            else
                *yaw = a + F32(U32(G_BCAM_REC) + BCR_ANGLE);
            *yaw = wrap_pi(*yaw + PI_F);
        } else {
            *yaw = wrap_pi(gdl_atan2f(dir[0], dir[2]) + PI_F);
        }
    }

    /* the distance */
    if (U32(G_BOSS_CAM_ACTIVE) == 0) {
        gaddr view = U32(G_MB_CUR_VIEW);
        v[0] = pos[0] - F32(view + 0x88);
        v[1] = pos[1] - F32(view + 0x8C);
        v[2] = pos[2] - F32(view + 0x90);
        want = sqrt_sum(v[1] * v[1] + v[0] * v[0] + v[2] * v[2]);
        U32(G_BCAM_EDGE) = 0;
    } else {
        rec = U32(G_BCAM_REC);
        float far = F32(rec + BCR_DIST_MAX);
        uint32_t state = U32(rec) & ~0x300u;
        float edge = BossCamEdge(FV(G_BCAM_MATRIX), FV(at), radius);
        F32(G_BCAM_EDGE) = edge;
        if (I32(G_WORLD_CE9C) != 0)
            far = far + far;
        float dist = F32(G_BCAM_DIST);
        want = dist;
        if (edge < 0.0f) {
            state |= 0x200;
            want = dist + 10.0f;
        } else if ((edge < 2.0f && dist < far) ||
                   (edge < 2.25f && dist < far && (U32(U32(G_BCAM_REC)) & 0x200))) {
            float d = 2.5f - edge;
            state |= 0x200;
            want = dist + (d + d);
        } else if (4.0f < edge || (2.5f < edge && (U32(U32(G_BCAM_REC)) & 0x100))) {
            state |= 0x100;
            want = dist - (edge - 2.5f);
        }
        rec = U32(G_BCAM_REC);
        float lo = F32(rec + BCR_DIST_MIN);
        U32(rec) = state;
        if (want < lo) {
            want = lo;
        } else {
            float hi = far + far;
            want = want <= hi ? want : hi;
        }
    }

    /* the zoom and the pitch */
    rec = U32(G_BCAM_REC);
    float lo = F32(rec + BCR_DIST_MIN);
    float span = F32(rec + BCR_DIST_MAX) - lo;
    float dist = F32(G_BCAM_DIST);
    float gap = dist - want;
    F32(G_BCAM_ZOOM) = from_bits(0x3C23D70Au) < span ? (dist - lo) / span : 1.0f; /* 0.01 */
    float zoom = F32(G_BCAM_ZOOM);
    if (zoom < 0.0f)
        F32(G_BCAM_ZOOM) = 0.0f;
    else
        F32(G_BCAM_ZOOM) = zoom <= 1.0f ? zoom : 1.0f;
    if (__builtin_fabsf(gap) < 10.0f) {
        rec = U32(G_BCAM_REC);
        float pn = F32(rec + BCR_PITCH_NEAR);
        *pitch = -(F32(G_BCAM_ZOOM) * (F32(rec + BCR_PITCH_FAR) - pn) + pn);
    } else {
        *pitch = F32(G_BCAM_PITCH);
    }

    if (U32(G_BOSS_CAM_ACTIVE) == 0) {
        copy3(pos, target);
        copy3(FV(G_BCAM_FROM), target);
        BossCamFromView();
    } else if (U32(G_GAME_FLAGS) & 4) {
        BossCamFreeFly();
    } else if (chase == 0) {
        BossCamTrack(target);
        BossCamSmoothAngles(*yaw, want, *pitch);
    } else {
        BossCamTrack(target);
        const float *eye = FV(G_BCAM_EYE);
        v[1] = pos[1] - eye[1];
        v[0] = pos[0] - eye[0];
        v[2] = pos[2] - eye[2];
        float len = sqrt_sum(v[1] * v[1] + v[0] * v[0] + v[2] * v[2]);
        VecToYawPitch(v, yaw, pitch);
        F32(G_BCAM_YAW) = *yaw;
        F32(G_BCAM_PITCH) = *pitch;
        if (F32(G_BCAM_DIST) < len || chase >= 2)
            F32(G_BCAM_DIST) = len;
        if ((U32(G_GAME_FLAGS) & 2) && I32(G_GAME_MODE) >= 2) {
            float w[3] = { degrees(*yaw), len, degrees(*pitch) };
            debug_line(1, 0x21, STR_BCAM_FOLLOW, w, 3);
        }
    }
    gdl_guest_frame_release();
}

/* 0x800A0898  Per-frame boss camera (called instead of the normal camera
 * update while a level has a boss camera record): initialise on the first
 * frame, run the menu step, the fight start or the fixed / follow camera,
 * then build the view direction from yaw and pitch, the eye at the distance
 * behind the look-at point, the camera matrix, game camera 0 and the engine
 * camera.  Returns 0 (nothing done) when the level has no boss camera record
 * outside the menu states, 1 otherwise. */
int32_t BossCamUpdate(void)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x40);
    float *dir = FV(G_BCAM_DIR), *pos = FV(G_BCAM_POS), *eye = FV(G_BCAM_EYE);

    if (I32(G_CAMERA_FREEZE) == 0)
        I32(G_DEBUG_CAMERA) = 0;
    I32(G_BCAM_CF18) = 0;
    if (U32(G_BOSS_CAM_ACTIVE) == 0)
        BossCamInit();
    int32_t state = I32(G_GAME_STATE);
    if (state == 0x4012 || state == 0x400C || state == 0x4017) {
        BossCamMenuStep();
    } else {
        if (U32(G_BCAM_REC) == 0) {
            gdl_guest_frame_release();
            return 0;
        }
        if (U32(G_BOSS_CAM_ACTIVE) == 0)
            BossCamStartCalc();
        else if (U32(U32(G_LEVEL_INFO) + LEVEL_BCAM) != 0) {
            if (I32(G_BOSS_FOLLOW) == 0)
                BossCamUpdateFixed();
            else
                BossCamUpdateFollow();
        }
    }
    F32(G_BCAM_YAW) = wrap_pi(F32(G_BCAM_YAW));
    F32(G_BCAM_PITCH) = wrap_pi(F32(G_BCAM_PITCH));
    VecRotateY(FV(G_BCAM_UP), dir, -F32(G_BCAM_YAW));
    VecTilt(dir, dir, -F32(G_BCAM_PITCH));
    CameraShake(GPTR(float, G_BCAM_EYE), GPTR(float, G_BCAM_POS));
    float back = -F32(G_BCAM_DIST);
    float px = pos[0], py = pos[1], pz = pos[2];
    eye[0] = dir[0] * back + px;
    eye[1] = dir[1] * back + py;
    eye[2] = dir[2] * back + pz;
    gdl_call_i4(FN_MATRIX_FROM_DIR, G_BCAM_DIR, G_BCAM_MATRIX, 0, 0);

    gaddr cam = G_GAME_CAMERA_0;
    I32(G_CUR_CAMERA) = 0;
    copy3(FV(cam + 0xF8), pos);
    copy3(FV(cam + 0x4C), eye);
    MatToAngles(FV(G_BCAM_MATRIX), FV(cam + 0x7C));
    F32(cam + 0x80) = wrap_pi(F32(cam + 0x80) + PI_F);
    MBSetCamera(eye, FV(G_BCAM_MATRIX));
    U32(G_BOSS_CAM_ACTIVE) = 1;
    if ((U32(G_GAME_FLAGS) & 2) && I32(G_GAME_MODE) >= 2) {
        float w[6] = { degrees(F32(G_BCAM_YAW)), degrees(F32(G_BCAM_PITCH)), F32(G_BCAM_DIST), F32(G_BCAM_EDGE), pos[0], pos[1] };
        F32(frame + 0x28) = pos[2]; /* the seventh argument word: a bridge passes six, the frame holds the rest */
        debug_line(1, 0x20, STR_BCAM_STATE, w, 6);
    }
    gdl_guest_frame_release();
    return 1;
}

/* 0x800A0C38  Level reset: clear word 0x8015716C and the 0x54-byte block at
 * 0x80237E00. */
void BossCamReset(void)
{
    U32(G_BCAM_716C) = 0;
    OsMemset(GPTR(void, G_BCAM_CLEAR), 0, BCAM_CLEAR_SIZE);
}
