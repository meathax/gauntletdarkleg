/* Module "enemy" (0x800255D8 .. 0x80033D14), round 3: the creature AI
 * behaviours that round 2 left as original code (EnemyThink jump table
 * 0x80128540).  Attack behaviours (melee, charge), fleeing, holding and the
 * special words (generator, spin).  See enemy.h. */
#include "gdl_fp.h"
#include "game/enemy.h"
#include "game/camera.h"    /* HeadingTo */
#include "game/texmod.h"    /* EnemyActionRequest */
#include "game/world.h"     /* WorldAttachPointA */
#include "math/gdl_math.h"  /* RandInt, MatFromAngles, MatCopy3x3, ApproxLength2D */
#include "game/level_logic.h" /* MilestoneNearest, MilestoneFindNext, CreatureFindObject */
#include "game/items.h"     /* MilestoneGetPos */
#include "libm/gdl_libm.h"  /* gdl_sinf, gdl_cosf, gdl_sqrtf */

#define I32(a) GVAR(int32_t, a)
#define U32(a) GVAR(uint32_t, a)
#define I16(a) GVAR(int16_t, a)
#define U16(a) GVAR(uint16_t, a)
#define F32(a) GVAR(float, a)

static inline float en_bits(uint32_t u) { float f; __builtin_memcpy(&f, &u, 4); return f; }
#define EN_PI_F en_bits(0x40490FDBu)     /* pi */
#define EN_NEG_PI_F en_bits(0xC0490FDBu) /* -pi */
#define EN_TWO_PI_F en_bits(0x40C90FDBu) /* 2 pi */
#define EN_HALF_PI_F en_bits(0x3FC90FDBu) /* pi / 2 */

/* (-pi, pi] by one step of 2 pi */
static float ai_wrap(float a)
{
    if (EN_PI_F < a)
        return a - EN_TWO_PI_F;
    if (a <= EN_NEG_PI_F)
        return a + EN_TWO_PI_F;
    return a;
}

/* the AI word changed since the last reset */
static void ai_reset_if_new(gaddr cr, int32_t index)
{
    if (I16(cr + EN_CR_AI) != I16(cr + EN_CR_AI_PREV))
        EnemyAiReset(index);
}

/* switches to AI word `ai` and thinks again at once */
static void ai_rethink(gaddr cr, int32_t index, int32_t ai)
{
    I16(cr + EN_CR_AI) = (int16_t)ai;
    EnemyThink(index);
}

/* turns to the wanted yaw and moves (the tail of most behaviours) */
static void ai_turn_move(gaddr cr, int32_t index)
{
    F32(cr + EN_CR_YAW) = EnemyTurnToWant(cr);
    EnemyMove(index);
}

/* ---- melee attacks: AI words 28, 23, 17 ---- */

/* the creature's player is in reach of a melee attack: the creature may attack
 * (+0x2B8), its distance to the player (+0x258) is at most 50, or 20 + 10 x the
 * player's +0x8C0 when that is at most 3, and it stands between 3 below and
 * 6 above the player's feet.  `p` is the player index (not negative). */
static int ai_melee_reach(gaddr cr, int32_t p)
{
    gaddr pl = EN_PLAYER(p);
    float dy = F32(cr + EN_CR_POS + 4) - F32(pl + EN_PL_POS + 4);
    float size = F32(pl + EN_PL_F8C0);
    float reach = 50.0f;
    if (!(3.0f < size))
        reach = size * 10.0f + 20.0f;
    if (I16(cr + EN_CR_H2B8) == 0)
        return 0;
    if (!(F32(cr + EN_CR_F258) <= reach))
        return 0;
    if (!(-3.0f <= dy))
        return 0;
    return dy <= 6.0f;
}

/* 0x8002A410 enemy_8002a410: AI word 28 (melee, alternating): faces its
 * player; in reach and with no delay left (+0x2FC) it attacks: action 0x10
 * after three hits (+0x1EA), else action 0xC and 0xE in turn (counter
 * +0x304); while the delay runs it counts it down.  Then turns and moves. */
void EnemyAiMelee(int32_t index)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr cr = EN_CREATURE(index);
    gdl_guest_frame(0x20);
    ai_reset_if_new(cr, index);
    F32(cr + EN_CR_YAW_WANT) = EnemyHeadingToPlayer(cr, 1);
    int32_t p = I16(cr + EN_CR_PLAYER);
    if (p >= 0 && ai_melee_reach(cr, p)) {
        int32_t delay = I32(cr + EN_CR_AI_2FC);
        if (delay > 0) {
            I32(cr + EN_CR_AI_2FC) = delay - I32(EN_FIELDS);
        } else if (I16(cr + EN_CR_HITS) >= 3) {
            EnemyActionRequest(cr, 0x10);
        } else {
            int32_t n = I32(cr + EN_CR_TARGET_PLAYER) + 1; /* used as an attack counter by this word */
            I32(cr + EN_CR_TARGET_PLAYER) = n;
            EnemyActionRequest(cr, (n & 1) != 0 ? 0xC : 0xE);
        }
    }
    ai_turn_move(cr, index);
    gdl_guest_frame_release();
}

/* 0x8002AA54 enemy_8002aa54: AI word 23 (melee after a delay): as AI 28,
 * but the attack is always action 0x18. */
void EnemyAiMeleeDelay(int32_t index)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr cr = EN_CREATURE(index);
    gdl_guest_frame(0x20);
    ai_reset_if_new(cr, index);
    F32(cr + EN_CR_YAW_WANT) = EnemyHeadingToPlayer(cr, 1);
    int32_t p = I16(cr + EN_CR_PLAYER);
    if (p >= 0 && ai_melee_reach(cr, p)) {
        int32_t delay = I32(cr + EN_CR_AI_2FC);
        if (delay > 0)
            I32(cr + EN_CR_AI_2FC) = delay - I32(EN_FIELDS);
        else
            EnemyActionRequest(cr, 0x18);
    }
    ai_turn_move(cr, index);
    gdl_guest_frame_release();
}

/* 0x8002BB0C enemy_8002bb0c: AI word 17 (melee at once): in reach it asks
 * for action 0x18 every step. */
void EnemyAiMeleeNow(int32_t index)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr cr = EN_CREATURE(index);
    gdl_guest_frame(0x20);
    ai_reset_if_new(cr, index);
    F32(cr + EN_CR_YAW_WANT) = EnemyHeadingToPlayer(cr, 1);
    int32_t p = I16(cr + EN_CR_PLAYER);
    if (p >= 0 && ai_melee_reach(cr, p))
        EnemyActionRequest(cr, 0x18);
    ai_turn_move(cr, index);
    gdl_guest_frame_release();
}

/* ---- 0x80029DE4 enemy_80029de4: AI word 31 (charge): faces its player.
 * With a player: no action is requested next (+0xB8 = 0), and when it may
 * attack (+0x2B8): in actions 0xC / 0xD it steps forward and draws a delay of
 * 30..59 fields (+0x2FC), noting its player in +0x2A8 when within 7.5; in
 * actions 0x10 / 0x11 it only draws the delay; once the delay is over it asks
 * for action 0xC within 10 units, 0x10 farther; while it runs it counts down
 * and steps forward at half speed (not in action 1).  Then turns and moves. */
void EnemyAiCharge(int32_t index)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr cr = EN_CREATURE(index);
    gdl_guest_frame(0x20);
    ai_reset_if_new(cr, index);
    F32(cr + EN_CR_YAW_WANT) = EnemyHeadingToPlayer(cr, 1);
    if (I16(cr + EN_CR_PLAYER) >= 0) {
        I32(cr + EN_CR_ACTION_NEXT) = 0;
        if (I16(cr + EN_CR_H2B8) != 0) {
            uint32_t act = U32(cr + EN_CR_ACTION);
            if (act - 0xCu < 2u) {
                EnemyMoveForward(cr, 1.0f);
                I32(cr + EN_CR_AI_2FC) = RandInt(30) + 30;
                if (F32(cr + EN_CR_F258) <= 7.5f)
                    I16(cr + EN_CR_HIT_PLAYER) = I16(cr + EN_CR_PLAYER);
            } else if (act - 0x10u < 2u) {
                I32(cr + EN_CR_AI_2FC) = RandInt(30) + 30;
            } else {
                int32_t delay = I32(cr + EN_CR_AI_2FC);
                if (delay <= 0) {
                    if (F32(cr + EN_CR_F258) <= 10.0f)
                        EnemyActionRequest(cr, 0xC);
                    else
                        EnemyActionRequest(cr, 0x10);
                } else if (act != 1) {
                    I32(cr + EN_CR_AI_2FC) = delay - I32(EN_FIELDS);
                    EnemyMoveForward(cr, 0.5f);
                }
            }
        }
    }
    ai_turn_move(cr, index);
    gdl_guest_frame_release();
}

/* 0x80029F58 enemy_80029f58: AI word 30 (seek and strike): next to the leader
 * AI 0x18; without a target flag or player AI 5 / 6.  When no cooldown runs it
 * counts its strike timer (+0x300) down; at the end it cools down 20..29
 * fields and draws a new timer from the pace table (0x80153F6C by
 * G_PACE_INDEX: cooldown + p + 0..p/2 - 1).  While a cooldown runs (also one
 * just started) and it may attack, it asks for action 0xC (0x10 after two
 * hits).  Then it seeks the player as AI word 0 (EnemyAiSeek) and is AI 30
 * again. */
void EnemyAiSeekStrike(int32_t index)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr cr = EN_CREATURE(index);
    gdl_guest_frame(0x20);
    if (EnemyNearLeader(index) != 0) {
        ai_rethink(cr, index, 0x18);
        gdl_guest_frame_release();
        return;
    }
    if (I16(cr + EN_CR_TARGET_FLAG) == 0 || I16(cr + EN_CR_PLAYER) < 0) {
        ai_rethink(cr, index, (index & 1) + 5);
        gdl_guest_frame_release();
        return;
    }
    ai_reset_if_new(cr, index);
    int strike = 1;
    if (I32(cr + EN_CR_COOLDOWN) <= 0) {
        int32_t t = I32(cr + EN_CR_AI_300) - I32(EN_FIELDS);
        I32(cr + EN_CR_AI_300) = t;
        if (t <= 0) {
            int32_t pace = I32(EN_STRIKE_PACE + (uint32_t)I32(EN_PACE_INDEX) * 4u);
            EnemySetCooldown(index, RandInt(10) + 20);
            int32_t r = RandInt(pace >> 1);
            I32(cr + EN_CR_AI_300) = I32(cr + EN_CR_COOLDOWN) + r + pace;
        }
        strike = I32(cr + EN_CR_COOLDOWN) > 0;
    }
    if (strike && I16(cr + EN_CR_H2B8) != 0)
        EnemyActionRequest(cr, I16(cr + EN_CR_HITS) < 2 ? 0xC : 0x10);
    I16(cr + EN_CR_AI) = 0;
    EnemyAiSeek(index);
    I16(cr + EN_CR_AI) = 30;
    gdl_guest_frame_release();
}

