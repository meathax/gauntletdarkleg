/* Module "enemy" (0x800255D8 .. 0x80033D14): small creature helpers (leader,
 * cooldown, chains, headings, turning and walking) and a few player helpers
 * that the linker placed in this range.  See enemy.h. */
#include "gdl_fp.h"
#include "gdl_guest_fp_ops.h" /* precise FP: every FP instruction that can trap reports at its original address */
#include "game/enemy.h"
#include "game/camera.h"    /* HeadingTo */
#include "game/saved_width.h" /* registers saved by a child on some paths only (save width) */
#include "game/items.h"     /* MilestoneGetPos */
#include "game/texmod.h"    /* EnemyActionRequest */
#include "game/collision.h" /* CollProbeVertical */
#include "math/gdl_math.h"  /* RandInt */
#include "libm/gdl_libm.h"  /* gdl_sinf, gdl_cosf, gdl_sqrtf */
#include "engine/mb_tree.h" /* MBRemoveNode, MBNodeSetFlags */
#include "game/world.h"     /* WorldAttachPointA */
#include "game/effects.h"   /* EffectsKillAttached */
#include "game/item_effects.h" /* ItemTraceNearest, CreatureTouchItem */
/* level_logic.h is not included (macro clashes): the two creature-type routines are declared here */
float EnemyTypeValue(int32_t type, float range); /* 0x80025488 (level_logic.c) */
int32_t EnemyTypeBand(int32_t type, float range); /* 0x8002550C (level_logic.c) */
/* missiles.h is not included with these headers */
int32_t MissileSegmentHit(gaddr centre, gaddr a, gaddr b, gaddr out, float radius, float height, int32_t side); /* 0x8008CD94 */

#define I32(a) GVAR(int32_t, a)
#define U32(a) GVAR(uint32_t, a)
#define I16(a) GVAR(int16_t, a)
#define U16(a) GVAR(uint16_t, a)
#define I8(a) GVAR(int8_t, a)
#define F32(a) GVAR(float, a)

static inline float en_bits(uint32_t u) { float f; __builtin_memcpy(&f, &u, 4); return f; }
#define EN_PI_F en_bits(0x40490FDBu)        /* pi */
#define EN_NEG_PI_F en_bits(0xC0490FDBu)    /* -pi */
#define EN_TWO_PI_F en_bits(0x40C90FDBu)    /* 2 pi */
#define EN_HALF_PI_F en_bits(0x3FC90FDBu)   /* pi / 2 */
#define EN_NEG_HALF_PI_F en_bits(0xBFC90FDBu)
#define EN_QUARTER_PI_F en_bits(0x3F490FDBu) /* pi / 4 */
#define EN_NEG_QUARTER_PI_F en_bits(0xBF490FDBu)
#define EN_3Q_PI_F en_bits(0x4016CBE5u)     /* 3 pi / 4 */
#define EN_NEG_3Q_PI_F en_bits(0xC016CBE5u)
#define EN_DIAG_F en_bits(0x3F34FDF4u)      /* 0.707: cos 45 degrees as the game stores it */

/* (-pi, pi] by one step of 2 pi */
static float en_wrap(float a)
{
    if (EN_PI_F < a)
        return a - EN_TWO_PI_F;
    if (a <= EN_NEG_PI_F)
        return a + EN_TWO_PI_F;
    return a;
}

/* 0x80025C88 enemy_80025c88: mean level (Player.level) of the players in play
 * (state 1), 1 when none is. */
int32_t PlayersAverageLevel(void)
{
    int32_t count = 0, sum = 0;
    for (int32_t i = 0; i < 4; i++) {
        gaddr p = EN_PLAYER(i);
        if (I32(p + EN_PL_STATE) == 1) {
            count++;
            sum += I32(p + EN_PL_LEVEL);
        }
    }
    if (count == 0)
        return 1;
    return sum / count;
}

/* 0x800264A0 enemy_800264a0: turns the horizontal part of a vector to one of
 * eight compass directions (dir 0 or >= 8: unchanged, 1 half turn, 2 / 3 a
 * quarter turn, 4..7 the diagonals) and returns the yaw of that turn.  The
 * cases lie at 0x800264D4..0x80026618 (unanalysed code_800264ec). */
float VecTurnDir8(const float *src, float *dst, uint32_t dir)
{
    float y = src[1], x = src[0], z = src[2];
    float c = EN_DIAG_F, t, yaw;
    dst[1] = y;
    switch (dir) {
    case 1:
        yaw = EN_PI_F;
        dst[0] = -x;
        dst[2] = -z;
        break;
    case 2:
        yaw = EN_NEG_HALF_PI_F;
        dst[0] = -z;
        dst[2] = x;
        break;
    case 3:
        yaw = EN_HALF_PI_F;
        dst[0] = z;
        dst[2] = -x;
        break;
    case 4:
        t = z * c;
        yaw = EN_QUARTER_PI_F;
        dst[0] = x * c + t;
        dst[2] = -x * c + t;
        break;
    case 5:
        t = x * c;
        yaw = EN_NEG_QUARTER_PI_F;
        dst[0] = -z * c + t;
        dst[2] = z * c + t;
        break;
    case 6:
        t = -x * c;
        yaw = EN_3Q_PI_F;
        dst[0] = z * c + t;
        dst[2] = -z * c + t;
        break;
    case 7:
        t = -z * c;
        yaw = EN_NEG_3Q_PI_F;
        dst[0] = -x * c + t;
        dst[2] = x * c + t;
        break;
    default: /* 0 and >= 8 */
        yaw = 0.0f;
        dst[0] = x;
        dst[2] = z;
        break;
    }
    return yaw;
}

/* 0x8002681C enemy_8002681c: AI word of a creature being spawned.  A non-zero
 * `ai` is kept for most kinds; kinds 0, 3, 6, .. 21, 22 keep only 2 or 4 and
 * otherwise draw one of them; the other kinds below 24 choose by `mode`
 * (4: 0x17, 5: 0x11, 6: 0x12, else 7) when `ai` is 0; kinds 24, 26, 27, 28
 * always get a fixed word.  The tail at 0x80026860 (RandInt) is the
 * unanalysed fragment code_80026860. */
int32_t EnemyAiForKind(uint32_t kind, int32_t mode, int32_t ai)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    if (kind >= 29)
        return ai;
    switch (kind) {
    case 0: case 3: case 6: case 9: case 12: case 15: case 18: case 21: case 22:
        if (ai == 2 || ai == 4)
            return ai;
        return RandInt(1) != 0 ? 4 : 2;
    case 24:
        return 0x1F;
    case 25:
        return ai;
    case 26:
        return 0x13;
    case 27:
        return 3;
    case 28:
        return 0x1B;
    default:
        if (ai != 0)
            return ai;
        if (mode == 5)
            return 0x11;
        if (mode < 6)
            return mode == 4 ? 0x17 : 7;
        return mode == 6 ? 0x12 : 7;
    }
}

/* 0x80026DA8 EnemyDebugDraw_helper_6da8: makes the first active creature with
 * AI word 0x12, flag +0x2B8 and action (or requested action) 4 the leader. */
void EnemyLeaderFind(void)
{
    int32_t count = I32(EN_CREATURE_COUNT);
    for (int32_t i = 0; i < count; i++) {
        gaddr cr = EN_CREATURE(i);
        if (I32(cr + EN_CR_STATE) != 1)
            continue;
        if (I16(cr + EN_CR_AI) != 0x12)
            continue;
        if (I16(cr + EN_CR_H2B8) == 0)
            continue;
        if (I32(cr + EN_CR_ACTION) == 4 || I32(cr + EN_CR_ACTION_NEXT) == 4) {
            I32(G_ENEMY_LEADER) = i;
            return;
        }
    }
}

/* 0x80027A84 enemy_80027a84: looks for the creature's id among the five
 * attacker slots of its player; found: the slot is noted (and the highest slot
 * seen raised); lost: the id is dropped. */
void EnemyAttackSlotCheck(gaddr cr)
{
    int32_t k = 0;
    gaddr slots = EN_PLAYERS + (uint32_t)(int32_t)I16(cr + EN_CR_PLAYER) * EN_PLAYER_SIZE + EN_PL_ATTACKERS;
    int32_t id = I32(cr + EN_CR_SLOT_ID);
    for (k = 0; k < 5; k++)
        if (id == I32(slots + 4u * (uint32_t)k))
            break;
    if (k < 5) {
        I32(cr + EN_CR_SLOT) = k;
        if (I32(cr + EN_CR_SLOT_MAX) < k)
            I32(cr + EN_CR_SLOT_MAX) = k;
    } else {
        I32(cr + EN_CR_SLOT_MAX) = 4;
        I32(cr + EN_CR_SLOT) = 0;
        I32(cr + EN_CR_SLOT_ID) = -1;
    }
}

/* 0x800284F8 enemy_800284f8: -1 when creature `index` is within 10 units of
 * the active leader (another creature, F258 at most 50) and is neither
 * appearing nor cooling down; 0 otherwise. */
int32_t EnemyNearLeader(int32_t index)
{
    gaddr cr = EN_CREATURE(index);
    int32_t leader = I32(G_ENEMY_LEADER);
    if (leader < 0)
        return 0;
    gaddr ld = EN_CREATURE(leader);
    if (I32(ld + EN_CR_STATE) != 1)
        return 0;
    if (50.0f < F32(ld + EN_CR_F258))
        return 0;
    if (index == leader)
        return 0;
    if (I16(cr + EN_CR_EMERGE) != 0)
        return 0;
    if (I32(cr + EN_CR_COOLDOWN) > 0)
        return 0;
    float dx = F32(ld + EN_CR_POS) - F32(cr + EN_CR_POS);
    float dy = F32(ld + EN_CR_POS + 4) - F32(cr + EN_CR_POS + 4);
    float dz = F32(ld + EN_CR_POS + 8) - F32(cr + EN_CR_POS + 8);
    float d2 = dy * dy + dx * dx;
    d2 = d2 + dz * dz;
    return d2 < 100.0f ? -1 : 0;
}

/* 0x800291E0 enemy_800291e0: starts a cooldown of `fields` unless one runs;
 * a long one (60 and more) also cancels a requested action 3 or 4. */
void EnemySetCooldown(int32_t index, int32_t fields)
{
    gaddr cr = EN_CREATURE(index);
    if (I32(cr + EN_CR_COOLDOWN) > 0)
        return;
    I32(cr + EN_CR_COOLDOWN) = fields;
    if (fields < 60)
        return;
    if ((uint32_t)(I32(cr + EN_CR_ACTION_NEXT) - 3) < 2u)
        I32(cr + EN_CR_ACTION_NEXT) = 0;
}

/* 0x80029238 enemy_80029238: +1 / -1 by the sign of the smaller horizontal
 * offset of a from b: when |dz| <= |dx| it is the z side (+1 when a is below b
 * in z), otherwise the x side (-1 when a is below b in x). */
int32_t EnemySideOf(const float *a, const float *b)
{
    float dx = a[0] - b[0];
    float dz = a[2] - b[2];
    if (__builtin_fabsf(dz) <= __builtin_fabsf(dx))
        return a[2] < b[2] ? 1 : -1;
    return a[0] < b[0] ? -1 : 1;
}

/* 0x80029618 enemy_80029618: faces the creature's player: the wanted yaw is
 * set to the heading to the player unless timer +0x350 is below +0x34C or the
 * creature has no player; returns the wanted yaw. */
float EnemyFacePlayer(gaddr cr)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    int32_t p = I16(cr + EN_CR_PLAYER);
    if (p < 0 || I32(cr + EN_CR_TIMER_350) < I32(cr + EN_CR_TIMER_34C))
        return F32(cr + EN_CR_YAW_WANT);
    float h = HeadingTo(GPTR(float, EN_PLAYER(p) + EN_PL_POS), GPTR(float, cr + EN_CR_POS));
    F32(cr + EN_CR_YAW_WANT) = h;
    return h;
}

/* 0x80029698 enemy_80029698: heading to the creature's player when `use` is
 * set and it has one, else the wanted yaw. */
float EnemyHeadingToPlayer(gaddr cr, int32_t use)
{
    int32_t p = I16(cr + EN_CR_PLAYER);
    if (p < 0 || use == 0)
        return F32(cr + EN_CR_YAW_WANT);
    return HeadingTo(GPTR(float, EN_PLAYER(p) + EN_PL_POS), GPTR(float, cr + EN_CR_POS));
}

/* 0x80029700 enemy_80029700: the same for the player index at +0x304. */
float EnemyHeadingToPlayer2(gaddr cr, int32_t use)
{
    int32_t p = I32(cr + EN_CR_TARGET_PLAYER);
    if (p < 0 || use == 0)
        return F32(cr + EN_CR_YAW_WANT);
    return HeadingTo(GPTR(float, EN_PLAYER(p) + EN_PL_POS), GPTR(float, cr + EN_CR_POS));
}

/* 0x80029768 enemy_80029768: heading from the creature to a milestone. */
float EnemyHeadingToMilestone(gaddr cr, int32_t milestone)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    float pos[3];
    MilestoneGetPos(milestone, pos);
    return HeadingTo(pos, GPTR(float, cr + EN_CR_POS));
}

/* 0x800297A0 enemy_800297a0: heading from the creature to the item it holds
 * (+0x324, index into G_ITEMS). */
float EnemyHeadingToItem(gaddr cr)
{
    gaddr item = U32(EN_ITEMS) + (uint32_t)I32(cr + EN_CR_HELD_INDEX) * EN_ITEM_SIZE;
    return HeadingTo(GPTR(float, item + 0x2C), GPTR(float, cr + EN_CR_POS));
}

/* 0x800297E8 enemy_800297e8: -1 for an item in use (+0xAC not -1) of class 2
 * (pick-up) that is present (+0xB5 zero), else 0. */
int32_t ItemIsLivePickup(gaddr item)
{
    if (item == 0)
        return 0;
    if (I16(item + 0xAC) == -1)
        return 0;
    if (I32(U32(item)) != 2)
        return 0;
    if (I8(item + 0xB5) != 0)
        return 0;
    return -1;
}

/* 0x8002982C enemy_8002982c: walks (action 3) or runs (action 4, double
 * speed) towards `yaw`: adds the kind's walking speed along the yaw to the
 * velocity.  Creatures of kind G_LEVEL_STATE and creatures in action 1 do not
 * move.  The sine and cosine of the last yaw are cached in the record. */
