/* Module "critter" (0x80092FA4 .. 0x8009C044), part 4: targets and attack
 * choice of the bosses.  A record keeps up to four targets (+0x112 int16
 * count, entries of 0x20 bytes from +0x114, sorted by +0x0C):
 *   +0x00 int32 player index, +0x08 float distance, +0x0C float sort key,
 *   +0x10 float weight, +0x14 float[3] direction (y 0).
 * An attack definition (a move +0x38, a move group +0x28) holds
 *   +0x00 minimum distance, +0x04 maximum distance (<= 0: none),
 *   +0x08 angle offset from the facing, +0x0C minimum cosine,
 *   +0x10 / +0x14 window of the record's +0xF4 (health fraction) in which the
 *   attack is allowed, +0x18 range the boss must be beyond (+0x238).
 * See critter.h. */
#include "gdl_fp.h"
#include "game/critter.h"
#include "game/precise_fp.h" /* FP instructions that can trap report at their original address */
#include "math/gdl_math.h"

static inline float fbits(uint32_t u) { return gdl_bits_float(u); }
#define F_FAR      fbits(0x62D8D727u) /* 2e21 */
#define F_HUGE     fbits(0x6258D727u) /* 1e21: "too far" bound of CritterTargetFind */
#define F_NOT_NOW  fbits(0x62821AB1u) /* 1.2e21: outside the health window */
#define F_TOO_NEAR fbits(0x625B0243u) /* 1.01e21 */
#define F_TOO_FAR  fbits(0x625D2D60u) /* 1.02e21 */
#define F_OFF_ANGLE fbits(0x626E8645u) /* 1.1e21 */
#define F_0_1      fbits(0x3DCCCCCDu) /* 0.1 */
#define F_0_25     fbits(0x3E800000u)
#define F_5        fbits(0x40A00000u)

#define I16(a) GVAR(int16_t, a)
#define U16(a) GVAR(uint16_t, a)
#define I32(a) GVAR(int32_t, a)
#define U32(a) GVAR(uint32_t, a)
#define F32(a) GVAR(float, a)

static inline gaddr crit_type(gaddr c) { return U32(c + CRT_TYPE); }
static inline gaddr target_at(gaddr c, int32_t i) { return c + CRT_TARGETS + (uint32_t)i * 0x20u; }

/* a target entry copied as the original does: four words read, four written, twice */
static void copy_entry(gaddr dst, gaddr src)
{
    for (uint32_t h = 0; h < 0x20u; h += 0x10u) {
        uint32_t w0 = U32(src + h), w1 = U32(src + h + 4u), w2 = U32(src + h + 8u), w3 = U32(src + h + 12u);

        U32(dst + h) = w0;
        U32(dst + h + 4u) = w1;
        U32(dst + h + 8u) = w2;
        U32(dst + h + 12u) = w3;
    }
}

/* the record's facing (+0x24) turned by -angle, flattened and normalised */
static void facing_turned(gaddr crit, float angle, float *out)
{
    VecRotateY(GPTR(const float, crit + 0x24u), out, -angle);
    out[1] = 0.0f;
    VecNormalize(out);
}

/* 0x800964DC  Which of two moves is preferred, by the comparison mode of the
 * first (+0x66) on the moves' int16 +0x06: 0 none (0); 20 the higher high
 * byte; 60 the lower value; 80 by the second alone (positive: 2); 90 always
 * the second; any other the higher value.  2: the second, 1: the first. */
int32_t CritterMovePrefer(gaddr a, gaddr b)
{
    int16_t va = I16(a + 6u), mode = I16(a + 0x66u), vb = I16(b + 6u);

    switch (mode) {
    case 0:
        return 0;
    case 20:
        return ((int32_t)va & -0x100) < ((int32_t)vb & -0x100) ? 2 : 1;
    case 60:
        return vb < va ? 1 : 2;
    case 80:
        return vb < 1 ? 1 : 2;
    case 90:
        return 2;
    default:
        return va < vb ? 2 : 1;
    }
}

/* 0x8009AA6C  Score of target `i` for `attack` (0: any): outside the health
 * window, nearer than the minimum, beyond the maximum or outside the angle
 * the result is one of the 1e21 markers; else the distance divided by the
 * cosine to the turned facing (x 10 when the cosine is at most 0.1), times
 * the target weight squared. */
