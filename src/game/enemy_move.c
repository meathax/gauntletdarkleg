/* Module "enemy" (0x800255D8 .. 0x80033D14), round 2: the creature movement
 * routine 0x80030314 and its helpers (0x8002FF04, 0x8002F64C and 0x8002F9EC
 * are still original code).  See enemy.h. */
#include "gdl_fp.h"
#include "gdl_guest_fp_ops.h" /* precise FP: every FP instruction that can trap reports at its original address */
#include "game/enemy.h"
#include "game/saved_width.h" /* registers saved by a child on some paths only (save width) */
#include "game/level_logic.h" /* CreatureNearestPlayer */
#include "math/gdl_math.h"    /* ApproxLength2D, MatFromAngles, MatCopy3x3 */
#include "game/world.h"       /* WorldAttachPointA */
#include "game/item_effects.h" /* CreatureBlockingItem */
#include "engine/mb_tree.h"   /* MBRemoveNode, MBNodeSetFlags, MBNodeClearFlags */
#include "game/collision.h"   /* CollTraceMove2, SlideAgainstWallXZ */
#include "game/texmod.h"      /* EnemyActionRequest */
#include "engine/mb_assets.h" /* MBNewObjectNodeByName */
/* missiles.h is not included with these headers */
int32_t MissileSegmentHit(gaddr centre, gaddr a, gaddr b, gaddr out, float radius, float height, int32_t side); /* 0x8008CD94 */

#define I32(a) GVAR(int32_t, a)
#define U32(a) GVAR(uint32_t, a)
#define I16(a) GVAR(int16_t, a)
#define F32(a) GVAR(float, a)

static inline float en_bits(uint32_t u) { float f; __builtin_memcpy(&f, &u, 4); return f; }

/* 0x8002F114 enemy_8002f114: the player that creature `index`, a cylinder
 * (`radius`, `height`) moving from `from` to `to`, runs into: every player in
 * play with `all`, else only the player nearest to the creature (none when the
 * creature has no player).  The segment is tested against each player cylinder
 * (MissileSegmentHit, radius and height of the player +0x7E0 / +0x7E4 added);
 * the hit point nearest to `to` (horizontally) wins.  Returns the player index
 * or -1.  A creature whose nearest player is -1 tests the record before player
 * 0, as the original does. */
int32_t CreaturePlayerHit(int32_t index, int32_t all, gaddr from, gaddr to, float radius, float height)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    gaddr cr = EN_CREATURE(index);
    int32_t first, last, found = -1;
    float best = 100000.0f;
    if (all != 0) {
        first = 0;
        last = 3;
    } else {
        if (I16(cr + EN_CR_PLAYER) < 0)
            return -1;
        first = CreatureNearestPlayer(cr);
        last = first;
    }
    gaddr frame = gdl_guest_frame(0x80);
    const float *hit = GPTR(const float, frame + 0x20);
    const float *t = GPTR(const float, to);
    for (int32_t i = first; i <= last; i++) {
        gaddr p = EN_PLAYER(i);
        if (I32(p + EN_PL_STATE) != 1)
            continue;
        if (MissileSegmentHit(p + EN_PL_CENTRE, from, to, frame + 0x20, radius + F32(p + EN_PL_PROBE_R),
                              height + F32(p + EN_PL_PROBE_H), 1) == 0)
            continue;
        float len = ApproxLength2D(hit[0] - t[0], hit[2] - t[2]);
        if (len < best) {
            found = i;
            best = len;
        }
    }
    gdl_guest_frame_release();
    return found;
}

static int32_t em_bridge(gaddr fn, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3)
{
    gdl_guest_regs r = { 0 };
    r.a[0] = a0;
    r.a[1] = a1;
    r.a[2] = a2;
    r.a[3] = a3;
    gdl_guest_call(fn, &r);
    return (int32_t)r.v0;
}
static uint32_t em_fbits(float f) { uint32_t u; __builtin_memcpy(&u, &f, 4); return u; }

int32_t CreatureFloorsWalls(int32_t index, float speed); /* 0x8002FF04, below */

/* the AI words whose blocked creatures bounce (else they only cool down) */
static int em_bouncer(int32_t ai) { return (uint32_t)(ai - 7) < 2u || ai == 10 || ai == 20; }

/* turning side against a blocking position (+0x338 of the creature), kept while it is +-1 or +-2 */
static void em_side(gaddr cr, gaddr at)
{
    int32_t v = I32(cr + EN_CR_TURN);
    if (v != 0 && (v < 0 ? -v : v) < 3)
        return;
    I32(cr + EN_CR_TURN) = EnemySideOf(GPTR(const float, cr + EN_CR_POS), GPTR(const float, at));
    I16(cr + EN_CR_BOUNCES) = 0;
}

static void em_bounce(int32_t index, int32_t ai, int32_t s7, int32_t l7, int32_t s8, int32_t l8, int32_t s10, int32_t l10,
                      int32_t s20, int32_t l20)
{
    if (ai == 7)
        EnemyBounce3(index, s7, l7);
    else if (ai == 8)
        EnemyBounce2(index, s8, l8);
    else if (ai == 10)
        EnemyBounce(index, s10, l10);
    else if (ai == 20)
        EnemyBounceBack(index, s20, l20);
}

