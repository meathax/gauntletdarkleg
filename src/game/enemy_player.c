/* Module "enemy" (0x800255D8 .. 0x80033D14), round 2: the player routines that
 * the linker placed after the creature code (called from the player update of
 * the effects_tables module, 0x80033D14 on).  See enemy.h. */
#include "gdl_guest_fp_ops.h" /* gfp_trunc_w: TRUNC.W.S with its exact causes */
#include "gdl_fp.h"
#include "game/enemy.h"
#include "game/saved_width.h" /* registers saved by a child on some paths only (save width) */
#include "game/collision.h" /* CollGridCreatureQuery* */
#include "math/gdl_math.h"  /* VecNormalize*, ApproxLength2D */
#include "libm/gdl_libm.h"  /* gdl_cosf */
#include "game/critter.h"   /* CritterQueryReset, CritterQuerySegment */
#include "game/world.h"      /* WorldObjListFlags */
/* missiles.h is not included with these headers */
int32_t HelpMessageShow(int32_t msg, int32_t player, gaddr pos); /* 0x8008B014 */
void MissileHitObject(gaddr player, gaddr object, int32_t killed); /* 0x8008D3D4 */
float ItemDamage(gaddr item, float damage, uint32_t element); /* 0x80043058 */
int32_t PlayerHeldPost(gaddr player); /* 0x80043730 */
void MatCopy3x3(const float *src, float *dst); /* 0x800C6200 */
int32_t PlayerStandOn(gaddr player, gaddr obj, float *vel); /* 0x80031D64 (enemy_util.c) */
float ItemTraceDist(gaddr item, const float *from, const float *to, float *hit, float radius); /* 0x80040D38 */
int32_t PlayerTouchItem(gaddr player, gaddr item); /* 0x800426BC */
void CollGridObjectQueryBegin(const float *pos, float radius); /* 0x80079BD8 */
int32_t CollGridObjectQueryNext(void); /* 0x80079CAC */
int32_t MissileSegmentHit(gaddr centre, gaddr a, gaddr b, gaddr out, float radius, float height, int32_t side); /* 0x8008CD94 */

#define I32(a) GVAR(int32_t, a)
#define U32(a) GVAR(uint32_t, a)
#define I16(a) GVAR(int16_t, a)
#define U16(a) GVAR(uint16_t, a)
#define F32(a) GVAR(float, a)
#define I8(a) GVAR(int8_t, a)

static inline float ep_bits(uint32_t u) { float f; __builtin_memcpy(&f, &u, 4); return f; }

/* 0x80030B0C enemy_80030b0c: the nearest creature in a cone: creatures of the
 * grid cells around `pos` (CollGridCreatureQuery, reach `range`) that are
 * active (state 1 or 8), not of kind 0x1C (nor 0x1B unless flag 0x80000), at
 * most 10 units above or below, within `range` of `pos` and inside the cone of
 * full angle `cone` around `dir` (the allowed horizontal cosine grows linearly
 * with the distance from cos(cone / 2) at the apex to 1 at `range`).  Returns
 * the distance of the nearest one (`range` when none); its normalised offset
 * goes to `out` (only when one is found) and its index to `out_index` (-1
 * when none) unless that is 0. */
float CreatureInCone(const float *pos, const float *dir, float cone, float range, float *out, int32_t *out_index,
                     uint32_t flags)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    float c = gdl_cosf(cone * 0.5f);
    float slope = (1.0f - c) / range;
    float best = range, save[3], d[3];
    int32_t found = -1, k;
    uint32_t any_1b = flags & 0x80000u;
    CollGridCreatureQueryBegin(pos, range);
    while ((k = CollGridCreatureQueryNext()) >= 0) {
        gaddr cr = EN_CREATURE(k);
        int32_t st = I32(cr + EN_CR_STATE);
        if (st != 1 && st != 8)
            continue;
        int32_t kind = I32(cr + EN_CR_KIND);
        if (kind == 0x1C)
            continue;
        if (kind == 0x1B && any_1b == 0)
            continue;
        d[0] = F32(cr + EN_CR_FX_POS) - pos[0];
        d[1] = F32(cr + EN_CR_FX_POS + 4) - pos[1];
        d[2] = F32(cr + EN_CR_FX_POS + 8) - pos[2];
        if (10.0f < __builtin_fabsf(d[1]))
            continue;
        float len = VecNormalizeApprox(d);
        if (range < len)
            continue;
        float flat = ApproxLength2D(d[0], d[2]);
        float limit = (len * slope + c) * flat;
        if (d[0] * dir[0] + d[2] * dir[2] < limit)
            continue;
        if (!(len < best))
            continue;
        found = k;
        best = len;
        save[0] = d[0];
        save[1] = d[1];
        save[2] = d[2];
    }
    if (found >= 0) {
        out[0] = save[0];
        out[1] = save[1];
        out[2] = save[2];
    }
    if (out_index != 0)
        *out_index = found;
    return best;
}

/* 0x80030F68 enemy_80030f68: the other player that `player` could act on: in
 * play, not linked or flagged, nearest within `range` horizontally and 3
 * units vertically, and ahead (horizontal cosine against its motion +0x28 at
 * least `min_dot`).  Returns -1 when `player` itself cannot (linked +0x610 /
 * +0x614, no +0x634, flag 0x400, not in play, rage under 60, not on solid
 * ground) or none qualifies. */
int32_t PlayerPartnerAhead(gaddr player, float range, float min_dot)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    float dir[3], d[3];
    int32_t found = -1;
    if (I32(player + EN_PL_LINK) != 0)
        return -1;
    if (I32(player + EN_PL_PARTNER) != 0)
        return -1;
    if (I32(player + EN_PL_W634) == 0)
        return -1;
    if (U32(player + EN_PL_FLAGS_FC) & 0x400u)
        return -1;
    if (I32(player + EN_PL_STATE) != 1)
        return -1;
    if (F32(player + EN_PL_RAGE) < 60.0f)
        return -1;
    gaddr ground = U32(player + EN_PL_GROUND);
    if (ground == 0 || (U32(ground + 0x10) & 0x1000u) != 0)
        return -1;
    dir[0] = F32(player + 0x28);
    dir[1] = F32(player + 0x2C);
    dir[2] = F32(player + 0x30);
    VecNormalizeXZApprox(dir);
    for (int32_t i = 0; i < 4; i++) {
        gaddr o = EN_PLAYER(i);
        if (i == I32(player + EN_PL_INDEX))
            continue;
        if (I32(o + EN_PL_STATE) != 1 || I32(o + EN_PL_LINK) != 0)
            continue;
        if (U16(o + EN_PL_ANIM_FLAGS) & 0x50u)
            continue;
        uint32_t act = U32(o + EN_PL_ACTION);
        if (act - 0x3Du < 13u || !(act < 0x50u))
            continue;
        if (U32(o + EN_PL_FLAGS_FC) & 0x400u)
            continue;
        if (I32(player + EN_PL_EXIT_TAKEN) != 0 && I32(EN_KIND_D16C) >= 0)
            continue;
        gaddr g = U32(o + EN_PL_GROUND);
        if (g == 0 || (U32(g + 0x10) & 0x1000u) != 0)
            continue;
        d[0] = F32(o + EN_PL_POS) - F32(player + EN_PL_POS);
        d[1] = F32(o + EN_PL_POS + 4) - F32(player + EN_PL_POS + 4);
        d[2] = F32(o + EN_PL_POS + 8) - F32(player + EN_PL_POS + 8);
        if (3.0f < __builtin_fabsf(d[1]))
            continue;
        float len = VecNormalizeXZApprox(d);
        if (range < len)
            continue;
        if (d[0] * dir[0] + d[2] * dir[2] < min_dot)
            continue;
        found = i;
        range = len;
    }
    return found;
}

/* 0x80031198 enemy_80031198: the action the player's controls ask for this
 * frame.  Pad record 0x8021D720 + 28 * index: +0 held buttons, +4 new presses,
 * +0x14 stick direction, +0x18 stick deflection.  With +0x7C4 set in a level
 * the 0xA00 bits are dropped first.  Animation flags 0x40 / 0x10 / 0x80 give
 * 0x1C / 0x1B / 0xE, global flag 0x20 gives 0x12, a new press of 0x200 gives
 * 0xF.  Button 0x400 (not with animation flags 0x600): without 0x800 0xB,
 * else a partner ahead (stored in +0x614) gives 0xD and none 0xC.  Otherwise
 * the stick: centred 1 (2 with 0x800); deflected without 0x800 8; with 0x800
 * its direction against the facing: behind 5, right / left 4 / 3, ahead 6
 * with rage under 5, else 7. */