/* ---- fleeing: AI words 24, 21, 3 ---- */

/* the extra turn of a fleeing creature: at the end of each cooldown the next
 * offset of table 0x80153E94 (eight entries, index +0x300) is used and the
 * cooldown is cleared; 0 otherwise */
static float ai_flee_offset(gaddr cr)
{
    float off = 0.0f;
    if (I32(cr + EN_CR_COOLDOWN) > 0) {
        int32_t k = I32(cr + EN_CR_AI_300);
        if (k < 8) {
            off = F32(EN_FLEE_OFFSETS + (uint32_t)k * 4u);
            I32(cr + EN_CR_AI_300) = k + 1;
            I32(cr + EN_CR_COOLDOWN) = 0;
        }
    }
    return off;
}

/* wanted yaw away from `heading` (half a turn plus `off`, wrapped) */
static float ai_flee_yaw(gaddr cr, float heading, float off)
{
    float y = (heading + EN_PI_F) + off;
    F32(cr + EN_CR_YAW_WANT) = y;
    y = ai_wrap(y);
    F32(cr + EN_CR_YAW_WANT) = y;
    return y;
}

/* after the move: a moving creature drops its cooldown; a cooldown that started
 * in this step (by a bounce) restarts the offsets and notes the wanted yaw */
static void ai_flee_after(gaddr cr, int was_cooling)
{
    if (I16(cr + EN_CR_MOVING) != 0)
        I32(cr + EN_CR_COOLDOWN) = 0;
    if (!was_cooling && I32(cr + EN_CR_COOLDOWN) > 0) {
        I32(cr + EN_CR_AI_300) = 0;
        F32(cr + EN_CR_YAW_LAST2) = F32(cr + EN_CR_YAW_WANT);
    }
}

/* 0x8002A8B4 enemy_8002a8b4: AI word 24 (run from the leader): heads away
 * from the leader creature (G_ENEMY_LEADER) and runs. */
void EnemyAiFleeLeader(int32_t index)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr cr = EN_CREATURE(index);
    gdl_guest_frame(0x28);
    int was_cooling = I32(cr + EN_CR_COOLDOWN) > 0;
    ai_reset_if_new(cr, index);
    float off = ai_flee_offset(cr);
    gaddr leader = EN_CREATURE(I32(G_ENEMY_LEADER));
    float h = HeadingTo(GPTR(float, leader + EN_CR_POS), GPTR(float, cr + EN_CR_POS));
    float y = ai_flee_yaw(cr, h, off);
    EnemyWalk(cr, 1, y);
    ai_turn_move(cr, index);
    ai_flee_after(cr, was_cooling);
    gdl_guest_frame_release();
}

/* 0x8002ADB4 enemy_8002adb4: AI word 21 (run from the player): without a
 * target flag or player AI 5 / 6; otherwise heads away from its player and
 * runs. */
void EnemyAiFleePlayer(int32_t index)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr cr = EN_CREATURE(index);
    gdl_guest_frame(0x28);
    int was_cooling = I32(cr + EN_CR_COOLDOWN) > 0;
    if (I16(cr + EN_CR_TARGET_FLAG) == 0 || I16(cr + EN_CR_PLAYER) < 0) {
        ai_rethink(cr, index, (index & 1) + 5);
        gdl_guest_frame_release();
        return;
    }
    ai_reset_if_new(cr, index);
    float off = ai_flee_offset(cr);
    float y = ai_flee_yaw(cr, EnemyHeadingToPlayer(cr, 1), off);
    EnemyWalk(cr, 1, y);
    ai_turn_move(cr, index);
    ai_flee_after(cr, was_cooling);
    gdl_guest_frame_release();
}

/* 0x8002E5DC enemy_8002e5dc: AI word 3 (back away from the second player):
 * action 1 is cleared first.  Next to the leader AI 0x18; with a target flag
 * and a player AI 0; without a second player (+0x304) AI 5 / 6.  Otherwise it
 * walks away from the second player (EnemyHeadingToPlayer2) at 90 % speed
 * (the velocity is scaled before the move); no AI reset. */
void EnemyAiBackAway(int32_t index)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr cr = EN_CREATURE(index);
    gdl_guest_frame(0x28);
    if (I32(cr + EN_CR_ACTION) == 1)
        I32(cr + EN_CR_ACTION) = 0;
    if (EnemyNearLeader(index) != 0) {
        ai_rethink(cr, index, 0x18);
        gdl_guest_frame_release();
        return;
    }
    if (I16(cr + EN_CR_TARGET_FLAG) != 0 && I16(cr + EN_CR_PLAYER) >= 0) {
        ai_rethink(cr, index, 0);
        gdl_guest_frame_release();
        return;
    }
    if (I32(cr + EN_CR_TARGET_PLAYER) < 0) {
        ai_rethink(cr, index, (index & 1) + 5);
        gdl_guest_frame_release();
        return;
    }
    int was_cooling = I32(cr + EN_CR_COOLDOWN) > 0;
    float off = ai_flee_offset(cr);
    float y = ai_flee_yaw(cr, EnemyHeadingToPlayer2(cr, 1), off);
    EnemyWalk(cr, 0, y);
    float yaw = EnemyTurnToWant(cr);
    float k = en_bits(0x3F666666u); /* 0.9 */
    float vx = F32(cr + EN_CR_VEL_X) * k;
    float vy = F32(cr + EN_CR_VEL_X + 4) * k;
    float vz = F32(cr + EN_CR_VEL_Z) * k;
    F32(cr + EN_CR_YAW) = yaw;
    F32(cr + EN_CR_VEL_X) = vx;
    F32(cr + EN_CR_VEL_X + 4) = vy;
    F32(cr + EN_CR_VEL_Z) = vz;
    EnemyMove(index);
    ai_flee_after(cr, was_cooling);
    gdl_guest_frame_release();
}

/* ---- 0x8002E990 enemy_8002e990: AI word 1 (stand facing the player): next
 * to the leader AI 0x18; without a target flag or player AI 5 / 6.  It faces
 * the player (EnemyFacePlayer).  Blocked by a player (+0x1DE = 2) it counts its
 * cooldown down; while a cooldown runs and the wanted yaw stays within
 * 6 degrees of the noted one (+0x238) it only turns; otherwise the cooldown is
 * cleared and it walks.  A cooldown that started in this step notes the
 * wanted yaw. */
void EnemyAiFacePlayer(int32_t index)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr cr = EN_CREATURE(index);
    gdl_guest_frame(0x20);
    int was_cooling = I32(cr + EN_CR_COOLDOWN) > 0;
    if (EnemyNearLeader(index) != 0) {
        ai_rethink(cr, index, 0x18);
        gdl_guest_frame_release();
        return;
    }
    if (I16(cr + EN_CR_TARGET_FLAG) == 0 || I16(cr + EN_CR_PLAYER) < 0) {
        ai_rethink(cr, index, (index & 1) + 5);
        gdl_guest_frame_release();
        return;
    }
    ai_reset_if_new(cr, index);
    F32(cr + EN_CR_YAW_WANT) = EnemyFacePlayer(cr);
    int walk = 1;
    int32_t cd = I32(cr + EN_CR_COOLDOWN);
    if (I16(cr + EN_CR_KILLER) != 2 || cd > 0) {
        if (I16(cr + EN_CR_KILLER) == 2)
            I32(cr + EN_CR_COOLDOWN) = cd - I32(EN_FIELDS);
        if (I32(cr + EN_CR_COOLDOWN) > 0 &&
            !(en_bits(0x3DD67750u) <= __builtin_fabsf(F32(cr + EN_CR_YAW_WANT) - F32(cr + EN_CR_YAW_LAST2)))) /* 6 degrees */
            walk = 0;
    }
    if (walk) {
        float y = F32(cr + EN_CR_YAW_WANT);
        I32(cr + EN_CR_COOLDOWN) = 0;
        EnemyWalk(cr, 0, y);
    }
    ai_turn_move(cr, index);
    if (!was_cooling && I32(cr + EN_CR_COOLDOWN) > 0)
        F32(cr + EN_CR_YAW_LAST2) = F32(cr + EN_CR_YAW_WANT);
    gdl_guest_frame_release();
}

/* ---- 0x8002C88C enemy_8002c88c: AI word 12 (leave the generator): next to
 * the leader AI 0x18; past stage 1 (+0x2F2), or without a generator item
 * (+0x26C), AI 0.  Otherwise it faces its player, turns and moves; stage 0:
 * the generator item's flags (+0xCE) get the creature's bits (+0x2F8), the
 * creature is placed at its emerge point (+0x2BC, attached again) and goes to
 * stage 1; stage 1: when the item's flags read 7 the emerge point is cleared
 * and it goes to stage 2. */