/* 0x80030314 enemy_80030314: moves creature `index` by its velocity for one
 * frame.  A stun timer (+0x1F0) or an action from 0x1C on stops it; the
 * acceleration (+0x240) times the frame time is added to the velocity; it is
 * "moving" (+0x25E) above 0.001 horizontally.  0x8002FF04 handles floors and
 * walls first.  Then the step is tried: a player in the way (+0x260, only for
 * creatures with +0x2B8) puts it back, turns its side to the player and runs
 * 0x8002F64C; another creature in the way (+0x264, EnemyCreatureBlock: pushed
 * aside once when 0x8002FF04 found nothing) or an item (CreatureBlockingItem)
 * put it back too, set its side and bounce or cool it down by AI word, with
 * block reason 2 / 3 in +0x1DE.  A free creature of AI 0 without cooldown
 * resets its sweep; AI 2 / 4 count +0x358 down.  At the end the matrix follows
 * the angles, the shadow node (+0x1BC) the position, and the time standing
 * still (+0x308) is counted. */
void EnemyMove(int32_t index)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    gaddr cr = EN_CREATURE(index);
    int32_t ai = I16(cr + EN_CR_AI);
    float radius = F32(cr + EN_CR_RADIUS), height = F32(cr + EN_CR_HEIGHT);
    int32_t stopped = 0, floor;
    gaddr frame = gdl_guest_frame(0xB0);
    float *old = GPTR(float, frame + 0x50);
    float *from = GPTR(float, frame + 0x60);
    float *to = GPTR(float, frame + 0x70);
    int32_t *pushed = GPTR(int32_t, frame + 0x80);
    float *vel = GPTR(float, cr + EN_CR_VEL_X);
    float *pos = GPTR(float, cr + EN_CR_POS);

    int32_t stun = I32(cr + EN_CR_STUN);
    if (stun > 0) {
        int32_t f = I32(EN_FIELDS);
        vel[0] = 0.0f;
        vel[1] = 0.0f;
        vel[2] = 0.0f;
        I32(cr + EN_CR_STUN) = stun - f;
    }
    if (!(I32(cr + EN_CR_ACTION) < 0x1C)) {
        vel[0] = 0.0f;
        vel[1] = 0.0f;
        vel[2] = 0.0f;
    }
    float dt = F32(EN_DT);
    vel[0] = F32(cr + EN_CR_ACCEL) * dt + vel[0];
    vel[2] = F32(cr + EN_CR_ACCEL + 8) * dt + vel[2];
    vel[1] = F32(cr + EN_CR_ACCEL + 4) * dt + vel[1];
    float speed = ApproxLength2D(vel[0], vel[2]);
    I16(cr + EN_CR_MOVING) = en_bits(0x3A83126Fu) < speed ? 1 : 0; /* 0.001 */
    floor = CreatureFloorsWalls(index, speed);
    old[0] = pos[0];
    old[1] = pos[1];
    old[2] = pos[2];
    {
        float x = pos[0] + vel[0], y = pos[1] + vel[1], z = pos[2] + vel[2];
        pos[0] = x;
        pos[1] = y;
        pos[2] = z;
    }
    from[0] = F32(cr + EN_CR_FX_POS);
    from[1] = F32(cr + EN_CR_FX_POS + 4);
    from[2] = F32(cr + EN_CR_FX_POS + 8);
    to[0] = from[0] + vel[0];
    to[1] = from[1] + vel[1];
    to[2] = from[2] + vel[2];

    if (I16(cr + EN_CR_H2B8) != 0) {
        float extra = I32(cr + EN_CR_KIND) == 0x1A ? en_bits(0x3F4CCCCDu) : 0.0f; /* 0.8 */
        I32(cr + EN_CR_GOAL_PLAYER) = CreaturePlayerHit(index, 0, frame + 0x60, frame + 0x70, radius + extra, height);
    } else {
        I32(cr + EN_CR_GOAL_PLAYER) = -1;
    }
    if (I32(cr + EN_CR_GOAL_PLAYER) >= 0) {
        I32(cr + EN_CR_W264) = -1;
        U32(cr + EN_CR_W268) = 0;
        I16(cr + EN_CR_MOVING) = 0;
        pos[0] = old[0];
        pos[1] = old[1];
        vel[0] = 0.0f;
        vel[1] = 0.0f;
        vel[2] = 0.0f;
        pos[2] = old[2];
        WorldAttachPointA(cr + EN_CR_NODE, cr + EN_CR_ATTACH);
        I32(cr + EN_CR_TURN) = EnemySideOf(pos, GPTR(const float, EN_PLAYER(I32(cr + EN_CR_GOAL_PLAYER)) + EN_PL_POS));
        CreatureContact(index);
        goto tail;
    }
    *pushed = 0;
    if (I32(cr + EN_CR_KIND) == 0x1B && U32(cr + EN_CR_NODE_1C0) != 0) {
        MBRemoveNode(U32(cr + EN_CR_NODE_1C0), 0);
        U32(cr + EN_CR_NODE_1C0) = 0;
    }
    {
        int32_t t = I32(cr + EN_CR_BLOCK_TIMER);
        if (t > 0) {
            t = t - I32(EN_FIELDS);
            I32(cr + EN_CR_BLOCK_TIMER) = t;
            if (t <= 0)
                I32(cr + EN_CR_BLOCK_TIMER) = 0;
        }
    }
    I32(cr + EN_CR_W264) = EnemyCreatureBlock(index, frame + 0x60, frame + 0x70, frame + 0x70, radius, height,
                                               floor == 0 ? frame + 0x80 : 0);
    if (I32(cr + EN_CR_W264) >= 0) {
        gaddr o = EN_CREATURE(I32(cr + EN_CR_W264));
        U32(cr + EN_CR_W268) = 0;
        I32(o + EN_CR_W264) = index;
        int keep = 0;
        if (*pushed != 0) {
            vel[0] = to[0] - F32(cr + EN_CR_FX_POS);
            vel[1] = to[1] - F32(cr + EN_CR_FX_POS + 4);
            vel[2] = to[2] - F32(cr + EN_CR_FX_POS + 8);
            if (em_bridge(FN_EN_SLIDE, cr, frame + 0x50, cr + EN_CR_VEL_X, em_fbits(radius)) != 0) {
                *pushed = 0;
            } else {
                pos[0] = vel[0] * 0.5f + old[0];
                pos[1] = vel[1] * 0.5f + old[1];
                pos[2] = vel[2] * 0.5f + old[2];
            }
            keep = *pushed != 0;
        }
        if (!keep) {
            I16(cr + EN_CR_MOVING) = 0;
            pos[0] = old[0];
            pos[1] = old[1];
            stopped = 1;
            vel[0] = 0.0f;
            vel[1] = 0.0f;
            vel[2] = 0.0f;
            pos[2] = old[2];
        }
        WorldAttachPointA(cr + EN_CR_NODE, cr + EN_CR_ATTACH);
        if (ai == 0) {
            I32(cr + EN_CR_TURN) = EnemySideOf(pos, GPTR(const float, o + EN_CR_POS));
            EnemySetCooldown(index, 60);
        } else if (em_bouncer(ai)) {
            em_side(cr, o + EN_CR_POS);
            em_bounce(index, ai, 15, 50, 10, 60, 15, 50, 10, 30);
        } else {
            EnemySetCooldown(index, 20);
        }
        I16(cr + EN_CR_KILLER) = 2;
    }
    if (stopped)
        goto tail;
    if (CreatureBlockingItem(index, from, to, I16(cr + EN_CR_MOVING)) != 0) {
        I16(cr + EN_CR_MOVING) = 0;
        stopped = 1;
        pos[0] = old[0];
        pos[1] = old[1];
        vel[0] = 0.0f;
        vel[1] = 0.0f;
        vel[2] = 0.0f;
        pos[2] = old[2];
        WorldAttachPointA(cr + EN_CR_NODE, cr + EN_CR_ATTACH);
        gaddr it = U32(cr + EN_CR_W268);
        if (ai == 0) {
            if (U32(it + 4) != 0)
                I32(cr + EN_CR_TURN) = EnemySideOf(pos, GPTR(const float, it + 0x2C));
            EnemySetCooldown(index, 60);
        } else if (em_bouncer(ai) && U32(it + 4) != 0) {
            em_side(cr, it + 0x2C);
            em_bounce(index, ai, 15, 15, 15, 15, 15, 15, 15, 15);
        } else {
            EnemySetCooldown(index, 20);
        }
        I16(cr + EN_CR_KILLER) = 3;
    }
    if (!stopped) {
        if (ai == 0 && I32(cr + EN_CR_COOLDOWN) <= 0) {
            I32(cr + EN_CR_TURN) = 1;
            I16(cr + EN_CR_BOUNCES) = 0;
        } else if (ai == 2 || ai == 4) {
            int32_t n = I32(cr + EN_CR_AI_358) - 1;
            I32(cr + EN_CR_AI_358) = n;
            if (n <= 0)
                I32(cr + EN_CR_AI_340) = 0;
        }
    }