void EnemyWalk(gaddr cr, int32_t run, float yaw)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    if (I32(cr + EN_CR_KIND) == I32(EN_KIND_D16C))
        return;
    if (I32(cr + EN_CR_ACTION) == 1)
        return;
    EnemyActionRequest(cr, run != 0 ? 4 : 3);
    if (!(F32(cr + EN_CR_DIR_YAW) == yaw)) {
        F32(cr + EN_CR_DIR_SIN) = gdl_sinf(yaw);
        F32(cr + EN_CR_DIR_COS) = gdl_cosf(yaw);
        F32(cr + EN_CR_DIR_YAW) = yaw;
    }
    float speed = F32(EN_WALK_SPEED + (uint32_t)I32(cr + EN_CR_KIND) * 4u);
    float dx = F32(cr + EN_CR_DIR_SIN) * speed;
    float dz = F32(cr + EN_CR_DIR_COS) * speed;
    if (run != 0) {
        dx = dx + dx;
        dz = dz + dz;
    }
    F32(cr + EN_CR_VEL_X) = F32(cr + EN_CR_VEL_X) + dx;
    F32(cr + EN_CR_VEL_Z) = F32(cr + EN_CR_VEL_Z) + dz;
}

/* 0x80029904 enemy_80029904: the creature's yaw turned towards `target` by at
 * most its kind's turn rate times the fields of this frame (three times as
 * fast in action 4); actions 1 and 0x1C and above do not turn.  Result in
 * (-pi, pi].  (The original also tests actions 0x1C / 0x1D for the faster
 * turn, which cannot reach that point.) */
float EnemyTurnToward(gaddr cr, float target)
{
    int32_t action = I32(cr + EN_CR_ACTION);
    if (action >= 0x1C)
        return F32(cr + EN_CR_YAW);
    float rate = F32(EN_TURN_RATE + (uint32_t)I32(cr + EN_CR_KIND) * 4u);
    float yaw = F32(cr + EN_CR_YAW);
    if (action == 1)
        return yaw;
    if (action == 4 || action == 0x1C || action == 0x1D)
        rate = rate * 3.0f;
    float diff = en_wrap(target - yaw);
    float step = rate * (float)I32(EN_FIELDS);
    int32_t reached, dir;
    if (0.0f <= diff) {
        reached = !(step < diff);
        dir = 1;
    } else {
        reached = !(diff < -step);
        dir = -1;
    }
    float r;
    if (reached)
        r = target;
    else if (dir <= 0)
        r = yaw - step;
    else
        r = yaw + step;
    return en_wrap(r);
}

/* 0x80029A94 enemy_80029a94: EnemyTurnToward to the wanted yaw. */
float EnemyTurnToWant(gaddr cr)
{
    return EnemyTurnToward(cr, F32(cr + EN_CR_YAW_WANT));
}

/* 0x80029D44 enemy_80029d44: adds `scale` times the kind's walking speed along
 * the wanted yaw to the velocity (no action change). */
void EnemyMoveForward(gaddr cr, float scale)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    float yaw = F32(cr + EN_CR_YAW_WANT);
    if (!(F32(cr + EN_CR_DIR_YAW) == yaw)) {
        F32(cr + EN_CR_DIR_SIN) = gdl_sinf(yaw);
        F32(cr + EN_CR_DIR_COS) = gdl_cosf(yaw);
        F32(cr + EN_CR_DIR_YAW) = yaw;
    }
    float speed = F32(EN_WALK_SPEED + (uint32_t)I32(cr + EN_CR_KIND) * 4u);
    float dx = F32(cr + EN_CR_DIR_SIN) * speed;
    float dz = F32(cr + EN_CR_DIR_COS) * speed;
    F32(cr + EN_CR_VEL_X) = dx * scale + F32(cr + EN_CR_VEL_X);
    F32(cr + EN_CR_VEL_Z) = dz * scale + F32(cr + EN_CR_VEL_Z);
}

/* 0x8002F2D8 enemy_8002f2d8: -1 when `other` follows creature `index` in its
 * chain (links +0x31C), 0 otherwise. */
int32_t EnemyChainHas(int32_t index, int32_t other)
{
    int32_t k = I32(EN_CREATURE(index) + EN_CR_CHAIN_NEXT);
    while (k >= 0) {
        if (k == other)
            return -1;
        k = I32(EN_CREATURE(k) + EN_CR_CHAIN_NEXT);
    }
    return 0;
}

/* 0x8003168C enemy_8003168c: in play (game state 0x400F) probes the ground
 * below the player (CollProbeVertical with objects, down to its probe height
 * + 3) into +0x850 and sets animation flag 1; returns whether there is
 * ground. */
int32_t PlayerGroundProbe(gaddr player)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    float to = -(F32(player + EN_PL_PROBE_H) + 3.0f);
    if (I32(EN_GAME_STATE) == 0x400F) {
        U32(player + EN_PL_GROUND) =
            (uint32_t)CollProbeVertical(player + EN_PL_POS, 0, F32(player + EN_PL_PROBE_R), 0.0f, to, 1, 0);
        U16(player + EN_PL_ANIM_FLAGS) = (uint16_t)(U16(player + EN_PL_ANIM_FLAGS) | 1u);
    }
    return U32(player + EN_PL_GROUND) != 0;
}

/* 0x800326F8 enemy_800326f8: 1 when the item lies on the side of `pos` that
 * the horizontal direction `dir` points to (or on the plane), and always for
 * class-7 items; 0 behind. */
int32_t ItemInFront(gaddr item, const float *pos, const float *dir)
{
    if (I32(U32(item)) == 7)
        return 1;
    float dx = F32(item + 0x48) - pos[0];
    float dz = F32(item + 0x50) - pos[2];
    float d = dz * dir[2] + dx * dir[0];
    return 0.0f <= d ? 1 : 0;
}

/* 0x8003275C enemy_8003275c: when a character is selected and the players are
 * locked (or the end countdown is done) the player goes back to waiting
 * (state 6); returns 1 then, else 0. */
int32_t PlayerLockCheck(gaddr player)
{
    if (I32(EN_CHARACTER_SELECT) == 0)
        return 0;
    if (I32(EN_PLAYERS_LOCKED) != 0 || I32(EN_END_DONE) != 0) {
        I32(player + EN_PL_STATE) = 6;
        I16(player + EN_PL_FLAGS_1AE) = 0;
        return 1;
    }
    return 0;
}

/* 0x800337B8 code_800337b8 (no caller): the player's motion +0x28 / +0x30 and
 * its vertical speed times 30; with move flag 8 the vertical speed is limited
 * to 0.707 and a positive one raised to at least 0.5.  The second argument is
 * not used. */
void PlayerVelocity30(gaddr player, int32_t unused, float *out)
{
    float vy = F32(player + EN_PL_VEL_Y);
    (void)unused;
    if (U32(player + EN_PL_MOVE_FLAGS) & 8u) {
        float lim = EN_DIAG_F;
        if (!(vy <= lim))
            vy = lim;
        if (0.0f < vy) {
            if (!(0.5f <= vy))
                vy = 0.5f;
        }
    }
    float x = F32(player + 0x28);
    float z = F32(player + 0x30);
    out[0] = x * 30.0f;
    out[1] = vy * 30.0f;
    out[2] = z * 30.0f;
}

/* 0x8003384C enemy_8003384c: per horizontal axis, a velocity that moves away
 * from `target` (seen from `pos`) is reduced by the offset and stopped at zero
 * (counted in the result); otherwise the offset divided by the frame time is
 * added to the player's push (+0x7F4 / +0x7FC) and the velocity is zeroed.
 * The second argument is not used (the target comes on the stack). */
int32_t PlayerPushBack(gaddr player, int32_t unused, float *vel, const float *pos, const float *target)
{
    float dx = target[0] - pos[0];
    float dz = target[2] - pos[2];
    int32_t n = 0;
    (void)unused;
    if (0.0f < dx && vel[0] < 0.0f) {
        float v = vel[0] + dx;
        vel[0] = v;
        if (0.0f < v)
            vel[0] = 0.0f;
        n = 1;
    } else if (dx < 0.0f && 0.0f < vel[0]) {
        float v = vel[0] + dx;
        vel[0] = v;
        if (v < 0.0f)
            vel[0] = 0.0f;
        n = n + 1;
    } else {
        float d = target[0] - pos[0];
        F32(player + EN_PL_PUSH_X) = d * F32(EN_INV_DT) + F32(player + EN_PL_PUSH_X);
        vel[0] = 0.0f;
    }
    if (0.0f < dz && vel[2] < 0.0f) {
        float v = vel[2] + dz;
        vel[2] = v;
        if (0.0f < v)
            vel[2] = 0.0f;
        n = n + 1;
    } else if (dz < 0.0f && 0.0f < vel[2]) {
        float v = vel[2] + dz;
        vel[2] = v;
        if (v < 0.0f)
            vel[2] = 0.0f;
        n = n + 1;
    } else {
        float d = target[2] - pos[2];
        F32(player + EN_PL_PUSH_Z) = d * F32(EN_INV_DT) + F32(player + EN_PL_PUSH_Z);
        vel[2] = 0.0f;
    }
    return n;
}

/* 0x80025D00 enemy_80025d00: resets the AI state of creature `index` for its
 * AI word (+0x2EC): per-word fields (jump table 0x801281D8, 32 words), then the
 * common part: attacker slot lost, cooldown 0, mean player level, a random
 * 0..8 start of the facing timer. */
void EnemyAiReset(int32_t index)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr cr = EN_CREATURE(index);
    int32_t ai = I16(cr + EN_CR_AI);
    U32(cr + EN_CR_AI_FLAGS) = 0;
    F32(cr + EN_CR_AI_F2DC) = 200.0f;
    F32(cr + EN_CR_AI_F2D8) = en_bits(0x404A2DD0u);
    switch ((uint32_t)ai < 32u ? ai : -1) {
    case 0: case 27:
        I32(cr + EN_CR_TURN) = 1;
        I16(cr + EN_CR_BOUNCES) = 0;
        break;
    case 2: case 4:
        I32(cr + EN_CR_AI_358) = 0;
        U32(cr + EN_CR_AI_FLAGS) |= 1u;
        break;
    case 3:
        I32(cr + EN_CR_TURN) = 1;
        I16(cr + EN_CR_BOUNCES) = 0;
        I32(cr + EN_CR_AI_300) = 0;
        I32(cr + EN_CR_TARGET_PLAYER) = -1;
        I32(cr + EN_CR_AI_2FC) = 0;
        break;
    case 5: case 6:
        U32(cr + EN_CR_AI_FLAGS) |= 1u;
        break;
    case 8:
        I32(cr + EN_CR_TURN) = 0;
        I16(cr + EN_CR_BOUNCES) = 0;
        I32(cr + EN_CR_AI_348) = 0;
        I32(cr + EN_CR_HELD) = 0;
        I32(cr + EN_CR_HELD_INDEX) = -1;
        F32(cr + EN_CR_HELD_DIST) = 100000.0f;
        break;
    case 9:
        I32(cr + EN_CR_ACTION_NEXT) = 0;
        U32(cr + EN_CR_AI_FLAGS) |= 5u;
        break;
    case 11:
        U32(cr + EN_CR_AI_FLAGS) |= 7u;
        break;
    case 12:
        I32(cr + EN_CR_AI_VEC) = 0;
        I32(cr + EN_CR_AI_VEC + 4) = 0;
        I32(cr + EN_CR_AI_VEC + 8) = 0;
        /* fall through */
    case 7: case 10: case 13: case 20:
        I32(cr + EN_CR_TURN) = 0;
        I16(cr + EN_CR_BOUNCES) = 0;
        I32(cr + EN_CR_AI_348) = 0;
        break;
    case 14:
        I32(cr + EN_CR_TURN) = 0;
        I16(cr + EN_CR_BOUNCES) = 0;
        I32(cr + EN_CR_AI_348) = 0;
        I32(cr + EN_CR_AI_300) = 0;
        break;
    case 16: case 17: case 23: case 26:
        I32(cr + EN_CR_AI_2FC) = RandInt(10);
        I32(cr + EN_CR_AI_300) = 0;
        break;
    case 21: case 24:
        I32(cr + EN_CR_AI_300) = 0;
        break;
    case 28: case 29: case 31:
        I32(cr + EN_CR_AI_2FC) = RandInt(30);
        I32(cr + EN_CR_AI_300) = 0;
        I32(cr + EN_CR_TARGET_PLAYER) = 0;
        break;
    case 30:
        I32(cr + EN_CR_TURN) = 1;
        I16(cr + EN_CR_BOUNCES) = 0;
        I32(cr + EN_CR_AI_300) = RandInt(60) + 60;
        break;
    default: /* 1, 15, 18, 19, 22, 25 and words outside 0..31 */
        break;
    }
    I32(cr + EN_CR_AI_308) = 20;
    I32(cr + EN_CR_SLOT_ID) = -1;
    I32(cr + EN_CR_AI_340) = 0;
    I32(cr + EN_CR_COOLDOWN) = 0;
    I32(cr + EN_CR_SLOT) = 0;
    I32(cr + EN_CR_SLOT_MAX) = 4;
    I16(cr + EN_CR_B2B2) = 0;
    I32(cr + EN_CR_LEVEL) = PlayersAverageLevel();
    I32(cr + EN_CR_TIMER_34C) = 8;
    I32(cr + EN_CR_TIMER_350) = RandInt(8);
}

static int32_t en_abs(int32_t v) { return v < 0 ? (int32_t)(0u - (uint32_t)v) : v; }
static int32_t en_reverse(int32_t v) { return (int32_t)((0u - (uint32_t)v) << 1); }

/* bounce count past `limit`: the turning direction is reversed and doubled */
static void en_bounce_tail(gaddr cr, int32_t limit)
{
    if (I16(cr + EN_CR_BOUNCES) >= limit) {
        int32_t t = I32(cr + EN_CR_TURN);
        I16(cr + EN_CR_BOUNCES) = 0;
        I32(cr + EN_CR_TURN) = en_reverse(t);
    }
}

/* 0x8002B354 enemy_8002b354: a blocked creature.  While its turning sweep is
 * small (|+0x338| < 3) it counts the bounce and cools down `short_cd`; else it
 * cools down `long_cd` and turns its back on EN_TARGET_YAW (+ pi, wrapped).
 * After seven bounces the sweep is reversed and doubled. */