void EnemyAiEmerge(int32_t index)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr cr = EN_CREATURE(index);
    gdl_guest_frame(0x20);
    gaddr gen = U32(cr + EN_CR_GENERATOR);
    if (EnemyNearLeader(index) != 0) {
        ai_rethink(cr, index, 0x18);
        gdl_guest_frame_release();
        return;
    }
    if (!(I16(cr + EN_CR_STAGE) < 2) || gen == 0) {
        ai_rethink(cr, index, 0);
        gdl_guest_frame_release();
        return;
    }
    ai_reset_if_new(cr, index);
    F32(cr + EN_CR_YAW_WANT) = EnemyHeadingToPlayer(cr, 1);
    ai_turn_move(cr, index);
    int32_t stage = I16(cr + EN_CR_STAGE);
    if (stage == 0) {
        U16(gen + 0xCE) = (uint16_t)(U16(gen + 0xCE) | U16(cr + EN_CR_GEN_BITS));
        float x = F32(cr + EN_CR_AI_VEC), y = F32(cr + EN_CR_AI_VEC + 4), z = F32(cr + EN_CR_AI_VEC + 8);
        F32(cr + EN_CR_POS) = x;
        F32(cr + EN_CR_POS + 4) = y;
        F32(cr + EN_CR_POS + 8) = z;
        WorldAttachPointA(cr + EN_CR_NODE, cr + EN_CR_ATTACH);
        I16(cr + EN_CR_STAGE) = 1;
    } else if (stage == 1) {
        if (I16(gen + 0xCE) != 7) {
            gdl_guest_frame_release();
            return;
        }
        F32(cr + EN_CR_AI_VEC) = 0.0f;
        F32(cr + EN_CR_AI_VEC + 4) = 0.0f;
        F32(cr + EN_CR_AI_VEC + 8) = 0.0f;
        I16(cr + EN_CR_STAGE) = 2;
    } else {
        I16(cr + EN_CR_STAGE) = 2;
    }
    gdl_guest_frame_release();
}

/* ---- 0x8002C9E0 enemy_8002c9e0: AI word 11 (spin away): no action is
 * requested; the wanted yaw turns by one degree per field, the creature turns
 * to it and its matrix is rebuilt from the angles.  Without a generator item,
 * or in state 9 when G_SPAWN_LEVEL is above 1, it is deleted. */
void EnemyAiSpin(int32_t index)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr cr = EN_CREATURE(index);
    gaddr frame = gdl_guest_frame(0x50);
    float step = (float)I32(EN_FIELDS) * EN_PI_F;
    I32(cr + EN_CR_ACTION_NEXT) = 0;
    float y = step * en_bits(0x3BB60B61u) + F32(cr + EN_CR_YAW_WANT); /* 1 / 180 */
    F32(cr + EN_CR_YAW_WANT) = y;
    F32(cr + EN_CR_YAW_WANT) = ai_wrap(y);
    F32(cr + EN_CR_YAW) = EnemyTurnToWant(cr);
    MatFromAngles(GPTR(float, frame + 0x10), GPTR(const float, cr + EN_CR_ANGLES));
    MatCopy3x3(GPTR(const float, frame + 0x10), GPTR(float, cr + EN_CR_MATRIX));
    if (U32(cr + EN_CR_GENERATOR) == 0 || (I32(cr + EN_CR_STATE) == 9 && !(I32(EN_SPAWN_LEVEL) < 2)))
        EnemyDelete(index);
    gdl_guest_frame_release();
}

/* ---- keep-away attacks: AI words 29, 26, 16 ----
 * The creature attacks its player when in reach; while its mode (+0x2F8) is
 * not 0 it backs off (or closes in) instead.  The back-off heading takes the
 * flee offsets of table 0x80153E94 at the end of each cooldown. */

/* the creature stands between 3 below and 6 above the feet of player `p` and may
 * attack (+0x2B8) */
static int ai_level_with(gaddr cr, int32_t p)
{
    float dy = F32(cr + EN_CR_POS + 4) - F32(EN_PLAYER(p) + EN_PL_POS + 4);
    if (I16(cr + EN_CR_H2B8) == 0)
        return 0;
    if (!(-3.0f <= dy))
        return 0;
    return dy <= 6.0f;
}

/* the next flee offset at the end of a cooldown (0 otherwise); past the eighth
 * the mode ends instead */
static float ai_mode_offset(gaddr cr)
{
    float off = 0.0f;
    if (I32(cr + EN_CR_AI_MODE) != 0 && I32(cr + EN_CR_COOLDOWN) > 0) {
        int32_t k = I32(cr + EN_CR_AI_300);
        if (k < 8) {
            off = F32(EN_FLEE_OFFSETS + (uint32_t)k * 4u);
            I32(cr + EN_CR_AI_300) = k + 1;
            I32(cr + EN_CR_COOLDOWN) = 0;
        } else {
            I32(cr + EN_CR_AI_MODE) = 0;
        }
    }
    return off;
}

/* the alternating melee attack of AI 28 / 29: action 0x10 after three hits, else
 * 0xC and 0xE in turn (counter +0x304) */
static void ai_melee_attack(gaddr cr)
{
    if (I16(cr + EN_CR_HITS) >= 3) {
        EnemyActionRequest(cr, 0x10);
    } else {
        int32_t n = I32(cr + EN_CR_TARGET_PLAYER) + 1;
        I32(cr + EN_CR_TARGET_PLAYER) = n;
        EnemyActionRequest(cr, (n & 1) != 0 ? 0xC : 0xE);
    }
}

/* 0x8002A0BC enemy_8002a0bc: AI word 29 (melee at a distance): next to the
 * leader AI 0x18.  Faces its player; level with it and able to attack: mode 0
 * becomes 1 within 10 units and 2 beyond 18; mode 1 ends beyond 10, mode 2
 * within 16.  Once its delay (+0x2FC) is over it attacks as AI 28 in mode 0 or
 * when blocked by a creature (+0x1DE = 1); else it walks away from the player
 * (mode 1) or towards it (mode 2), with the flee offset, asking for action 3,
 * and its cooldown is cleared. */
void EnemyAiMeleeKeep(int32_t index)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr cr = EN_CREATURE(index);
    gdl_guest_frame(0x28);
    int was_cooling = I32(cr + EN_CR_COOLDOWN) > 0;
    float off = 0.0f;
    if (EnemyNearLeader(index) != 0) {
        ai_rethink(cr, index, 0x18);
        gdl_guest_frame_release();
        return;
    }
    ai_reset_if_new(cr, index);
    F32(cr + EN_CR_YAW_WANT) = EnemyHeadingToPlayer(cr, 1);
    int32_t p = I16(cr + EN_CR_PLAYER);
    if (p >= 0 && ai_level_with(cr, p)) {
        int32_t mode = I32(cr + EN_CR_AI_MODE);
        if (mode == 0) {
            float d = F32(cr + EN_CR_F258);
            if (d <= 10.0f) {
                I32(cr + EN_CR_AI_MODE) = 1;
                d = F32(cr + EN_CR_F258);
            }
            if (18.0f < d)
                I32(cr + EN_CR_AI_MODE) = 2;
        } else {
            int end;
            if (mode == 1)
                end = 10.0f < F32(cr + EN_CR_F258);
            else
                end = F32(cr + EN_CR_F258) <= 16.0f;
            if (end)
                I32(cr + EN_CR_AI_MODE) = 0;
            off = ai_mode_offset(cr);
        }
        int32_t delay = I32(cr + EN_CR_AI_2FC);
        if (delay > 0) {
            I32(cr + EN_CR_AI_2FC) = delay - I32(EN_FIELDS);
        } else {
            mode = I32(cr + EN_CR_AI_MODE);
            if (mode == 0 || I16(cr + EN_CR_KILLER) == 1) {
                ai_melee_attack(cr);
            } else {
                float y = mode == 1 ? F32(cr + EN_CR_YAW_WANT) + EN_PI_F : F32(cr + EN_CR_YAW_WANT);
                y = ai_wrap(y + off);
                EnemyWalk(cr, 0, y);
                EnemyActionRequest(cr, 3);
                I32(cr + EN_CR_COOLDOWN) = 0;
            }
        }
    }
    ai_turn_move(cr, index);
    ai_flee_after(cr, was_cooling);
    gdl_guest_frame_release();
}

/* 0x8002A600 enemy_8002a600: AI word 26 (strike and back off): next to the
 * leader AI 0x18; without a target flag or player AI 5 / 6.  Faces its player;
 * level with it and able to attack: mode 0 becomes 1 within 30 units, mode 1
 * ends beyond 30.  Once its delay is over it asks for action 0x18 in mode 0;
 * else it walks away from the player (with the flee offset), asks for action
 * 0x16 and its cooldown is cleared. */
void EnemyAiStrikeBack(int32_t index)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr cr = EN_CREATURE(index);
    gdl_guest_frame(0x28);
    int was_cooling = I32(cr + EN_CR_COOLDOWN) > 0;
    float off = 0.0f;
    if (EnemyNearLeader(index) != 0) {
        ai_rethink(cr, index, 0x18);
        gdl_guest_frame_release();
        return;
    }
    if (I16(cr + EN_CR_TARGET_FLAG) == 0 || I16(cr + EN_CR_PLAYER) < 0) {
        ai_rethink(cr, index, (index & 1) + 5);
        gdl_guest_frame_release();
        return;
    }
    ai_reset_if_new(cr, index);
    F32(cr + EN_CR_YAW_WANT) = EnemyHeadingToPlayer(cr, 1);
    int32_t p = I16(cr + EN_CR_PLAYER);
    if (p >= 0 && ai_level_with(cr, p)) {
        if (I32(cr + EN_CR_AI_MODE) == 0) {
            if (F32(cr + EN_CR_F258) <= 30.0f)
                I32(cr + EN_CR_AI_MODE) = 1;
        } else if (30.0f < F32(cr + EN_CR_F258)) {
            I32(cr + EN_CR_AI_MODE) = 0;
        } else {
            off = ai_mode_offset(cr);
        }
        int32_t delay = I32(cr + EN_CR_AI_2FC);
        if (delay > 0) {
            I32(cr + EN_CR_AI_2FC) = delay - I32(EN_FIELDS);
        } else if (I32(cr + EN_CR_AI_MODE) == 0) {
            EnemyActionRequest(cr, 0x18);
        } else {
            float y = ai_wrap((F32(cr + EN_CR_YAW_WANT) + EN_PI_F) + off);
            EnemyWalk(cr, 0, y);
            EnemyActionRequest(cr, 0x16);
            I32(cr + EN_CR_COOLDOWN) = 0;
        }
    }
    ai_turn_move(cr, index);
    ai_flee_after(cr, was_cooling);
    gdl_guest_frame_release();
}

/* 0x8002BC50 enemy_8002bc50: AI word 16 (strike and retreat): as AI 26 with a
 * range of 20 and no target-flag test; it asks for action 0x16 first and walks
 * away only while that action (0x16 / 0x17) runs. */