static int32_t player_input_action(gaddr player, saved_width *sw)
{
    gaddr pad = EN_PADS + (uint32_t)I32(player + EN_PL_INDEX) * EN_PAD_SIZE;
    if (I32(player + EN_PL_EXIT_TAKEN) != 0 && I32(EN_KIND_D16C) >= 0) {
        uint32_t pressed = U32(pad + 4), held = U32(pad);
        U32(pad + 4) = pressed & ~0xA00u;
        U32(pad) = held & ~0xA00u;
    }
    uint32_t af = U16(player + EN_PL_ANIM_FLAGS);
    if (af & 0x40u)
        return 0x1C;
    if (af & 0x10u)
        return 0x1B;
    if (af & 0x80u)
        return 0xE;
    if (U32(EN_CTRL_FLAGS) & 0x20u)
        return 0x12;
    if (U32(pad + 4) & 0x200u)
        return 0xF;
    uint32_t held = U32(pad);
    if ((held & 0x400u) && !(af & 0x600u)) {
        if (!(held & 0x800u))
            return 0xB;
        int32_t k = PlayerPartnerAhead(player, 5.0f, ep_bits(0x3F34FDF4u)); /* 0.707 */
        saved_width_sext(sw, 0x000E0000u);
        if (k < 0)
            return 0xC;
        U32(player + EN_PL_PARTNER) = EN_PLAYER(k);
        return 0xD;
    }
    if (F32(pad + 0x18) == 0.0f)
        return (U32(pad) & 0x800u) ? 2 : 1;
    if (!(U32(pad) & 0x800u))
        return 8;
    float a = (F32(EN_CAM0_YAW) + F32(pad + 0x14)) - F32(player + EN_PL_HEADING);
    if (ep_bits(0x40490FDBu) < a)        /* pi */
        a = a - ep_bits(0x40C90FDBu);
    else if (a <= ep_bits(0xC0490FDBu))
        a = a + ep_bits(0x40C90FDBu);
    if (ep_bits(0x4016CBE5u) < a)        /* 3 pi / 4 */
        return 5;
    if (a < ep_bits(0xC016CBE5u))
        return 5;
    if (ep_bits(0x3F490FDBu) < a)        /* pi / 4 */
        return 4;
    if (a < ep_bits(0xBF490FDBu))
        return 3;
    return F32(player + EN_PL_RAGE) < 5.0f ? 6 : 7;
}
/* s1..s3 come back sign-extended iff PlayerPartnerAhead (it saves them) ran */
int32_t PlayerInputAction(gaddr player)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    saved_width sw;
    int32_t r;
    saved_width_begin(&sw, 0x000E0000u);
    r = player_input_action(player, &sw);
    saved_width_end(&sw);
    return r;
}

/* 0x800322BC enemy_800322bc: the other player that a cylinder (`radius`,
 * `height`) moving from `from` to `to` runs into: players in state 1 or 6
 * without animation flag 0x20, ahead of the motion (horizontally), hit by the
 * segment (MissileSegmentHit, radii added); the nearest hit point to `to`
 * wins (with `first` the first hit ends the search).  `out` gets `to` pushed
 * out of that player horizontally to the sum of the radii (or `from` when `to`
 * is at its centre).  Returns the player index or -1 (`out` untouched). */
int32_t PlayerSegmentBlock(gaddr player, const float *from, const float *to, float *out, float radius, float height,
                           int32_t first)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    int32_t found = -1;
    float best = 0.0f;
    gaddr frame = gdl_guest_frame(0xA0);
    const float *hit = GPTR(const float, frame + 0x30);
    for (int32_t i = 0; i < 4; i++) {
        gaddr o = EN_PLAYER(i);
        if (i == I32(player + EN_PL_INDEX))
            continue;
        int32_t st = I32(o + EN_PL_STATE);
        if (st != 1 && st != 6)
            continue;
        if (U16(o + EN_PL_ANIM_FLAGS) & 0x20u)
            continue;
        float ox = F32(o + EN_PL_CENTRE) - from[0];
        float oz = F32(o + EN_PL_CENTRE + 8) - from[2];
        float mx = to[0] - from[0];
        float mz = to[2] - from[2];
        if (ox * mx + oz * mz < 0.0f)
            continue;
        if (MissileSegmentHit(o + EN_PL_CENTRE, gdl_guest(from), gdl_guest(to), frame + 0x30,
                              radius + F32(o + EN_PL_PROBE_R), height, 1) == 0)
            continue;
        float len = ApproxLength2D(hit[0] - to[0], hit[2] - to[2]);
        if (found < 0 || len < best) {
            found = i;
            best = len;
        }
        if (first != 0)
            break;
    }
    if (found >= 0) {
        gaddr o = EN_PLAYER(found);
        float dx = to[0] - F32(o + EN_PL_CENTRE);
        float dz = to[2] - F32(o + EN_PL_CENTRE + 8);
        float len = ApproxLength2D(dx, dz);
        if (ep_bits(0x3A83126Fu) < len) { /* 0.001 */
            float f = ((radius + F32(o + EN_PL_PROBE_R)) - len) / len;
            out[0] = dx * f + to[0];
            out[1] = 0.0f * f + to[1];
            out[2] = dz * f + to[2];
        } else {
            out[0] = from[0];
            out[1] = from[1];
            out[2] = from[2];
        }
    }
    gdl_guest_frame_release();
    return found;
}

/* 0x80032004 enemy_80032004: the creature that a cylinder (`radius`, `height`)
 * moving from `from` to `to` runs into: creatures near `to` (grid query) in
 * state 1 or 8 (or 10 while 0x8021CC6C is set), not of kind 0x1C, whose
 * cylinder (radii added) contains `to` horizontally; one whose own radius
 * contains `to` within its height counts without a segment test (unless of
 * kind 0x1B), the others must be hit by the segment (MissileSegmentHit into
 * `out`).  The one with the hit point (`out`, stale for the first kind)
 * nearest to `to` wins.  Returns the creature index or -1.  The first
 * argument is not used. */
int32_t CreatureSegmentBlock(gaddr unused, gaddr from, const float *to, gaddr out, float radius, float height)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    int32_t found = -1, k;
    float best = 0.0f;
    const float *o_pt = GPTR(const float, out);
    CollGridCreatureQueryBegin(to, radius);
    while ((k = CollGridCreatureQueryNext()) >= 0) {
        gaddr cr = EN_CREATURE(k);
        int32_t st = I32(cr + EN_CR_STATE);
        if (st != 1 && st != 8 && !(st == 10 && I32(EN_DYING_BLOCK) != 0))
            continue;
        if (I32(cr + EN_CR_KIND) == 0x1C)
            continue;
        float dx = F32(cr + EN_CR_FX_POS) - to[0];
        float cr_r = F32(cr + EN_CR_RADIUS);
        float dy = F32(cr + EN_CR_FX_POS + 4) - to[1];
        float dz = F32(cr + EN_CR_FX_POS + 8) - to[2];
        float r = radius + cr_r;
        float d2 = dx * dx + dz * dz;
        float h = height + F32(cr + EN_CR_HEIGHT);
        if (r * r < d2)
            continue;
        int inside = d2 < cr_r * cr_r && __builtin_fabsf(dy) < F32(cr + EN_CR_HEIGHT) && I32(cr + EN_CR_KIND) != 0x1B;
        if (!inside && MissileSegmentHit(cr + EN_CR_FX_POS, from, gdl_guest(to), out, r, h, 1) == 0)
            continue;
        float len = ApproxLength2D(o_pt[0] - to[0], o_pt[2] - to[2]);
        if (found < 0 || len < best) {
            found = k;
            best = len;
        }
    }
    return found;
}

/* 0x80033994 enemy_80033994: the launch direction `dir` (from the stick
 * direction `ref`, both horizontal unit-ish vectors) and the speed of a
 * shot.  In a level (G_LEVEL_STATE >= 0) only the horizontal part is kept
 * (snapped to `ref` when more than 30 degrees off) and the result is
 * min(`range`, 100) + 100 * `power` - 10.  Elsewhere the vertical part comes
 * from the vertical speed (at most 0.707; at least 0.5 when moving up with
 * flag 8; + 0.2 for character 4): with flag 0x100000 or more than 30 degrees
 * off it is `ref` with that height; with a target (`target` >= 0 or `aim`)
 * the height is blended with the current one; else the horizontal part is
 * scaled to keep unit length.  A downward height is halved, the vector
 * normalised, and one steeper than 60 degrees replaced by `ref`.  Returns
 * 200 * `power` + 15. */
float PlayerAimDir(gaddr player, const float *ref, float *dir, float range, float power, uint32_t flags, int32_t target,
                   int32_t aim)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    float t = ref[2] * dir[2];
    float dot = ref[0] * dir[0] + t;
    float len = ApproxLength2D(dir[0], dir[2]);
    float cos30 = ep_bits(0x3F5DB22Du); /* 0.866 */
    if (I32(EN_KIND_D16C) >= 0) {
        if (dot < len * cos30) {
            dir[0] = ref[0] * len;
            dir[2] = ref[2] * len;
        }
        if (!(range <= 100.0f))
            range = 100.0f;
        return range + (power * 100.0f + -10.0f);
    }
    float up = F32(player + EN_PL_VEL_Y);
    float up_max = ep_bits(0x3F34FDF4u); /* 0.707 */
    if (!(up <= up_max))
        up = up_max;
    if ((U32(player + EN_PL_MOVE_FLAGS) & 8u) && 0.0f < up) {
        if (!(0.5f <= up))
            up = 0.5f;
    }
    if (I32(player + EN_PL_CHARACTER) == 4)
        up = up + ep_bits(0x3E4CCCCDu); /* 0.2 */
    if (dot < len * cos30 || (flags & 0x100000u)) {
        dir[0] = ref[0];
        float z = ref[2];
        dir[1] = up;
        dir[2] = z;
    } else if (target >= 0 || aim != 0) {
        float y = dir[1];
        if (0.0f < y)
            dir[1] = y * 1.5f;
        y = dir[1];
        if (__builtin_fabsf(y) < __builtin_fabsf(up))
            dir[1] = (y + up) * 0.5f;
    } else {
        float s = ApproxSqrt01(-(up * up - 1.0f));
        float x = dir[0] * s;
        float z = dir[2] * s;
        dir[1] = up;
        dir[0] = x;
        dir[2] = z;
    }
    if (dir[1] < 0.0f)
        dir[1] = dir[1] * 0.5f;
    VecNormalizeApprox(dir);
    if (cos30 < dir[1]) {
        dir[0] = ref[0];
        dir[1] = ref[1];
        dir[2] = ref[2];
    }
    return power * 200.0f + 15.0f;
}

