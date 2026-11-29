/* Module "critter" (0x80092FA4 .. 0x8009C044), part 8: the head look of the
 * bosses.  A record may have two look nodes (+0xAC, +0xB0) that turn towards
 * the target player within limits of the type (+0x54..+0x68); the current
 * look angles are kept in +0xE4 / +0xEC (first node) and +0xE8 / +0xF0
 * (second node).  See critter.h. */
#include "gdl_fp.h"
#include "game/critter.h"
#include "game/precise_fp.h" /* FP instructions that can trap report at their original address */
#include "engine/mb_assets.h"
#include "math/gdl_math.h"

static inline float fbits(uint32_t u) { return gdl_bits_float(u); }
#define F_PI      fbits(0x40490FDBu)
#define F_MINUS_PI fbits(0xC0490FDBu)
#define F_2PI     fbits(0x40C90FDBu)
#define F_HALF_PI fbits(0x3FC90FDBu)

#define I16(a) GVAR(int16_t, a)
#define U16(a) GVAR(uint16_t, a)
#define I32(a) GVAR(int32_t, a)
#define U32(a) GVAR(uint32_t, a)
#define F32(a) GVAR(float, a)

/* The original inlines the angle step four times; each copy has its own instruction addresses:
 * sub.s, c.lt.s pi, sub.s 2pi, c.le.s -pi, add.s 2pi (the wrap into (-pi, pi]), c.le.s / c.le.s (the clamp to
 * [-lim, lim], selected with movt.s / movf.s; neg.s raises no event) and the final add.s. */
typedef struct {
    uint32_t sub, lt, wsub, le, wadd, c1, c2, add;
} LookStepPcs;

/* base + (target - base wrapped, clamped to [-lim, lim]) */
static float look_step(float target, float base, float lim, const LookStepPcs *pc)
{
    float d = pfp_sub(target, base, pc->sub), w, s;

    if (pfp_lt(F_PI, d, pc->lt))
        w = pfp_sub(d, F_2PI, pc->wsub);
    else if (pfp_le(d, F_MINUS_PI, pc->le))
        w = pfp_add(d, F_2PI, pc->wadd);
    else
        w = d;
    s = lim;
    if (pfp_le(w, lim, pc->c1))
        s = w;
    if (!pfp_le(-lim, s, pc->c2))
        s = -lim;
    return pfp_add(base, s, pc->add);
}

static const LookStepPcs LOOK_YAW = { 0x8009B9C4u, 0x8009B9D4u, 0x8009B9F0u, 0x8009BA00u, 0x8009BA18u, 0x8009BA3Cu, 0x8009BA48u, 0x8009BA50u };
static const LookStepPcs LOOK_PITCH = { 0x8009BA64u, 0x8009BA74u, 0x8009BA90u, 0x8009BAA0u, 0x8009BAB8u, 0x8009BADCu, 0x8009BAE8u, 0x8009BAF0u };
static const LookStepPcs LOOK_NODE_YAW = { 0x8009BB10u, 0x8009BB20u, 0x8009BB3Cu, 0x8009BB4Cu, 0x8009BB64u, 0x8009BB6Cu, 0x8009BB7Cu, 0x8009BB84u };
static const LookStepPcs LOOK_NODE_PITCH = { 0x8009BB90u, 0x8009BBA0u, 0x8009BBBCu, 0x8009BBCCu, 0x8009BBE4u, 0x8009BBECu, 0x8009BBF8u, 0x8009BC04u };

/* 0x8009B8E8  Turn look node `node` towards `target` (0: back to rest): the
 * wanted yaw and pitch are the target's direction from the node's world
 * position relative to the node's own forward axis, plus the offsets.  The
 * kept angles (*yaw, *pitch) follow by at most a quarter turn per second,
 * and the node's local rotation (+0x3C, angles 1 and 0) follows them by at
 * most yaw_limit / pitch_limit per frame.  Every FP instruction reports at
 * its address (game/precise_fp.h). */