void EnemyAiStrikeRetreat(int32_t index)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr cr = EN_CREATURE(index);
    gdl_guest_frame(0x28);
    int was_cooling = I32(cr + EN_CR_COOLDOWN) > 0;
    float off = 0.0f;
    if (EnemyNearLeader(index) != 0) {
        ai_rethink(cr, index, 0x18);
        gdl_guest_frame_release();
        return;
    }
    ai_reset_if_new(cr, index);
    F32(cr + EN_CR_YAW_WANT) = EnemyHeadingToPlayer(cr, 1);
    int32_t p = I16(cr + EN_CR_PLAYER);
    if (p >= 0 && ai_level_with(cr, p)) {
        if (I32(cr + EN_CR_AI_MODE) == 0) {
            if (F32(cr + EN_CR_F258) <= 20.0f)
                I32(cr + EN_CR_AI_MODE) = 1;
        } else if (20.0f < F32(cr + EN_CR_F258)) {
            I32(cr + EN_CR_AI_MODE) = 0;
        } else {
            off = ai_mode_offset(cr);
        }
        int32_t delay = I32(cr + EN_CR_AI_2FC);
        if (delay > 0) {
            I32(cr + EN_CR_AI_2FC) = delay - I32(EN_FIELDS);
        } else if (I32(cr + EN_CR_AI_MODE) == 0) {
            EnemyActionRequest(cr, 0x18);
        } else {
            float y = ai_wrap((F32(cr + EN_CR_YAW_WANT) + EN_PI_F) + off);
            EnemyActionRequest(cr, 0x16);
            if (U32(cr + EN_CR_ACTION) - 0x16u < 2u)
                EnemyWalk(cr, 0, y);
            I32(cr + EN_CR_COOLDOWN) = 0;
        }
    }
    ai_turn_move(cr, index);
    ai_flee_after(cr, was_cooling);
    gdl_guest_frame_release();
}

/* ---- 0x8002ABBC enemy_8002abbc: AI word 22 (follow the milestones): next to
 * the leader AI 0x18; without a target flag or player AI 5 / 6.  Stage
 * (+0x2F2) -1: it faces its player and stands.  Otherwise, at stage 0 it takes
 * the milestone nearest to it (+0x2F8) and goes to stage 1; within 1.5 units
 * (horizontally) of its milestone it takes the next one within 10 degrees
 * (MilestoneFindNext), counting the stage up, or stage -1 when there is none;
 * it heads for its milestone and walks.  Then turns and moves. */
void EnemyAiFollowRoute(int32_t index)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gaddr cr = EN_CREATURE(index);
    gaddr frame = gdl_guest_frame(0x38);
    if (EnemyNearLeader(index) != 0) {
        ai_rethink(cr, index, 0x18);
        gdl_guest_frame_release();
        return;
    }
    if (I16(cr + EN_CR_TARGET_FLAG) == 0 || I16(cr + EN_CR_PLAYER) < 0) {
        ai_rethink(cr, index, (index & 1) + 5);
        gdl_guest_frame_release();
        return;
    }
    ai_reset_if_new(cr, index);
    if (I16(cr + EN_CR_STAGE) == -1) {
        F32(cr + EN_CR_YAW_WANT) = EnemyHeadingToPlayer(cr, 1);
    } else {
        if (I16(cr + EN_CR_STAGE) == 0) {
            int32_t m = MilestoneNearest(GPTR(const float, cr + EN_CR_POS));
            I32(cr + EN_CR_AI_MODE) = m;
            F32(cr + EN_CR_YAW_WANT) = EnemyHeadingToMilestone(cr, m);
            I16(cr + EN_CR_STAGE) = 1;
        }
        float *d = GPTR(float, frame + 0x10); /* offset to the milestone (y is not used) */
        gaddr ms = EN_MILESTONES + (uint32_t)I32(cr + EN_CR_AI_MODE) * 0x50u + 0x28u;
        float dx = F32(ms) - F32(cr + EN_CR_POS);
        d[0] = dx;
        ms = EN_MILESTONES + (uint32_t)I32(cr + EN_CR_AI_MODE) * 0x50u + 0x28u;
        d[1] = F32(ms + 4) - F32(cr + EN_CR_POS + 4);
        ms = EN_MILESTONES + (uint32_t)I32(cr + EN_CR_AI_MODE) * 0x50u + 0x28u;
        float dz = F32(ms + 8) - F32(cr + EN_CR_POS + 8);
        d[2] = dz;
        if (ApproxLength2D(dx, dz) <= 1.5f) {
            int32_t m = I32(cr + EN_CR_AI_MODE);
            int32_t next = MilestoneFindNext(m, en_bits(0x3E32B8C3u)); /* 10 degrees */
            I32(cr + EN_CR_AI_MODE) = next;
            if (next != m)
                U16(cr + EN_CR_STAGE) = (uint16_t)(U16(cr + EN_CR_STAGE) + 1u);
            else
                I16(cr + EN_CR_STAGE) = -1;
        }
        F32(cr + EN_CR_YAW_WANT) = EnemyHeadingToMilestone(cr, I32(cr + EN_CR_AI_MODE));
    }
    if (I16(cr + EN_CR_STAGE) >= 0)
        EnemyWalk(cr, 0, F32(cr + EN_CR_YAW_WANT));
    ai_turn_move(cr, index);
    gdl_guest_frame_release();
}


/* a guest routine of one argument (sound routines, the attacker-slot refresh) */
static void ai_call1(gaddr fn, gaddr arg)
{
    gdl_guest_regs r = { 0 };
    r.a[0] = arg;
    gdl_guest_call(fn, &r);
}

/* DebugPrintf(fmt, index, arg2): arg2 only for a format with a second conversion */
static void ai_debug_printf2(gaddr fmt, int32_t index, int32_t arg2)
{
    gdl_guest_regs r = { 0 };
    r.a[0] = fmt;
    r.a[1] = (uint32_t)index;
    r.a[2] = (uint32_t)arg2;
    gdl_guest_call(FN_EN_DEBUG_PRINTF, &r);
}
static void ai_debug_printf(gaddr fmt, int32_t index) { ai_debug_printf2(fmt, index, 0); }

/* sqrt.s, and the library sqrtf when that gave a NaN (the compiler's sqrtf) */
static float ai_sqrt_sum(float sum)
{
    float d = __builtin_sqrtf(sum);
    if (d != d)
        d = gdl_sqrtf(sum);
    return d;
}

/* ---- sweeping walkers: AI words 20, 8 (and 10) ---- */

/* probes the step of `speed` along `yaw` from the creature (at the height of
 * its radius + 0.1, into the frame word `step`): a heading back to the one of
 * the step before (more than 2 degrees from the wanted yaw, within 2 of the
 * kept one) counts as blocked without a probe; otherwise EnemyCanStep decides.
 * Blocked steps are counted in +0x348 (cleared by a free one).  Returns 1 when
 * blocked. */
static int ai_step_blocked(gaddr cr, int32_t index, float yaw, float speed, gaddr step)
{
    float *s = GPTR(float, step);
    float two_deg = en_bits(0x3D0EFA36u);
    s[0] = F32(cr + EN_CR_POS);
    float y = F32(cr + EN_CR_POS + 4);
    s[1] = y;
    s[2] = F32(cr + EN_CR_POS + 8);
    s[1] = y + (F32(cr + EN_CR_RADIUS) + en_bits(0x3DCCCCCDu)); /* + 0.1 */
    s[0] = gdl_sinf(yaw) * speed + s[0];
    s[2] = gdl_cosf(yaw) * speed + s[2];
    float last = F32(cr + EN_CR_YAW_LAST);
    int probe = 1;
    if (two_deg < __builtin_fabsf(F32(cr + EN_CR_YAW_WANT) - last) && __builtin_fabsf(yaw - last) <= two_deg)
        probe = 0;
    if (probe && EnemyCanStep(step, index) != 0) {
        I32(cr + EN_CR_AI_348) = 0;
        return 0;
    }
    I32(cr + EN_CR_AI_348) = I32(cr + EN_CR_AI_348) + 1;
    return 1;
}

/* the sweep around a heading: `side` > 0 adds, otherwise subtracts the offset of
 * table `tab` for bounce count `k` */
static float ai_sweep(float yaw, int32_t side, gaddr tab, int32_t k)
{
    float off = F32(tab + (uint32_t)k * 4u);
    return side > 0 ? yaw + off : yaw - off;
}

/* 0x8002AF58 enemy_8002af58: AI word 20 (run away): without a target flag or
 * player AI 5 / 6.  The heading away from the player is the one to it
 * (EN_TARGET_YAW) plus half a turn.  Unless a cooldown runs it takes that
 * heading, or (blocked by a creature, +0x1DE = 1) sweeps around it by the
 * offsets of table 0x80153F98 (side +0x338, chosen by EnemyTurnSide the first
 * time), or keeps sweeping from its wanted yaw while it has a preferred target
 * (+0x264) or an item (+0x268); it probes the step (counted in +0x348; after
 * eleven blocked steps it takes the heading away) and keeps its last wanted yaw
 * in +0x234.  It runs, turns (blocked: only towards the heading away) and
 * moves. */