/* 0x800313F8 enemy_800313f8: moves a step `vel` from `pos` against the walls
 * (CollTraceMove1 with `radius`): no hit 0.  The hit point and normal are kept
 * (0x8015B868 / 0x8015B878, the object in 0x8015B884).  A hit object with flags
 * 0x38 gives 1 during action 0x76, else 2.  A solid object (flag 0x1000)
 * pushes the step back horizontally out of its hit point to `radius` (1).  A
 * wall slides the step along it (SlideAgainstWallXZ), counts the contact in
 * the byte table and traces again with 95 % of the radius: a second hit whose
 * normal is more than 60 degrees from the first stops the step (1). */
int32_t PlayerMoveAgainstWalls(gaddr player, const float *pos, float *vel, float radius)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x68);
    float *to = GPTR(float, frame + 0x18);
    float *hit_pt = GPTR(float, EN_WALL_HIT);
    float *normal = GPTR(float, EN_WALL_NORMAL);
    const float *res = GPTR(const float, G_COLL_RESULT + 0xC);
    float rb = radius;
    uint32_t bits;
    to[0] = gfp_add(pos[0], vel[0], 0x80031438u);
    to[1] = gfp_add(pos[1], vel[1], 0x80031450u);
    to[2] = gfp_add(pos[2], vel[2], 0x80031470u);
    __builtin_memcpy(&bits, &rb, 4);
    gaddr hit = (gaddr)CollTraceMove1(gdl_guest(pos), frame + 0x18, EN_WALL_HIT, bits);
    U32(EN_WALL_OBJECT) = hit;
    if (hit == 0) {
        gdl_guest_frame_release();
        return 0;
    }
    normal[0] = res[0];
    normal[1] = res[1];
    normal[2] = res[2];
    uint32_t fl = U32(hit + 0x10);
    if (fl & 0x38u) {
        gdl_guest_frame_release();
        return I32(player + EN_PL_ACTION) == 0x76 ? 1 : 2;
    }
    if (fl & 0x1000u) {
        float d[3];
        d[0] = gfp_sub(hit_pt[0], to[0], 0x800314F4u);
        d[1] = 0.0f;
        d[2] = gfp_sub(hit_pt[2], to[2], 0x80031500u);
        float push = gfp_sub(radius, VecNormalizeXZ(d), 0x80031514u);
        if (gfp_lt(0.0f, push, 0x8003151Cu)) {
            d[0] = gfp_mul(d[0], push, 0x8003152Cu);
            d[1] = gfp_mul(d[1], push, 0x80031534u);
            d[2] = gfp_mul(d[2], push, 0x8003153Cu);
            vel[0] = gfp_sub(vel[0], d[0], 0x80031550u);
            vel[1] = gfp_sub(vel[1], d[1], 0x80031560u);
            vel[2] = gfp_sub(vel[2], d[2], 0x80031570u);
        }
        gdl_guest_frame_release();
        return 1;
    }
    SlideAgainstWallXZ(pos, vel, hit_pt, normal, radius);
    to[0] = gfp_add(pos[0], vel[0], 0x8003159Cu);
    to[1] = gfp_add(pos[1], vel[1], 0x800315B4u);
    to[2] = gfp_add(pos[2], vel[2], 0x800315D4u);
    rb = gfp_mul(radius, ep_bits(0x3F733333u), 0x800315E8u); /* 0.95, before the contact count is stored */
    GVAR(uint8_t, U32(EN_WALL_COUNTS) + U32(EN_WALL_COUNT_INDEX)) += 1;
    __builtin_memcpy(&bits, &rb, 4);
    hit = (gaddr)CollTraceMove1(gdl_guest(pos), frame + 0x18, EN_WALL_HIT, bits);
    if (hit != 0) {
        U32(EN_WALL_OBJECT) = hit;
        float dot = gfp_mul(res[1], normal[1], 0x80031618u);
        dot = gfp_madd(res[0], normal[0], dot, 0x8003162Cu);
        dot = gfp_madd(res[2], normal[2], dot, 0x80031638u);
        if (gfp_lt(dot, 0.5f, 0x8003163Cu)) {
            vel[0] = 0.0f;
            vel[1] = 0.0f;
            vel[2] = 0.0f;
        }
    }
    gdl_guest_frame_release();
    return 1;
}

/* 0x80032208 enemy_80032208: the critter that a body of `radius` moving from
 * `from` to `to` meets (CritterQuerySegment, any critter, after
 * CritterQueryReset), with the hit point in `out`; a critter whose definition
 * kind (+0xFC -> +0x18) is 4 does not count while the player has flag 0x8000
 * at +0x860.  0 for none. */
gaddr PlayerCritterHit(gaddr player, gaddr from, gaddr to, gaddr out, float radius)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    CritterQueryReset();
    gaddr c = CritterQuerySegment(from, to, out, radius, -1, 0.0f);
    if (c != 0 && I16(U32(U32(c) + 0xFC) + 0x18) == 4 && (U32(player + 0x860) & 0x8000u) != 0)
        return 0;
    return c;
}

/* ---- round 4 (agent dc_enemy_w1) ---- */

/* 0x800327A0 enemy_800327a0: the wait of a player on an attract post.  Nothing happens while the players are
 * locked (PlayerLockCheck).  Standing on a post (PlayerHeldPost) the counter +0x8E8 advances by the fields of the
 * frame when the players are locked, the end screen is up or the pad's stick is not deflected; off a post it is
 * cleared.  From 6 on the player is put in state 6 (waiting) and its flag word +0x1AE cleared; the help message
 * 0xB is then shown only while the level state word (0x8021D16C) is negative, and not when fewer than two players play, the help is suppressed
 * (0x8021CEA4) or a character is being chosen (G_CHARACTER_SELECT >= 3).  Below 6 a waiting player returns to
 * state 1. */
void PlayerPostTimer(gaddr player)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    if (PlayerLockCheck(player) != 0)
        return;
    if (PlayerHeldPost(player) == 0) {
        U16(player + EN_PL_POST_TIMER) = 0;
    } else if (I32(EN_PLAYERS_LOCKED) != 0 || I32(EN_END_DONE) != 0 ||
               F32(EN_PADS + (uint32_t)I32(player + EN_PL_INDEX) * EN_PAD_SIZE + 0x18u) == 0.0f) {
        U16(player + EN_PL_POST_TIMER) = (uint16_t)(U16(player + EN_PL_POST_TIMER) + U16(EN_FIELDS));
    }
    int32_t level = I32(EN_KIND_D16C);
    if (I16(player + EN_PL_POST_TIMER) < 6) {
        if (I32(player + EN_PL_STATE) == 6)
            I32(player + EN_PL_STATE) = 1;
    } else {
        I32(player + EN_PL_STATE) = 6;
        I16(player + EN_PL_FLAGS_1AE) = 0;
        if (level < 0 && I32(EN_PLAYER_COUNT) >= 2 && I32(EN_HELP_SUPPRESS) == 0 && I32(EN_CHARACTER_SELECT) < 3)
            HelpMessageShow(0xB, I32(player + EN_PL_INDEX), player + EN_PL_MSG_POS);
    }
}

/* 0x800331B8 enemy_800331b8: the player hits an item with `damage` (0: the player's own, +0xE4) of element
 * `element`.  ItemDamage answers the damage left (negative: the item was not hurt); the missile hit routine
 * runs with the "destroyed" flag when none is left, and a hit on a class-3 or class-10 item (its definition
 * type) sets the hit word 0x8021CC68; a class-10 item whose definition byte +0x28 is 0 also shows help
 * message 0x14 at the item's position (3 units up). */
