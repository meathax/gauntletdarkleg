/* Module "critter" (0x80092FA4 .. 0x8009C044), part 1: the per-frame driver
 * and the queries other modules ask about critters (aiming, melee reach,
 * missile segments, recent hitters).  See critter.h. */
#include "gdl_fp.h"
#include "game/critter.h"
#include "game/precise_fp.h" /* FP instructions that can trap report at their original address */
#include "game/missiles.h"
#include "engine/mb_assets.h"
#include "math/gdl_math.h"

static inline float fbits(uint32_t u) { return gdl_bits_float(u); }
#define F_FAR     fbits(0x62D8D727u) /* 2e21: "nothing found" distance and score */
#define F_AIM_COS fbits(0x3F34FDF4u) /* 0.70700002: cone of the aiming score */
#define F_3       fbits(0x40400000u) /* 3 */

#define I16(a) GVAR(int16_t, a)
#define I32(a) GVAR(int32_t, a)
#define U32(a) GVAR(uint32_t, a)
#define F32(a) GVAR(float, a)

/* record `i` of the critter table (32-bit guest address arithmetic, no check) */
static inline gaddr critter_at(int32_t i) { return G_CRITTERS + (uint32_t)i * CRITTER_SIZE; }
static inline gaddr crit_type(gaddr c) { return U32(c + CRT_TYPE); }
static inline int16_t zone_count(gaddr c) { return I16(crit_type(c) + CTY_ZONE_COUNT); }
/* hit zone `i` of critter `c` */
static inline gaddr zone_at(gaddr c, int32_t i) { return U32(c + CRT_ZONES) + (uint32_t)i * CZN_SIZE; }
/* a zone counts while it is active and its damage is below its health */
static inline int zone_live(gaddr z) { return U32(z + CZN_ACTIVE) != 0 && !(F32(z + CZN_HEALTH) <= F32(z + CZN_DAMAGE)); }

/* 0x800993BC  Aiming score of one critter seen from `pos` looking along
 * `facing`: for a critter with hit zones the live zone that is best aimed at
 * (inside the cone cos > 0.707 and, when the zone has a reach, not farther
 * than it; score distance / ((cos - 0.707) * weight), smallest wins), else
 * the hit centre of the body.  `dir_out` receives the normalised direction
 * to the chosen point; the result is its distance, 2e21 when the critter is
 * dead or not targetable (state 0 or 1). */
float CritterAimScore(gaddr crit, gaddr pos, gaddr facing, gaddr dir_out)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    const float *p = GPTR(const float, pos);
    const float *f = GPTR(const float, facing);
    float *o = GPTR(float, dir_out);
    gaddr type = crit_type(crit);
    float best_dist = F_FAR, best_score = F_FAR;
    float v[3];

    /* Every FP instruction reports at its address (game/precise_fp.h): a NaN position, a zero aiming weight or a
     * cone factor that overflows traps exactly where the original does, before the stores that follow it. */
    if (pfp_le(F32(crit + CRT_HEALTH), 0.0f, 0x80099428u))
        return best_dist;
    if (U32(crit + CRT_STATE) < 2u)
        return best_dist;
    if (U32(type + CTY_FLAGS) & 2u) {
        for (int32_t i = 0; i < I16(type + CTY_ZONE_COUNT); i++) {
            gaddr z = zone_at(crit, i);
            gaddr def;
            float d, reach, cosv, t;

            if (U32(z + CZN_ACTIVE) == 0)
                continue;
            if (pfp_le(F32(z + CZN_HEALTH), F32(z + CZN_DAMAGE), 0x80099484u))
                continue; /* the zone is destroyed */
            v[0] = pfp_sub(F32(z + CZN_POS), p[0], 0x80099498u);
            v[1] = pfp_sub(F32(z + CZN_POS + 4u), p[1], 0x800994A8u);
            v[2] = pfp_sub(F32(z + CZN_POS + 8u), p[2], 0x800994B8u);
            d = VecNormalizeApprox(v);
            def = U32(z + CZN_DEF);
            reach = F32(def + CZD_REACH);
            if (pfp_lt(0.0f, reach, 0x800994CCu) && pfp_lt(reach, d, 0x800994D8u))
                continue;
            t = pfp_mul(v[1], f[1], 0x800994F0u);
            t = pfp_madd(v[0], f[0], t, 0x80099500u);
            cosv = pfp_madd(v[2], f[2], t, 0x80099504u);
            if (pfp_le(cosv, F_AIM_COS, 0x80099508u))
                continue;
            {
                float score;

                t = pfp_sub(cosv, F_AIM_COS, 0x80099514u);
                t = pfp_mul(t, F32(def + CZD_AIM_WEIGHT), 0x8009951Cu);
                score = pfp_div(d, t, 0x80099520u);
                if (pfp_lt(score, best_score, 0x80099524u)) {
                    o[0] = v[0];
                    best_score = score;
                    o[1] = v[1];
                    best_dist = d;
                    o[2] = v[2];
                }
            }
        }
        if (pfp_lt(best_dist, F_FAR, 0x8009956Cu))
            return best_dist;
    }
    v[0] = pfp_sub(F32(crit + CRT_CENTRE), p[0], 0x80099588u);
    v[1] = pfp_sub(F32(crit + CRT_CENTRE + 4u), p[1], 0x80099598u);
    v[2] = pfp_sub(F32(crit + CRT_CENTRE + 8u), p[2], 0x800995A8u);
    best_dist = VecNormalizeApprox(v);
    o[0] = v[0];
    o[1] = v[1];
    o[2] = v[2];
    return best_dist;
}