float CritterTargetScore(gaddr crit, gaddr attack, int32_t i)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr t = target_at(crit, i);
    const float *atk = GPTR(const float, attack);
    float d;

    /* every FP instruction reports at its address (game/precise_fp.h); abs.s and neg.s raise no event */
    if (attack != 0) {
        float h = F32(crit + 0xF4u);

        if (pfp_lt(h, atk[4], 0x8009AA9Cu))
            return F_NOT_NOW;
        if (pfp_lt(atk[4], atk[5], 0x8009AAB8u) && pfp_le(atk[5], h, 0x8009AAC4u))
            return F_NOT_NOW;
    }
    d = F32(t + 8u);
    if (attack != 0) {
        float v[3], cosv;

        if (pfp_lt(d, atk[0], 0x8009AAF0u))
            return F_TOO_NEAR;
        if (pfp_lt(0.0f, atk[1], 0x8009AB14u) && pfp_lt(atk[1], d, 0x8009AB20u))
            return F_TOO_FAR;
        facing_turned(crit, atk[2], v);
        cosv = pfp_mul(F32(t + 0x1Cu), v[2], 0x8009AB64u);
        cosv = pfp_madd(F32(t + 0x14u), v[0], cosv, 0x8009AB74u);
        if (pfp_lt(cosv, atk[3], 0x8009AB78u))
            return F_OFF_ANGLE;
        if (pfp_lt(F_0_1, cosv, 0x8009AB98u))
            d = pfp_div(d, __builtin_fabsf(cosv), 0x8009ABACu);
        else
            d = pfp_mul(d, 10.0f, 0x8009ABB8u);
    }
    d = pfp_mul(d, F32(t + 0x10u), 0x8009ABC0u);
    return pfp_mul(d, F32(t + 0x10u), 0x8009ABC4u);
}

/* 0x8009ABE0  The player the record attacks with `attack`: the target with
 * the best CritterTargetScore (with any == 0 only when below 1e21).  An
 * attack whose range (+0x18) is positive and below the record's +0x238 is
 * not possible (-1).  With any != 0 and no target, a part asks its main
 * record.  Returns the player index, -1 for none. */
int32_t CritterTargetFind(gaddr crit, gaddr attack, int32_t any)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    float best_s = F_FAR;
    int32_t best = -1;

    if (attack != 0 && 0.0f < F32(attack + 0x18u) && F32(attack + 0x18u) < F32(crit + 0x238u))
        return -1;
    for (int32_t k = 0; k < I16(crit + CRT_TARGET_COUNT); k++) {
        float s = CritterTargetScore(crit, attack, k);

        if (best < 0 || s < best_s) {
            best = k;
            best_s = s;
        }
    }
    if (any == 0 && !(best_s < F_HUGE))
        best = -1;
    if (best >= 0)
        return I32(target_at(crit, best));
    if (any != 0 && U32(crit + CRT_PARENT) != 0)
        return CritterTargetFind(U32(crit + CRT_PARENT), attack, any);
    return best;
}

/* 0x8009AD0C  Position of the first target's player into `out` (1), or 0
 * and a zero vector without targets.  (The original continues after the
 * zero vector with a loop that would average the targets and divide by
 * their number; it reads the count again, which is still not positive, so
 * the loop and the division never run.) */
int32_t CritterTargetPos(gaddr crit, gaddr out)
{
    float *o = GPTR(float, out);

    if (I16(crit + CRT_TARGET_COUNT) > 0) {
        gaddr p = G_PLAYERS_CRT + (uint32_t)I32(crit + CRT_TARGETS) * PLAYER_SIZE_CRT;

        o[0] = F32(p + 0x50u);
        o[1] = F32(p + 0x54u);
        o[2] = F32(p + 0x58u);
        return 1;
    }
    o[0] = 0.0f;
    o[1] = 0.0f;
    o[2] = 0.0f;
    return 0;
}

/* 0x8009A174  Damage factor of player `player` against the critter: 1
 * without a type +0xD8; else ((+0xD8 - the player's boss damage) / +0xD8)
 * times +0xCC / (+0xCC - the player's 0x802375A0 entry) (+0xCC + 1 when
 * that is not positive), clamped to 0.25 .. 5. */
float CritterDamageFactor(gaddr crit, int32_t player)
{
    gaddr type = crit_type(crit);
    float total = F32(type + CTY_DAMAGE_TOTAL);
    float base, d, dealt, r;

    if (total <= 0.0f)
        return 1.0f;
    base = F32(type + CTY_DAMAGE_BASE);
    d = base - F32(G_CRT_PLAYER_SCALE + (uint32_t)player * 4u);
    dealt = F32(G_BOSS_DAMAGE_CRT + (uint32_t)player * 4u);
    if (d <= 0.0f)
        base = base + 1.0f;
    else
        base = base / d;
    r = (total - dealt) / total * base;
    if (r < F_0_25)
        return F_0_25;
    return r <= F_5 ? r : F_5;
}