void PlayerHitItem(gaddr player, gaddr item, float damage, uint32_t element)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x38);
    gaddr pos = frame + 0x10;
    if (gfp_eq(damage, 0.0f, 0x800331E0u))
        damage = F32(player + EN_PL_DAMAGE);
    if (item != 0) {
        F32(pos) = F32(item + 0x3C);
        F32(pos + 4) = gfp_add(F32(item + 0x40), 3.0f, 0x80033214u);
        F32(pos + 8) = F32(item + 0x44);
        float left = ItemDamage(item, damage, element);
        int32_t none_left = gfp_eq(left, 0.0f, 0x80033230u); /* tested before the sign, as the original does */
        if (gfp_le(0.0f, left, 0x80033238u)) {
            MissileHitObject(player, item, none_left);
            int32_t type = I32(U32(item));
            if (type == 3) {
                I32(EN_HIT_WORD) = 1;
            } else if (type == 10) {
                if (I8(U32(item) + 0x28) == 0)
                    HelpMessageShow(0x14, I32(player + EN_PL_INDEX), pos);
                I32(EN_HIT_WORD) = 1;
            }
        }
    }
    gdl_guest_frame_release();
}

/* 0x80033600 enemy_80033600: a player touches the world object `obj` at `at` (`from` is the point the damage
 * comes from).  By the hazard class of the object's flags (as CreatureHazardHit): 2 costs 10 (element 0x10),
 * 3 / 4 / 5 cost 15 (element 0x20, and the hurt sound 0x8004BCF4), 1 and the unknown classes 5.  Only while
 * the player's action word +0x224 is below 0x14 and its hazard time +0x878 has not passed the clock
 * 0x8021CF58; the time then moves on to the clock + 1.  The flat direction away from the hit is normalised
 * and handed to PlayerDamage for the classes 2 .. 5. */
void PlayerHazardHit(gaddr player, gaddr obj, gaddr at, gaddr from)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x40);
    gaddr vec = frame + 0x18;
    uint32_t flags = WorldObjListFlags(obj);
    uint32_t cls = flags & 0xF0000u;
    if (cls == 0 || (flags & 0x0A000000u) == 0x02000000u || U32(player + EN_PL_W224) >= 0x14u ||
        F32(EN_HAZARD_CLOCK) < F32(player + EN_PL_HAZARD_TIME)) {
        gdl_guest_frame_release();
        return;
    }
    F32(vec) = F32(at) - F32(from);
    F32(vec + 4) = 0.0f;
    F32(vec + 8) = F32(at + 8) - F32(from + 8);
    VecNormalizeXZApprox(GPTR(float, vec));
    gdl_guest_regs g = { 0 };
    g.a[0] = U32(player);
    g.a[2] = 1;
    g.stack_words = 1;
    if (cls == 0x20000) {
        g.a[1] = 0x41200000u; /* 10.0 */
        g.a[3] = 0x10;
        g.stack[0] = vec;
        gdl_guest_call(FN_EN_PLAYER_DAMAGE, &g);
        F32(player + EN_PL_HAZARD_TIME) = F32(EN_HAZARD_CLOCK) + 1.0f;
    } else if (cls == 0x30000 || cls == 0x40000 || cls == 0x50000) {
        F32(player + EN_PL_HAZARD_TIME) = F32(EN_HAZARD_CLOCK) + 1.0f;
        g.a[1] = 0x41700000u; /* 15.0 */
        g.a[3] = 0x20;
        g.stack[0] = vec;
        gdl_guest_call(FN_EN_PLAYER_DAMAGE, &g);
        gdl_call_i4(FN_EN_HURT_SOUND, player + 0x50, 0, 0, 0);
    } else {
        F32(player + EN_PL_HAZARD_TIME) = F32(EN_HAZARD_CLOCK) + 1.0f;
        g.a[1] = 0x40A00000u; /* 5.0 */
        g.a[3] = 0;
        g.stack[0] = 0;
        gdl_guest_call(FN_EN_PLAYER_DAMAGE, &g);
    }
    gdl_guest_frame_release();
}

/* 0x80031E48 enemy_80031e48: the player's ground contact `m` (a 3x3 matrix, the object stood on at +0x34) is
 * applied to the player.  A player whose target (+0x850) is a solid, carried object (flags 0x0C000000 and
 * 0x20000000 set) other than the contact's keeps its place: `vel` is cleared and 0 returned.  Otherwise the
 * matrix is copied into the splash node's matrix (+0x3C of the node +0x620), the player stands on the object
 * (PlayerStandOn: its result is returned), the vertical speed +0x848 is set (from the matrix and the player's
 * velocity +0x28.. when the object is not a mover with flag 8, from the slope of `vel` otherwise: only while
 * its flat and its full length exceed 0.01, and with flag 8 in +0x84C only when |vel y| does too) and the
 * object's flags are remembered in +0x84C. */
int32_t PlayerGroundAlign(gaddr m, gaddr player, gaddr vel)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gaddr tgt = U32(player + EN_PL_GROUND);
    if (tgt != 0 && (U32(tgt + EN_OBJ_FLAGS) & 0x0C000000u) != 0 && (U32(tgt + EN_OBJ_FLAGS) & 0x20000000u) != 0 &&
        tgt != U32(m + 0x34)) {
        F32(vel) = 0.0f;
        F32(vel + 4) = 0.0f;
        F32(vel + 8) = 0.0f;
        return 0;
    }
    MatCopy3x3(GPTR(const float, m), GPTR(float, U32(player + EN_PL_SPLASH) + 0x3C));
    int32_t r = PlayerStandOn(player, U32(m + 0x34), GPTR(float, vel));
    gaddr obj = U32(m + 0x34);
    if (obj == 0 || (U32(obj + EN_OBJ_FLAGS) & 8u) == 0) {
        float t10 = F32(m + 0x14) * F32(player + 0x2C);
        float x10 = F32(m + 0x10) * F32(player + 0x30) - t10;
        float t18 = F32(m + 0x10) * F32(player + 0x28);
        float x18 = F32(m + 0xC) * F32(player + 0x2C) - t18;
        float a = x10 * F32(m + 0x14);
        F32(player + EN_PL_VEL_Y) = x18 * F32(m + 0xC) - a;
    } else {
        float flat = ApproxLength2D(F32(vel), F32(vel + 8));
        float full = ApproxLength2D(flat, F32(vel + 4));
        float lim = ep_bits(0x3C23D70Au); /* 0.01 */
        if (lim < flat && lim < full) {
            if ((U32(player + EN_PL_MOVE_FLAGS) & 8u) == 0 || lim < __builtin_fabsf(F32(vel + 4)))
                F32(player + EN_PL_VEL_Y) = F32(vel + 4) / full;
        }
    }
    U32(player + EN_PL_MOVE_FLAGS) = obj != 0 ? U32(obj + EN_OBJ_FLAGS) : 0;
    return r;
}

/* 0x80032554 enemy_80032554: the items on the way of a player's swing from `from` to `to` (a body of `radius`):
 * the objects of the grid cells around `to` (reach `radius`, 50 more on levels 0x26 / 0x27) are traced
 * (ItemTraceDist; a trace distance below 0 is a miss).  The nearest hit item (the first one when a later one
 * is not strictly nearer) is kept and its hit point goes to `out_pos` (when given); the result counts the hit
 * items the player touches (PlayerTouchItem answers 1).  With `stop` set the search ends at the first
 * touched item, and the player's own record (+0x838) is not updated; without it the nearest item is stored
 * there.  `out_item` (when given) receives the nearest item (0 for none). */
int32_t PlayerItemSearch(gaddr player, gaddr from, gaddr to, gaddr out_pos, float radius, int32_t stop, gaddr out_item)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x70);
    gaddr hit = frame + 0x18;
    gaddr best = 0;
    int32_t count = 0;
    float best_d = 0.0f;
    float reach = radius;
    if ((uint32_t)(I32(EN_KIND_D16C) - 0x26) < 2u)
        reach = radius + 50.0f;
    CollGridObjectQueryBegin(GPTR(const float, to), reach);
    for (;;) {
        int32_t k = CollGridObjectQueryNext();
        if (k < 0)
            break;
        gaddr item = U32(EN_ITEMS) + (uint32_t)k * EN_ITEM_SIZE;
        float d = ItemTraceDist(item, GPTR(const float, from), GPTR(const float, to), GPTR(float, hit), radius);
        if (!(0.0f <= d))
            continue;
        if (PlayerTouchItem(player, item) == 1)
            count++;
        if (best != 0 && !(d < best_d))
            continue;
        best = item;
        best_d = d;
        if (out_pos != 0) {
            F32(out_pos) = F32(hit);
            F32(out_pos + 4) = F32(hit + 4);
            F32(out_pos + 8) = F32(hit + 8);
        }
        if (stop != 0 && count != 0)
            break;
    }
    if (stop == 0)
        U32(player + EN_PL_HELD) = best;
    if (out_item != 0)
        U32(out_item) = best;
    gdl_guest_frame_release();
    return count;
}

void MissileHitCreature(gaddr player, gaddr creature, int32_t type, int32_t killed, int32_t magic); /* 0x8008D538 */

/* 0x80033058 enemy_80033058: the player hits creature `cr` with `damage` (0: the player's own, +0xE4; one and a
 * half times that with player flag 0x100 in +0xFC) and element `element`; `a5` and `a6` are handed on to the damage
 * routine and the hit routine.  Only a creature in state 1 or 8 whose +0x1E4 is positive can be hit.  The damage
 * routine (0x80027220, the player as attacker, the player's flat motion +0x28 / +0x30 and a lift of 0.05 per
 * point of damage, at most 2, as the push) answers the damage dealt (negative: none); a hit that did some on a
 * creature that is not appearing counts +0x8C4, and from the sixth one on (only while the level state
 * word 0x8021D16C is negative) the help message 0x16 shows.  MissileHitCreature follows for any result of 0 or more. */