/* 0x8009960C  The critter (main record or part) best aimed at from `pos`
 * along `facing` (smallest CritterAimScore distance; main records are the
 * entries with parent 0, each followed by its chain of parts).  `dir_out`
 * (if not 0) receives the direction to it, or `facing` when none is nearer
 * than 2e21; `dist_out` (if not 0) the distance.  Returns the record, 0 for
 * none. */
gaddr CritterAimNearest(gaddr pos, gaddr facing, gaddr dir_out, gaddr dist_out)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    float best = F_FAR;
    float bestdir[3] = { 0.0f, 0.0f, 0.0f };
    gaddr cur = 0, found = 0;
    int32_t i = -1;
    float tmp[3];
    gaddr frame = gdl_guest_frame(0x60);
    gaddr tmpg = frame + 0x10u; /* the original's local at sp+0x10 */

    while (I32(G_CRITTERS_ON) >= 0) {
        if (cur == 0 || (cur = U32(cur + CRT_PART_NEXT)) == 0) {
            /* next main record */
            i++;
            if (!(i < I32(G_CRITTERS_ON)))
                break;
            cur = critter_at(i);
            while (U32(cur + CRT_PARENT) != 0) {
                i++;
                if (!(i < I32(G_CRITTERS_ON)))
                    break;
                cur = cur + CRITTER_SIZE;
            }
            if (!(i < I32(G_CRITTERS_ON)))
                break;
        }
        {
            float d = CritterAimScore(cur, pos, facing, tmpg);

            if (pfp_lt(d, best, 0x80099700u)) {
                best = d;
                tmp[0] = GPTR(float, tmpg)[0];
                tmp[1] = GPTR(float, tmpg)[1];
                tmp[2] = GPTR(float, tmpg)[2];
                bestdir[0] = tmp[0];
                bestdir[1] = tmp[1];
                bestdir[2] = tmp[2];
                found = cur;
            }
        }
    }
    if (dir_out != 0) {
        float *o = GPTR(float, dir_out);

        if (pfp_le(F_FAR, best, 0x8009974Cu)) { /* the only other FP instruction (precise_fp.h) */
            const float *f = GPTR(const float, facing);

            o[0] = f[0];
            o[1] = f[1];
            o[2] = f[2];
        } else {
            o[0] = bestdir[0];
            o[1] = bestdir[1];
            o[2] = bestdir[2];
        }
    }
    if (dist_out != 0)
        F32(dist_out) = best;
    gdl_guest_frame_release();
    return found;
}

/* 0x800997CC  Remember hitter `id` on critter `crit` for `seconds`: the first
 * of the four slots that has expired, else the slot that expires first.
 * Nothing for seconds <= 0. */