void EnemyBounceBack(int32_t index, int32_t short_cd, int32_t long_cd)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr cr = EN_CREATURE(index);
    if (en_abs(I32(cr + EN_CR_TURN)) < 3) {
        I16(cr + EN_CR_BOUNCES) = (int16_t)(U16(cr + EN_CR_BOUNCES) + 1u);
        EnemySetCooldown(index, short_cd);
    } else {
        EnemySetCooldown(index, long_cd);
        float yaw = F32(EN_TARGET_YAW) + EN_PI_F;
        F32(cr + EN_CR_YAW_WANT) = yaw;
        yaw = en_wrap(yaw);
        F32(cr + EN_CR_YAW_WANT) = yaw;
        F32(cr + EN_CR_YAW) = yaw;
        I16(cr + EN_CR_BOUNCES) = 0;
        I32(cr + EN_CR_TURN) = 0;
    }
    en_bounce_tail(cr, 7);
}

/* the same with EN_TARGET_YAW itself */
static void en_bounce(int32_t index, int32_t short_cd, int32_t long_cd)
{
    gaddr cr = EN_CREATURE(index);
    if (en_abs(I32(cr + EN_CR_TURN)) < 3) {
        I16(cr + EN_CR_BOUNCES) = (int16_t)(U16(cr + EN_CR_BOUNCES) + 1u);
        EnemySetCooldown(index, short_cd);
    } else {
        EnemySetCooldown(index, long_cd);
        float yaw = F32(EN_TARGET_YAW);
        I16(cr + EN_CR_BOUNCES) = 0;
        I32(cr + EN_CR_TURN) = 0;
        F32(cr + EN_CR_YAW_WANT) = yaw;
        F32(cr + EN_CR_YAW) = yaw;
    }
    en_bounce_tail(cr, 7);
}

/* 0x8002D4CC enemy_8002d4cc: a blocked creature; as EnemyBounceBack, but it
 * turns to EN_TARGET_YAW itself.  0x8002D928 and 0x8002DD40 are copies. */
void EnemyBounce(int32_t index, int32_t short_cd, int32_t long_cd) { GDL_SAVED_OWN(0x00010000u); en_bounce(index, short_cd, long_cd); }
/* 0x8002D928 enemy_8002d928: same code as EnemyBounce. */
void EnemyBounce2(int32_t index, int32_t short_cd, int32_t long_cd) { GDL_SAVED_OWN(0x00010000u); en_bounce(index, short_cd, long_cd); }
/* 0x8002DD40 enemy_8002dd40: same code as EnemyBounce. */
void EnemyBounce3(int32_t index, int32_t short_cd, int32_t long_cd) { GDL_SAVED_OWN(0x00010000u); en_bounce(index, short_cd, long_cd); }

/* 0x8002EDD8 enemy_8002edd8: a blocked creature counts the bounce and cools
 * down 5 fields (60 when its sweep is 3 or wider); after nine bounces the sweep
 * is reversed and doubled, and a wide one turns to EN_TARGET_YAW. */
void EnemyBounceSweep(int32_t index)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr cr = EN_CREATURE(index);
    int32_t cd = en_abs(I32(cr + EN_CR_TURN)) < 3 ? 5 : 60;
    I16(cr + EN_CR_BOUNCES) = (int16_t)(U16(cr + EN_CR_BOUNCES) + 1u);
    EnemySetCooldown(index, cd);
    if (I16(cr + EN_CR_BOUNCES) >= 9) {
        int32_t t = I32(cr + EN_CR_TURN);
        I16(cr + EN_CR_BOUNCES) = 0;
        t = en_reverse(t);
        I32(cr + EN_CR_TURN) = t;
        if (en_abs(t) >= 3) {
            float yaw = F32(EN_TARGET_YAW);
            F32(cr + EN_CR_YAW_WANT) = yaw;
            F32(cr + EN_CR_YAW) = yaw;
        }
    }
}

/* the yaw 30 degrees to either side of the creature's facing */
#define EN_SIDE_F en_bits(0x3F060A92u) /* 0.5236 */

/* 0x80029288 enemy_80029288: which way to turn away from the player: probes a
 * unit step 30 degrees left and right of the facing and returns -1 when the
 * right-hand probe (yaw - 30) is not farther from the player, else 1. */
int32_t EnemyTurnSide(gaddr cr)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    float a = F32(cr + EN_CR_YAW) + EN_SIDE_F;
    gaddr pl = EN_PLAYER((int32_t)I16(cr + EN_CR_PLAYER));
    float dx = F32(cr + EN_CR_POS) - F32(pl + EN_PL_POS);
    float dz = F32(cr + EN_CR_POS + 8) - F32(pl + EN_PL_POS + 8);
    a = en_wrap(a);
    float s1 = gdl_sinf(a) + dx;
    float c1 = gdl_cosf(a) + dz;
    float b = en_wrap(F32(cr + EN_CR_YAW) - EN_SIDE_F);
    float s2 = gdl_sinf(b) + dx;
    float c2 = gdl_cosf(b) + dz;
    float d1 = c1 * c1;
    d1 = s1 * s1 + d1;
    float d2 = c2 * c2;
    d2 = s2 * s2 + d2;
    return d2 <= d1 ? -1 : 1;
}

/* 0x80029434 enemy_80029434: the same choice against the creature's milestone
 * (+0x32C), with ApproxLength2D distances. */
int32_t EnemyTurnSideMilestone(gaddr cr)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    float m[3];
    MilestoneGetPos(I32(cr + EN_CR_MILESTONE), m);
    float dx = F32(cr + EN_CR_POS) - m[0];
    float dz = F32(cr + EN_CR_POS + 8) - m[2];
    float a = en_wrap(F32(cr + EN_CR_YAW) + EN_SIDE_F);
    float s = gdl_sinf(a);
    float c = gdl_cosf(a);
    float d1 = ApproxLength2D(s + dx, c + dz);
    float b = en_wrap(F32(cr + EN_CR_YAW) - EN_SIDE_F);
    s = gdl_sinf(b);
    c = gdl_cosf(b);
    float d2 = ApproxLength2D(s + dx, c + dz);
    return d2 <= d1 ? -1 : 1;
}

static float en_sqrt_sum(float sum)
{
    float d = __builtin_sqrtf(sum);
    if (d != d)
        d = gdl_sqrtf(sum);
    return d;
}

/* distance of a milestone's position from the origin */
static float en_milestone_norm(int32_t m)
{
    gaddr p = EN_MILESTONES + (uint32_t)m * 0x50u + 0x28u;
    float x = F32(p), y = F32(p + 4), z = F32(p + 8);
    float s = y * y;
    s = x * x + s;
    s = z * z + s;
    return en_sqrt_sum(s);
}

/* 0x80029AB0 enemy_80029ab0: the milestone `step` places before or after
 * `milestone` on the route: the one after when there is none before, the one
 * before when there is none after, else the one whose position is nearer the
 * origin (the later one on a tie).  -1 when the milestone is not on the route. */
int32_t MilestoneRouteStep(int32_t milestone, int32_t step)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    int32_t n = I32(EN_ROUTE_COUNT), k;
    if (n <= 0)
        return -1;
    for (k = 0; k < n; k++)
        if (I32(EN_ROUTE + 4u * (uint32_t)k) == milestone)
            break;
    n = I32(EN_ROUTE_COUNT);
    if (!(k < n))
        return -1;
    int32_t lo = (int32_t)((uint32_t)k - (uint32_t)step), hi = (int32_t)((uint32_t)k + (uint32_t)step);
    if (lo < 0)
        return I32(EN_ROUTE + 4u * (uint32_t)hi);
    if (n - 1 < hi)
        return I32(EN_ROUTE + 4u * (uint32_t)lo);
    int32_t before = I32(EN_ROUTE + 4u * (uint32_t)lo);
    float d_before = en_milestone_norm(before);
    int32_t after = I32(EN_ROUTE + 4u * (uint32_t)hi);
    float d_after = en_milestone_norm(after);
    return d_before < d_after ? before : after;
}

static void en_debug_printf(gaddr fmt)
{
    gdl_guest_regs r = { 0 };
    r.a[0] = fmt;
    gdl_guest_call(FN_EN_DEBUG_PRINTF, &r);
}

/* 0x80026E2C enemy_EnemyHasNon_6e2c: takes creature `index` out of its chain,
 * gives up the leadership (AI word 0x12 negated), and tells its generator
 * item: the chain end moves back, a burst generator (AI 15) stops, and the
 * generator's count of creatures alive goes down ("Enemy has non generator
 * generator" when the item is not a generator). */
void EnemyUnlink(int32_t index)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr cr = EN_CREATURE(index);
    int32_t prev = I32(cr + EN_CR_CHAIN_PREV);
    if (prev >= 0) {
        I32(EN_CREATURE(prev) + EN_CR_CHAIN_NEXT) = I32(cr + EN_CR_CHAIN_NEXT);
        I32(cr + EN_CR_CHAIN_PREV) = -1;
    }
    int32_t next = I32(cr + EN_CR_CHAIN_NEXT);
    if (next >= 0) {
        I32(EN_CREATURE(next) + EN_CR_CHAIN_PREV) = I32(cr + EN_CR_CHAIN_PREV);
        I32(cr + EN_CR_CHAIN_NEXT) = -1;
    }
    if (I16(cr + EN_CR_AI) == 0x12) {
        I32(G_ENEMY_LEADER) = -1;
        I16(cr + EN_CR_AI) = (int16_t)(0u - U16(cr + EN_CR_AI));
    }
    gaddr item = U32(cr + EN_CR_GENERATOR);
    if (item == 0)
        return;
    if (I8(item + 0xC9) == index)
        GVAR(uint8_t, item + 0xC9) = GVAR(uint8_t, cr + EN_CR_CHAIN_PREV);
    if (I16(cr + EN_CR_AI) == 15) {
        GVAR(uint8_t, U32(cr + EN_CR_GENERATOR) + 0xCB) = 0;
        GVAR(uint8_t, U32(cr + EN_CR_GENERATOR) + 0xC6) = 0;
    }
    item = U32(cr + EN_CR_GENERATOR);
    if (I32(U32(item)) == 3) {
        if (I8(item + 0xC6) > 0)
            GVAR(uint8_t, item + 0xC6) = (uint8_t)(GVAR(uint8_t, item + 0xC6) - 1u);
    } else {
        en_debug_printf(STR_EN_NON_GENERATOR);
    }
    U32(cr + EN_CR_GENERATOR) = 0;
}

/* 0x80026F84 enemy_80026f84: a creature dies: state 10, `killer` noted; the
 * leader kind (AI 0x12) bursts with a sound; then EnemyUnlink.  The index is
 * recovered from the record address by the compiler's exact division by
 * 0x368 (multiply by the inverse of 109, shift by 3). */
void EnemyKill(gaddr cr, int32_t killer)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    int32_t index = (int32_t)((uint32_t)(cr - EN_CREATURES) * 0xDA6C0965u) >> 3;
    int32_t ai = I16(cr + EN_CR_AI);
    I32(cr + EN_CR_STATE) = 10;
    I32(cr + EN_CR_W1E4) = 0;
    I16(cr + EN_CR_KILLER) = (int16_t)killer;
    if (ai == 0x12) {
        gdl_guest_regs r = { 0 };
        r.a[0] = cr + EN_CR_FX_POS;
        r.a[1] = 0x42480000u; /* 50.0 */
        gdl_guest_call(FN_EN_BURST, &r);
        gdl_guest_regs s = { 0 };
        s.a[0] = cr + EN_CR_FX_POS;
        gdl_guest_call(FN_EN_BURST_SOUND, &s);
    }
    EnemyUnlink(index);
}

/* 0x80027004 EnemyDelete_helper_7004: death effect of a kind-0x18 creature,
 * oriented from the creature to its player (or the first player in play) and
 * placed at the creature; nothing without a player. */
void EnemyDeathFx(gaddr cr)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    int32_t p = I16(cr + EN_CR_PLAYER);
    gaddr pl = 0;
    if (p >= 0) {
        pl = EN_PLAYER(p);
    } else {
        int32_t k;
        for (k = 0; k < 4; k++)
            if (I32(EN_PLAYER(k) + EN_PL_STATE) == 1)
                break;
        if (k < 4)
            pl = EN_PLAYER(k);
    }
    if (pl == 0)
        return;
    gaddr frame = gdl_guest_frame(0x58);
    float *m = GPTR(float, frame + 0x10); /* 3x4 matrix; its translation (+0x34) is the creature */
    float *dir = GPTR(float, frame + 0x40);
    float x = F32(cr + EN_CR_POS), y = F32(cr + EN_CR_POS + 4), z = F32(cr + EN_CR_POS + 8);
    m[9] = x;
    m[10] = y;
    m[11] = z;
    dir[0] = F32(pl + EN_PL_POS) - x;
    dir[1] = F32(pl + EN_PL_POS + 4) - y;
    dir[2] = F32(pl + EN_PL_POS + 8) - z;
    VecNormalizeApprox(dir);
    MatLookAlong(m, dir, 0);
    gdl_guest_regs r = { 0 };
    r.a[0] = frame + 0x10;
    gdl_guest_call(FN_EN_DEATH_FX, &r);
    gdl_guest_frame_release();
}

/* 0x80027118 EnemyDelete: frees creature `index`: death effect (kind 0x18),
 * state 0, camera tracking, its extra nodes, attached effects (kind 0x18),
 * animation tree and node (FatalError when the node still has children), then
 * EnemyUnlink. */