tail:
    if (I32(cr + EN_CR_STATE) != 0) {
        float *m = GPTR(float, frame + 0x20);
        MatFromAngles(m, GPTR(const float, cr + EN_CR_ANGLES));
        MatCopy3x3(m, GPTR(float, cr + EN_CR_MATRIX));
        if (U32(cr + EN_CR_NODE_1BC) != 0) {
            F32(U32(cr + EN_CR_NODE_1BC) + 0x60) = pos[0];
            F32(U32(cr + EN_CR_NODE_1BC) + 0x64) = pos[1];
            F32(U32(cr + EN_CR_NODE_1BC) + 0x68) = pos[2];
            if (I32(cr + EN_CR_ACTION) == 1)
                MBNodeSetFlags(U32(cr + EN_CR_NODE_1BC), 2, 0);
            else
                MBNodeClearFlags(U32(cr + EN_CR_NODE_1BC), 2, 0);
        }
    }
    if (I16(cr + EN_CR_MOVING) == 0) {
        if ((uint32_t)(I32(cr + EN_CR_ACTION_NEXT) - 3) < 2u && ai != 0x12 && I32(cr + EN_CR_KIND) != 0x1A)
            I32(cr + EN_CR_ACTION_NEXT) = 0;
        if (I16(cr + EN_CR_MOVING) == 0) {
            I32(cr + EN_CR_AI_308) = 0;
            gdl_guest_frame_release();
            return;
        }
    }
    I32(cr + EN_CR_AI_308) = I32(cr + EN_CR_AI_308) + I32(EN_FIELDS);
    gdl_guest_frame_release();
}