void CritterHitRemember(gaddr crit, int32_t id, float seconds)
{
    float oldest = -1.0f;
    int32_t slot = -1;

    /* every FP instruction reports at its address (game/precise_fp.h) */
    if (pfp_le(seconds, 0.0f, 0x800997DCu))
        return;
    for (int32_t k = 0; k < 4; k++) {
        float until = F32(crit + CRT_HIT_UNTIL + 4u * (uint32_t)k);

        if (pfp_lt(until, F32(G_GAME_TIME_CRT), 0x80099804u)) {
            float t = pfp_add(F32(G_GAME_TIME_CRT), seconds, 0x80099814u);

            I16(crit + CRT_HIT_ID + 2u * (uint32_t)k) = (int16_t)id;
            F32(crit + CRT_HIT_UNTIL + 4u * (uint32_t)k) = t;
            return;
        }
        if (pfp_lt(oldest, 0.0f, 0x80099824u) || pfp_lt(until, oldest, 0x80099830u)) {
            oldest = until;
            slot = k;
        }
    }
    if (slot >= 0) {
        float t = pfp_add(F32(G_GAME_TIME_CRT), seconds, 0x8009986Cu);

        I16(crit + CRT_HIT_ID + 2u * (uint32_t)slot) = (int16_t)id;
        F32(crit + CRT_HIT_UNTIL + 4u * (uint32_t)slot) = t;
    }
}

/* 0x80099888  1 when `id` hit critter `crit` recently (a slot holds the id
 * and has not expired), else 0. */
int32_t CritterHitRecent(gaddr crit, int32_t id)
{
    for (int32_t k = 0; k < 4; k++) {
        if (I16(crit + CRT_HIT_ID + 2u * (uint32_t)k) == id &&
            pfp_lt(F32(G_GAME_TIME_CRT), F32(crit + CRT_HIT_UNTIL + 4u * (uint32_t)k), 0x800998A8u))
            return 1;
    }
    return 0;
}

/* 0x800998D4  CritterHitRecent for the whole creature: the record itself,
 * then its main record for a part, or every part for a main record. */
int32_t CritterHitRecentChain(gaddr crit, int32_t id)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr parent;

    if (CritterHitRecent(crit, id) != 0)
        return 1;
    parent = U32(crit + CRT_PARENT);
    if (parent != 0)
        return CritterHitRecent(parent, id) != 0;
    for (gaddr p = U32(crit + CRT_PART_NEXT); p != 0; p = U32(p + CRT_PART_NEXT)) {
        if (CritterHitRecent(p, id) != 0)
            return 1;
    }
    return 0;
}

/* 0x80099950  Restart the query iterator (CritterQueryNext, CritterQuerySegment). */
void CritterQueryReset(void)
{
    I32(G_CRITTER_ITER) = 0;
}

/* 0x8009995C  Body of `crit` within `reach` of `pos` in the ground plane:
 * `dir_out` receives the direction from `pos` to the hit centre (normalised
 * in x/z).  Within reach + type radius and, when cos_min > -1, inside the
 * cone (x/z dot product with `facing` >= cos_min): 1, else 0. */
int32_t CritterBodyInReach(gaddr crit, gaddr pos, float reach, gaddr facing, float cos_min, gaddr dir_out)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    const float *p = GPTR(const float, pos);
    const float *f = GPTR(const float, facing);
    float *o = GPTR(float, dir_out);
    float d;

    float r, t;

    /* every FP instruction reports at its address (game/precise_fp.h) */
    o[0] = pfp_sub(F32(crit + CRT_CENTRE), p[0], 0x80099984u);
    o[1] = pfp_sub(F32(crit + CRT_CENTRE + 4u), p[1], 0x8009999Cu);
    o[2] = pfp_sub(F32(crit + CRT_CENTRE + 8u), p[2], 0x800999ACu);
    d = VecNormalizeXZApprox(o);
    r = pfp_add(reach, F32(crit_type(crit) + CTY_RADIUS), 0x800999CCu);
    if (pfp_lt(r, d, 0x800999D0u))
        return 0;
    if (!pfp_lt(-1.0f, cos_min, 0x800999E4u))
        return 1;
    t = pfp_mul(o[2], f[2], 0x800999F8u);
    t = pfp_madd(o[0], f[0], t, 0x80099A04u);
    if (pfp_lt(t, cos_min, 0x80099A08u))
        return 0;
    return 1;
}