void EnemyDelete(int32_t index)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr cr = EN_CREATURE(index);
    if (I32(cr + EN_CR_KIND) == EN_CR_DEATH_KIND)
        EnemyDeathFx(cr);
    I32(cr + EN_CR_W1E4) = 0;
    I32(cr + EN_CR_STATE) = 0;
    CameraTrackRemove(cr + EN_CR_NODE);
    if (U32(cr + EN_CR_NODE_1BC) != 0) {
        gdl_call_i4(FN_MB_REMOVE_NODE, U32(cr + EN_CR_NODE_1BC), 0, 0, 0);
        U32(cr + EN_CR_NODE_1BC) = 0;
    }
    if (U32(cr + EN_CR_NODE_1C0) != 0) {
        gdl_call_i4(FN_MB_REMOVE_NODE, U32(cr + EN_CR_NODE_1C0), 0, 0, 0);
        U32(cr + EN_CR_NODE_1C0) = 0;
    }
    if (I32(cr + EN_CR_KIND) == EN_CR_DEATH_KIND)
        EffectsKillAttached(U32(cr + EN_CR_NODE), 0, -1);
    AtreeFreeTree(GPTR(gaddr, cr + EN_CR_ATREE));
    gaddr node = U32(cr + EN_CR_NODE);
    if (node != 0 && U32(node + 0x1C) != 0) {
        gdl_guest_regs r = { 0 };
        r.a[0] = STR_EN_NODE_KIDS;
        gdl_guest_call(FN_EN_FATAL_ERROR, &r);
    }
    gdl_call_i4(FN_MB_REMOVE_NODE, U32(cr + EN_CR_NODE), 0, 0, 0);
    U32(cr + EN_CR_NODE) = 0;
    EnemyUnlink(index);
}

/* ---- behaviours of AI words 4..7 ---- */

static void en_rethink(gaddr cr, int32_t index, int32_t ai)
{
    I16(cr + EN_CR_AI) = (int16_t)ai;
    EnemyThink(index);
}

static void en_move(int32_t index)
{
    EnemyMove(index);
}

/* 0x8002F340 enemy_8002f340: the nearest other creature that a creature of
 * cylinder (`radius`, `height`) moving from `from` to `to` would hit
 * (MissileSegmentHit against each creature near `to` of the creature grid,
 * cylinders added), or -1.  Gone or dying creatures, creatures of its own
 * chain and a low kind-0x1A creature are skipped.  Without `count` the
 * creature's preferred target (+0x264) is tried first and ends the search when
 * hit.  With `count`, a single hit in game mode > 0 pushes `to` out of that
 * creature into `out` and stores the count. */
int32_t EnemyCreatureBlock(int32_t index, gaddr from, gaddr to, gaddr out, float radius, float height, gaddr count)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr cr = EN_CREATURE(index);
    int32_t best = -1, hits = 0, first, k;
    float best_dist = 100000.0f;
    gaddr frame = gdl_guest_frame(0xA8);
    float *d = GPTR(float, frame + 0x40);
    float *t = GPTR(float, to);
    int32_t pref = I32(cr + EN_CR_W264);
    F32(frame + 0x50) = F32(cr + 0x20); /* copied and not used */
    F32(frame + 0x54) = F32(cr + 0x24);
    F32(frame + 0x58) = F32(cr + 0x28);
    first = count == 0 ? pref : -1;
    CollGridCreatureQueryBegin(t, radius);
    for (;;) {
        if (first >= 0) {
            k = first;
            first = -1;
        } else {
            k = CollGridCreatureQueryNext();
        }
        if (k < 0)
            break;
        gaddr o = EN_CREATURE(k);
        if (k == index)
            continue;
        int32_t st = I32(o + EN_CR_STATE);
        if (st == 0 || st == 10)
            continue;
        if (EnemyChainHas(index, k) != 0)
            continue;
        if (F32(o + EN_CR_HEIGHT) <= 2.0f && I32(o + EN_CR_KIND) == 0x1A)
            continue;
        d[0] = F32(o + EN_CR_FX_POS) - t[0];
        d[1] = F32(o + EN_CR_FX_POS + 4) - t[1];
        d[2] = F32(o + EN_CR_FX_POS + 8) - t[2];
        float dist = VecNormalizeXZApprox(d);
        if (best_dist <= dist)
            continue;
        if (MissileSegmentHit(o + EN_CR_FX_POS, from, to, frame + 0x20, radius + F32(o + EN_CR_RADIUS),
                              height + F32(o + EN_CR_HEIGHT), 1) == 0)
            continue;
        best_dist = dist;
        best = k;
        hits++;
        if (count != 0)
            continue;
        if (best != pref)
            continue;
        break;
    }
    if (count != 0 && hits == 1 && I32(EN_GAME_MODE) > 0 && best >= 0) {
        gaddr o = EN_CREATURE(best);
        float dx = t[0] - F32(o + EN_CR_FX_POS);
        d[1] = 0.0f;
        d[0] = dx;
        float dz = t[2] - F32(o + EN_CR_FX_POS + 8);
        d[2] = dz;
        float len = ApproxLength2D(dx, dz);
        if (en_bits(0x3A83126Fu) < len) { /* 0.001 */
            float f = ((radius + F32(o + EN_CR_RADIUS)) - len) / len;
            float *w = GPTR(float, out);
            w[0] = d[0] * f + t[0];
            w[1] = d[1] * f + t[1];
            w[2] = d[2] * f + t[2];
            I32(count) = hits;
        }
    }
    gdl_guest_frame_release();
    return best;
}

/* 0x80029C34 enemy_80029c34: -1 when creature `index` may step to `to`: no
 * creature in the way (0x8002F340 with its radius and height + 0.1, from its
 * position at the height of `to`), no item it touches on the way
 * (ItemTraceNearest, CreatureTouchItem) and no wall (CollTraceWalls); else 0. */
int32_t EnemyCanStep(gaddr to, int32_t index)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr cr = EN_CREATURE(index);
    int32_t free_step = -1;
    gaddr frame = gdl_guest_frame(0x48);
    float *from = GPTR(float, frame + 0x20);
    float r = F32(cr + EN_CR_RADIUS) + en_bits(0x3DCCCCCDu);  /* + 0.1 */
    float h = F32(cr + EN_CR_HEIGHT) + en_bits(0x3DCCCCCDu);
    from[0] = F32(cr + EN_CR_FX_POS);
    from[1] = F32(cr + EN_CR_FX_POS + 4);
    from[2] = F32(cr + EN_CR_FX_POS + 8);
    from[1] = F32(to + 4);
    if (EnemyCreatureBlock(index, frame + 0x20, to, 0, r, h, 0) >= 0)
        free_step = 0;
    if (free_step != 0) {
        gaddr item = ItemTraceNearest(from, GPTR(float, to), 0, r, 0);
        if (item != 0 && CreatureTouchItem(-1, item) != 0)
            free_step = 0;
        if (free_step != 0 && CollTraceWalls(frame + 0x20, to, 0, 2) != 0)
            free_step = 0;
    }
    gdl_guest_frame_release();
    return free_step;
}

static int32_t en_can_step(gaddr to, int32_t index)
{
    return EnemyCanStep(to, index);
}

/* cooldown of the AI step: counts the fields of this frame down; at its end the
 * wanted yaw turns by `turn` (wrapped) and the turn counter +0x340 advances.
 * Returns the counter after the step (-1 when the cooldown is not running out). */
static int32_t en_cooldown_turn(gaddr cr, float turn)
{
    int32_t cd = I32(cr + EN_CR_COOLDOWN);
    if (cd <= 0)
        return -1;
    cd = cd - I32(EN_FIELDS);
    I32(cr + EN_CR_COOLDOWN) = cd;
    if (cd > 0)
        return -1;
    float y = F32(cr + EN_CR_YAW_WANT) + turn;
    F32(cr + EN_CR_YAW_WANT) = y;
    y = en_wrap(y);
    int32_t n = I32(cr + EN_CR_AI_340);
    F32(cr + EN_CR_YAW_WANT) = y;
    n = n + 1;
    I32(cr + EN_CR_AI_340) = n;
    return n;
}

/* AI words 4 and 2 (wander in a square, turning right / left): next to the
 * leader the creature becomes AI 0x18, with its player within 8 units AI 0;
 * otherwise it turns 45 degrees at the end of each cooldown (after four turns
 * it changes to the other word), heads for the player of +0x260 when it has
 * one, walks and moves. */
static void en_ai_square(int32_t index, int32_t left)
{
    gaddr cr = EN_CREATURE(index);
    gdl_guest_frame(0x20); /* nested bridged behaviours run at the original stack pointer */
    if (EnemyNearLeader(index) != 0) {
        en_rethink(cr, index, 0x18);
        gdl_guest_frame_release();
        return;
    }
    if (I16(cr + EN_CR_PLAYER) >= 0 && F32(cr + EN_CR_PLAYER_DIST) <= 8.0f) {
        en_rethink(cr, index, 0);
        gdl_guest_frame_release();
        return;
    }
    if (I16(cr + EN_CR_AI) != I16(cr + EN_CR_AI_PREV))
        EnemyAiReset(index);
    if (en_cooldown_turn(cr, left ? EN_QUARTER_PI_F : -EN_QUARTER_PI_F) >= 4) {
        I16(cr + EN_CR_AI) = (int16_t)(left ? 4 : 2);
        I16(cr + EN_CR_AI_NEXT) = (int16_t)(left ? 4 : 2);
        I32(cr + EN_CR_AI_340) = 0;
        I32(cr + EN_CR_AI_358) = 4;
    }
    int32_t p = I32(cr + EN_CR_GOAL_PLAYER);
    if (p >= 0)
        F32(cr + EN_CR_YAW_WANT) = HeadingTo(GPTR(float, EN_PLAYER(p) + EN_PL_POS), GPTR(float, cr + EN_CR_POS));
    EnemyWalk(cr, 0, F32(cr + EN_CR_YAW_WANT));
    F32(cr + EN_CR_YAW) = EnemyTurnToWant(cr);
    en_move(index);
    gdl_guest_frame_release();
}

/* 0x8002E410 enemy_8002e410: AI word 4: wanders turning right; becomes AI 2. */
void EnemyAiWander(int32_t index) { GDL_SAVED_OWN(0x00030000u); en_ai_square(index, 0); }

/* 0x8002E7C4 enemy_8002e7c4: AI word 2: wanders turning left; becomes AI 4. */
void EnemyAiWanderLeft(int32_t index) { GDL_SAVED_OWN(0x00030000u); en_ai_square(index, 1); }

/* AI words 5 and 6 (follow a wall on the right / left): the shared body.
 * `turn` is the quarter turn of the word (-pi / 2 for 5, +pi / 2 for 6). */
static void en_ai_wall(int32_t index, int32_t left)
{
    gaddr cr = EN_CREATURE(index);
    float radius = F32(cr + EN_CR_RADIUS);
    float speed = F32(EN_WALK_SPEED + (uint32_t)I32(cr + EN_CR_KIND) * 4u);
    gaddr frame = gdl_guest_frame(0x70);
    if (EnemyNearLeader(index) != 0) {
        en_rethink(cr, index, 0x18);
        gdl_guest_frame_release();
        return;
    }
    float *step = GPTR(float, frame + 0x10);
    float *from = GPTR(float, frame + 0x20);
    float *to = GPTR(float, frame + 0x30);
    if (I16(cr + EN_CR_AI) != I16(cr + EN_CR_AI_PREV))
        EnemyAiReset(index);
    if (en_cooldown_turn(cr, left ? EN_HALF_PI_F : -EN_HALF_PI_F) >= 4)
        I32(cr + EN_CR_AI_340) = 0;
    float x = F32(cr + EN_CR_POS);
    from[0] = x;
    float y = F32(cr + EN_CR_POS + 4);
    from[1] = y;
    float z = F32(cr + EN_CR_POS + 8);
    from[2] = z;
    y = y + (F32(cr + EN_CR_RADIUS) + en_bits(0x3DCCCCCDu)); /* + 0.1 */
    to[0] = x;
    to[2] = z;
    from[1] = y;
    to[1] = y;
    radius = radius + 0.5f;
    to[0] = gdl_sinf(F32(cr + EN_CR_YAW_WANT)) * radius + to[0];
    to[2] = gdl_cosf(F32(cr + EN_CR_YAW_WANT)) * radius + to[2];
    int32_t turn = 0;
    if (CollTraceWalls(frame + 0x20, frame + 0x30, 0, 2) != 0) {
        turn = 1;
    } else {
        step[0] = from[0];
        step[1] = from[1];
        step[2] = from[2];
        step[0] = gdl_sinf(F32(cr + EN_CR_YAW_WANT)) * speed + step[0];
        step[2] = gdl_cosf(F32(cr + EN_CR_YAW_WANT)) * speed + step[2];
        if (en_can_step(frame + 0x10, index) == 0)
            turn = 1;
    }
    if (turn) {
        float w = left ? F32(cr + EN_CR_YAW_WANT) + EN_HALF_PI_F : F32(cr + EN_CR_YAW_WANT) - EN_HALF_PI_F;
        F32(cr + EN_CR_YAW_WANT) = w;
        F32(cr + EN_CR_YAW_WANT) = en_wrap(w);
        EnemySetCooldown(index, 20);
    }
    EnemyWalk(cr, 0, F32(cr + EN_CR_YAW_WANT));
    F32(cr + EN_CR_YAW) = EnemyTurnToWant(cr);
    en_move(index);
    gdl_guest_frame_release();
}

/* 0x8002E108 enemy_8002e108: AI word 5: walks along a wall on its right: when
 * a wall is just ahead (CollTraceWalls) or the next step is not allowed
 * (0x80029C34) it turns 90 degrees right and cools down 20 fields; the end of a
 * cooldown also turns it right. */
void EnemyAiWallRight(int32_t index) { GDL_SAVED_OWN(0x00030000u); en_ai_wall(index, 0); }

/* 0x8002DE00 enemy_8002de00: AI word 6: the same, turning left. */
void EnemyAiWallLeft(int32_t index) { GDL_SAVED_OWN(0x00030000u); en_ai_wall(index, 1); }

/* 0x8002D9E8 enemy_8002d9e8: AI word 7 (chase the player): next to the leader
 * it becomes AI 0x18; without a target flag (+0x2BA) or player it becomes AI 5
 * or 6 (by the parity of its index).  Otherwise, unless a cooldown runs, it
 * heads for the player (EN_TARGET_YAW), or sweeps around that heading by the
 * offsets of table 0x80153FF8 (index +0x25C, side +0x338: chosen by
 * EnemyTurnSide the first time), probes the step and counts blocked steps
 * (after 11 it heads straight for the player).  It keeps its last wanted yaw
 * in +0x234, walks, turns (blocked: only towards the player) and moves; a
 * kind-3 creature with no request asks for action 3. */