/* ---- round 4 (agent dc_enemy_w1): hazards and wall slide of a creature step ---- */

/* 0x8002F8A8 enemy_8002f8a8: a creature touches the world object `obj` at `at` (`from` is the point the
 * damage comes from).  By the hazard class in the flags of the object's list (WorldObjListFlags bits 16..19):
 * 1 hurts for 5 (no element), 2 for 5 (element 0x10), 3 / 4 / 5 for 15 (element 0x20); no damage for a
 * creature of kind 0x18, for objects without a hazard class or with flags 0x02000000 set and 0x08000000
 * clear.  The damage routine (0x80027220, attacker -1) gets the direction away from the hit, flat and
 * normalised. */
void CreatureHazardHit(gaddr cr, gaddr obj, gaddr at, gaddr from)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x48);
    gaddr vec = frame + 0x20;
    uint32_t flags = WorldObjListFlags(obj);
    uint32_t cls = flags & 0xF0000u, element, amount;
    saved_width sw; /* s4..s7 / fp: as the damage routine (run as the original) leaves them, else unchanged */
    saved_width_begin(&sw, 0x40F00000u);
    if (I32(cr) == 0x18 || cls == 0 || (flags & 0x0A000000u) == 0x02000000u) {
        saved_width_end(&sw);
        gdl_guest_frame_release();
        return;
    }
    F32(vec) = F32(at) - F32(from);
    F32(vec + 4) = 0.0f;
    F32(vec + 8) = F32(at + 8) - F32(from + 8);
    VecNormalizeXZApprox(GPTR(float, vec));
    switch (cls) {
    case 0x10000: amount = 0x40A00000u; element = 0; break; /* 5.0 */
    case 0x20000: amount = 0x40A00000u; element = 0x10; break;
    case 0x30000: case 0x40000: case 0x50000: amount = 0x41700000u; element = 0x20; break; /* 15.0 */
    default:
        saved_width_end(&sw);
        gdl_guest_frame_release();
        return;
    }
    gdl_guest_regs g = { 0 };
    g.a[0] = cr;
    g.a[1] = amount;
    g.a[2] = 0xFFFFFFFFu;
    g.a[3] = element;
    g.stack[0] = from;
    g.stack[1] = vec;
    g.stack[2] = 1;
    g.stack_words = 3;
    saved_width_call(&sw, FN_EN_DAMAGE, &g);
    saved_width_end(&sw);
    gdl_guest_frame_release();
}

/* 0x8002F9EC enemy_8002f9ec: a creature at `pos` with motion `vel` and body `radius`: traces the move
 * (CollTraceMove2 with 1.5 times the radius; the hit goes to 0x8015B854 / 0x8015B858).  0 when nothing is hit.
 * On a hit the hazard of the object applies (CreatureHazardHit); an object whose flags have none of 0x38 stops
 * the creature only when it has no AI flag 1: the motion then slides along the wall (SlideAgainstWallXZ):
 * 1 when it could, 2 when it could not (x and z of the motion are cleared). */
int32_t CreatureWallSlide(gaddr cr, gaddr pos, gaddr vel, float radius)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x48);
    gaddr to = frame + 0x18;
    float r = radius * 1.5f;
    uint32_t bits;
    int32_t result = 0;
    F32(to) = F32(pos) + F32(vel);
    F32(to + 4) = F32(pos + 4) + F32(vel + 4);
    F32(to + 8) = F32(pos + 8) + F32(vel + 8);
    __builtin_memcpy(&bits, &r, 4);
    U32(EN_CWALL_OBJ) = (uint32_t)CollTraceMove2(pos, to, EN_CWALL_PT, bits);
    if (U32(EN_CWALL_OBJ) != 0) {
        CreatureHazardHit(cr, U32(EN_CWALL_OBJ), pos, EN_CWALL_PT);
        if ((U32(U32(EN_CWALL_OBJ) + EN_OBJ_FLAGS) & 0x38u) == 0) {
            result = 1;
            if ((U32(cr + EN_CR_AI_FLAGS) & 1u) == 0) {
                if (SlideAgainstWallXZ(GPTR(const float, pos), GPTR(float, vel), GPTR(const float, EN_CWALL_PT),
                                       GPTR(const float, EN_CWALL_NORMAL), r) < 0) {
                    result = 2;
                    F32(vel + 8) = 0.0f;
                    F32(vel) = 0.0f;
                }
            }
        }
    }
    gdl_guest_frame_release();
    return result;
}