void EnemyAiRunAway(int32_t index)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gaddr cr = EN_CREATURE(index);
    float speed = F32(EN_WALK_SPEED + (uint32_t)I32(cr + EN_CR_KIND) * 4u);
    int blocked = 0;
    float yaw;
    gaddr frame = gdl_guest_frame(0x48);
    if (I16(cr + EN_CR_TARGET_FLAG) == 0 || I16(cr + EN_CR_PLAYER) < 0) {
        ai_rethink(cr, index, (index & 1) + 5);
        gdl_guest_frame_release();
        return;
    }
    ai_reset_if_new(cr, index);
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
        if (I32(cr + EN_CR_GOAL_PLAYER) >= 0) {
            yaw = F32(EN_TARGET_YAW) + EN_PI_F;
        } else if (I16(cr + EN_CR_KILLER) == 1) {
            int32_t k = I16(cr + EN_CR_BOUNCES);
            yaw = F32(EN_TARGET_YAW) + EN_PI_F;
            int32_t side = I32(cr + EN_CR_TURN);
            if (side == 0) {
                I32(cr + EN_CR_TURN) = EnemyTurnSide(cr);
                side = I32(cr + EN_CR_TURN);
            }
            yaw = ai_sweep(yaw, side, EN_RUN_OFFSETS, k);
        } else if (I32(cr + EN_CR_W268) == 0 && I32(cr + EN_CR_W264) < 0) {
            yaw = F32(EN_TARGET_YAW) + EN_PI_F;
        } else {
            yaw = F32(cr + EN_CR_YAW_WANT);
            int32_t side = I32(cr + EN_CR_TURN);
            yaw = ai_sweep(yaw, side, EN_RUN_OFFSETS, I16(cr + EN_CR_BOUNCES));
        }
        yaw = ai_wrap(yaw);
        blocked = ai_step_blocked(cr, index, yaw, speed, frame + 0x10);
        if (I32(cr + EN_CR_AI_348) >= 11) {
            F32(cr + EN_CR_YAW_WANT) = ai_wrap(F32(EN_TARGET_YAW) + EN_PI_F);
            yaw = F32(cr + EN_CR_YAW_WANT);
        }
        if (!blocked) {
            float old = F32(cr + EN_CR_YAW_WANT);
            F32(cr + EN_CR_YAW_WANT) = yaw;
            F32(cr + EN_CR_YAW_LAST) = old;
        }
    }
    EnemyWalk(cr, 1, yaw);
    if (!blocked || yaw == ai_wrap(F32(EN_TARGET_YAW) + EN_PI_F))
        F32(cr + EN_CR_YAW) = EnemyTurnToward(cr, yaw);
    EnemyMove(index);
    gdl_guest_frame_release();
}

/* 0x8002D5A8 enemy_8002d5a8: AI word 8 (collect items): next to the leader AI
 * 0x18; without a target flag or player AI 5 / 6.  It looks for an item
 * (CreatureFindObject) and heads for it (+0x324 not negative,
 * EnemyHeadingToItem) or for its player (EN_TARGET_YAW).  Unless a cooldown
 * runs: with a goal player it heads for its player; holding a live pickup
 * (+0x268, ItemIsLivePickup) straight for the target; blocked by a creature it
 * sweeps around the target by the offsets of table 0x80153FD8, or from its
 * wanted yaw while it has a preferred target or an item; then as AI 20 (after
 * eleven blocked steps it heads for the target), walking. */
void EnemyAiCollect(int32_t index)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gaddr cr = EN_CREATURE(index);
    float speed = F32(EN_WALK_SPEED + (uint32_t)I32(cr + EN_CR_KIND) * 4u);
    int blocked = 0;
    float yaw;
    gaddr frame = gdl_guest_frame(0x48);
    if (EnemyNearLeader(index) != 0) {
        ai_rethink(cr, index, 0x18);
        gdl_guest_frame_release();
        return;
    }
    if (I16(cr + EN_CR_TARGET_FLAG) == 0 || I16(cr + EN_CR_PLAYER) < 0) {
        ai_rethink(cr, index, (index & 1) + 5);
        gdl_guest_frame_release();
        return;
    }
    ai_reset_if_new(cr, index);
    CreatureFindObject(index);
    if (I32(cr + EN_CR_HELD_INDEX) >= 0)
        F32(EN_TARGET_YAW) = EnemyHeadingToItem(cr);
    else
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
        if (I32(cr + EN_CR_GOAL_PLAYER) >= 0) {
            F32(EN_TARGET_YAW) = EnemyHeadingToPlayer(cr, 1);
            yaw = F32(EN_TARGET_YAW);
        } else if (ItemIsLivePickup(U32(cr + EN_CR_W268)) != 0) {
            yaw = F32(EN_TARGET_YAW);
        } else if (I16(cr + EN_CR_KILLER) == 1) {
            yaw = F32(EN_TARGET_YAW);
            int32_t k = I16(cr + EN_CR_BOUNCES);
            int32_t side = I32(cr + EN_CR_TURN);
            if (side == 0) {
                I32(cr + EN_CR_TURN) = EnemyTurnSide(cr);
                side = I32(cr + EN_CR_TURN);
            }
            yaw = ai_sweep(yaw, side, EN_COLLECT_OFFSETS, k);
        } else if (I32(cr + EN_CR_W268) == 0 && I32(cr + EN_CR_W264) < 0) {
            yaw = F32(EN_TARGET_YAW);
        } else {
            yaw = F32(cr + EN_CR_YAW_WANT);
            int32_t side = I32(cr + EN_CR_TURN);
            yaw = ai_sweep(yaw, side, EN_COLLECT_OFFSETS, I16(cr + EN_CR_BOUNCES));
        }
        yaw = ai_wrap(yaw);
        blocked = ai_step_blocked(cr, index, yaw, speed, frame + 0x10);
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
    EnemyMove(index);
    gdl_guest_frame_release();
}

/* ---- 0x8002B46C enemy_8002b46c: AI word 19 (lie in wait): until it is
 * triggered (+0x2F8) the creature waits with +0x76 = 0: it triggers when its
 * object (+0x314) is an item of class 7 with +0xB0 set, or of class 5 whose
 * part (+0xC4) is of kind 0x17 with a count below 20 or of kind 0x14 with count
 * 1; without an object, when its player is within 25 and it may attack.  The
 * trigger plays a sound at the creature.  Triggered (+0x76 = 1): without a
 * target flag or player AI 5 / 6; it faces its player; stage 0 (and other
 * values but 1 and 2) starts a timer of 1 and goes to stage 1; stage 1 asks for
 * action 3 and, once that runs, draws a timer of 30..119 fields and goes to
 * stage 2; stage 2 walks (unless a cooldown runs), counts the timer down
 * (ending a requested action 3) and falls back to stage 0 when a cooldown runs
 * after a creature block, or when no action runs.  After the move, in action 3
 * a running cooldown shortens the timer to 1, and the animation frame (+0x70)
 * passing 10 or 25 plays a step sound; in the attack actions 0xC / 0xE / 0x10
 * it passing 2 plays another.  The frame is kept in +0x360. */
void EnemyAiAmbush(int32_t index)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr cr = EN_CREATURE(index);
    gdl_guest_frame(0x20);
    if (I32(cr + EN_CR_AI_MODE) == 0) {
        int trigger = 0;
        gaddr obj = U32(cr + EN_CR_OBJECT);
        if (obj == 0) {
            if (I16(cr + EN_CR_PLAYER) >= 0 && F32(cr + EN_CR_F258) < 25.0f)
                trigger = I16(cr + EN_CR_H2B8) != 0;
        } else {
            int32_t cls = I32(U32(obj));
            if (cls == 7) {
                trigger = GVAR(int8_t, obj + 0xB0) != 0;
            } else if (cls == 5) {
                gaddr part = U32(obj + 0xC4);
                int32_t kind = -1;
                if (part != 0)
                    kind = I16(part + 0x14);
                if (kind == 0x17)
                    trigger = GVAR(int8_t, part + 0x16) < 0x14;
                else if (kind == 0x14)
                    trigger = GVAR(int8_t, part + 0x16) == 1;
            }
        }
        if (trigger) {
            I32(cr + EN_CR_AI_MODE) = 1;
            ai_call1(FN_EN_SOUND_WAKE, cr + EN_CR_POS);
        }
        if (I32(cr + EN_CR_AI_MODE) == 0) {
            I16(cr + EN_CR_AWAKE) = 0;
            gdl_guest_frame_release();
            return;
        }
    }
    I16(cr + EN_CR_AWAKE) = 1;
    if (I16(cr + EN_CR_TARGET_FLAG) == 0 || I16(cr + EN_CR_PLAYER) < 0) {
        ai_rethink(cr, index, (index & 1) + 5);
        gdl_guest_frame_release();
        return;
    }
    ai_reset_if_new(cr, index);
    F32(cr + EN_CR_YAW_WANT) = EnemyHeadingToPlayer(cr, 1);
    int32_t stage = I16(cr + EN_CR_STAGE);
    int run_stage2 = stage == 2;
    if (stage != 1 && stage != 2) {
        I32(cr + EN_CR_AI_300) = 1;
        U16(cr + EN_CR_STAGE) = (uint16_t)(U16(cr + EN_CR_STAGE) + 1u);
    }
    if (!run_stage2) {
        EnemyActionRequest(cr, 3);
        if (I32(cr + EN_CR_ACTION) == 3) {
            I32(cr + EN_CR_AI_300) = RandInt(90) + 30;
            U16(cr + EN_CR_STAGE) = (uint16_t)(U16(cr + EN_CR_STAGE) + 1u);
        }
        run_stage2 = I16(cr + EN_CR_STAGE) == 2;
    }
    if (run_stage2) {
        int32_t cd = I32(cr + EN_CR_COOLDOWN);
        int walk = 1;
        if (cd > 0) {
            cd = cd - I32(EN_FIELDS);
            I32(cr + EN_CR_COOLDOWN) = cd;
            walk = !(cd > 0);
        }
        if (walk)
            EnemyWalk(cr, 0, F32(cr + EN_CR_YAW_WANT));
        int32_t t = I32(cr + EN_CR_AI_300) - I32(EN_FIELDS);
        I32(cr + EN_CR_AI_300) = t;
        if (t <= 0 && I32(cr + EN_CR_ACTION_NEXT) == 3)
            I32(cr + EN_CR_ACTION_NEXT) = 0;
        if (I32(cr + EN_CR_COOLDOWN) > 0 && I16(cr + EN_CR_KILLER) == 1)
            I16(cr + EN_CR_STAGE) = 0;
        else if (I32(cr + EN_CR_ACTION) == 0)
            I16(cr + EN_CR_STAGE) = 0;
    }
    ai_turn_move(cr, index);
    int32_t act = I32(cr + EN_CR_ACTION);
    if (act == 3) {
        if (I32(cr + EN_CR_COOLDOWN) > 0 && !(I32(cr + EN_CR_AI_300) < 2))
            I32(cr + EN_CR_AI_300) = 1;
        float last = F32(cr + EN_CR_FRAME_LAST);
        if ((last < 10.0f && 10.0f <= F32(cr + EN_CR_FRAME)) || (last < 25.0f && 25.0f <= F32(cr + EN_CR_FRAME)))
            ai_call1(FN_EN_SOUND_STEP, cr);
        act = I32(cr + EN_CR_ACTION);
    }
    if ((act == 0xC || act == 0xE || act == 0x10) && F32(cr + EN_CR_FRAME_LAST) < 2.0f) {
        if (!(2.0f <= F32(cr + EN_CR_FRAME))) {
            F32(cr + EN_CR_FRAME_LAST) = F32(cr + EN_CR_FRAME);
            gdl_guest_frame_release();
            return;
        }
        ai_call1(FN_EN_SOUND_STRIKE, cr + EN_CR_POS);
    }
    F32(cr + EN_CR_FRAME_LAST) = F32(cr + EN_CR_FRAME);
    gdl_guest_frame_release();
}