void EnemyAiChase(int32_t index)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gaddr cr = EN_CREATURE(index);
    float speed = F32(EN_WALK_SPEED + (uint32_t)I32(cr + EN_CR_KIND) * 4u);
    int32_t blocked = 0;
    float yaw;
    gaddr frame = gdl_guest_frame(0x48);
    if (EnemyNearLeader(index) != 0) {
        en_rethink(cr, index, 0x18);
        gdl_guest_frame_release();
        return;
    }
    if (I16(cr + EN_CR_TARGET_FLAG) == 0 || I16(cr + EN_CR_PLAYER) < 0) {
        en_rethink(cr, index, (index & 1) + 5);
        gdl_guest_frame_release();
        return;
    }
    float *step = GPTR(float, frame + 0x10);
    if (I16(cr + EN_CR_AI) != I16(cr + EN_CR_AI_PREV))
        EnemyAiReset(index);
    F32(EN_TARGET_YAW) = EnemyHeadingToPlayer(cr, 1);
    int32_t cd = I32(cr + EN_CR_COOLDOWN), cooling = 0;
    if (cd > 0) {
        cd = cd - I32(EN_FIELDS);
        I32(cr + EN_CR_COOLDOWN) = cd;
        cooling = cd > 0;
    }
    if (cooling) {
        yaw = F32(cr + EN_CR_YAW_WANT);
    } else {
        int32_t sweep = 0, k = 0, side = 0;
        if (I32(cr + EN_CR_GOAL_PLAYER) >= 0) {
            yaw = F32(EN_TARGET_YAW);
        } else if (I16(cr + EN_CR_KILLER) == 1) {
            yaw = F32(EN_TARGET_YAW);
            k = I16(cr + EN_CR_BOUNCES);
            side = I32(cr + EN_CR_TURN);
            if (side == 0) {
                I32(cr + EN_CR_TURN) = EnemyTurnSide(cr);
                side = I32(cr + EN_CR_TURN);
            }
            sweep = 1;
        } else if (I32(cr + EN_CR_W268) == 0 && I32(cr + EN_CR_W264) < 0) {
            yaw = F32(EN_TARGET_YAW);
        } else {
            yaw = F32(cr + EN_CR_YAW_WANT);
            k = I16(cr + EN_CR_BOUNCES);
            side = I32(cr + EN_CR_TURN);
            sweep = 1;
        }
        if (sweep) {
            float off = F32(EN_SWEEP_OFFSETS + (uint32_t)k * 4u);
            yaw = side > 0 ? yaw + off : yaw - off;
        }
        yaw = en_wrap(yaw);
        float x = F32(cr + EN_CR_POS);
        step[0] = x;
        float y = F32(cr + EN_CR_POS + 4);
        step[1] = y;
        step[2] = F32(cr + EN_CR_POS + 8);
        step[1] = y + (F32(cr + EN_CR_RADIUS) + en_bits(0x3DCCCCCDu)); /* + 0.1 */
        step[0] = gdl_sinf(yaw) * speed + step[0];
        step[2] = gdl_cosf(yaw) * speed + step[2];
        float last = F32(cr + EN_CR_YAW_LAST);
        float two_deg = en_bits(0x3D0EFA36u);
        int32_t probe = 1;
        if (two_deg < __builtin_fabsf(F32(cr + EN_CR_YAW_WANT) - last) && __builtin_fabsf(yaw - last) <= two_deg)
            probe = 0; /* back to the heading of the step before: counted as blocked without a probe */
        if (probe && en_can_step(frame + 0x10, index) != 0) {
            I32(cr + EN_CR_AI_348) = 0;
        } else {
            I32(cr + EN_CR_AI_348) = I32(cr + EN_CR_AI_348) + 1;
            blocked = 1;
        }
        if (I32(cr + EN_CR_AI_348) >= 11) {
            yaw = F32(EN_TARGET_YAW);
            F32(cr + EN_CR_YAW_WANT) = yaw;
        }
        if (!blocked) {
            float old = F32(cr + EN_CR_YAW_WANT);
            F32(cr + EN_CR_YAW_WANT) = yaw;
            F32(cr + EN_CR_YAW_LAST) = old;
        }
    }
    EnemyWalk(cr, 0, yaw);
    if (!blocked || yaw == F32(EN_TARGET_YAW))
        F32(cr + EN_CR_YAW) = EnemyTurnToward(cr, yaw);
    en_move(index);
    if (I32(cr + EN_CR_KIND) == 3 && I32(cr + EN_CR_ACTION_NEXT) == 0)
        EnemyActionRequest(cr, 3);
    gdl_guest_frame_release();
}

/* 0x8002EAEC enemy_8002eaec: AI word 0 (seek the player): next to the leader
 * it becomes AI 0x18; without a target flag or player AI 5 or 6.  Unless a
 * cooldown runs it heads for the player (EN_TARGET_YAW) and sweeps from that
 * heading by the offsets of table 0x80154018 (side +0x338) until a step is
 * free (EnemyCanStep), at most nine tries; a heading back to the last one or
 * nearly a half turn from the wanted yaw is not probed.  The number of tries
 * goes to +0x25C; after nine it heads straight for the player.  Then it walks,
 * turns to the wanted yaw and moves. */
void EnemyAiSeek(int32_t index)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gaddr cr = EN_CREATURE(index);
    float speed = F32(EN_WALK_SPEED + (uint32_t)I32(cr + EN_CR_KIND) * 4u);
    int32_t tries = 0;
    gaddr frame = gdl_guest_frame(0x68);
    float *step = GPTR(float, frame + 0x10);
    if (EnemyNearLeader(index) != 0) {
        en_rethink(cr, index, 0x18);
        gdl_guest_frame_release();
        return;
    }
    if (I16(cr + EN_CR_TARGET_FLAG) == 0 || I16(cr + EN_CR_PLAYER) < 0) {
        en_rethink(cr, index, (index & 1) + 5);
        gdl_guest_frame_release();
        return;
    }
    if (I16(cr + EN_CR_AI) != I16(cr + EN_CR_AI_PREV))
        EnemyAiReset(index);
    int32_t cd = I32(cr + EN_CR_COOLDOWN), cooling = 0;
    if (cd > 0) {
        cd = cd - I32(EN_FIELDS);
        I32(cr + EN_CR_COOLDOWN) = cd;
        cooling = cd > 0;
    }
    if (!cooling) {
        float yaw = EnemyHeadingToPlayer(cr, 1);
        gaddr off = EN_SEEK_OFFSETS;
        float two_deg = en_bits(0x3D0EFA36u);
        F32(EN_TARGET_YAW) = yaw;
        for (;;) {
            if (I32(cr + EN_CR_TURN) > 0)
                yaw = yaw + F32(off);
            else
                yaw = yaw - F32(off);
            yaw = en_wrap(yaw);
            float y = F32(cr + EN_CR_POS + 4);
            step[0] = F32(cr + EN_CR_POS);
            step[1] = y;
            step[2] = F32(cr + EN_CR_POS + 8);
            step[1] = y + (F32(cr + EN_CR_RADIUS) + en_bits(0x3DCCCCCDu)); /* + 0.1 */
            step[0] = gdl_sinf(yaw) * speed + step[0];
            step[2] = gdl_cosf(yaw) * speed + step[2];
            float turn = en_wrap(yaw - F32(cr + EN_CR_YAW_WANT));
            float last = F32(cr + EN_CR_YAW_LAST);
            if (two_deg < __builtin_fabsf(F32(cr + EN_CR_YAW_WANT) - last) && __builtin_fabsf(yaw - last) <= two_deg) {
                /* back to the heading of the step before: not probed */
            } else if (en_bits(0x4046D3F2u) <= __builtin_fabsf(turn)) {
                /* nearly a half turn (pi - 2 degrees and more): not probed */
            } else if (EnemyCanStep(frame + 0x10, index) != 0) {
                break;
            }
            tries++;
            if (tries >= 9)
                break;
            off += 4;
        }
        if (tries < 9)
            I16(cr + EN_CR_BOUNCES) = (int16_t)tries;
        else
            yaw = F32(EN_TARGET_YAW);
        float old = F32(cr + EN_CR_YAW_WANT);
        F32(cr + EN_CR_YAW_WANT) = yaw;
        F32(cr + EN_CR_YAW_LAST) = old;
    }
    EnemyWalk(cr, 0, F32(cr + EN_CR_YAW_WANT));
    F32(cr + EN_CR_YAW) = EnemyTurnToWant(cr);
    en_move(index);
    gdl_guest_frame_release();
}

/* 0x8002CB04 enemy_8002cb04: a creature with a goal player (+0x260) heads
 * for its player, without cooldown, walks, turns and moves; returns -1 then,
 * 0 without a goal. */
int32_t EnemyChaseGoal(int32_t index)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr cr = EN_CREATURE(index);
    if (I32(cr + EN_CR_GOAL_PLAYER) < 0)
        return 0;
    gdl_guest_frame(0x20);
    if (I16(cr + EN_CR_AI) != I16(cr + EN_CR_AI_PREV))
        EnemyAiReset(index);
    float yaw = EnemyHeadingToPlayer(cr, 1);
    F32(cr + EN_CR_YAW_WANT) = yaw;
    I32(cr + EN_CR_COOLDOWN) = 0;
    EnemyWalk(cr, 0, yaw);
    F32(cr + EN_CR_YAW) = EnemyTurnToWant(cr);
    en_move(index);
    gdl_guest_frame_release();
    return -1;
}

/* 0x8002A5BC enemy_8002a5bc: AI word 27: becomes AI word 0 and runs EnemyAiSeek. */
void EnemyAiBecomeDefault(int32_t index)
{
    gdl_guest_frame(0x18);
    I16(EN_CREATURE(index) + EN_CR_AI) = 0;
    EnemyAiSeek(index);
    gdl_guest_frame_release();
}

/* 0x8002D58C enemy_8002d58c: AI word 9 runs the behaviour of AI word 0 (EnemyAiSeek). */
void EnemyAiAsDefault(int32_t index)
{
    gdl_guest_frame(0x18);
    EnemyAiSeek(index);
    gdl_guest_frame_release();
}

/* 0x8002EE98 enemy_8002ee98: one AI step of creature `index`: the velocity is
 * cleared and the behaviour of its AI word runs (an unknown word deletes the
 * creature).  Returns -1 while the creature is gone (state 0), else 0. */
int32_t EnemyThink(int32_t index)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr cr = EN_CREATURE(index);
    int32_t ai = I16(cr + EN_CR_AI);
    F32(cr + EN_CR_VEL_X) = 0.0f;
    F32(cr + EN_CR_VEL_X + 4) = 0.0f;
    F32(cr + EN_CR_VEL_Z) = 0.0f;
    gdl_guest_frame(0x18);
    switch ((uint32_t)ai < 32u ? ai : 25) {
    case 0: EnemyAiSeek(index); break;
    case 1: EnemyAiFacePlayer(index); break;
    case 2: EnemyAiWanderLeft(index); break;
    case 3: EnemyAiBackAway(index); break;
    case 4: EnemyAiWander(index); break;
    case 5: EnemyAiWallRight(index); break;
    case 6: EnemyAiWallLeft(index); break;
    case 7: EnemyAiChase(index); break;
    case 8: EnemyAiCollect(index); break;
    case 9: EnemyAiAsDefault(index); break;
    case 10: EnemyAiRoute(index); break;
    case 11: EnemyAiSpin(index); break;
    case 12: EnemyAiEmerge(index); break;
    case 13: EnemyListCheck(index); break;
    case 14: EnemyAiCircle(index); break;
    case 15: EnemyAiPatrol(index); break;
    case 16: EnemyAiStrikeRetreat(index); break;
    case 17: EnemyAiMeleeNow(index); break;
    case 18: EnemyAiFuse(index); break;
    case 19: EnemyAiAmbush(index); break;
    case 20: EnemyAiRunAway(index); break;
    case 21: EnemyAiFleePlayer(index); break;
    case 22: EnemyAiFollowRoute(index); break;
    case 23: EnemyAiMeleeDelay(index); break;
    case 24: EnemyAiFleeLeader(index); break;
    case 26: EnemyAiStrikeBack(index); break;
    case 27: EnemyAiBecomeDefault(index); break;
    case 28: EnemyAiMelee(index); break;
    case 29: EnemyAiMeleeKeep(index); break;
    case 30: EnemyAiSeekStrike(index); break;
    case 31: EnemyAiCharge(index); break;
    default: EnemyDelete(index); break; /* 25 and words outside 0..31 */
    }
    gdl_guest_frame_release();
    return I32(cr + EN_CR_STATE) != 0 ? 0 : -1;
}

/* 0x80030D50 enemy_80030d50 (no caller): cosine between creature i's facing
 * (its matrix row at +0x20, horizontal part) and the horizontal direction to
 * creature j, both normalised with VecNormalizeXZApprox. */
float EnemyFacingDot(int32_t i, int32_t j)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr a = EN_CREATURE(i), b = EN_CREATURE(j);
    float f[3], d[3];
    f[0] = F32(a + 0x20);
    f[1] = F32(a + 0x24);
    f[2] = F32(a + 0x28);
    VecNormalizeXZApprox(f);
    d[0] = F32(b + EN_CR_POS) - F32(a + EN_CR_POS);
    d[1] = F32(b + EN_CR_POS + 4) - F32(a + EN_CR_POS + 4);
    d[2] = F32(b + EN_CR_POS + 8) - F32(a + EN_CR_POS + 8);
    VecNormalizeXZApprox(d);
    float r = f[2] * d[2];
    return f[0] * d[0] + r;
}

/* 0x80030E2C enemy_80030e2c: turns the player to face `other` (another
 * player record), plus `offset`: the player's matrix (+0x10) is rotated about
 * y by the change of heading (from its forward row +0x28 / +0x30) and the new
 * heading is kept in +0x824. */
void PlayerFaceToward(gaddr player, gaddr other, float offset)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    float d[3];
    d[0] = F32(other + EN_PL_POS) - F32(player + EN_PL_POS);
    d[1] = F32(other + EN_PL_POS + 4) - F32(player + EN_PL_POS + 4);
    d[2] = F32(other + EN_PL_POS + 8) - F32(player + EN_PL_POS + 8);
    VecNormalize(d);
    float a = en_wrap(gdl_atan2f(d[0], d[2]) + offset);
    float b = gdl_atan2f(F32(player + 0x28), F32(player + 0x30));
    MatRotateY(en_wrap(a - b), GPTR(float, player + 0x10));
    F32(player + EN_PL_HEADING) = a;
}

int32_t PlayerOtherOnSolidTarget(int32_t index, gaddr target); /* 0x8001F4BC (player.c; player.h is not included with these headers) */