/* 0x80099A38  The first live hit zone of `crit` within `reach` (+ zone
 * radius) of `pos` in the ground plane; its index goes to +0x274 (-1 when
 * none) and `dir_out` holds the x/z-normalised direction to the last zone
 * tried.  The cone test applies when cos_min > -1.  The original keeps
 * that condition as an integer 0 / 1 (sp+0x10) and tests it as a float
 * (0 < f): the bits 1 are the denormal 1.4e-45, which is greater than 0
 * as long as denormals are not flushed (the port never sets DAZ / FTZ, like
 * the harness), so the test is true exactly when the flag is 1. */
int32_t CritterZoneInReach(gaddr crit, gaddr pos, float reach, gaddr facing, float cos_min, gaddr dir_out)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    const float *p = GPTR(const float, pos);
    const float *f = GPTR(const float, facing);
    float *o = GPTR(float, dir_out);
    int32_t i;

    i = 0;
    if (0 < zone_count(crit)) {
        /* the original's int at sp+0x10 (c.lt.s on condition code 1); every FP instruction reports at its address */
        volatile uint32_t use_cone_bits = pfp_lt(-1.0f, cos_min, 0x80099A98u) ? 1u : 0u;

        for (; i < zone_count(crit); i++) {
            gaddr z = zone_at(crit, i);
            float d, r, t;

            if (U32(z + CZN_ACTIVE) == 0)
                continue;
            if (pfp_le(F32(z + CZN_HEALTH), F32(z + CZN_DAMAGE), 0x80099AC4u))
                continue; /* the zone is destroyed */
            o[0] = pfp_sub(F32(z + CZN_POS), p[0], 0x80099AD8u);
            o[1] = pfp_sub(F32(z + CZN_POS + 4u), p[1], 0x80099AE8u);
            o[2] = pfp_sub(F32(z + CZN_POS + 8u), p[2], 0x80099AF8u);
            d = VecNormalizeXZApprox(o);
            r = pfp_add(reach, F32(U32(z + CZN_DEF) + CZD_RADIUS), 0x80099B0Cu);
            if (pfp_lt(r, d, 0x80099B10u))
                continue;
            {
                volatile float use_cone = gdl_bits_float(use_cone_bits);

                if (pfp_lt(0.0f, use_cone, 0x80099B24u)) {
                    t = pfp_mul(o[2], f[2], 0x80099B38u);
                    t = pfp_madd(o[0], f[0], t, 0x80099B44u);
                    if (pfp_lt(t, cos_min, 0x80099B48u))
                        continue;
                }
            }
            I16(crit + CRT_ZONE_HIT) = (int16_t)i;
            return 1;
        }
    }
    I16(crit + CRT_ZONE_HIT) = -1;
    return 0;
}

/* 0x80099BB4  Next critter (from the query iterator G_CRITTER_ITER on) that
 * `pos` reaches: a hit zone (critters with zones), else the body, as
 * CritterZoneInReach / CritterBodyInReach decide; critters that `id` hit
 * recently (whole creature) are skipped.  The one found remembers `id` for
 * `seconds` and is returned; 0 when the iterator runs out.  `dir_out` may be
 * 0 (a local of the original receives the direction then). */
gaddr CritterQueryNext(gaddr pos, float reach, gaddr facing, float cos_min, gaddr dir_out, int32_t id, float seconds)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x68);
    int32_t hit = 0;

    if (dir_out == 0)
        dir_out = frame + 0x18u;
    while (I32(G_CRITTER_ITER) < I32(G_CRITTERS_ON)) {
        int32_t i = I32(G_CRITTER_ITER);
        gaddr c = critter_at(i);

        I32(G_CRITTER_ITER) = i + 1;
        if (crit_type(c) == 0)
            continue;
        if (CritterHitRecentChain(c, id) != 0)
            continue;
        if (U32(crit_type(c) + CTY_FLAGS) & 2u)
            hit = CritterZoneInReach(c, pos, reach, facing, cos_min, dir_out);
        if (hit == 0) {
            hit = CritterBodyInReach(c, pos, reach, facing, cos_min, dir_out);
            if (hit == 0)
                continue;
        }
        CritterHitRemember(c, id, seconds);
        gdl_guest_frame_release();
        return c;
    }
    gdl_guest_frame_release();
    return 0;
}

/* 0x80099D48  Does the segment a..b (MissileSegmentHit) touch the body of
 * `crit` (an upright cylinder at the hit centre, radius + type radius,
 * height radius + type height)?  A quick test first: b within that radius
 * (plus len_xz2, the squared x/z length of the segment) in the ground
 * plane, and the centre at most height + len_y2 above b. */