/* ---- round 5: a creature that touches its player (0x8002F64C) ---- */
int32_t PlayerXpGain(int32_t index, int32_t amount, int32_t kind);                  /* 0x80021D38 (player.c) */
int32_t HelpMessageShow(int32_t msg, int32_t player, gaddr pos);                    /* 0x8008B014 (missiles.c) */
#define FN_EN_SOUND_CONTACT_HIT 0x80047B1Cu /* GameSound80047B1C(pos, player): the sleeping dead is struck */
#define FN_EN_SOUND_CONTACT_DIE 0x80047BE0u /* GameSound80047BE0(pos): it dies */
#define STR_EN_DEAD_NODE 0x801285C0u        /* object name of the node a struck kind-0x1B creature gets (+0x1C0) */
#define EN_CR_FUSE 0x2FCu                   /* int32 [C] set to 1 when the creature is struck to death */
#define EN_CR_PLAYER_REACH 0x260u           /* int32 [C] the creature's player (EN_CR_GOAL_PLAYER) */
#define EN_LAST_ACTIVATOR 0x8021CD14u       /* int32 [C]: player who last woke a kind-0x1C creature, < 0 none */
#define EN_STRUCK_WORD 0x8015B560u          /* int32 [C]: set to 1 when a struck creature still stands */

/* 0x8002F64C enemy_DeathArc_f64c: creature `index` has run into its player (CreatureWallSlide's caller, EnemyMove).
 * Kind 0x1B (the sleeping dead): nothing while stunned (+0x1F0) or when the player has flag 0x80000 (+0xF8); a
 * counter +0x2B0 above 0 only counts down; otherwise the action 0xC is requested, a block timer +0x1EC counts the
 * fields down and when it runs out (+3 fields added again) the player gains one experience (PlayerXpGain -1 / -2),
 * 0x8021CC68 is set, the hit count +0x2AA rises and a node of the object 0x801285C0 is made below the creature node
 * once (+0x1C0); the life +0x1E4 drops by +0xA4: while it stays at 0 or more the struck sound plays and 0x8015B560
 * is set, below 0 the creature dies (+0x2FC = 1, death sound, EnemyKill).  Kind 0x1C: the previous activator
 * (0x8021CD14) loses +0x8F0, the player gains it with the help message 0x32 shown, and the creature is killed.
 * Any other kind not of AI word 0x1F notes the struck player (+0x2A8) and requests action 0x10 on every eighth hit
 * (+0x2AA & 7 == 7), else 0xC. */
void CreatureContact(int32_t index)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr cr = EN_CREATURE(index);
    int32_t who;
    if (I32(cr) == 0x1B) {
        if (I32(cr + EN_CR_STUN) > 0)
            return;
        if ((U32(EN_PLAYER(I32(cr + EN_CR_PLAYER_REACH)) + 0xF8) & 0x80000u) != 0)
            return;
        if (GVAR(int16_t, cr + 0x2B0) > 0) {
            GVAR(uint16_t, cr + 0x2B0) = (uint16_t)(GVAR(uint16_t, cr + 0x2B0) - 1u);
            return;
        }
        EnemyActionRequest(cr, 0xC);
        I32(cr + EN_CR_BLOCK_TIMER) = I32(cr + EN_CR_BLOCK_TIMER) - I32(EN_FIELDS);
        if (I32(cr + EN_CR_BLOCK_TIMER) > 0)
            return;
        I32(cr + EN_CR_BLOCK_TIMER) = I32(cr + EN_CR_BLOCK_TIMER) + 3;
        PlayerXpGain(I32(cr + EN_CR_PLAYER_REACH), -1, -2);
        I32(EN_HIT_WORD) = 1;
        GVAR(uint16_t, cr + EN_CR_HIT_COUNT) = (uint16_t)(GVAR(uint16_t, cr + EN_CR_HIT_COUNT) + 1u);
        if (U32(cr + EN_CR_NODE_1C0) == 0)
            U32(cr + EN_CR_NODE_1C0) = MBNewObjectNodeByName(STR_EN_DEAD_NODE, 0, U32(cr + EN_CR_NODE), 0x800);
        /* the original compares before its store (SWC1 in the delay slot), so a trap leaves +0x1E4 unchanged */
        float left = gfp_sub(F32(cr + EN_CR_W1E4), F32(cr + EN_CR_STRENGTH), 0x8002F774u);
        int32_t alive = gfp_le(0.0f, left, 0x8002F77Cu);
        F32(cr + EN_CR_W1E4) = left;
        if (alive) {
            gdl_call_i4(FN_EN_SOUND_CONTACT_HIT, cr + EN_CR_POS, (uint32_t)I32(cr + EN_CR_PLAYER_REACH), 0, 0);
            U32(EN_STRUCK_WORD) = 1;
            return;
        }
        I32(cr + EN_CR_FUSE) = 1;
        gdl_call_i4(FN_EN_SOUND_CONTACT_DIE, cr + EN_CR_POS, 0, 0, 0);
        who = I32(cr + EN_CR_PLAYER_REACH);
    } else {
        if (I32(cr) != 0x1C) {
            if (I16(cr + EN_CR_AI) == 0x1F)
                return;
            GVAR(uint16_t, cr + EN_CR_HIT_PLAYER) = GVAR(uint16_t, cr + EN_CR_PLAYER_REACH);
            EnemyActionRequest(cr, (GVAR(uint16_t, cr + EN_CR_HIT_COUNT) & 7u) == 7u ? 0x10u : 0xCu);
            return;
        }
        if (I32(EN_LAST_ACTIVATOR) >= 0)
            GVAR(uint16_t, EN_PLAYER(I32(EN_LAST_ACTIVATOR)) + 0x8F0) = 0;
        who = I32(cr + EN_CR_PLAYER_REACH);
        I32(EN_LAST_ACTIVATOR) = who;
        GVAR(uint16_t, EN_PLAYER(who) + 0x8F0) = 1;
        HelpMessageShow(0x32, I32(EN_PLAYER(who)), EN_PLAYER(who) + EN_PL_MSG_POS);
        who = I32(EN_LAST_ACTIVATOR);
    }
    EnemyKill(cr, who);
}