/* 0x80031D64 enemy_80031d64: the player stands on `obj` (an item, or 0): a
 * carrying object (node at +0x28, flag 0x1000) takes the player's node unless
 * another player already stands on a solid one (then the player keeps its old
 * object, is stopped horizontally and 1 is returned); without a carrying
 * object the node goes back under G_PLAYERS_NODE.  A change of object sets
 * animation flag 1. */
int32_t PlayerStandOn(gaddr player, gaddr obj, float *vel)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    int32_t blocked = 0;
    if (obj != 0 && U32(obj + EN_OBJ_NODE) != 0 && (U32(obj + EN_OBJ_FLAGS) & 0x1000u)) {
        if (PlayerOtherOnSolidTarget(I32(player + EN_PL_INDEX), obj) != 0)
            blocked = 1;
        else
            MBNodeReparent(U32(player + EN_PL_NODE), U32(obj + EN_OBJ_NODE));
    }
    gaddr g = blocked ? U32(player + EN_PL_GROUND) : obj;
    if (g == 0 || !(U32(g + EN_OBJ_FLAGS) & 0x1000u))
        MBNodeReparent(U32(player + EN_PL_NODE), U32(EN_PLAYERS_NODE));
    if (obj != U32(player + EN_PL_GROUND))
        U16(player + EN_PL_ANIM_FLAGS) = (uint16_t)(U16(player + EN_PL_ANIM_FLAGS) | 1u);
    U32(player + EN_PL_GROUND) = obj;
    if (blocked) {
        vel[0] = 0.0f;
        vel[2] = 0.0f;
    }
    return blocked;
}

/* 0x80033C38 enemy_80033c38: places the player's splash node (+0x620) at
 * `src` +0x24: above the water (+0x858 above +0x840) at the water surface +
 * 0.1 with the SPLASH texture, else at +0x840 with no texture override; the
 * node is shown (flag 2 cleared). */
void PlayerSplashPlace(gaddr player, gaddr src)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr n;
    if (F32(player + EN_PL_FLOOR_Y) < F32(player + EN_PL_WATER_Y)) {
        U32(U32(player + EN_PL_SPLASH) + 0x60) = U32(src + 0x24);
        U32(U32(player + EN_PL_SPLASH) + 0x64) = U32(src + 0x28);
        U32(U32(player + EN_PL_SPLASH) + 0x68) = U32(src + 0x2C);
        float y = F32(player + EN_PL_WATER_Y) + en_bits(0x3DCCCCCDu); /* + 0.1 */
        uint32_t tex = U32(EN_TEX_SPLASH);
        F32(U32(player + EN_PL_SPLASH) + 0x64) = y;
        n = U32(player + EN_PL_SPLASH);
        MBNodeSetTexOverride(n, -2, tex, 1);
    } else {
        U32(U32(player + EN_PL_SPLASH) + 0x60) = U32(src + 0x24);
        U32(U32(player + EN_PL_SPLASH) + 0x64) = U32(src + 0x28);
        U32(U32(player + EN_PL_SPLASH) + 0x68) = U32(src + 0x2C);
        U32(U32(player + EN_PL_SPLASH) + 0x64) = U32(player + EN_PL_FLOOR_Y);
        n = U32(player + EN_PL_SPLASH);
        MBNodeSetTexOverride(n, -1, 0, 1);
    }
    MBNodeClearFlags(U32(player + EN_PL_SPLASH), 2, 0);
}

/* 0x80028434 EnemyDebugDraw_helper_8434: one AI step of creature `index` from
 * the creature update: its age (+0x2B2) grows by the fields of this frame; a
 * creature with F258 above 50 and no flag +0x2B6 stays idle (-1); a change of
 * player (+0x252 against +0x250) resets its attacker slot; while the boss
 * camera holds (G_BCAM_HOLD) in a level (G_LEVEL_STATE >= 0) the creature is
 * deleted (-1); otherwise EnemyThink decides. */
int32_t EnemyThinkStep(int32_t index)
{
    gaddr cr = EN_CREATURE(index);
    int32_t r;
    gdl_guest_frame(0x18);
    I16(cr + EN_CR_B2B2) = (int16_t)(U16(cr + EN_CR_B2B2) + U16(EN_FIELDS));
    if (50.0f < F32(cr + EN_CR_F258) && I16(cr + EN_CR_H2B6) == 0) {
        gdl_guest_frame_release();
        return -1;
    }
    int32_t p2 = I16(cr + EN_CR_PLAYER_NEW);
    if (p2 >= 0 && I16(cr + EN_CR_PLAYER) != p2) {
        I32(cr + EN_CR_SLOT) = 0;
        I32(cr + EN_CR_SLOT_MAX) = 4;
    }
    if (I32(EN_KIND_D16C) >= 0 && I32(EN_BCAM_HOLD) != 0) {
        EnemyDelete(index);
        r = -1;
    } else {
        r = EnemyThink(index);
    }
    gdl_guest_frame_release();
    return r;
}

/* ---- round 4 (agent dc_enemy_w1): the placement test of a new creature ---- */

/* 0x80026618 enemy_80026618: may creature record `index` stand at `from` + `delta` (delta 0: at `from`)?  The
 * move from `from` to the target must not hit the level (CollTraceMove2 with the creature's radius): -1;
 * the target position goes into the record (+0x2C) and a vertical probe (0.1 radius, 4 above to 10 below,
 * kind 2) must find a floor within 6 units of `from`'s height: else -1; the floor height is stored (+0x30) and
 * the model node attached (WorldAttachPointA).  A player in the way (CreaturePlayerHit, all four) or another
 * creature (EnemyCreatureBlock, half the radius) gives 0; an item in the way (ItemTraceNearest, half the
 * radius) that is not the creature's generator item gives 0 when the creature touches it
 * (CreatureTouchItem); otherwise 1. */
int32_t EnemySpawnCheck(gaddr from, gaddr delta, int32_t index)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr cr = EN_CREATURE(index);
    float r = F32(cr + EN_CR_RADIUS), h = F32(cr + EN_CR_HEIGHT);
    gaddr frame = gdl_guest_frame(0x50);
    gaddr to = frame + 0x20;
    int32_t result;
    if (delta != 0) {
        F32(to) = F32(delta) + F32(from);
        F32(to + 4) = F32(delta + 4) + F32(from + 4);
        F32(to + 8) = F32(delta + 8) + F32(from + 8);
        uint32_t bits;
        __builtin_memcpy(&bits, &r, 4);
        if (CollTraceMove2(from, to, 0, bits) != 0) {
            gdl_guest_frame_release();
            return -1;
        }
    } else {
        F32(to) = F32(from);
        F32(to + 4) = F32(from + 4);
        F32(to + 8) = F32(from + 8);
    }
    F32(cr + EN_CR_POS) = F32(to);
    F32(cr + EN_CR_POS + 4) = F32(to + 4);
    F32(cr + EN_CR_POS + 8) = F32(to + 8);
    if (CollProbeVertical(to, 0, en_bits(0x3DCCCCCDu), 4.0f, -10.0f, 0, 2) == 0) {
        gdl_guest_frame_release();
        return -1;
    }
    float floor_y = F32(EN_PROBE_Y);
    float d = floor_y - F32(from + 4);
    if (6.0f < (d < 0.0f ? -d : d)) {
        gdl_guest_frame_release();
        return -1;
    }
    F32(cr + EN_CR_POS + 4) = floor_y;
    WorldAttachPointA(cr + EN_CR_NODE, cr + EN_CR_ATTACH);
    if (CreaturePlayerHit(index, 1, from, to, r, h) >= 0) {
        gdl_guest_frame_release();
        return 0;
    }
    r = r * 0.5f;
    if (EnemyCreatureBlock(index, from, to, 0, r, h, 0) >= 0) {
        gdl_guest_frame_release();
        return 0;
    }
    gaddr item = ItemTraceNearest(GPTR(const float, from), GPTR(const float, to), 0, r, 0);
    if (item == 0 || item == U32(cr + EN_CR_GENERATOR))
        result = 1;
    else
        result = CreatureTouchItem(-1, item) == 0 ? 1 : 0;
    gdl_guest_frame_release();
    return result;
}

/* 0x80026CFC enemy_80026cfc: the side step of a generated creature (GeneratorPlaceSideStep): EnemySpawnCheck at
 * `pos` raised by the creature's attachment height (+0x214).  -1 when the place is free; otherwise the creature
 * is taken away again (node and extra node hidden, state 0) and the result is 0. */
int32_t EnemySideStepCheck(int32_t index, gaddr pos)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr cr = EN_CREATURE(index);
    gaddr frame = gdl_guest_frame(0x28);
    gaddr at = frame + 0x10;
    F32(at) = F32(pos);
    F32(at + 4) = F32(pos + 4) + F32(cr + EN_CR_ATTACH + 4);
    F32(at + 8) = F32(pos + 8);
    int32_t r = EnemySpawnCheck(at, 0, index);
    int32_t result = -1;
    if (r <= 0) {
        MBNodeSetFlags(U32(cr + EN_CR_NODE), 2, 0);
        if (U32(cr + EN_CR_NODE_1BC) != 0)
            MBNodeSetFlags(U32(cr + EN_CR_NODE_1BC), 2, 0);
        I32(cr + EN_CR_STATE) = 0;
        result = 0;
    }
    gdl_guest_frame_release();
    return result;
}

/* 0x8002634C enemy_8002634c: a creature slot for a new creature of kind `kind`: the first free record (state 0)
 * ends the search at once.  Otherwise the record with the highest score is the one to give up: kind 0x1C
 * never, the distance to the players +0x258 (times 0.01 in states 10 and 8 and while it appears, plus 10000
 * for a record without the may-be-leader word +0x2B6 that is not appearing).  A new creature of kind below
 * 0x19 does not push out a record that has the +0x2B6 word (the search then fails with -1) unless `force`
 * is set; the picked record is deleted (EnemyDelete) and its distances reset to 1.  0x8021CD4C is set when the
 * record has the word. */
int32_t EnemySlotFind(uint32_t kind, int32_t force)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    int32_t best = 0, i, count = I32(EN_CREATURE_COUNT);
    int32_t flag = 1;
    float score = 0.0f;
    saved_width sw; /* s1 / s2 come back sign-extended iff EnemyDelete (it saves them) ran */
    saved_width_begin(&sw, 0x00060000u);
    for (i = 0; i < count; i++) {
        gaddr cr = EN_CREATURE(i);
        int32_t state = I32(cr + EN_CR_STATE);
        if (state == 0) {
            saved_width_end(&sw);
            return i;
        }
        if (I32(cr + EN_CR_KIND) == 0x1C)
            continue;
        float f = F32(cr + EN_CR_F258);
        int32_t h = I16(cr + EN_CR_H2B6);
        if (state == 10)
            f = f * en_bits(0x3C23D70Au); /* 0.01 */
        else if (state == 8)
            f = f * en_bits(0x3C23D70Au);
        else if (I16(cr + EN_CR_EMERGE) == 0) {
            if (h == 0)
                f = f + en_bits(0x461C4000u); /* 10000 */
        } else
            f = f * en_bits(0x3C23D70Au);
        if (score < f) {
            score = f;
            best = i;
            flag = h;
        }
    }
    if (flag != 0)
        I32(EN_SLOT_FULL) = 1;
    if (kind < 0x19u && force == 0 && flag != 0) {
        saved_width_end(&sw);
        return -1;
    }
    EnemyDelete(best);
    saved_width_sext(&sw, 0x00060000u);
    saved_width_end(&sw);
    F32(EN_CREATURE(best) + EN_CR_PLAYER_DIST) = 1.0f;
    F32(EN_CREATURE(best) + EN_CR_F258) = 1.0f;
    return best;
}

/* the hit push (+0x284 x, +0x288 y, +0x28C z) times `scale` is added to the acceleration (+0x240..), the creature
 * turns to face along it (atan2 of x and z plus pi, one step of 2 pi back into range) and the push is cleared */
static void en_hit_push(gaddr cr, float scale)
{
    F32(cr + EN_CR_ACCEL) = F32(cr + EN_CR_PUSH) * scale + F32(cr + EN_CR_ACCEL);
    F32(cr + EN_CR_ACCEL + 8) = F32(cr + EN_CR_PUSH + 8) * scale + F32(cr + EN_CR_ACCEL + 8);
    F32(cr + EN_CR_ACCEL + 4) = F32(cr + EN_CR_PUSH + 4) * scale + F32(cr + EN_CR_ACCEL + 4);
    float a = gdl_atan2f(F32(cr + EN_CR_PUSH), F32(cr + EN_CR_PUSH + 8)) + EN_PI_F;
    F32(cr + EN_CR_YAW_WANT) = a;
    if (EN_PI_F < a)
        a = a - EN_TWO_PI_F;
    else if (a <= EN_NEG_PI_F)
        a = a + EN_TWO_PI_F;
    F32(cr + EN_CR_YAW_WANT) = a;
    U32(cr + EN_CR_PUSH) = 0;
    U32(cr + EN_CR_PUSH + 4) = 0;
    U32(cr + EN_CR_PUSH + 8) = 0;
}

/* 0x80028170 enemy_80028170: the reaction of a creature to the damage it took (the damage total +0x27C, the
 * damage flags +0x280 and the hit push +0x284..0x28C that 0x80027220 left).  Nothing for a creature of the
 * level kind or while the damage total is 1 or less.  Hard hits (flags 0x10060, or flags 0x200 with a total
 * above 10) request action 0x1D (the fall), the push moves the creature's acceleration (+0x240..) by 40 times
 * the push (20 for a tall creature or kind 0x1C, 2 for kind 0x1A, none for kind 0x15; kind 0x1A also sets
 * +0x2F8) and turns it to face along the push (atan2, plus pi, one wrap); a flag-0x10 hit that is not hard
 * requests action 0x1C and pushes by 8.  Everything else only requests action 0x1C (kind 0x1A and 0x15 with
 * flag 0x10 set +0x2F8 instead).  Damage total and flags are cleared; a creature with no life left falls
 * (action 0x1D), one that lives flashes (FlashStateInit on +0x1C4). */