int32_t CritterBodySegmentHit(gaddr crit, gaddr a, gaddr b, gaddr out, float radius, float len_xz2, float len_y2)
{
    gaddr type = crit_type(crit);
    const float *pb = GPTR(const float, b);
    /* every FP instruction reports at its address (game/precise_fp.h) */
    float r = pfp_add(radius, F32(type + CTY_RADIUS), 0x80099D5Cu);
    float dz = pfp_sub(F32(crit + CRT_CENTRE + 8u), pb[2], 0x80099D68u);
    float dx = pfp_sub(F32(crit + CRT_CENTRE), pb[0], 0x80099D74u);
    float h = pfp_add(radius, F32(type + CTY_HEIGHT), 0x80099D7Cu);
    float dz2 = pfp_mul(dz, dz, 0x80099D80u);
    float lim = pfp_madd(r, r, len_xz2, 0x80099D88u);
    float d2 = pfp_madd(dx, dx, dz2, 0x80099D8Cu);
    float dy;

    if (pfp_lt(lim, d2, 0x80099D90u))
        return 0;
    dy = pfp_sub(F32(crit + CRT_CENTRE + 4u), pb[1], 0x80099DA4u);
    if (pfp_lt(pfp_add(h, len_y2, 0x80099DACu), dy, 0x80099DB0u))
        return 0;
    return MissileSegmentHit(crit + CRT_CENTRE, a, b, out, r, h, 0) != 0;
}

/* 0x80099DE0  The first live hit zone of `crit` that the segment a..b
 * touches (MissileSegmentHit with a sphere-like cylinder, radius = height =
 * radius + zone radius), after the same quick test as the body; its index
 * goes to +0x274 (-1 when none).  1 when found. */
int32_t CritterZoneSegmentHit(gaddr crit, gaddr a, gaddr b, gaddr out, float radius, float len_xz2, float len_y2)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    const float *pb = GPTR(const float, b);

    for (int32_t i = 0; i < zone_count(crit); i++) {
        gaddr z = zone_at(crit, i);
        float dx, dz, dy, r, lim, d2;

        /* every FP instruction reports at its address (game/precise_fp.h) */
        if (U32(z + CZN_ACTIVE) == 0)
            continue;
        if (pfp_le(F32(z + CZN_HEALTH), F32(z + CZN_DAMAGE), 0x80099E60u))
            continue; /* the zone is destroyed */
        dx = pfp_sub(F32(z + CZN_POS), pb[0], 0x80099E74u);
        dz = pfp_sub(F32(z + CZN_POS + 8u), pb[2], 0x80099E84u);
        r = pfp_add(radius, F32(U32(z + CZN_DEF) + CZD_RADIUS), 0x80099E8Cu);
        {
            float dz2 = pfp_mul(dz, dz, 0x80099E90u);

            lim = pfp_madd(r, r, len_xz2, 0x80099E94u);
            d2 = pfp_madd(dx, dx, dz2, 0x80099E98u);
        }
        if (pfp_lt(lim, d2, 0x80099E9Cu))
            continue;
        dy = pfp_sub(F32(z + CZN_POS + 4u), pb[1], 0x80099EB0u);
        if (pfp_lt(pfp_add(r, len_y2, 0x80099EB4u), dy, 0x80099EB8u))
            continue;
        if (MissileSegmentHit(z + CZN_POS, a, b, out, r, r, 1) != 0) {
            I16(crit + CRT_ZONE_HIT) = (int16_t)i;
            return 1;
        }
    }
    I16(crit + CRT_ZONE_HIT) = -1;
    return 0;
}

/* 0x80099F48  Next critter (from the query iterator on) that the segment
 * a..b with `radius` touches: a hit zone (critters with zones), else the
 * body.  With id >= 0, critters that `id` hit recently are skipped and the
 * one found remembers `id` for `seconds`.  Returns the critter, 0 when the
 * iterator runs out. */