/* ---- 0x8002B7DC enemy_8002b7dc: AI word 18 (fuse): faces its player.  Stage
 * 0 (and values but 1 and 2): once it may still think (+0x2B6) and has a
 * player it goes to stage 1 with a fuse of 60 fields (+0x2F8) and a burn count
 * of 0 (+0x2FC).  Stage 1: with a player and not yet in action 4 it burns the
 * fuse and asks for action 9 at its end; in action 4 it goes to stage 2 with a
 * sound.  Stage 2 counts the fields burning (+0x2FC); without a target flag or
 * player AI 5 / 6; when it may no longer think the leadership goes and it is at
 * stage 0 again.  It flees as AI 1 faces (cooldown only counted down when
 * blocked by a player; the flee offsets of table 0x80153E94, sixteen of them;
 * within 6 degrees of the noted yaw it only turns), running.  After the move,
 * 180 fields of burning or a goal player blow it up: no leader, 1000 damage
 * (enemy_80027220, attacker -2, mode 1). */
void EnemyAiFuse(int32_t index)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr cr = EN_CREATURE(index);
    gdl_guest_frame(0x38);
    int was_cooling = I32(cr + EN_CR_COOLDOWN) > 0;
    float off = 0.0f;
    ai_reset_if_new(cr, index);
    F32(cr + EN_CR_YAW_WANT) = EnemyHeadingToPlayer(cr, 1);
    int32_t stage = I16(cr + EN_CR_STAGE);
    uint16_t stage_u = U16(cr + EN_CR_STAGE);
    int burn = 0;
    if (stage == 1) {
        if (I16(cr + EN_CR_PLAYER) >= 0 && I32(cr + EN_CR_ACTION) != 4) {
            int32_t t = I32(cr + EN_CR_AI_MODE) - I32(EN_FIELDS);
            I32(cr + EN_CR_AI_MODE) = t;
            if (t <= 0)
                EnemyActionRequest(cr, 9);
        }
        if (I32(cr + EN_CR_ACTION) == 4) {
            U16(cr + EN_CR_STAGE) = (uint16_t)(U16(cr + EN_CR_STAGE) + 1u);
            ai_call1(FN_EN_SOUND_FUSE, cr + EN_CR_FUSE_POS);
            burn = 1;
        }
    } else if (stage == 2) {
        burn = 1;
    } else if (I16(cr + EN_CR_H2B6) != 0 && I16(cr + EN_CR_PLAYER) >= 0) {
        U16(cr + EN_CR_STAGE) = (uint16_t)(stage_u + 1u);
        I32(cr + EN_CR_AI_MODE) = 60;
        I32(cr + EN_CR_AI_2FC) = 0;
    }
    if (burn) {
        I32(cr + EN_CR_AI_2FC) = I32(cr + EN_CR_AI_2FC) + I32(EN_FIELDS);
        if (I16(cr + EN_CR_TARGET_FLAG) == 0 || I16(cr + EN_CR_PLAYER) < 0) {
            ai_rethink(cr, index, (index & 1) + 5);
            gdl_guest_frame_release();
            return;
        }
        if (I16(cr + EN_CR_H2B6) == 0) {
            I32(G_ENEMY_LEADER) = -1;
            I16(cr + EN_CR_STAGE) = 0;
        }
        int walk = 1;
        int32_t cd = I32(cr + EN_CR_COOLDOWN);
        if (I16(cr + EN_CR_KILLER) != 2 || cd > 0) {
            if (I16(cr + EN_CR_KILLER) == 2)
                I32(cr + EN_CR_COOLDOWN) = cd - I32(EN_FIELDS);
            if (I32(cr + EN_CR_COOLDOWN) > 0) {
                int32_t k = I32(cr + EN_CR_AI_300);
                if (k < 16) {
                    off = F32(EN_FLEE_OFFSETS + (uint32_t)k * 4u);
                    I32(cr + EN_CR_AI_300) = k + 1;
                    I32(cr + EN_CR_COOLDOWN) = 0;
                }
                float y = F32(cr + EN_CR_YAW_WANT) + off;
                F32(cr + EN_CR_YAW_WANT) = y;
                y = ai_wrap(y);
                F32(cr + EN_CR_YAW_WANT) = y;
                if (I32(cr + EN_CR_COOLDOWN) > 0 &&
                    !(en_bits(0x3DD67750u) <= __builtin_fabsf(y - F32(cr + EN_CR_YAW_LAST2)))) /* 6 degrees */
                    walk = 0;
            }
        }
        if (walk) {
            float y = F32(cr + EN_CR_YAW_WANT);
            I32(cr + EN_CR_COOLDOWN) = 0;
            EnemyWalk(cr, 1, y);
        }
    }
    ai_turn_move(cr, index);
    if (I16(cr + EN_CR_MOVING) != 0)
        I32(cr + EN_CR_COOLDOWN) = 0;
    if (180.0f <= (float)I32(cr + EN_CR_AI_2FC) || I32(cr + EN_CR_GOAL_PLAYER) >= 0) {
        I32(G_ENEMY_LEADER) = -1;
        gdl_guest_regs r = { 0 };
        r.a[0] = cr;
        r.a[1] = 0x4479C000u; /* 1000.0 */
        r.a[2] = (uint32_t)-2;
        r.a[3] = 1;
        r.stack[0] = 0;
        r.stack[1] = 0;
        r.stack[2] = 0;
        r.stack_words = 3;
        gdl_guest_call(FN_EN_DAMAGE, &r);
    } else if (!was_cooling && I32(cr + EN_CR_COOLDOWN) > 0) {
        I32(cr + EN_CR_AI_300) = 0;
        F32(cr + EN_CR_YAW_LAST2) = F32(cr + EN_CR_YAW_WANT);
    }
    gdl_guest_frame_release();
}

/* ---- 0x8002BEFC enemy_8002befc: AI word 15 (patrol the lookouts): next to
 * the leader AI 0x18; with its player within 25 units (+0x254) and 20
 * horizontally it becomes AI 0 (and its stage 0).  Stage 0: it takes the
 * nearest lookout in use (G_LOOKOUTS, 0x54 bytes, +0x50 not negative) and goes
 * to stage 1; stage 1: it heads for its lookout and, within 4 units of its
 * height and 1 horizontally, takes the lookout's next one (+0x50).  It walks,
 * turns and moves. */
void EnemyAiPatrol(int32_t index)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    gaddr cr = EN_CREATURE(index);
    gaddr frame = gdl_guest_frame(0x58);
    if (EnemyNearLeader(index) != 0) {
        ai_rethink(cr, index, 0x18);
        gdl_guest_frame_release();
        return;
    }
    float *d = GPTR(float, frame + 0x20);
    int32_t p = I16(cr + EN_CR_PLAYER);
    if (p >= 0 && F32(cr + EN_CR_PLAYER_DIST) <= 25.0f) {
        float dx = F32(EN_PLAYER(I16(cr + EN_CR_PLAYER)) + EN_PL_POS) - F32(cr + EN_CR_POS);
        d[0] = dx;
        d[1] = F32(EN_PLAYER(I16(cr + EN_CR_PLAYER)) + EN_PL_POS + 4) - F32(cr + EN_CR_POS + 4);
        float dz = F32(EN_PLAYER(I16(cr + EN_CR_PLAYER)) + EN_PL_POS + 8) - F32(cr + EN_CR_POS + 8);
        d[2] = dz;
        if (ApproxLength2D(dx, dz) <= 20.0f) {
            I16(cr + EN_CR_AI) = 0;
            EnemyThink(index);
            I16(cr + EN_CR_STAGE) = 0;
            gdl_guest_frame_release();
            return;
        }
    }
    ai_reset_if_new(cr, index);
    int32_t stage = I16(cr + EN_CR_STAGE);
    if (stage == 0) {
        float *at = GPTR(float, frame + 0x10);
        float best = 100000.0f;
        int32_t found = -1;
        at[0] = F32(cr + EN_CR_POS);
        at[1] = F32(cr + EN_CR_POS + 4);
        at[2] = F32(cr + EN_CR_POS + 8);
        for (int32_t k = 0; k < I32(EN_LOOKOUT_COUNT); k++) {
            gaddr lk = EN_LOOKOUTS + (uint32_t)k * 0x54u;
            if (I32(lk + 0x50) < 0)
                continue;
            float ex = F32(lk + 0x28) - at[0];
            d[0] = ex;
            float ey = F32(lk + 0x2C) - at[1];
            d[1] = ey;
            float ez = F32(lk + 0x30) - at[2];
            d[2] = ez;
            float s = ey * ey;
            s = ex * ex + s;
            s = ez * ez + s;
            float dist = ai_sqrt_sum(s);
            if (dist < best) {
                best = dist;
                found = k;
            }
        }
        I32(cr + EN_CR_AI_MODE) = found;
        I16(cr + EN_CR_STAGE) = 1;
        stage = 1;
    }
    if (stage == 1) {
        gaddr lk = EN_LOOKOUTS + (uint32_t)I32(cr + EN_CR_AI_MODE) * 0x54u;
        F32(cr + EN_CR_YAW_WANT) = HeadingTo(GPTR(const float, lk + 0x28), GPTR(const float, cr + EN_CR_POS));
        float dx = F32(lk + 0x28) - F32(cr + EN_CR_POS);
        d[0] = dx;
        float dy = F32(lk + 0x2C) - F32(cr + EN_CR_POS + 4);
        d[1] = dy;
        float dz = F32(lk + 0x30) - F32(cr + EN_CR_POS + 8);
        d[2] = dz;
        if (__builtin_fabsf(dy) < 4.0f && ApproxLength2D(dx, dz) < 1.0f)
            I32(cr + EN_CR_AI_MODE) = I32(lk + 0x50);
    }
    EnemyWalk(cr, 0, F32(cr + EN_CR_YAW_WANT));
    ai_turn_move(cr, index);
    gdl_guest_frame_release();
}