void EnemyHitReact(gaddr cr)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    uint32_t flags;
    if (I32(cr) == I32(EN_KIND_D16C))
        return;
    if (!(1.0f < F32(cr + EN_CR_DAMAGE_TOTAL)))
        return;
    flags = U32(cr + EN_CR_DAMAGE_FLAGS);
    if ((flags & 0x10060u) != 0 || (10.0f < F32(cr + EN_CR_DAMAGE_TOTAL) && (flags & 0x200u) != 0)) {
        float scale;
        EnemyActionRequest(cr, 0x1D);
        if (I32(cr) == 0x1A)
            I32(cr + EN_CR_AI_MODE) = 1;
        if (I32(cr) == 0x15)
            scale = 0.0f;
        else if (!(F32(cr + EN_CR_HEIGHT) <= 2.0f) || I32(cr) == 0x1C)
            scale = I32(cr) == 0x1A ? 2.0f : 20.0f;
        else
            scale = 40.0f;
        en_hit_push(cr, scale);
    } else if ((flags & 0x10u) == 0) {
        if (I32(cr) != 0x1A)
            EnemyActionRequest(cr, 0x1C);
        else
            I32(cr + EN_CR_AI_MODE) = 1;
    } else if (I32(cr) == 0x1A || I32(cr) == 0x15) {
        I32(cr + EN_CR_AI_MODE) = 1;
    } else {
        EnemyActionRequest(cr, 0x1C);
        en_hit_push(cr, 8.0f);
    }
    U32(cr + EN_CR_DAMAGE_FLAGS) = 0;
    F32(cr + EN_CR_DAMAGE_TOTAL) = 0.0f;
    if (F32(cr + EN_CR_W1E4) <= 0.0f)
        EnemyActionRequest(cr, 0x1D);
    else
        FlashStateInit(GPTR(FlashState, cr + EN_CR_FLASH), I32(EN_FLASH_BASE), 1, 1.0f, 1);
}

/* 0x80025EE4 enemy_80025ee4: resets the fields of creature record `index` for a new creature of its kind (+0x00,
 * set by the caller): life state, links and chains (-1), cooldowns, the velocity, accelerations and push, the
 * hit counters, the AI words (`ai` 1 becomes 0, 10 becomes 7; a word of 0x20 or more is replaced by the kind's
 * own, table 0x80153CB4), and from the kind's tables (0x80153444 half height, 0x801534BC radius, 0x80153624
 * reciprocal, 0x80153714, 0x80153D2C, 0x80153DA4) its size and speeds.  `band_arg` goes to EnemyTypeBand (the
 * hits word +0x1EA); EnemyAiReset runs for the new AI word, then +0xA4 is EnemyTypeValue of the life +0x1E4. */
void EnemyRecordInit(int32_t index, float band_arg, int32_t ai)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr cr = EN_CREATURE(index);
    uint32_t i;
    U32(cr + 0x1C4) = 0;
    U32(cr + 0x31C) = 0xFFFFFFFFu;
    U32(cr + 0x318) = 0xFFFFFFFFu;
    U32(cr + 0x0B4) = 0;
    U32(cr + 0x1EC) = 0;
    U32(cr + 0x1F0) = 0;
    U16(cr + 0x252) = 0xFFFFu;
    U16(cr + 0x250) = 0xFFFFu;
    F32(cr + 0x254) = 1.0f;
    F32(cr + 0x258) = 1.0f;
    F32(cr + 0x220) = F32(EN_KIND_HALF_HEIGHT + 4u * (uint32_t)I32(cr)) * 0.5f;
    U16(cr + 0x1DE) = 0;
    U32(cr + 0x260) = 0xFFFFFFFFu;
    U32(cr + 0x264) = 0xFFFFFFFFu;
    U32(cr + 0x268) = 0;
    U32(cr + 0x274) = 0;
    U32(cr + 0x340) = 0;
    U16(cr + 0x2A8) = 0xFFFFu;
    U16(cr + 0x2AA) = 0;
    U32(cr + 0x2AC) = 0;
    U32(cr + 0x27C) = 0;
    U32(cr + 0x280) = 0;
    U32(cr + 0x21C) = U32(EN_KIND_RADIUS + 4u * (uint32_t)I32(cr));
    for (i = 0; i < 5; i++)
        U32(cr + 0x290 + 4u * i) = 0;
    U32(cr + 0x284) = 0;
    U32(cr + 0x288) = 0;
    U32(cr + 0x28C) = 0;
    U32(cr + 0x240) = 0;
    U32(cr + 0x244) = 0;
    U32(cr + 0x248) = 0;
    U32(cr + 0x24C) = 0;
    U32(cr + 0x26C) = 0;
    U32(cr + 0x364) = 0xFFFFFFFFu;
    U16(cr + 0x1E0) = 0;
    U32(cr + 0x35C) = 0;
    U16(cr + 0x1E8) = 0;
    U16(cr + 0x1EA) = (uint16_t)EnemyTypeBand(I32(cr), band_arg);
    if (ai == 1)
        ai = 0;
    if (ai == 10)
        ai = 7;
    U16(cr + 0x1E2) = 0;
    U16(cr + 0x2F4) = 0;
    U16(cr + 0x2F2) = 0;
    U32(cr + 0x2FC) = 0;
    U32(cr + 0x2F8) = 0;
    U32(cr + 0x304) = 0;
    U32(cr + 0x300) = 0;
    U16(cr + 0x2BA) = 0;
    U32(cr + 0x30C) = 0;
    F32(cr + 0x2E8) = en_bits(0xC479F99Au);
    F32(cr + 0x2E4) = 0.0f;
    F32(cr + 0x2E0) = 0.0f;
    if ((uint32_t)ai < 0x20u)
        U16(cr + 0x2EC) = (uint16_t)ai;
    else
        U16(cr + 0x2EC) = U16(EN_KIND_AI + 4u * (uint32_t)I32(cr));
    U16(cr + 0x2EE) = U16(cr + 0x2EC);
    U16(cr + 0x2F0) = U16(cr + 0x2EC);
    EnemyAiReset(index);
    F32(cr + 0x0A0) = 1.0f / F32(EN_KIND_RECIP + 4u * (uint32_t)I32(cr));
    F32(cr + 0x0A4) = EnemyTypeValue(I32(cr), F32(cr + 0x1E4));
    F32(cr + 0x0A8) = F32(EN_KIND_A8 + 4u * (uint32_t)I32(cr));
    U32(cr + 0x0AC) = U32(EN_KIND_AC + 4u * (uint32_t)I32(cr));
    U32(cr + 0x0B0) = U32(EN_KIND_B0 + 4u * (uint32_t)I32(cr));
}

/* ---- creature attack resolution (0x80027CD0) ---- */
#define FN_EN_SOUND_HIT 0x8004A458u      /* GameSound8004A458(creature): the sound of a light attack */
#define FN_EN_SOUND_CLAW 0x80049864u     /* GameSound80049864(player, kind, flag): the sound of a hit on a player */
#define FN_EN_PLAYER_DAMAGE_U 0x8001EC5Cu /* PlayerDamage(player, float amount, sound, flags, push) */

/* where a ranged attack of creature `cr` aims: the centre of its player (+0x250), or 20 units ahead of the
 * creature along its facing (+0x228) when it has none.  The original inlines this twice; `pc` is the address of
 * the first of the two MADD.S of that copy (the second is 0x14 after it). */
static void en_attack_target(gaddr cr, gaddr tgt, uint32_t pc)
{
    int32_t p = I16(cr + EN_CR_PLAYER);
    if (p >= 0) {
        gaddr pl = EN_PLAYER(p);
        F32(tgt) = F32(pl + EN_PL_CENTRE);
        F32(tgt + 4) = F32(pl + EN_PL_CENTRE + 4);
        F32(tgt + 8) = F32(pl + EN_PL_CENTRE + 8);
    } else {
        F32(tgt) = F32(cr + EN_CR_FX_POS);
        F32(tgt + 4) = F32(cr + EN_CR_FX_POS + 4);
        F32(tgt + 8) = F32(cr + EN_CR_FX_POS + 8);
        float k = 20.0f;
        F32(tgt) = gfp_madd(gdl_sinf(F32(cr + EN_CR_YAW)), k, F32(tgt), pc);
        F32(tgt + 8) = gfp_madd(gdl_cosf(F32(cr + EN_CR_YAW)), k, F32(tgt + 8), pc + 0x14u);
    }
}

/* 0x80027CD0 enemy_80027cd0: resolves the attack bits (+0x2AC) a creature's animation raised.  Ranged attacks
 * (bits 0..3 of kinds 0x1C .. 0x1E, bit 1 of AI 0x1F) fire at the player's centre (EnemyFireMissile) when the
 * creature has no player to hit directly (+0x260 < 0); a melee attack (bits 0..3 with a player struck +0x2A8)
 * hurts that player when it is in play (state 1): the damage +0xA4 (1.5 times with bit 2, half in the first
 * field of the game clock 0x8021CC04 < 1) with flags 0x10 (20 or more) / 0x20 (kind 0x1A) / 0x40000000 (below
 * 2 high or in the slow game); light attacks make the creature's own sound (kinds 0..., 2, 8, 0xB, or low ones
 * other than 0x1C) or the claw sound (kinds 4, 5, 10) and hurt without a push; the others push the player
 * away (PlayerDamage with the flat-normalised direction).  The hit word 0x8021CC68 is set and +0x2AA counted.
 * Bit 4 fires a ranged attack at the end and asks the AI for mode 1 (+0x2F8). */
void EnemyAttackResolve(gaddr cr)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x50);
    gaddr tgt = frame + 0x28, vec = frame + 0x18;
    uint32_t dflags = 0;
    uint32_t ai = U16(cr + EN_CR_AI);
    if ((((uint16_t)(ai - 0x1C) < 3u && (U32(cr + EN_CR_ATTACK) & 0xFu) != 0) ||
         ((int16_t)ai == 0x1F && (U32(cr + EN_CR_ATTACK) & 2u) != 0)) &&
        I32(cr + EN_CR_GOAL_PLAYER) < 0) {
        en_attack_target(cr, tgt, 0x80027DFCu);
        EnemyFireMissile(cr, tgt, cr + EN_CR_FX_POS);
        U32(cr + EN_CR_ATTACK) = U32(cr + EN_CR_ATTACK) & ~0xFu;
    }
    int32_t hit = I16(cr + EN_CR_HIT_PLAYER);
    if (hit >= 0) {
        uint32_t atk = U32(cr + EN_CR_ATTACK);
        if ((atk & 0xFu) != 0) {
            gaddr pl = EN_PLAYER(hit);
            if (I32(pl + EN_PL_STATE) == 1) {
                float amount = F32(cr + EN_CR_STRENGTH);
                uint32_t sound = 1;
                if ((atk & 2u) != 0)
                    amount = gfp_mul(amount, 1.5f, 0x80027EA0u);
                if (gfp_lt(F32(EN_GAME_CLOCK), 1.0f, 0x80027EB0u)) {
                    dflags |= 0x40000000u;
                    amount = gfp_mul(amount, 0.5f, 0x80027ECCu);
                } else if (I32(cr) == 0x1A) {
                    dflags |= 0x20u;
                } else if (gfp_le(20.0f, amount, 0x80027EF0u)) {
                    dflags |= 0x10u;
                }
                int small = gfp_le(F32(cr + EN_CR_HEIGHT), 2.0f, 0x80027F08u);
                if (small)
                    dflags |= 0x40000000u;
                gdl_guest_regs g = { 0 };
                g.a[0] = (uint32_t)(int32_t)(int16_t)I16(cr + EN_CR_HIT_PLAYER);
                __builtin_memcpy(&g.a[1], &amount, 4);
                g.a[3] = dflags;
                g.stack_words = 1;
                if ((dflags & 0x30u) == 0) {
                    int32_t kind = I32(cr);
                    if ((small && kind != 0x1C) || kind == 2 || kind == 8 || kind == 0xB) {
                        gdl_call_i4(FN_EN_SOUND_HIT, cr, 0, 0, 0);
                        sound = 0;
                    } else if ((uint32_t)(kind - 4) < 2u || kind == 10) {
                        gdl_call_i4(FN_EN_SOUND_CLAW, (uint32_t)(int32_t)I16(cr + EN_CR_HIT_PLAYER),
                                    I16(cr + EN_CR_HITS) < 2 ? 4u : 3u, 1, 0);
                        sound = 0;
                    }
                    g.a[0] = (uint32_t)(int32_t)I16(cr + EN_CR_HIT_PLAYER);
                    g.a[2] = sound;
                    g.stack[0] = 0;
                } else {
                    F32(vec) = gfp_sub(F32(pl + EN_PL_CENTRE), F32(cr + EN_CR_FX_POS), 0x80027F2Cu);
                    float dy = gfp_sub(F32(pl + EN_PL_CENTRE + 4), F32(cr + EN_CR_FX_POS + 4), 0x80027F3Cu);
                    F32(vec + 4) = dy;
                    F32(vec + 8) = gfp_sub(F32(pl + EN_PL_CENTRE + 8), F32(cr + EN_CR_FX_POS + 8), 0x80027F4Cu);
                    F32(vec + 4) = -dy;
                    VecNormalizeApprox(GPTR(float, vec));
                    g.a[2] = 1;
                    g.stack[0] = vec;
                }
                gdl_guest_call(FN_EN_PLAYER_DAMAGE_U, &g);
                I32(EN_HIT_WORD) = 1;
                U16(cr + EN_CR_HIT_COUNT) = (uint16_t)(U16(cr + EN_CR_HIT_COUNT) + 1u);
                U32(cr + EN_CR_ATTACK) = U32(cr + EN_CR_ATTACK) & ~0xFu;
            }
            I16(cr + EN_CR_HIT_PLAYER) = (int16_t)-1;
        }
    }
    if ((U32(cr + EN_CR_ATTACK) & 0x10u) != 0) {
        en_attack_target(cr, tgt, 0x80028114u);
        EnemyFireMissile(cr, tgt, cr + EN_CR_FX_POS);
        I32(cr + EN_CR_AI_MODE) = 1;
        U32(cr + EN_CR_ATTACK) = U32(cr + EN_CR_ATTACK) & ~0x10u;
    }
    gdl_guest_frame_release();
}