gaddr CritterQuerySegment(gaddr a, gaddr b, gaddr out, float radius, int32_t id, float seconds)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    const float *pa = GPTR(const float, a);
    const float *pb = GPTR(const float, b);
    /* every FP instruction reports at its address (game/precise_fp.h) */
    float dz = pfp_sub(pb[2], pa[2], 0x80099FA8u);
    float dx = pfp_sub(pb[0], pa[0], 0x80099FB8u);
    float dy = pfp_sub(pb[1], pa[1], 0x80099FC8u);
    float dz2 = pfp_mul(dz, dz, 0x80099FCCu);
    float len_y2 = pfp_mul(dy, dy, 0x80099FDCu);
    float len_xz2 = pfp_madd(dx, dx, dz2, 0x80099FE4u);
    int32_t hit = 0;

    while (I32(G_CRITTER_ITER) < I32(G_CRITTERS_ON)) {
        int32_t i = I32(G_CRITTER_ITER);
        gaddr c = critter_at(i);

        I32(G_CRITTER_ITER) = i + 1;
        if (crit_type(c) == 0)
            continue;
        if (id >= 0 && CritterHitRecentChain(c, id) != 0)
            continue;
        if (U32(crit_type(c) + CTY_FLAGS) & 2u)
            hit = CritterZoneSegmentHit(c, a, b, out, radius, len_xz2, len_y2);
        if (hit == 0) {
            hit = CritterBodySegmentHit(c, a, b, out, radius, len_xz2, len_y2);
            if (hit == 0)
                continue;
        }
        CritterHitRemember(c, id, seconds);
        return c;
    }
    return 0;
}

/* 0x8009A114  Count the players in play (state 1) into G_CRITTER_PLAYERS. */
void CritterCountPlayers(void)
{
    int32_t n = 0;

    for (int32_t k = 0; k < 4; k++) {
        if (I32(G_PLAYERS_CRT + (uint32_t)k * PLAYER_SIZE_CRT + 0xC8u) == 1)
            n++;
    }
    I32(G_CRITTER_PLAYERS) = n;
}

/* 0x80098E1C  Per-frame update of all critters (called from the creature
 * update): advance the critter frame count, count the players in play,
 * then update every record in use (critter_800989b8, which also updates
 * its parts); the result is the sum of the update results. */
int32_t CritterUpdateAll(void)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    int32_t sum = 0;

    gdl_guest_frame(0x28);
    GVAR(uint16_t, G_CRITTER_FRAME) = (uint16_t)(GVAR(uint16_t, G_CRITTER_FRAME) + 1u);
    CritterCountPlayers();
    for (int32_t i = 0; i < I32(G_CRITTERS_ON); i++) {
        gaddr c = critter_at(i);

        if (crit_type(c) != 0)
            sum += CritterUpdateOne(c);
    }
    gdl_guest_frame_release();
    return sum;
}

/* 0x800988B8  Forget the last hit record of `crit` 3 s after the hit. */
void CritterHitRecordExpire(gaddr crit)
{
    float t = F32(crit + CRT_HITREC_T);

    if (0.0f < t && F_3 < F32(G_GAME_TIME_CRT) - t) {
        F32(crit + CRT_HITREC) = 0.0f;
        U32(crit + CRT_HITREC + 4u) = 0;
        F32(crit + CRT_HITREC_T) = 0.0f;
        F32(crit + CRT_HITREC + 8u) = 0.0f;
        F32(crit + CRT_HITREC + 12u) = 0.0f;
        F32(crit + CRT_HITREC + 16u) = 0.0f;
    }
}

/* 0x80098908  A part follows its main record: matrix and the base / centre
 * points copied; the part's own matrix (+0x1B4) is its node's world matrix
 * (and the part position becomes that matrix's position) or, without a
 * node, the main record's matrix. */
void CritterPartFollow(gaddr main, gaddr part)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr node;

    MatCopy3x4(GPTR(const float, main + CRT_MATRIX), GPTR(float, part + CRT_MATRIX));
    node = U32(part + 0xB4u);
    for (uint32_t k = 0; k < 0x18u; k += 4u)
        U32(part + CRT_BASE + k) = U32(main + CRT_BASE + k);
    if (node != 0) {
        MBNodeWorldMatrix(node, GPTR(float, part + 0x1B4u), 0);
        U32(part + CRT_POS) = U32(part + 0x1D8u);
        U32(part + CRT_POS + 4u) = U32(part + 0x1DCu);
        U32(part + CRT_POS + 8u) = U32(part + 0x1E0u);
    } else {
        MatCopy3x4(GPTR(const float, main + CRT_MATRIX), GPTR(float, part + 0x1B4u));
    }
}