/* ---- round 5: the floor probe of a creature step (0x8002FB18) ---- */
#define EN_PROBE_RESULT 0x80226640u  /* CollProbeVertical result buffer of the creature steps: +0x24 / +0x28 hit point / height */
#define EN_CR_FLOOR_Y 0x270u         /* float [C] floor height under the creature */
#define EN_CR_LIFT 0x200u            /* float [C] extra height (set by EnemyModelBuild) */
#define EN_CR_OLD_POS 0x2C8u         /* float[3] [C] position of the last step */
#define EN_FLOOR_FALLBACK_Y 0x8021CE60u /* float [C]: floor height used when none is found */

/* 0x8002FB18 enemy_8002fb18: probes the floor ahead of creature `cr` at `pos` that moves by `vel` (body `radius` and
 * `height`; `mode` the wall rule: 1 and 3 slide along a wall, 2 and 3 are stopped by it).  The probe point is `pos`
 * plus `vel` stretched to `radius` plus its length (CollProbeVertical, kind 2, down to -10); a hit goes through
 * CreatureHazardHit, a miss keeps the floor below the creature (+0x270 = fallback - 1000) or stops it (`vel` x and z
 * cleared) when it has no acceleration.  The floor found may differ from the creature's floor by at most
 * 2 x (height + radius), half of it for a kind-0x1A or low creature heading away from its last position (+0x2C8);
 * beyond a tenth of the height a second probe at `pos` plus the whole `vel` must hit too.  Mode 1 / 3 then slide the
 * move along the wall (SlideAgainstWallXZ: stopped when the creature has AI flag 1 or the slide fails), mode 2 stops it.
 * Returns the floor surface found (0 when none: the move is stopped), and copies its matrix to the extra node. */