void PlayerHitCreature(gaddr player, gaddr cr, float damage, uint32_t element, uint32_t a5, int32_t a6)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x48);
    gaddr push = frame + 0x20;
    if (gfp_eq(damage, 0.0f, 0x8003307Cu))
        damage = F32(player + EN_PL_DAMAGE);
    if (gfp_lt(0.0f, F32(cr + EN_CR_W1E4), 0x80033090u) && (I32(cr + EN_CR_STATE) == 1 || I32(cr + EN_CR_STATE) == 8)) {
        if ((U32(player + EN_PL_FLAGS_FC) & 0x100u) != 0)
            damage = gfp_mul(damage, 1.5f, 0x800330C8u);
        F32(push) = F32(player + 0x28);
        float lift = gfp_mul(damage, ep_bits(0x3D4CCCCDu), 0x800330ECu); /* 0.05 */
        /* the original first stores the player's +0x2C there (overwritten below), so memory at a trap of the
         * compare is its own */
        F32(push + 4) = F32(player + 0x2C);
        F32(push + 8) = F32(player + 0x30);
        int32_t high = gfp_lt(2.0f, lift, 0x800330FCu);
        F32(push + 4) = lift;
        if (high)
            F32(push + 4) = 2.0f;
        int32_t state = I32(cr + EN_CR_STATE);
        gdl_guest_regs g = { 0 };
        g.a[0] = cr;
        __builtin_memcpy(&g.a[1], &damage, 4);
        g.a[2] = U32(player);
        g.a[3] = element;
        g.stack[0] = a5;
        g.stack[1] = push;
        g.stack[2] = 1;
        g.stack_words = 3;
        gdl_guest_call(FN_EN_DAMAGE, &g);
        int32_t r = (int32_t)g.v0;
        if (r > 0 && I16(cr + EN_CR_EMERGE) == 0) {
            int32_t n = I32(player + EN_PL_HIT_COUNT) + 1;
            I32(player + EN_PL_HIT_COUNT) = n;
            if (n >= 6 && I32(EN_KIND_D16C) < 0)
                HelpMessageShow(0x16, I32(player + EN_PL_INDEX), player + EN_PL_MSG_POS);
        }
        if (r >= 0)
            MissileHitCreature(player, cr, state, r, a6);
    }
    gdl_guest_frame_release();
}

/* ---- transporter fade ---- */
gaddr PlayerTransporter(gaddr player);                 /* 0x800437C0 (item_effects.c) */
int32_t MBSphereInView(const float *world_pos, float radius); /* 0x800A48F0 (cull.c) */
void MBNodeSetTransparency(gaddr node, int16_t transparency, int32_t recurse); /* 0x800AC3E8 (tree.c) */
int32_t CollProbeVertical(gaddr pos, gaddr result, float radius, float from_dy, float to_dy, int32_t with_objects, uint32_t kind); /* 0x80077900 */

/* 0x800328BC enemy_800328bc: the fade of a player on a transporter.  The fade counter +0x8D8 (in fields times 2)
 * runs down while it is positive, setting the player's node transparency (+0x0C): 255 * n / 29 below 30,
 * 255 - 255 * (n - 30) / 30 from 30 on.  Result 1 while the fade runs, 2 in the field the counter drops below 30
 * (the player is moved to the destination: `out` gets the offset from `pos` to the remembered destination +0x8DC
 * and its floor height; the transport-wait +0x8D4 is set and help message 9 shown).  With no fade running the
 * transporter the player stands on (PlayerTransporter, destination item +0x2C) is waited for: the wait +0x8D4
 * counts down while there is none; one on screen (MBSphereInView at minus `radius`) with a floor below
 * (CollProbeVertical) starts the fade at 60 with the transport sound 0x8004BC1C.  The result is 0 when nothing
 * happens. */
int32_t PlayerTransportStep(gaddr player, gaddr pos, gaddr out, float radius)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x50);
    gaddr tmp = frame + 0x20;
    int32_t result;
    int32_t n = I32(player + EN_PL_FADE);
    if (n > 0) {
        int32_t v = n - I32(EN_FIELDS) * 2;
        int32_t alpha;
        I32(player + EN_PL_FADE) = v;
        if (v < 0)
            I32(player + EN_PL_FADE) = 0;
        v = I32(player + EN_PL_FADE);
        if (v < 0x1E)
            alpha = (v * 255) / 29;
        else
            alpha = 255 - ((v - 0x1E) * 255) / 30;
        MBNodeSetTransparency(U32(player + 0xC), (int16_t)alpha, 1);
        if (n < 0x1E || !(I32(player + EN_PL_FADE) < 0x1E)) {
            result = 1;
        } else {
            F32(tmp) = F32(player + EN_PL_DEST);
            F32(tmp + 4) = F32(player + EN_PL_DEST + 4);
            F32(tmp + 8) = F32(player + EN_PL_DEST + 8);
            CollProbeVertical(tmp, 0, radius, 4.0f, -10.0f, 0, 1);
            F32(out) = F32(tmp) - F32(pos);
            F32(out + 8) = F32(tmp + 8) - F32(pos + 8);
            F32(out + 4) = F32(EN_PROBE_Y) - F32(player + EN_PL_POS + 4);
            I32(player + EN_PL_WAIT) = 1;
            HelpMessageShow(9, I32(player), player + EN_PL_MSG_POS);
            result = 2;
        }
    } else {
        gaddr t = PlayerTransporter(player);
        result = 0;
        if (t == 0) {
            if (I32(player + EN_PL_WAIT) != 0)
                I32(player + EN_PL_WAIT) = I32(player + EN_PL_WAIT) - 1;
        } else if (!(I32(player + EN_PL_WAIT) > 0)) {
            F32(tmp) = F32(t + 0x2C);
            F32(tmp + 4) = F32(t + 0x30);
            F32(tmp + 8) = F32(t + 0x34);
            F32(player + EN_PL_DEST) = F32(tmp);
            F32(player + EN_PL_DEST + 4) = F32(tmp + 4);
            F32(player + EN_PL_DEST + 8) = F32(tmp + 8);
            if (MBSphereInView(GPTR(const float, tmp), -radius) != 0) {
                result = 1;
                if (CollProbeVertical(tmp, 0, radius, 4.0f, -10.0f, 0, 1) != 0) {
                    gdl_call_i4(FN_EN_TRANSPORT_SOUND, tmp, 0, 0, 0);
                    I32(player + EN_PL_FADE) = 0x3C;
                }
            }
        }
    }
    gdl_guest_frame_release();
    return result;
}

/* ---- reaction of a player to the damage taken ---- */
void FlashStateInit(FlashState *s, int32_t base, int32_t period, float rate, int32_t repeats); /* 0x80076560 (collision_effects.c) */
int32_t EffectStartHitBlood(gaddr pos, uint32_t element, int32_t dying); /* 0x80074A4C (effects.c) */

/* 0x800332A8 enemy_800332a8: the hit reaction of a player: the damage flags +0x860 (this field's and the last's
 * +0x864), amount +0x85C, push +0x868.. and returns the hurt class (the action to play).  Flag 0x4000 (nothing
 * else counts) gives 300; flag 0x8000 gives 301, copying the push to the motion +0x800.. the first field it is
 * seen.  When flag 0x8000 has just ended the stored amount is paid by PlayerDamage.  A player with flag 0x10000
 * in +0xF8 shrugs everything off (0).  Otherwise the class is 200 for a hit with flag 0x4000000 (0 without), but
 * only an amount above 2 hurts: by the flags it is 0x1E (0x10000, push 100), 0x14 (0x40: push 100; 0x20: push 32,
 * 80 with flag 0x400 in +0xFC), 10 (0x10: push 16) or 3 / 2 / 1 without push (0x2000 / 0x80 / other).  The
 * push is added to the motion.  Classes of 10 and up turn the player (out_yaw) to face the push (atan2, one step
 * back into range) and become one more when the push is more than a quarter turn from `yaw` (turning round);
 * the blood effect plays at +0x44 unless flag 0x1000000, the flash +0x734 is set and the damage fields are
 * cleared.  An amount of 2 or less only gives class 2 for flag 0x80, otherwise the class above (0 or 200 /
 * 2). */