/* ---- 0x8002C248 enemy_8002c248: AI word 14 (circle the player): next to the
 * leader AI 0x18; without a target flag or player AI 5 / 6; within 8 units of
 * its player AI 0.  At the end of its leg timer (+0x340) it turns a quarter in
 * the direction +0x2F8 (negated each time), the leg gets 45 fields more and the
 * legs are counted (+0x2F2).  It turns, walks and moves.  Then, with its
 * re-aim timer (+0x300) over and a cooldown running (or after four legs with
 * the player more than a quarter turn off its heading) it heads for the player
 * again, offset by 45 degrees + 15 x +0x2FC (to the side of +0x2F8, negated
 * after four legs), clearing the legs and cooldown, re-aim timer 30, +0x2FC
 * counted up; otherwise +0x2FC counts down to 0 and the re-aim timer runs. */
void EnemyAiCircle(int32_t index)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr cr = EN_CREATURE(index);
    gdl_guest_frame(0x28);
    if (EnemyNearLeader(index) != 0) {
        ai_rethink(cr, index, 0x18);
        gdl_guest_frame_release();
        return;
    }
    if (I16(cr + EN_CR_TARGET_FLAG) == 0 || I16(cr + EN_CR_PLAYER) < 0) {
        ai_rethink(cr, index, (index & 1) + 5);
        gdl_guest_frame_release();
        return;
    }
    if (F32(cr + EN_CR_PLAYER_DIST) <= 8.0f) {
        ai_rethink(cr, index, 0);
        gdl_guest_frame_release();
        return;
    }
    ai_reset_if_new(cr, index);
    float target = EnemyHeadingToPlayer(cr, 1);
    int32_t leg = I32(cr + EN_CR_AI_340) - I32(EN_FIELDS);
    F32(EN_TARGET_YAW) = target;
    I32(cr + EN_CR_AI_340) = leg;
    if (leg <= 0) {
        int32_t dir = -I32(cr + EN_CR_AI_MODE);
        I32(cr + EN_CR_AI_MODE) = dir;
        if (dir > 0)
            F32(cr + EN_CR_YAW_WANT) = F32(cr + EN_CR_YAW_WANT) + EN_HALF_PI_F;
        else
            F32(cr + EN_CR_YAW_WANT) = F32(cr + EN_CR_YAW_WANT) - EN_HALF_PI_F;
        float y = ai_wrap(F32(cr + EN_CR_YAW_WANT));
        int32_t l = I32(cr + EN_CR_AI_340);
        uint16_t n = U16(cr + EN_CR_STAGE);
        F32(cr + EN_CR_YAW_WANT) = y;
        I32(cr + EN_CR_AI_340) = l + 45;
        U16(cr + EN_CR_STAGE) = (uint16_t)(n + 1u);
    }
    float yaw = EnemyTurnToWant(cr);
    float want = F32(cr + EN_CR_YAW_WANT);
    F32(cr + EN_CR_YAW) = yaw;
    EnemyWalk(cr, 0, want);
    EnemyMove(index);
    float off_player = ai_wrap(F32(EN_TARGET_YAW) - F32(cr + EN_CR_YAW_WANT));
    if (I32(cr + EN_CR_AI_300) <= 0 &&
        (I32(cr + EN_CR_COOLDOWN) > 0 || (!(I16(cr + EN_CR_STAGE) < 4) && EN_HALF_PI_F < __builtin_fabsf(off_player)))) {
        float a = (float)I32(cr + EN_CR_AI_2FC) * en_bits(0x3E860A92u) + en_bits(0x3F490FDBu); /* 15 degrees, 45 degrees */
        if (!(I16(cr + EN_CR_STAGE) < 4))
            I32(cr + EN_CR_AI_MODE) = -I32(cr + EN_CR_AI_MODE);
        int32_t p = I16(cr + EN_CR_PLAYER);
        I32(cr + EN_CR_COOLDOWN) = 0;
        float h = HeadingTo(GPTR(const float, EN_PLAYER(p) + EN_PL_POS), GPTR(const float, cr + EN_CR_POS));
        F32(cr + EN_CR_YAW_WANT) = h;
        F32(cr + EN_CR_YAW_WANT) = I32(cr + EN_CR_AI_MODE) > 0 ? h + a : h - a;
        float y = ai_wrap(F32(cr + EN_CR_YAW_WANT));
        int32_t n = I32(cr + EN_CR_AI_2FC);
        F32(cr + EN_CR_YAW_WANT) = y;
        I32(cr + EN_CR_AI_340) = 0;
        I16(cr + EN_CR_STAGE) = 0;
        I32(cr + EN_CR_AI_300) = 30;
        I32(cr + EN_CR_AI_2FC) = n + 1;
    } else {
        int32_t n = I32(cr + EN_CR_AI_2FC);
        if (n > 0)
            I32(cr + EN_CR_AI_2FC) = n - 1;
        I32(cr + EN_CR_AI_300) = I32(cr + EN_CR_AI_300) - I32(EN_FIELDS);
    }
    gdl_guest_frame_release();
}

/* ---- 0x8002C5FC EnemyListCheck: AI word 13 (follow the chain): next to the
 * leader AI 0x18; without a target flag or player AI 5 / 6.  In game mode 3 it
 * reports (DebugPrintf) when it is its own chain neighbour or both neighbours
 * are the same.  Without a generator item or a creature before it in the chain
 * (+0x318) it becomes AI 7.  Otherwise it heads for that creature, walks,
 * turns and moves; 15 units or more away it counts the fields (+0x344), and
 * after 180 the chain before it breaks up: every creature before it becomes
 * AI 7 without neighbours. */
void EnemyListCheck(int32_t index)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gaddr cr = EN_CREATURE(index);
    gaddr frame = gdl_guest_frame(0x38);
    gaddr gen = U32(cr + EN_CR_GENERATOR);
    if (EnemyNearLeader(index) != 0) {
        ai_rethink(cr, index, 0x18);
        gdl_guest_frame_release();
        return;
    }
    if (I16(cr + EN_CR_TARGET_FLAG) == 0 || I16(cr + EN_CR_PLAYER) < 0) {
        ai_rethink(cr, index, (index & 1) + 5);
        gdl_guest_frame_release();
        return;
    }
    if (I32(EN_GAME_MODE) == 3) {
        if (index == I32(cr + EN_CR_CHAIN_PREV))
            ai_debug_printf(STR_EN_SELF_PREV, index);
        if (index == I32(cr + EN_CR_CHAIN_NEXT))
            ai_debug_printf(STR_EN_SELF_NEXT, index);
        int32_t prev = I32(cr + EN_CR_CHAIN_PREV);
        if (prev >= 0 && prev == I32(cr + EN_CR_CHAIN_NEXT))
            ai_debug_printf2(STR_EN_SAME_NEIGHBOURS, index, prev);
    }
    if (gen == 0 || I32(cr + EN_CR_CHAIN_PREV) < 0) {
        ai_rethink(cr, index, 7);
        gdl_guest_frame_release();
        return;
    }
    ai_reset_if_new(cr, index);
    gaddr lead = EN_CREATURE(I32(cr + EN_CR_CHAIN_PREV));
    float y = HeadingTo(GPTR(const float, lead + EN_CR_POS), GPTR(const float, cr + EN_CR_POS));
    F32(cr + EN_CR_YAW_WANT) = y;
    EnemyWalk(cr, 0, y);
    ai_turn_move(cr, index);
    float *d = GPTR(float, frame + 0x10);
    float dx = F32(lead + EN_CR_POS) - F32(cr + EN_CR_POS);
    d[0] = dx;
    float dy = F32(lead + EN_CR_POS + 4) - F32(cr + EN_CR_POS + 4);
    d[1] = dy;
    float dz = F32(lead + EN_CR_POS + 8) - F32(cr + EN_CR_POS + 8);
    d[2] = dz;
    float s = dy * dy;
    s = dx * dx + s;
    s = dz * dz + s;
    if (!(15.0f <= ai_sqrt_sum(s))) {
        gdl_guest_frame_release();
        return;
    }
    int32_t t = I32(cr + EN_CR_CHAIN_TIME) + I32(EN_FIELDS);
    I32(cr + EN_CR_CHAIN_TIME) = t;
    if (t < 180) {
        gdl_guest_frame_release();
        return;
    }
    int32_t k = I32(cr + EN_CR_CHAIN_PREV);
    gaddr o = EN_CREATURE(k);
    do {
        k = I32(o + EN_CR_CHAIN_PREV);
        I16(o + EN_CR_AI) = 7;
        I16(o + EN_CR_AI_NEXT) = 7;
        I32(o + EN_CR_CHAIN_NEXT) = -1;
        I32(o + EN_CR_CHAIN_PREV) = -1;
        o = EN_CREATURE(k);
    } while (k >= 0);
    I32(cr + EN_CR_CHAIN_PREV) = -1;
    gdl_guest_frame_release();
}

/* ---- 0x80027B14 enemy_80027b14: the creature reached its milestone (+0x32C):
 * within 2.5 units of its height and 1.4 horizontally it gives up its attacker
 * slot (EnemyAttackSlotCheck), forgets the milestone, restarts its facing timer
 * (+0x350 = +0x34C), steps its slot back (and the highest slot with it) and, as
 * AI word 10, clears its bounces, side and blocked steps. */
void EnemyMilestoneReached(gaddr cr)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    float m[3];
    if (I32(cr + EN_CR_MILESTONE) < 0)
        return;
    MilestoneGetPos(I32(cr + EN_CR_MILESTONE), m);
    float dx = F32(cr + EN_CR_POS) - m[0];
    float dy = F32(cr + EN_CR_POS + 4) - m[1];
    float dz = F32(cr + EN_CR_POS + 8) - m[2];
    if (!(__builtin_fabsf(dy) < 2.5f))
        return;
    if (!(ApproxLength2D(dx, dz) < en_bits(0x3FB33333u))) /* 1.4 */
        return;
    EnemyAttackSlotCheck(cr);
    int32_t slot = I32(cr + EN_CR_SLOT);
    I32(cr + EN_CR_MILESTONE) = -1;
    I32(cr + EN_CR_TIMER_350) = I32(cr + EN_CR_TIMER_34C);
    if (slot > 0) {
        I32(cr + EN_CR_SLOT) = slot - 1;
        I32(cr + EN_CR_SLOT_MAX) = slot - 1;
    }
    if (I16(cr + EN_CR_AI) == 10) {
        I16(cr + EN_CR_BOUNCES) = 0;
        I32(cr + EN_CR_TURN) = 0;
        I32(cr + EN_CR_AI_348) = 0;
    }
}