/* ---- creature damage (0x80027220) ---- */
void DamageAdjust(float *amount, uint32_t *flags, uint32_t armour, float resist); /* 0x8008D234 (missiles.c) */
gaddr ItemAddByName(int32_t type, int32_t subtype, gaddr name, gaddr matrix);       /* 0x8003D50C (items.c) */
void MBNodeSetBrightness(gaddr node, int16_t brightness, int32_t recurse);          /* 0x800AC5F8 (tree.c) */
int32_t PlayerXpGain(int32_t index, int32_t amount, int32_t kind);                  /* 0x80021D38 (player.c) */
int32_t EffectStartHit(gaddr pos, uint32_t element, int32_t dying, int32_t target_kind, float scale); /* 0x80074864 (effects.c) */
void MatCopy3x4(const float *src, float *dst);                                      /* 0x800C61B8 */
void WorldAttachPoints(gaddr ctx, gaddr a, gaddr b);                                /* 0x8004E608 */
int32_t HelpMessageShow(int32_t msg, int32_t player, gaddr pos);                    /* 0x8008B014 */
#define FN_EN_SOUND_D_8A6BC 0x8004A6BCu  /* GameSound8004A6BC(kind, pos): a 0x1B creature is hurt */
#define FN_EN_SOUND_D_47BB4 0x80047BB4u  /* GameSound80047BB4(pos): a 0x1B creature gets up */
#define FN_EN_SOUND_D_47C0C 0x80047C0Cu  /* GameSound80047C0C(pos): a creature dies */
#define FN_EN_SOUND_D_4A514 0x8004A514u  /* GameSound8004A514(creature, sound): death cry */
#define FN_EN_SOUND_D_4A5D0 0x8004A5D0u  /* GameSound8004A5D0(creature, sound): hurt cry */
#define FN_EN_SOUND_D_4A7B0 0x8004A7B0u  /* GameSound8004A7B0(creature): fuse creature dies */
#define STR_EN_KEY 0x801283A0u           /* "KEY" */
#define EN_DEATH_FX_FLASH_A 0x8021CF78u  /* int32 [C]: flash base of a dying kind 0x1A */
#define EN_DEATH_FX_FLASH_B 0x8021CF8Cu  /* int32 [C]: flash base of a dying kind 0xB / 5 */
#define EN_DEATH_FX_FLASH_TABLE 0x8022FE90u /* int32[16] [C]: flash base by element (flags & 0xF) */

/* 0x80027220 enemy_80027220: creature `cr` takes `amount_in` damage from player `attacker` (-1: none, below -1: not a
 * player) with element flags `flags_in` (`push` is added to the record push, `from` is where the hit came from, `sound`
 * 0 for silent).  Returns -1 for a creature that cannot be hurt (state 9 / 10, kind 0x1C), 0 when it lives, 1 when it
 * dies.  Kind 0x1B (the sleeping dead): flag 0x200 kills at once, state 8 counts +0x2B0 down and gets up (model rebuilt),
 * else it takes one point of life (an attacker with flag 0x80000 gains experience).  Others: DamageAdjust by element and
 * armour (+0xB0, +0xA8), double damage in the first second, the total +0x27C, the damage flags +0x280 and the push +0x284
 * are kept for EnemyHitReact; kind 0x1A is hurt less with 2 or more players (0.5 / 0.75) and by a strong attacker (+0x8C0
 * above 2 / 1.5); life +0x1E4 drops by the amount (10000 in damage mode 3), +0xA4 is recomputed; a generator's flags
 * follow AI 0xC and 0xF.  A creature that survives hears its hurt cry and shows the hit effect (not for flag 0x1000000
 * or the level kind); one that dies is killed (EnemyKill) with the death cry, the kill counted for the attacker, its
 * flash and brightness, the hit effect, and an item "KEY" at its place when it carried one (+0x1E2).  The amount and
 * the flags live in the caller's argument home slots (frame + 0x7C / + 0x84), as DamageAdjust changes them there. */
int32_t EnemyDamage(gaddr cr, float amount_in, int32_t attacker, uint32_t flags_in, gaddr from, gaddr push, int32_t sound)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x78);
    gaddr a_amount = frame + 0x7C, a_flags = frame + 0x84;
    gaddr pos = frame + 0x18, mat = frame + 0x28;
    float life0 = F32(cr + EN_CR_W1E4);
    F32(a_amount) = amount_in;
    U32(a_flags) = flags_in;
    if (I32(cr + EN_CR_STATE) == 9 || I32(cr + EN_CR_STATE) == 10 || I32(cr) == 0x1C) {
        gdl_guest_frame_release();
        return -1;
    }
    if (attacker >= 0)
        I32(EN_HIT_WORD) = 1;
    if (I32(cr) == 0x1B) {
        if ((U32(a_flags) & 0x200u) != 0) {
            F32(cr + EN_CR_W1E4) = 0.0f;
        } else if (I32(cr + EN_CR_STATE) == 8) {
            if (sound != 0)
                gdl_call_i4(FN_EN_SOUND_D_8A6BC, 0x1B, cr + EN_CR_POS, 0, 0);
            U16(cr + 0x2B0) = (uint16_t)(U16(cr + 0x2B0) - 1u);
            if ((int32_t)((uint32_t)U16(cr + 0x2B0) << 16) > 0) {
                gdl_guest_frame_release();
                return 0;
            }
            I32(cr + EN_CR_STATE) = 1;
            if (sound != 0)
                gdl_call_i4(FN_EN_SOUND_D_47BB4, cr + EN_CR_POS, 0, 0, 0);
            MatCopy3x4(GPTR(const float, cr + EN_CR_MATRIX), GPTR(float, mat));
            EnemyModelBuild(cr, I32(cr), 1);
            MatCopy3x4(GPTR(const float, mat), GPTR(float, cr + EN_CR_MATRIX));
            WorldAttachToNode(cr + EN_CR_NODE);
            WorldAttachPoints(cr + EN_CR_NODE, cr + 0x210, cr + 0x204);
            MBNodeClearFlags(U32(cr + EN_CR_NODE), 2, 0);
            if (attacker >= 0)
                I32(EN_PLAYER(attacker) + 0x7AC) = I32(EN_PLAYER(attacker) + 0x7AC) + 1;
            gdl_guest_frame_release();
            return 0;
        } else if (attacker >= 0 && (U32(EN_PLAYER(attacker) + 0xF8) & 0x80000u) != 0) {
            F32(cr + EN_CR_W1E4) = gfp_sub(F32(cr + EN_CR_W1E4), 1.0f, 0x800273ECu);
            PlayerXpGain(attacker, 1, -2);
        } else {
            F32(cr + EN_CR_W1E4) = gfp_sub(F32(cr + EN_CR_W1E4), 1.0f, 0x80027414u);
            if (attacker >= 0)
                HelpMessageShow(0, attacker, EN_PLAYER(attacker) + EN_PL_MSG_POS);
        }
        if (!gfp_le(F32(cr + EN_CR_W1E4), 0.0f, 0x80027460u)) {
            gdl_guest_frame_release();
            return 0;
        }
        if (sound != 0)
            gdl_call_i4(FN_EN_SOUND_D_47C0C, cr + EN_CR_POS, 0, 0, 0);
        EnemyKill(cr, attacker);
        if (attacker >= 0)
            I32(EN_PLAYER(attacker) + 0x1CC) = I32(EN_PLAYER(attacker) + 0x1CC) + 1;
        gdl_guest_frame_release();
        return 1;
    }
    I16(cr + 0x2B2) = 0;
    DamageAdjust(GPTR(float, a_amount), GPTR(uint32_t, a_flags), U32(cr + 0xB0), F32(cr + 0xA8));
    if (gfp_lt(F32(EN_GAME_CLOCK), 1.0f, 0x800274B4u))
        F32(a_amount) = gfp_add(F32(a_amount), F32(a_amount), 0x800274C4u);
    F32(cr + EN_CR_DAMAGE_TOTAL) = gfp_add(F32(cr + EN_CR_DAMAGE_TOTAL), F32(a_amount), 0x800274D4u);
    if ((U32(a_flags) & 0xFu) != 0)
        U32(cr + EN_CR_DAMAGE_FLAGS) = U32(cr + EN_CR_DAMAGE_FLAGS) & ~0xFu;
    U32(cr + EN_CR_DAMAGE_FLAGS) = U32(cr + EN_CR_DAMAGE_FLAGS) | U32(a_flags);
    if (push != 0) {
        F32(cr + EN_CR_PUSH) = gfp_add(F32(push), F32(cr + EN_CR_PUSH), 0x80027514u);
        F32(cr + EN_CR_PUSH + 4) = gfp_add(F32(push + 4), F32(cr + EN_CR_PUSH + 4), 0x80027524u);
        F32(cr + EN_CR_PUSH + 8) = gfp_add(F32(push + 8), F32(cr + EN_CR_PUSH + 8), 0x80027534u);
    }
    F32(pos) = F32(cr + EN_CR_FUSE_POS);
    F32(pos + 4) = F32(cr + EN_CR_FUSE_POS + 4);
    F32(pos + 8) = F32(cr + EN_CR_FUSE_POS + 8);
    if (I32(cr) == 0x1A) {
        int32_t players = I32(EN_PLAYER_COUNT);
        if (!(players < 3)) {
            F32(a_amount) = gfp_mul(F32(a_amount), 0.75f, 0x80027584u);
        } else if (!(players < 2)) {
            F32(a_amount) = gfp_mul(F32(a_amount), 0.5f, 0x8002759Cu);
        }
        if (attacker >= 0) {
            float f = F32(EN_PLAYER(attacker) + EN_PL_F8C0);
            if (gfp_lt(2.0f, f, 0x800275DCu))
                F32(a_amount) = gfp_mul(F32(a_amount), 0.5f, 0x800275F8u);
            else if (gfp_lt(1.5f, f, 0x80027604u))
                F32(a_amount) = gfp_mul(F32(a_amount), 0.75f, 0x8002761Cu);
        }
    }
    if (gfp_le(F32(a_amount), 0.0f, 0x8002762Cu))
        sound = 0;
    else
        U16(cr + 0x1E8) = (uint16_t)(U16(cr + 0x1E8) + 1u);
    {
        float life = F32(cr + EN_CR_W1E4);
        life = I32(EN_DAMAGE_MODE) == 3 ? gfp_sub(life, en_bits(0x461C4000u), 0x8002766Cu) : gfp_sub(life, F32(a_amount), 0x80027674u);
        F32(cr + EN_CR_W1E4) = life;
        F32(cr + EN_CR_STRENGTH) = EnemyTypeValue(I32(cr), life);
    }
    if ((int16_t)I16(cr + EN_CR_AI) == 0xC && I16(cr + EN_CR_STAGE) < 2 && U32(cr + EN_CR_GENERATOR) != 0) {
        U16(U32(cr + EN_CR_GENERATOR) + 0xCE) = 7;
        GVAR(uint8_t, U32(cr + EN_CR_GENERATOR) + 0xC8) = 3;
    } else if ((int16_t)I16(cr + EN_CR_AI) == 0xF && U32(cr + EN_CR_GENERATOR) != 0) {
        GVAR(uint8_t, U32(cr + EN_CR_GENERATOR) + 0xCB) = 0;
    }
    if (!gfp_le(F32(cr + EN_CR_W1E4), 0.0f, 0x800276ECu)) {
        if (sound != 0)
            gdl_call_i4(FN_EN_SOUND_D_4A5D0, cr, (uint32_t)sound, 0, 0);
        if ((U32(a_flags) & 0x1000000u) != 0 || I32(cr) == I32(EN_KIND_D16C)) {
            gdl_guest_frame_release();
            return 0;
        }
        if (from != 0 && gfp_le(4.0f, F32(cr + EN_CR_HEIGHT), 0x80027978u)) {
            F32(pos) = F32(from);
            F32(pos + 4) = F32(from + 4);
            F32(pos + 8) = F32(from + 8);
        }
        EffectStartHit(pos, U32(a_flags), 0, I32(cr), F32(cr + EN_CR_HEIGHT));
        gdl_guest_frame_release();
        return 0;
    }
    if (I32(cr) == I32(EN_KIND_D16C)) {
        if (!gfp_lt(0.0f, life0, 0x80027708u)) {
            gdl_guest_frame_release();
            return 1;
        }
    } else {
        if (sound != 0) {
            if ((int16_t)I16(cr + EN_CR_AI) == 0x12)
                gdl_call_i4(FN_EN_SOUND_D_4A7B0, cr, 0, 0, 0);
            gdl_call_i4(FN_EN_SOUND_D_4A514, cr, (uint32_t)sound, 0, 0);
        }
        EnemyKill(cr, attacker);
        if (attacker >= 0)
            I32(EN_PLAYER(attacker) + 0x1CC) = I32(EN_PLAYER(attacker) + 0x1CC) + 1;
        if (attacker >= -1) {
            if (U32(cr + EN_CR_NODE) != 0) {
                uint32_t fl = U32(a_flags);
                if (I32(cr) == 0x1A && (fl & 0xFu) == 0) {
                    FlashStateInit(GPTR(FlashState, cr + EN_CR_FLASH), I32(EN_DEATH_FX_FLASH_A), 0xF, 0.5f, 0);
                } else if (I32(cr) == 0xB && (fl & 0xFu) == 0) {
                    FlashStateInit(GPTR(FlashState, cr + EN_CR_FLASH), I32(EN_DEATH_FX_FLASH_B), 0xA, 0.5f, 0);
                } else if (I32(cr) == 5 && (fl & 0xFu) == 0) {
                    FlashStateInit(GPTR(FlashState, cr + EN_CR_FLASH), I32(EN_DEATH_FX_FLASH_B), 0xA, 0.5f, 0);
                } else if (gfp_lt(2.0f, F32(cr + EN_CR_HEIGHT), 0x80027880u)) {
                    FlashStateInit(GPTR(FlashState, cr + EN_CR_FLASH), I32(EN_DEATH_FX_FLASH_TABLE + 4u * (fl & 0xFu)), 0xA, 0.5f, 0);
                }
                MBNodeSetBrightness(U32(cr + EN_CR_NODE), 0x3E7, 1);
            }
            if ((U32(a_flags) & 0x1000000u) == 0 && I32(cr) != I32(EN_KIND_D16C))
                EffectStartHit(pos, U32(a_flags), 1, I32(cr), F32(cr + EN_CR_HEIGHT));
        }
        if (I16(cr + 0x1E2) != 0)
            ItemAddByName(1, 2, STR_EN_KEY, cr + EN_CR_MATRIX);
        gdl_guest_frame_release();
        return 1;
    }
    if (attacker >= 0)
        I32(EN_PLAYER(attacker) + 0x1CC) = I32(EN_PLAYER(attacker) + 0x1CC) + 1;
    gdl_guest_frame_release();
    return 1;
}