static int32_t player_hit_react(gaddr player, gaddr out_yaw, float yaw, saved_width *sw)
{
    gaddr frame = gdl_guest_frame(0x38);
    uint32_t flags, prev;
    int32_t cls;
    if (0.0f < F32(player + EN_PL_HIT_PUSH + 4))
        F32(player + EN_PL_HIT_PUSH + 4) = 0.0f;
    flags = U32(player + EN_PL_HIT_FLAGS);
    prev = U32(player + EN_PL_HIT_PREV);
    U32(player + EN_PL_HIT_PREV) = flags;
    if ((flags & 0x4000u) != 0) {
        U32(player + EN_PL_HIT_FLAGS) = flags & 0x4000u;
        gdl_guest_frame_release();
        return 300;
    }
    if ((flags & 0x8000u) != 0) {
        U32(player + EN_PL_HIT_FLAGS) = flags & 0x8000u;
        if ((prev & 0x8000u) == 0) {
            F32(player + EN_PL_MOTION) = F32(player + EN_PL_HIT_PUSH);
            F32(player + EN_PL_MOTION + 4) = F32(player + EN_PL_HIT_PUSH + 4);
            F32(player + EN_PL_MOTION + 8) = F32(player + EN_PL_HIT_PUSH + 8);
        }
        gdl_guest_frame_release();
        return 301;
    }
    if ((prev & 0x8000u) != 0) {
        gdl_guest_regs g = { 0 };
        g.a[0] = U32(player);
        g.a[1] = U32(player + EN_PL_HIT_AMOUNT);
        g.a[2] = 1;
        g.a[3] = 0;
        g.stack[0] = 0;
        g.stack_words = 1;
        saved_width_call(sw, FN_EN_PLAYER_DAMAGE, &g);
        F32(player + EN_PL_HIT_AMOUNT) = 0.0f;
    }
    if ((U32(player + 0xF8) & 0x10000u) != 0) {
        F32(player + EN_PL_HIT_AMOUNT) = 0.0f;
        U32(player + EN_PL_HIT_FLAGS) = 0;
        gdl_guest_frame_release();
        return 0;
    }
    flags = U32(player + EN_PL_HIT_FLAGS);
    cls = (flags & 0x4000000u) != 0 ? 200 : 0;
    if (!(2.0f < F32(player + EN_PL_HIT_AMOUNT))) {
        if ((flags & 0x80u) != 0)
            cls = 2;
    } else {
        float push_scale = 0.0f;
        int apply = 0;
        if ((flags & 0x10000u) != 0) {
            cls = 0x1E;
            push_scale = 100.0f;
            apply = 1;
        } else if ((flags & 0x40u) != 0) {
            cls = 0x14;
            push_scale = 100.0f;
            apply = 1;
        } else if ((flags & 0x20u) != 0) {
            cls = 0x14;
            push_scale = (U32(player + EN_PL_FLAGS_FC) & 0x400u) != 0 ? 80.0f : 32.0f;
            apply = 1;
        } else if ((flags & 0x10u) != 0) {
            cls = 10;
            push_scale = 16.0f;
            apply = 1;
        } else if ((flags & 0x2000u) != 0) {
            cls = 3;
        } else {
            cls = 1;
            if ((flags & 0x80u) != 0)
                cls = 2;
        }
        if (apply) {
            F32(player + EN_PL_MOTION) = F32(player + EN_PL_HIT_PUSH) * push_scale + F32(player + EN_PL_MOTION);
            F32(player + EN_PL_MOTION + 4) = F32(player + EN_PL_HIT_PUSH + 4) * push_scale + F32(player + EN_PL_MOTION + 4);
            F32(player + EN_PL_MOTION + 8) = F32(player + EN_PL_HIT_PUSH + 8) * push_scale + F32(player + EN_PL_MOTION + 8);
        }
        if (cls >= 10) {
            float a = gdl_atan2f(F32(player + EN_PL_HIT_PUSH), F32(player + EN_PL_HIT_PUSH + 8));
            float d = a - yaw;
            if (ep_bits(0x40490FDBu) < d)
                d = d - ep_bits(0x40C90FDBu);
            else if (d <= ep_bits(0xC0490FDBu))
                d = d + ep_bits(0x40C90FDBu);
            if (ep_bits(0x3FC90FDBu) < __builtin_fabsf(d)) {
                cls++;
                a = a + ep_bits(0x40490FDBu);
            }
            if (ep_bits(0x40490FDBu) < a)
                F32(out_yaw) = a - ep_bits(0x40C90FDBu);
            else if (a <= ep_bits(0xC0490FDBu))
                F32(out_yaw) = a + ep_bits(0x40C90FDBu);
            else
                F32(out_yaw) = a;
        }
        if ((U32(player + EN_PL_HIT_FLAGS) & 0x1000000u) == 0) {
            EffectStartHitBlood(player + EN_PL_MSG_POS, U32(player + EN_PL_HIT_FLAGS), 0);
            saved_width_sext(sw, 0x00080000u);
        }
        FlashStateInit(GPTR(FlashState, player + EN_PL_FLASH), I32(EN_FLASH_BASE), 1, 1.0f, 1);
    }
    F32(player + EN_PL_HIT_PUSH) = 0.0f;
    F32(player + EN_PL_HIT_PUSH + 4) = 0.0f;
    F32(player + EN_PL_HIT_PUSH + 8) = 0.0f;
    F32(player + EN_PL_HIT_AMOUNT) = 0.0f;
    U32(player + EN_PL_HIT_FLAGS) = 0;
    gdl_guest_frame_release();
    return cls;
}
/* s3..s7 / fp come back as the damage routine (run as the original) leaves them, s3 also sign-extended by
 * EffectStartHitBlood (it saves s0..s3); on the other paths unchanged */
int32_t PlayerHitReact(gaddr player, gaddr out_yaw, float yaw)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    saved_width sw;
    int32_t r;
    saved_width_begin(&sw, 0x40F80000u);
    r = player_hit_react(player, out_yaw, yaw, &sw);
    saved_width_end(&sw);
    return r;
}

/* ---- round 5: the target in front of a player (0x80032B18) ---- */
float BossAimDirection(gaddr pos, gaddr facing, gaddr out);                          /* 0x8009CF74 (rt_movie.c) */
float ItemTraceDist(gaddr item, const float *from, const float *to, float *hit, float radius);      /* 0x80040D38 (item_effects.c) */
float ItemAimAssist(const float *pos, const float *dir, float angle, float range, float *out_dir, gaddr *out_item); /* 0x8004382C (item_effects.c) */
#define STR_EN_NO_TARGET 0x801285D0u  /* FatalError text: no target found in a level with no boss */

/* 0x80032B18 enemy_80032b18: the target `player` aims at from `from` along `dir`; the direction to it goes to `out`
 * (unit vector), `*creature_out` (in: the creature already aimed at, -1 none; out: the target creature, -1 when
 * none) and `*item_out` (a null item pointer or the target item, either may be a null pointer) are kept, and the
 * distance (30 when nothing is in reach) is returned.  In a level (state 0x8021D16C non-negative) the boss
 * (BossAimDirection) decides: its distance plus 5 is the reach.  Otherwise the creature already aimed at stays when
 * it is farther than its radius (or is of kind 0x1B) and in front (dot with `dir` negative, a position behind the
 * player counts as in front here: the test is "< 0"), the item already aimed at when it is not flagged (+0xB7 sign)
 * and in front (dot below 0.5, horizontal); else a creature in a cone of 90 degrees (CreatureInCone, the player's
 * flags +0xE8) and an item (ItemAimAssist) compete for the nearest.  With nothing found the player's own heading
 * (+0xA8) is the direction, and the player's position (+0x50) ... gives the slope.  A player holding an item of
 * type 7 aims past a creature behind a wall (ItemTraceDist on the line to it): the target is then dropped. */