int32_t CreatureFloorStep(gaddr cr, gaddr pos, gaddr vel, float radius, int32_t mode, float height)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    /* Precise FP (gdl_guest_fp_ops.h): every FP instruction at its raw PC in raw order, with the original's frame
     * stores of the old-position differences (+0x40) and their sums with the move (+0x50) */
    gaddr frame = gdl_guest_frame(0xA0);
    gaddr v = frame + 0x30, q = frame + 0x20, d = frame + 0x40, e = frame + 0x50;
    float hr = gfp_add(height, radius, 0x8002FB5Cu);
    float lim = gfp_add(hr, hr, 0x8002FB70u); /* the delay slot of the kind test: always */
    float floor_y, len, k, rh, lift, dy, ad, sq;
    int32_t res;
    if (I32(cr) == 0x1A || gfp_le(F32(cr + EN_CR_HEIGHT), 2.0f, 0x8002FB80u)) {
        float a = gfp_sub(F32(cr + EN_CR_OLD_POS), F32(pos), 0x8002FB94u);
        F32(d) = a;
        float b = gfp_sub(F32(cr + EN_CR_OLD_POS + 4), F32(pos + 4), 0x8002FBA4u);
        F32(d + 4) = b;
        float c = gfp_sub(F32(cr + EN_CR_OLD_POS + 8), F32(pos + 8), 0x8002FBB4u);
        F32(d + 8) = c;
        float e0 = gfp_add(a, F32(vel), 0x8002FBC0u);
        F32(e) = e0;
        float e1 = gfp_add(b, F32(vel + 4), 0x8002FBCCu);
        float l0 = gfp_mul(b, b, 0x8002FBD0u);
        F32(e + 4) = e1;
        float r0 = gfp_mul(e1, e1, 0x8002FBDCu);
        float e2 = gfp_add(c, F32(vel + 8), 0x8002FBE0u);
        l0 = gfp_madd(a, a, l0, 0x8002FBE4u);  /* |old - pos|^2 */
        l0 = gfp_madd(c, c, l0, 0x8002FBE8u);
        r0 = gfp_madd(e0, e0, r0, 0x8002FBECu); /* |old - pos + vel|^2 */
        F32(e + 8) = e2;
        r0 = gfp_madd(e2, e2, r0, 0x8002FBF4u);
        if (gfp_lt(l0, r0, 0x8002FBF8u)) /* heading away from the last position: half the limit */
            lim = gfp_mul(hr, 0.5f, 0x8002FC0Cu);
    }
    F32(v) = F32(vel);
    F32(v + 4) = F32(vel + 4);
    F32(v + 8) = F32(vel + 8);
    len = VecNormalizeApprox(GPTR(float, v));
    k = gfp_add(radius, len, 0x8002FC30u);
    F32(v) = gfp_mul(F32(v), k, 0x8002FC38u);
    F32(v + 4) = gfp_mul(F32(v + 4), k, 0x8002FC40u);
    F32(v + 8) = gfp_mul(F32(v + 8), k, 0x8002FC48u);
    F32(q) = gfp_add(F32(pos), F32(v), 0x8002FC5Cu);
    F32(q + 4) = gfp_add(F32(pos + 4), F32(v + 4), 0x8002FC74u);
    rh = gfp_mul(radius, 0.5f, 0x8002FC84u);
    F32(q + 8) = gfp_add(F32(pos + 8), F32(v + 8), 0x8002FC94u);
    res = CollProbeVertical(q, EN_PROBE_RESULT, rh, 1.0f, en_bits(0xC1200000u), 0, 2);
    if (res == 0) {
        sq = gfp_mul(F32(cr + 0x248), F32(cr + 0x248), 0x8002FCE4u);
        sq = gfp_madd(F32(cr + 0x240), F32(cr + 0x240), sq, 0x8002FCF8u);
        if (gfp_lt(sq, en_bits(0x3C23D70Au), 0x8002FCFCu)) {
            F32(vel + 8) = 0.0f;
            F32(vel) = 0.0f;
        } else {
            F32(cr + EN_CR_FLOOR_Y) = gfp_sub(F32(EN_FLOOR_FALLBACK_Y), en_bits(0x447A0000u), 0x8002FD18u);
        }
        gdl_guest_frame_release();
        return 0;
    }
    CreatureHazardHit(cr, (gaddr)res, pos, EN_PROBE_RESULT + 0x24);
    lift = F32(cr + EN_CR_LIFT);
    floor_y = F32(EN_PROBE_RESULT + 0x28);
    dy = gfp_sub(F32(cr + EN_CR_FLOOR_Y), lift, 0x8002FD24u);
    dy = gfp_sub(floor_y, dy, 0x8002FD30u);
    ad = __builtin_fabsf(dy); /* ABS.S: no event */
    if (gfp_lt(lim, ad, 0x8002FD38u)) {
        sq = gfp_mul(F32(cr + 0x248), F32(cr + 0x248), 0x8002FD48u);
        sq = gfp_madd(F32(cr + 0x240), F32(cr + 0x240), sq, 0x8002FD5Cu);
        if (gfp_lt(sq, en_bits(0x3C23D70Au), 0x8002FD60u)) {
            F32(vel + 8) = 0.0f;
            F32(vel) = 0.0f;
        } else {
            F32(cr + EN_CR_FLOOR_Y) = gfp_add(floor_y, lift, 0x8002FD68u); /* the likely branch's delay slot */
        }
        gdl_guest_frame_release();
        return 0;
    }
    if (gfp_lt(gfp_mul(height, en_bits(0x3DCCCCCDu), 0x8002FD94u), ad, 0x8002FD98u)) {
        F32(q) = gfp_add(F32(pos), F32(vel), 0x8002FDACu);
        F32(q + 4) = gfp_add(F32(pos + 4), F32(vel + 4), 0x8002FDBCu);
        F32(q + 8) = gfp_add(F32(pos + 8), F32(vel + 8), 0x8002FDCCu);
        rh = gfp_mul(radius, 0.5f, 0x8002FDD8u);
        res = CollProbeVertical(q, EN_PROBE_RESULT, rh, 1.0f, en_bits(0xC1200000u), 0, 2);
        if (res == 0) {
            F32(vel + 8) = 0.0f;
            F32(vel) = 0.0f;
            gdl_guest_frame_release();
            return 0;
        }
        floor_y = F32(EN_PROBE_RESULT + 0x28);
    }
    if ((uint32_t)(mode - 1) < 2u || (mode == 3 && U32(EN_CWALL_OBJ) != (uint32_t)res)) {
        if ((mode != 1 && mode != 3) || (U32(cr + EN_CR_AI_FLAGS) & 1u) != 0 ||
            SlideAgainstWallXZ(GPTR(const float, pos), GPTR(float, vel), GPTR(const float, EN_CWALL_PT),
                               GPTR(const float, EN_CWALL_NORMAL), radius) < 0) {
            F32(vel + 8) = 0.0f;
            F32(vel) = 0.0f;
            gdl_guest_frame_release();
            return 0;
        }
        /* a slide stores floor + lift here and again at the common store below (raw 8002FE88 / 8002FEAC) */
        F32(cr + EN_CR_FLOOR_Y) = gfp_add(floor_y, F32(cr + EN_CR_LIFT), 0x8002FE88u);
    }
    F32(cr + EN_CR_FLOOR_Y) = gfp_add(floor_y, F32(cr + EN_CR_LIFT), 0x8002FEACu);
    if (U32(cr + EN_CR_NODE_1BC) != 0)
        MatCopy3x3(GPTR(const float, EN_PROBE_RESULT), GPTR(float, U32(cr + EN_CR_NODE_1BC) + 0x3C));
    gdl_guest_frame_release();
    return res;
}