/* ---- 0x8002CBB4 enemy_8002cbb4: AI word 10 (hunt along the route) ---- */

/* the heading of an AI-10 step before the probe: towards a milestone it sweeps
 * around EN_TARGET_YAW (side chosen by EnemyTurnSideMilestone the first time);
 * otherwise as AI 20 / 8: blocked by a creature it sweeps around EN_TARGET_YAW
 * (EnemyTurnSide), with a preferred target or an item from its wanted yaw, else
 * it takes EN_TARGET_YAW.  Offsets of table 0x80153FB8; wrapped. */
static float ai_route_heading(gaddr cr, int milestone)
{
    float yaw;
    int32_t side, k;
    if (milestone) {
        yaw = F32(EN_TARGET_YAW);
        side = I32(cr + EN_CR_TURN);
        k = I16(cr + EN_CR_BOUNCES);
        if (side == 0) {
            I32(cr + EN_CR_TURN) = EnemyTurnSideMilestone(cr);
            side = I32(cr + EN_CR_TURN);
        }
        yaw = ai_sweep(yaw, side, EN_ROUTE_OFFSETS, k);
    } else if (I16(cr + EN_CR_KILLER) == 1) {
        yaw = F32(EN_TARGET_YAW);
        side = I32(cr + EN_CR_TURN);
        k = I16(cr + EN_CR_BOUNCES);
        if (side == 0) {
            I32(cr + EN_CR_TURN) = EnemyTurnSide(cr);
            side = I32(cr + EN_CR_TURN);
        }
        yaw = ai_sweep(yaw, side, EN_ROUTE_OFFSETS, k);
    } else if (I32(cr + EN_CR_W268) != 0 || I32(cr + EN_CR_W264) >= 0) {
        yaw = F32(cr + EN_CR_YAW_WANT);
        side = I32(cr + EN_CR_TURN);
        k = I16(cr + EN_CR_BOUNCES);
        yaw = ai_sweep(yaw, side, EN_ROUTE_OFFSETS, k);
    } else {
        yaw = F32(EN_TARGET_YAW);
    }
    return ai_wrap(yaw);
}

/* AI 10 stage 0 and 1 begin with the goal-player chase and the AI reset */
static int ai_route_goal(gaddr cr, int32_t index)
{
    if (EnemyChaseGoal(index) != 0)
        return 1;
    ai_reset_if_new(cr, index);
    return 0;
}

/* the creature's milestone becomes the next one `step` places along the route
 * (MilestoneRouteStep), or stays when there is none */
static void ai_route_advance(gaddr cr, int32_t m)
{
    int16_t st = (int16_t)(U16(cr + EN_CR_ROUTE_STEP) + 1u);
    U16(cr + EN_CR_ROUTE_STEP) = (uint16_t)st;
    int32_t r = MilestoneRouteStep(m, st);
    I32(cr + EN_CR_MILESTONE) = r;
    if (r < 0)
        I32(cr + EN_CR_MILESTONE) = m;
    I32(cr + EN_CR_AI_348) = 0;
    I16(cr + EN_CR_BOUNCES) = 0;
}

/* AI word 10 (hunt along the route): next to the leader AI 0x18; without a
 * target flag or player AI 5 / 6.  It refreshes its attacker slot
 * (EnemyMilestoneReached).  Stage (+0x2F2) 0: a goal player is chased
 * (EnemyChaseGoal); after five bounces it takes the milestone in its player's
 * first attacker slot (+0x910) and goes to stage 1 (route step +0x2F4 0),
 * else it heads for the player.  Stage 1: towards its milestone (+0x32C),
 * after five blocked steps the next one on the route; without a milestone it
 * walks the route backwards (+0x2F4 down) and, at its start or off the route,
 * heads for the player again at stage 0.  Other stages: the milestones of
 * the player's attacker slots in turn (+0x330, up to +0x334) after five
 * blocked steps, starting over (slot 0, last 4) and heading for the player
 * when they run out.  Then, unless a cooldown runs, it sweeps and probes as AI
 * 20 (ai_route_heading), walks, turns (blocked: only to EN_TARGET_YAW) and
 * moves.  EN_TARGET_YAW is not refreshed where the original does not. */
void EnemyAiRoute(int32_t index)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    gaddr cr = EN_CREATURE(index);
    float speed = F32(EN_WALK_SPEED + (uint32_t)I32(cr + EN_CR_KIND) * 4u);
    int blocked = 0, milestone = 0;
    float yaw;
    gaddr frame = gdl_guest_frame(0x48);
    if (EnemyNearLeader(index) != 0) {
        ai_rethink(cr, index, 0x18);
        gdl_guest_frame_release();
        return;
    }
    if (I16(cr + EN_CR_TARGET_FLAG) == 0 || I16(cr + EN_CR_PLAYER) < 0) {
        ai_rethink(cr, index, (index & 1) + 5);
        gdl_guest_frame_release();
        return;
    }
    EnemyMilestoneReached(cr);
    int32_t stage = I16(cr + EN_CR_STAGE);
    if (stage == 0) {
        if (ai_route_goal(cr, index)) {
            gdl_guest_frame_release();
            return;
        }
        if (!(I16(cr + EN_CR_BOUNCES) < 5)) {
            I32(cr + EN_CR_AI_348) = 0;
            int32_t v = I32(EN_PLAYER(I16(cr + EN_CR_PLAYER)) + EN_PL_ATTACKERS);
            I32(cr + EN_CR_MILESTONE) = v;
            if (v >= 0) {
                uint16_t st = U16(cr + EN_CR_STAGE);
                I16(cr + EN_CR_ROUTE_STEP) = 0;
                I16(cr + EN_CR_BOUNCES) = 0;
                U16(cr + EN_CR_STAGE) = (uint16_t)(st + 1u);
            }
        } else {
            F32(EN_TARGET_YAW) = EnemyHeadingToPlayer(cr, 1);
        }
    } else if (stage == 1) {
        if (ai_route_goal(cr, index)) {
            gdl_guest_frame_release();
            return;
        }
        int32_t m = I32(cr + EN_CR_MILESTONE);
        if (m >= 0) {
            if (!(I32(cr + EN_CR_AI_348) < 5))
                ai_route_advance(cr, m);
            F32(EN_TARGET_YAW) = EnemyHeadingToMilestone(cr, I32(cr + EN_CR_MILESTONE));
        } else {
            int16_t st = (int16_t)(U16(cr + EN_CR_ROUTE_STEP) - 1u);
            int found = 0;
            U16(cr + EN_CR_ROUTE_STEP) = (uint16_t)st;
            if (st > 0) {
                int32_t r = MilestoneRouteStep(I32(cr + EN_CR_MILESTONE), st);
                found = r >= 0 ? stage : 0;
                I32(cr + EN_CR_MILESTONE) = r;
                if (found) {
                    I32(cr + EN_CR_AI_348) = 0;
                    I16(cr + EN_CR_BOUNCES) = 0;
                    F32(EN_TARGET_YAW) = EnemyHeadingToMilestone(cr, r);
                }
            }
            if (!found) {
                F32(EN_TARGET_YAW) = EnemyHeadingToPlayer(cr, 1);
                I16(cr + EN_CR_STAGE) = 0;
                I16(cr + EN_CR_ROUTE_STEP) = 0;
                I32(cr + EN_CR_AI_348) = 0;
                I16(cr + EN_CR_BOUNCES) = 0;
            }
        }
        milestone = 1;
    } else {
        ai_reset_if_new(cr, index);
        int32_t m = I32(cr + EN_CR_MILESTONE);
        gaddr slots = EN_PLAYER(I16(cr + EN_CR_PLAYER)) + EN_PL_ATTACKERS;
        if (m >= 0) {
            if (I32(cr + EN_CR_AI_348) < 5) {
                F32(EN_TARGET_YAW) = EnemyHeadingToMilestone(cr, m);
            } else {
                int32_t slot = I32(cr + EN_CR_SLOT) + 1;
                I32(cr + EN_CR_SLOT) = slot;
                int32_t v = -1;
                if (!(I32(cr + EN_CR_SLOT_MAX) < slot))
                    v = I32(slots + (uint32_t)slot * 4u);
                if (v >= 0) {
                    I32(cr + EN_CR_MILESTONE) = v;
                    I32(cr + EN_CR_AI_348) = 0;
                } else {
                    I32(cr + EN_CR_SLOT_MAX) = 4;
                    I32(cr + EN_CR_SLOT) = 0;
                    I32(cr + EN_CR_MILESTONE) = -1;
                    F32(EN_TARGET_YAW) = EnemyHeadingToPlayer(cr, 1);
                }
            }
        } else if (I32(cr + EN_CR_AI_348) < 5) {
            F32(EN_TARGET_YAW) = EnemyHeadingToPlayer(cr, 1);
        } else {
            int32_t v = I32(slots + (uint32_t)I32(cr + EN_CR_SLOT) * 4u);
            I32(cr + EN_CR_MILESTONE) = v;
            if (v < 0)
                F32(EN_TARGET_YAW) = EnemyHeadingToPlayer(cr, 1);
            else
                F32(EN_TARGET_YAW) = EnemyHeadingToMilestone(cr, v);
        }
        milestone = 1;
    }
    int32_t cd = I32(cr + EN_CR_COOLDOWN), cooling = 0;
    if (cd > 0) {
        cd = cd - I32(EN_FIELDS);
        I32(cr + EN_CR_COOLDOWN) = cd;
        cooling = cd > 0;
    }
    if (cooling) {
        yaw = F32(cr + EN_CR_YAW_WANT);
    } else {
        yaw = ai_route_heading(cr, milestone && I32(cr + EN_CR_MILESTONE) >= 0);
        blocked = ai_step_blocked(cr, index, yaw, speed, frame + 0x10);
        if (!(I32(cr + EN_CR_AI_348) < 11)) {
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
    EnemyMove(index);
    gdl_guest_frame_release();
}