float PlayerTargetFront(gaddr player, gaddr from, gaddr dir, gaddr out, gaddr creature_out, gaddr item_out)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x88);
    gaddr loc30 = frame + 0x30, loc20 = frame + 0x20, p_idx = frame + 0x40, p_item = frame + 0x44;
    int32_t found = 0;
    float dist, reach;
    I32(p_idx) = I32(creature_out);
    U32(p_item) = item_out == 0 ? 0 : U32(item_out);
    dist = 30.0f;
    reach = 30.0f;
    if (I32(EN_KIND_D16C) >= 0) {
        dist = BossAimDirection(from, dir, out);
        if (item_out != 0)
            U32(item_out) = 0;
        found = 1;
        reach = gfp_add(dist, 5.0f, 0x80032BC8u);
    }
    if (I32(p_idx) >= 0 && I32(EN_CREATURE(I32(p_idx))) != 0x1C) {
        gaddr cr = EN_CREATURE(I32(p_idx));
        F32(out) = gfp_sub(F32(cr + EN_CR_FX_POS), F32(from), 0x80032C14u);
        F32(out + 4) = gfp_sub(F32(EN_CREATURE(I32(p_idx)) + EN_CR_FX_POS + 4), F32(from + 4), 0x80032C48u);
        F32(out + 8) = gfp_sub(F32(EN_CREATURE(I32(p_idx)) + EN_CR_FX_POS + 8), F32(from + 8), 0x80032C58u);
        dist = VecNormalizeApprox(GPTR(float, out));
        cr = EN_CREATURE(I32(p_idx));
        if (gfp_lt(F32(cr + EN_CR_RADIUS), dist, 0x80032C94u) || I32(cr) == 0x1B) {
            float d = gfp_mul(F32(out + 4), F32(dir + 4), 0x80032CC0u);
            d = gfp_madd(F32(out), F32(dir), d, 0x80032CD0u);
            d = gfp_madd(F32(out + 8), F32(dir + 8), d, 0x80032CD4u);
            if (gfp_lt(d, 0.0f, 0x80032CD8u))
                dist = reach;
            else
                found = 0;
        } else {
            found = 0;
        }
    }
    int near = 0;
    if (gfp_le(reach, dist, 0x80032CE8u)) {
        near = 1;
        if (U32(p_item) != 0 && GVAR(int8_t, U32(p_item) + 0xB7) >= 0) {
            gaddr it = U32(p_item);
            F32(out) = gfp_sub(F32(it + 0x48), F32(from), 0x80032D14u);
            F32(out + 4) = gfp_sub(F32(U32(p_item) + 0x4C), F32(from + 4), 0x80032D28u);
            F32(out + 8) = gfp_sub(F32(U32(p_item) + 0x50), F32(from + 8), 0x80032D38u);
            dist = VecNormalizeXZApprox(GPTR(float, out));
            float d = gfp_mul(F32(out + 4), F32(dir + 4), 0x80032D5Cu);
            d = gfp_madd(F32(out), F32(dir), d, 0x80032D6Cu);
            d = gfp_madd(F32(out + 8), F32(dir + 8), d, 0x80032D70u);
            if (gfp_lt(d, 0.5f, 0x80032D74u))
                dist = reach;
            else
                found = 0;
            near = gfp_le(reach, dist, 0x80032D84u);
        }
        if (near) {
            float cone = ep_bits(0x3FC90FDBu);
            float a = CreatureInCone(GPTR(const float, from), GPTR(const float, dir), cone, reach, GPTR(float, out), GPTR(int32_t, p_idx),
                                     (uint32_t)gfp_trunc_w(F32(player + 0xE8), 0x80032DB4u));
            float b = ItemAimAssist(GPTR(const float, from), GPTR(const float, dir), cone, reach, GPTR(float, loc30), GPTR(gaddr, p_item));
            dist = a;
            if (gfp_lt(b, a, 0x80032DF0u)) {
                dist = b;
                F32(out) = F32(loc30);
                F32(out + 4) = F32(loc30 + 4);
                found = 0;
                F32(out + 8) = F32(loc30 + 8);
                I32(p_idx) = -1;
            }
        }
        near = gfp_le(reach, dist, 0x80032E20u);
    }
    if (near && !found) {
        float dx, dz, len;
        I32(p_idx) = -1;
        dx = gfp_sub(F32(from), F32(player + 0x50), 0x80032E40u);
        F32(loc20) = dx;
        F32(loc20 + 4) = gfp_sub(F32(from + 4), F32(player + 0x54), 0x80032E50u);
        dz = gfp_sub(F32(from + 8), F32(player + 0x58), 0x80032E60u);
        F32(loc20 + 8) = dz;
        len = ApproxLength2D(dx, dz);
        if (gfp_lt(len, ep_bits(0x3D4CCCCDu), 0x80032E7Cu))
            F32(out + 4) = 0.0f;
        else
            F32(out + 4) = gfp_div(F32(loc20 + 4), len, 0x80032E94u);
        F32(out) = gdl_sinf(F32(player + 0xA8));
        F32(out + 8) = gdl_cosf(F32(player + 0xA8));
        VecNormalizeApprox(GPTR(float, out));
    }
    if (I32(p_idx) >= 0) {
        gaddr held = U32(player + 0x838);
        if (held != 0 && I32(U32(held)) == 7) {
            gaddr cr = EN_CREATURE(I32(p_idx));
            float rr;
            F32(loc30) = gfp_sub(F32(cr + EN_CR_FX_POS), F32(from), 0x80032F14u);
            F32(loc30 + 4) = gfp_sub(F32(cr + EN_CR_FX_POS + 4), F32(from + 4), 0x80032F24u);
            F32(loc30 + 8) = gfp_sub(F32(cr + EN_CR_FX_POS + 8), F32(from + 8), 0x80032F34u);
            VecNormalizeApprox(GPTR(float, loc30));
            rr = gfp_add(F32(player + 0x7E0), F32(player + 0x7E0), 0x80032F4Cu);
            F32(loc30) = gfp_madd(F32(loc30), rr, F32(from), 0x80032F58u);
            rr = gfp_add(F32(player + 0x7E0), F32(player + 0x7E0), 0x80032F64u);
            F32(loc30 + 4) = gfp_madd(F32(loc30 + 4), rr, F32(from + 4), 0x80032F70u);
            rr = gfp_add(F32(player + 0x7E0), F32(player + 0x7E0), 0x80032F7Cu);
            F32(loc30 + 8) = gfp_madd(F32(loc30 + 8), rr, F32(from + 8), 0x80032F8Cu);
            if (gfp_le(0.0f, ItemTraceDist(held, GPTR(const float, from), GPTR(const float, loc30), 0, F32(player + 0x7E0)), 0x80032FB0u)) {
                I32(p_idx) = -1;
                dist = reach;
            }
        }
    }
    if (I32(p_idx) < 0) {
        if (I32(EN_KIND_D16C) < 0 && U32(p_item) == 0 && gfp_lt(dist, reach, 0x80032FE8u)) {
            gdl_guest_regs r = { 0 };
            r.a[0] = STR_EN_NO_TARGET;
            gdl_guest_call(FN_EN_FATAL_ERROR, &r);
        }
    }
    if (creature_out != 0)
        I32(creature_out) = I32(p_idx);
    if (item_out != 0)
        U32(item_out) = U32(p_item);
    gdl_guest_frame_release();
    return dist;
}

/* ---- round 6: the floor step of a player (0x8003170C) ---- */
#define PF_PROBE 0x80226BE0u           /* G_PA_FLOOR_PROBE: CollProbeVertical result of this routine (+0x24 point, +0x28 height, +0x34 surface) */
#define PF_OBJ_PROBE 0x8022FF40u       /* the record whose +0x28 / +0x34 (height, surface) are kept in 0x8021CD40 / 0x8021CD44 */
#define PF_FLOOR_SURF 0x8021CD44u      /* gaddr [C]: second floor surface (G_PA_FLOOR_SURF) */
#define PF_FLOOR_Y2 0x8021CD40u        /* float [C]: its height (G_PA_FLOOR_Y2) */
#define PF_DEF_PROBE 0x8022FEC0u       /* default result buffer of CollProbeVertical (EN_PROBE_Y is its +0x28) */
#define PF_FLOOR_DEFAULT_Y 0x8021CE60u /* float [C]: level floor height (G_FLOOR_DEFAULT_Y) */
#define PF_WALL_SURF 0x8015B884u       /* gaddr [C]: wall surface of the last PlayerMoveAgainstWalls (G_PA_WALL_SURF) */
#define PF_WALL_POINT 0x8015B868u      /* float[3] [C]: its contact point */
#define PF_WALL_NORMAL 0x8022FF0Cu     /* float[3] [C]: normal of the last CollTraceAll hit (G_WORLD_HIT_NORMAL) */
#define PF_PLAYER_Y 0x38u              /* float [C]: the player's own height (the feet) */
#define PF_PLAYER_CC 0xCCu             /* int32 [C]: 1: a player standing still keeps its floor */
#define PF_SMALL 0x3A83126Fu           /* 0.001 */

/* 0x8003170C enemy_8003170c: the floor under the step `vel` of `player` from `pos` (a body of `radius`; `height`
 * and the wall mode 0 / 1 / 2 as the player action code passes them).  The step's end point is probed straight down
 * to `height` + 3 below it (CollProbeVertical with objects; the object probe's floor stays in 0x8021CD40 / 44).
 * Result 2: a floor was found and its height is the player's (+0x840); 0: the step is stopped (its horizontal part
 * zeroed; +0x840 the player's own height for a step to a floor farther than 3, 4 on the carried object); 1: the
 * player stays where it is (a step of floor height below 0.001 from a standing still, or the floor point right
 * below / behind the step); -1: the step would leave the carried solid object (all three components zeroed);
 * -2: no floor at all (+0x840 = the level floor, +0x850 cleared when the step is below 0.001, the horizontal part
 * zeroed unless the player has the 0x8000 flag).  Mode 2 slides the step along the last wall contact first
 * (SlideAgainstWallXZ) and probes again; otherwise a floor point beside the step end takes the step off by its
 * horizontal offset (the step is pushed one radius ahead and probed with objects when it is standing still at
 * mode 0). */