/* 0x8002FF04 enemy_8002ff04: the floors and walls of the move of creature `index` (speed = its horizontal speed this
 * step; EnemyMove).  A creature that is not moving and stands on a surface without the carrying flag 0x1000 is left
 * alone (only the fall below).  Otherwise: with the creature moving, CreatureWallSlide traces it (half the radius for
 * kind 0x1A); then CreatureFloorStep probes the floor at the effective position (record +0x48 raised by 2) with the
 * wall result as its mode and the speed as its height.  A floor found becomes the creature's surface (+0x274; a wall
 * surface with flags 0x38 stops a small creature: result 2, no x / z motion); none found keeps the previous
 * surface when it carries (0x1000) or tries once more with half the radius and no x / z motion, taking the floor
 * under the creature (+0x270 = floor + lift) .  The node hangs under the carrying surface's node (+0x28 of the
 * surface when it carries, else the root); +0x278 keeps the surface flags.  A creature that stands still (horizontal
 * motion below 0.01) turns by its AI word (bounce helpers; 0 sweeps, 7, 8, 10, 0x14 have their own, else a
 * cooldown of 20) and sets +0x1DE.  Falling: the fall (+0x270 - y) is at most -16 dt per field's worth; a drop of more than 5
 * hurts the creature by 100000.  The vertical motion and +0x270 follow.  Returns the wall result 0 .. 2. */
int32_t CreatureFloorsWalls(int32_t index, float speed)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    gaddr cr = EN_CREATURE(index), vel = cr + EN_CR_VEL_X;
    gaddr frame = gdl_guest_frame(0x68);
    gaddr q = frame + 0x20;
    int32_t ai = I16(cr + EN_CR_AI), wall = 0;
    gaddr surf;
    float fall, minfall = F32(EN_DT) * -16.0f;
    if (I32(cr) == 0x1C || !(I32(cr + EN_CR_COOLDOWN) > 0))
        GVAR(uint16_t, cr + EN_CR_KILLER) = 0;
    if (!(I16(cr + EN_CR_MOVING) == 0 && U32(cr + 0x274) != 0 && (U32(U32(cr + 0x274) + 0x10) & 0x1000u) == 0))
    {
        float radius = F32(cr + EN_CR_RADIUS);
        F32(q) = F32(cr + EN_CR_FX_POS);
        F32(q + 4) = F32(cr + EN_CR_FX_POS + 4);
        F32(q + 8) = F32(cr + EN_CR_FX_POS + 8);
        F32(q + 4) = F32(q + 4) + 2.0f;
        if (I16(cr + EN_CR_MOVING) != 0) {
            float r = I32(cr) == 0x1A ? radius * 0.5f : radius;
            wall = CreatureWallSlide(cr, q, vel, r);
            if (wall == 3 && F32(cr + EN_CR_HEIGHT) <= 2.0f) {
                wall = 2;
                F32(vel + 8) = 0.0f;
                F32(vel) = 0.0f;
            }
        }
        surf = (gaddr)CreatureFloorStep(cr, q, vel, radius, wall, speed);
        if (surf != 0) {
            U32(cr + 0x274) = surf;
            if (F32(cr + EN_CR_HEIGHT) <= 2.0f && (U32(surf + 0x10) & 0x38u) != 0) {
                wall = 2;
                F32(vel + 8) = 0.0f;
                F32(vel) = 0.0f;
            }
        } else if (U32(cr + 0x274) == 0 || (U32(U32(cr + 0x274) + 0x10) & 0x1000u) != 0) {
            radius = radius * 0.5f;
            F32(vel + 8) = 0.0f;
            F32(vel) = 0.0f;
            surf = (gaddr)CollProbeVertical(q, EN_PROBE_RESULT, radius, 1.0f, en_bits(0xC1200000u), 0, 2);
            if (surf != 0) {
                F32(cr + EN_CR_FLOOR_Y) = F32(EN_PROBE_RESULT + 0x28) + F32(cr + EN_CR_LIFT);
                if (U32(cr + EN_CR_NODE_1BC) != 0)
                    MatCopy3x3(GPTR(const float, EN_PROBE_RESULT), GPTR(float, U32(cr + EN_CR_NODE_1BC) + 0x3C));
            }
        }
        if (surf == 0 || U32(surf + 0x28) == 0 || (U32(surf + 0x10) & 0x1000u) == 0)
            MBNodeReparent(U32(cr + EN_CR_NODE), U32(EN_ROOT_NODE));
        else
            MBNodeReparent(U32(cr + EN_CR_NODE), U32(surf + 0x28));
        U32(cr + 0x278) = surf == 0 ? 0 : U32(surf + 0x10);
        if (ApproxLength2D(F32(vel), F32(vel + 8)) < en_bits(0x3C23D70Au)) {
            switch (ai) {
            case 0: EnemyBounceSweep(index); break;
            case 7: EnemyBounce3(index, 10, 0x3C); break;
            case 8: EnemyBounce2(index, 5, 0x3C); break;
            case 10: EnemyBounce(index, 10, 0x3C); break;
            case 0x14: EnemyBounceBack(index, 3, 0x1E); break;
            default: EnemySetCooldown(index, 0x14); break;
            }
            GVAR(uint16_t, cr + EN_CR_KILLER) = 1;
        }
    }
    fall = F32(cr + EN_CR_FLOOR_Y) - F32(cr + EN_CR_POS + 4);
    if (fall < en_bits(0xC0A00000u))
        EnemyDamage(cr, en_bits(0x47C34F80u), -1, 0, 0, 0, 0);
    if (!(minfall <= fall))
        fall = minfall;
    F32(vel + 4) = F32(vel + 4) + fall;
    F32(cr + EN_CR_FLOOR_Y) = F32(cr + EN_CR_POS + 4) + fall;
    gdl_guest_frame_release();
    return wall;
}