/* 0x8009A214  Score of the point `pos` for `attack` (0: no limits) as
 * CritterTargetScore does for a target, from the hit centre in the ground
 * plane; with `out` (a target entry) its cosine (+4), distance (+8), score
 * (+0x0C) and direction (+0x14) are filled in. */
float CritterAttackScorePoint(gaddr crit, gaddr attack, gaddr pos, gaddr out)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    const float *atk = GPTR(const float, attack);
    const float *p = GPTR(const float, pos);
    float dir[3], v[3], len, cosv, s;

    /* every FP instruction reports at its address (game/precise_fp.h); abs.s and neg.s raise no event */
    if (attack != 0) {
        float h = F32(crit + 0xF4u);

        if (pfp_lt(h, atk[4], 0x8009A244u) || (pfp_lt(0.0f, atk[5], 0x8009A258u) && pfp_le(atk[5], h, 0x8009A264u)))
            return F_NOT_NOW;
    }
    dir[0] = pfp_sub(p[0], F32(crit + CRT_CENTRE), 0x8009A288u);
    dir[1] = pfp_sub(p[1], F32(crit + CRT_CENTRE + 4u), 0x8009A298u);
    dir[1] = 0.0f;
    dir[2] = pfp_sub(p[2], F32(crit + CRT_CENTRE + 8u), 0x8009A2A8u);
    len = VecNormalize(dir);
    if (attack != 0) {
        if (pfp_lt(len, atk[0], 0x8009A2C8u))
            return F_TOO_NEAR;
        if (pfp_lt(0.0f, atk[1], 0x8009A2ECu) && pfp_lt(atk[1], len, 0x8009A2F8u))
            return F_TOO_FAR;
        facing_turned(crit, atk[2], v);
        cosv = pfp_mul(dir[2], v[2], 0x8009A338u);
        cosv = pfp_madd(dir[0], v[0], cosv, 0x8009A348u);
        if (pfp_lt(cosv, atk[3], 0x8009A34Cu))
            return F_OFF_ANGLE;
        if (pfp_lt(F_0_1, cosv, 0x8009A36Cu))
            s = pfp_div(len, __builtin_fabsf(cosv), 0x8009A3D4u);
        else
            s = pfp_mul(len, 10.0f, 0x8009A3E0u);
    } else {
        v[0] = F32(crit + 0x24u);
        v[1] = 0.0f;
        v[2] = F32(crit + 0x2Cu);
        VecNormalize(v);
        cosv = pfp_mul(dir[2], v[2], 0x8009A3A4u);
        cosv = pfp_madd(dir[0], v[0], cosv, 0x8009A3BCu);
        if (pfp_lt(F_0_1, cosv, 0x8009A3C0u))
            s = pfp_div(len, __builtin_fabsf(cosv), 0x8009A3D4u);
        else
            s = pfp_mul(len, 10.0f, 0x8009A3E0u);
    }
    if (out != 0) {
        F32(out + 4u) = cosv;
        F32(out + 8u) = len;
        F32(out + 0x0Cu) = s;
        F32(out + 0x14u) = dir[0];
        U32(out + 0x18u) = 0;
        F32(out + 0x1Cu) = dir[2];
    }
    return s;
}

/* 0x8009A430  Insert the target entry `entry` (0x20 bytes) into the record's
 * list sorted by +0x0C: before the first entry with a larger key, moving the
 * later ones down (an entry pushed past the fourth is lost); the count grows
 * up to 4, and an entry that would be fifth is dropped. */
void CritterTargetInsert(gaddr crit, gaddr entry)
{
    float key = F32(entry + 0x0Cu);
    int32_t i = 0;

    for (; i < I16(crit + CRT_TARGET_COUNT); i++) {
        if (key < F32(target_at(crit, i) + 0x0Cu)) {
            for (int32_t n = I16(crit + CRT_TARGET_COUNT); i < n; n--) {
                if (n < 4)
                    copy_entry(target_at(crit, n), target_at(crit, n - 1));
            }
            break;
        }
    }
    if (I16(crit + CRT_TARGET_COUNT) < 4)
        U16(crit + CRT_TARGET_COUNT) = (uint16_t)(U16(crit + CRT_TARGET_COUNT) + 1u);
    if (i < 4)
        copy_entry(target_at(crit, i), entry);
}