void CritterLookNode(gaddr node, gaddr target, gaddr yaw, float yaw_limit, float yaw_offset, gaddr pitch,
                     float pitch_limit, float pitch_offset)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    float y, p, lim, ang[3];

    if (target != 0) {
        float m[12], y0, p0, d[3];
        const float *t = GPTR(const float, target);

        MBNodeWorldMatrix(node, m, 0);
        VecToYawPitch(m + 6, &y0, &p0);
        d[0] = pfp_sub(t[0], m[9], 0x8009B948u);
        d[1] = pfp_sub(t[1], m[10], 0x8009B958u);
        d[2] = pfp_sub(t[2], m[11], 0x8009B968u);
        VecToYawPitch(d, &y, &p);
        y = pfp_sub(y, y0, 0x8009B988u);
        p = pfp_sub(p, p0, 0x8009B994u);
        y = pfp_add(y, yaw_offset, 0x8009B99Cu);
        p = pfp_add(p, pitch_offset, 0x8009B9A4u);
    } else {
        y = 0.0f;
        p = 0.0f;
    }
    {
        /* the wrap runs before the limit is computed (mul.s at 0x8009BA30) */
        float d = pfp_sub(y, F32(yaw), LOOK_YAW.sub), w, s;

        if (pfp_lt(F_PI, d, LOOK_YAW.lt))
            w = pfp_sub(d, F_2PI, LOOK_YAW.wsub);
        else if (pfp_le(d, F_MINUS_PI, LOOK_YAW.le))
            w = pfp_add(d, F_2PI, LOOK_YAW.wadd);
        else
            w = d;
        lim = pfp_mul(F32(G_DT_CRT), F_HALF_PI, 0x8009BA30u);
        s = lim;
        if (pfp_le(w, lim, LOOK_YAW.c1))
            s = w;
        if (!pfp_le(-lim, s, LOOK_YAW.c2))
            s = -lim;
        y = pfp_add(F32(yaw), s, LOOK_YAW.add);
        F32(yaw) = y;
    }
    {
        float d = pfp_sub(p, F32(pitch), LOOK_PITCH.sub), w, s;

        if (pfp_lt(F_PI, d, LOOK_PITCH.lt))
            w = pfp_sub(d, F_2PI, LOOK_PITCH.wsub);
        else if (pfp_le(d, F_MINUS_PI, LOOK_PITCH.le))
            w = pfp_add(d, F_2PI, LOOK_PITCH.wadd);
        else
            w = d;
        lim = pfp_mul(F32(G_DT_CRT), F_HALF_PI, 0x8009BAD0u);
        s = lim;
        if (pfp_le(w, lim, LOOK_PITCH.c1))
            s = w;
        if (!pfp_le(-lim, s, LOOK_PITCH.c2))
            s = -lim;
        p = pfp_add(F32(pitch), s, LOOK_PITCH.add);
        F32(pitch) = p;
    }
    MatToAngles3(GPTR(const float, node + 0x3Cu), ang);
    ang[1] = look_step(y, ang[1], yaw_limit, &LOOK_NODE_YAW);
    ang[0] = look_step(p, ang[0], pitch_limit, &LOOK_NODE_PITCH);
    MatFromAngles2(GPTR(float, node + 0x3Cu), ang);
}

/* 0x8009BC3C  Head look of the record for move `move` (0: none): moves of
 * kind 0 and 0x10 leave the look nodes alone; a death move (0x11), a move
 * flagged 1, a frozen record (+0x280 > 0) or a running turn hold (+0x282,
 * counted down by the video fields) turn the nodes back to rest; otherwise
 * they look at the target player's head (+0x44) if there is one (+0x10C). */
void CritterLookUpdate(gaddr crit, gaddr move)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr type = U32(crit + CRT_TYPE), target = 0;
    int32_t rest = 0;

    if (move != 0) {
        int32_t k = I32(move);

        if (k == 0x10 || k == 0)
            return;
        if (k == 0x11)
            rest = 1;
        else if ((U16(move + 4u) & 1u) != 0)
            rest = 1;
    }
    if (!(I16(crit + CRT_TINT) < 1))
        rest = 1;
    if (I16(crit + 0x282u) > 0) {
        rest = 1;
        U16(crit + 0x282u) = (uint16_t)(U16(crit + 0x282u) - U16(G_FIELDS_CRT));
    }
    if (!rest && I16(crit + 0x10Cu) >= 0) {
        gaddr p = G_PLAYERS_CRT + (uint32_t)I16(crit + 0x10Cu) * PLAYER_SIZE_CRT;

        target = gdl_guest_alloca(16);
        F32(target) = F32(p + 0x44u);
        F32(target + 4u) = F32(p + 0x48u);
        F32(target + 8u) = F32(p + 0x4Cu);
    }
    if (U32(crit + 0xACu) != 0)
        CritterLookNode(U32(crit + 0xACu), target, crit + 0xE4u, F32(type + 0x54u), 0.0f, crit + 0xECu,
                        F32(type + 0x5Cu), F32(type + 0x64u));
    if (U32(crit + 0xB0u) != 0)
        CritterLookNode(U32(crit + 0xB0u), target, crit + 0xE8u, F32(type + 0x58u), 0.0f, crit + 0xF0u,
                        F32(type + 0x60u), F32(type + 0x68u));
}