int32_t PlayerFloorStep(gaddr player, gaddr pos, gaddr vel, float radius, float height, int32_t wall_mode)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    /* Every FP arithmetic instruction and compare reports at its original address in the original's order
     * (gdl_guest_fp_ops.h): a NaN or an overflowing step traps where the original does. */
    gaddr frame = gdl_guest_frame(0x50);
    gaddr to = frame + 0x20, v30 = frame + 0x30, d = frame + 0x40;
    float neg, len, dot = 0.0f, fy, a;
    uint32_t wf;
    int32_t blocked, res;
    gaddr surf;

    F32(to) = gfp_add(F32(pos), F32(vel), 0x8003175Cu);
    F32(to + 4) = gfp_add(F32(pos + 4), F32(vel + 4), 0x8003177Cu);
    F32(to + 8) = gfp_add(F32(pos + 8), F32(vel + 8), 0x8003179Cu);
    neg = -gfp_add(height, 3.0f, 0x800317B0u);
    surf = (gaddr)CollProbeVertical(to, PF_PROBE, radius, 0.0f, neg, 1, 1);
    U32(PF_FLOOR_SURF) = U32(PF_OBJ_PROBE + 0x34);
    F32(PF_FLOOR_Y2) = F32(PF_OBJ_PROBE + 0x28);
    len = ApproxLength2D(F32(vel), F32(vel + 8));
    wf = WorldObjListFlags(U32(player + EN_PL_GROUND));
    blocked = (wf & 0x0C000000u) != 0 && (wf & 0x20000000u) != 0;
    if (blocked && U32(player + EN_PL_GROUND) != surf) {
        F32(vel) = 0.0f;
        F32(vel + 4) = 0.0f;
        F32(vel + 8) = 0.0f;
        res = surf != 0 ? -1 : -2;
        goto out;
    }
    if (surf == 0) {
        if (gfp_lt(len, ep_bits(PF_SMALL), 0x8003185Cu))
            U32(player + EN_PL_GROUND) = 0;
        if ((U32(player + EN_PL_HIT_FLAGS) & 0x8000u) == 0) {
            U32(vel) = 0;
            U32(vel + 8) = 0;
        }
        F32(player + EN_PL_FLOOR_Y) = F32(PF_FLOOR_DEFAULT_Y);
        res = -2;
        goto out;
    }
    fy = F32(PF_PROBE + 0x28);
    a = __builtin_fabsf(gfp_sub(fy, F32(player + EN_PL_FLOOR_Y), 0x80031894u));
    if ((U32(player + EN_PL_HIT_FLAGS) & 0x8000u) != 0) {
        if (!gfp_lt(gfp_sub(F32(player + PF_PLAYER_Y), fy, 0x800318ACu), ep_bits(0x3E4CCCCDu), 0x800318BCu)) { /* 0.2 */
            res = 0;
            goto out;
        }
        U32(player + EN_PL_HIT_FLAGS) = U32(player + EN_PL_HIT_FLAGS) & 0xFFFF7FFFu;
    }
    if (gfp_lt(len, ep_bits(PF_SMALL), 0x800318E4u) && I32(player + PF_PLAYER_CC) == 1) {
        if (gfp_lt(3.0f, a, 0x80031904u))
            F32(player + EN_PL_FLOOR_Y) = fy;
        else if ((U32(surf + 0x10) & 0x1000u) != 0)
            F32(player + EN_PL_FLOOR_Y) = fy;
        res = gfp_lt(ep_bits(PF_SMALL), a, 0x80031930u) ? 1 : 0;
        goto out;
    }
    {
        float limit = 3.0f;
        if (U32(PF_PROBE + 0x34) == U32(player + EN_PL_GROUND))
            limit = 4.0f;
        if (gfp_lt(limit, a, 0x80031964u)) {
            F32(player + EN_PL_FLOOR_Y) = F32(player + PF_PLAYER_Y);
            U32(vel) = 0;
            U32(vel + 8) = 0;
            res = 0;
            goto out;
        }
    }
    if (wall_mode == 2 && surf != U32(PF_WALL_SURF)) {
        SlideAgainstWallXZ(GPTR(const float, pos), GPTR(float, vel), GPTR(const float, PF_WALL_POINT), GPTR(const float, PF_WALL_NORMAL), radius);
        F32(to) = gfp_add(F32(pos), F32(vel), 0x800319BCu);
        F32(to + 4) = gfp_add(F32(pos + 4), F32(vel + 4), 0x800319CCu);
        F32(to + 8) = gfp_add(F32(pos + 8), F32(vel + 8), 0x800319E8u);
        surf = (gaddr)CollProbeVertical(to, PF_PROBE, radius, 0.0f, neg, 0, 1);
        if (blocked && U32(player + EN_PL_GROUND) != surf) {
            F32(vel) = 0.0f;
            F32(vel + 4) = 0.0f;
            F32(vel + 8) = 0.0f;
            res = -1;
            goto out;
        }
    } else {
        float dx = gfp_sub(F32(to), F32(PF_PROBE + 0x24), 0x80031A40u);
        float dy = gfp_sub(F32(to + 4), F32(PF_PROBE + 0x28), 0x80031A4Cu);
        float dz = gfp_sub(F32(to + 8), F32(PF_PROBE + 0x2C), 0x80031A58u);
        float l2, dt;
        F32(d) = dx;
        F32(d + 4) = dy;
        F32(d + 8) = dz;
        dt = gfp_mul(F32(vel + 4), dy, 0x80031A6Cu);
        dt = gfp_madd(F32(vel), dx, dt, 0x80031A78u);
        dot = gfp_madd(F32(vel + 8), dz, dt, 0x80031A80u); /* the call's delay slot: before ApproxLength2D */
        l2 = ApproxLength2D(dx, dz);
        if (gfp_lt(l2, ep_bits(PF_SMALL), 0x80031A94u) && wall_mode == 0) {
            float sx, sy, sz;
            F32(v30) = F32(vel);
            F32(v30 + 4) = F32(vel + 4);
            F32(v30 + 8) = F32(vel + 8);
            VecNormalizeApprox(GPTR(float, v30));
            sx = gfp_mul(F32(v30), radius, 0x80031AD4u);
            sy = gfp_mul(F32(v30 + 4), radius, 0x80031AE4u);
            F32(to) = gfp_add(F32(to), sx, 0x80031AE8u);
            sz = gfp_mul(F32(v30 + 8), radius, 0x80031AF4u);
            F32(to + 4) = gfp_add(F32(to + 4), sy, 0x80031AF8u);
            F32(to + 8) = gfp_add(F32(to + 8), sz, 0x80031B08u);
            F32(v30) = sx;
            F32(v30 + 4) = sy;
            F32(v30 + 8) = sz;
            surf = (gaddr)CollProbeVertical(to, 0, radius, 0.0f, neg, 1, 1);
            if (blocked && U32(player + EN_PL_GROUND) != surf) {
                F32(vel) = 0.0f;
                F32(vel + 4) = 0.0f;
                F32(vel + 8) = 0.0f;
                res = -1;
                goto out;
            }
            if (surf == 0) {
                dot = 0.0f;
                l2 = radius;
                F32(d) = F32(v30);
                F32(d + 4) = F32(v30 + 4);
                F32(d + 8) = F32(v30 + 8);
            } else {
                float ah = __builtin_fabsf(gfp_sub(F32(PF_DEF_PROBE + 0x28), fy, 0x80031B64u));
                if ((U32(U32(PF_DEF_PROBE + 0x34) + 0x10) & 8u) != 0 && gfp_lt(ah, 4.0f, 0x80031B80u)) {
                    l2 = 0.0f;
                } else {
                    float ex = gfp_sub(F32(to), F32(PF_DEF_PROBE + 0x24), 0x80031BA8u);
                    float ey = gfp_sub(F32(to + 4), F32(PF_DEF_PROBE + 0x28), 0x80031BB4u);
                    float ez = gfp_sub(F32(to + 8), F32(PF_DEF_PROBE + 0x2C), 0x80031BC0u);
                    F32(d) = ex;
                    F32(d + 4) = ey;
                    F32(d + 8) = ez;
                    dt = gfp_mul(F32(vel + 4), ey, 0x80031BD4u);
                    dt = gfp_madd(F32(vel), ex, dt, 0x80031BE0u);
                    dot = gfp_madd(F32(vel + 8), ez, dt, 0x80031BE8u);
                    l2 = ApproxLength2D(ex, ez);
                }
            }
        }
        if (gfp_lt(l2, ep_bits(PF_SMALL), 0x80031C20u)) {
            F32(player + EN_PL_FLOOR_Y) = fy;
            res = 1;
            goto out;
        }
        if (gfp_lt(dot, 0.0f, 0x80031C30u)) {
            F32(player + EN_PL_FLOOR_Y) = fy;
            res = gfp_lt(dot, ep_bits(0xBE800000u), 0x80031C4Cu) ? 1 : 2; /* -0.25 */
            goto out;
        }
        F32(vel) = gfp_sub(F32(vel), F32(d), 0x80031C68u);
        F32(vel + 8) = gfp_sub(F32(vel + 8), F32(d + 8), 0x80031C78u);
        F32(to) = gfp_add(F32(pos), F32(vel), 0x80031C88u);
        F32(to + 4) = gfp_add(F32(pos + 4), F32(vel + 4), 0x80031C98u);
        F32(to + 8) = gfp_add(F32(pos + 8), F32(vel + 8), 0x80031CB0u);
        surf = (gaddr)CollProbeVertical(to, PF_PROBE, radius, 0.0f, neg, 0, 1);
        if (blocked && U32(player + EN_PL_GROUND) != surf) {
            F32(vel) = 0.0f;
            F32(vel + 4) = 0.0f;
            F32(vel + 8) = 0.0f;
            res = -1;
            goto out;
        }
    }
    if (surf != 0) {
        F32(player + EN_PL_FLOOR_Y) = F32(PF_PROBE + 0x28);
        res = 2;
    } else {
        U32(vel) = 0;
        U32(vel + 8) = 0;
        res = 0;
    }
out:
    gdl_guest_frame_release();
    return res;
}
