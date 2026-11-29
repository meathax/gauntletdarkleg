/* Module "enemy_update" (0x8003D6D4 .. 0x800408C0): the per-frame update of
 * the level items and world objects.  See enemy_update.h. */
#include "gdl_fp.h"
#include "gdl_guest_fp_ops.h" /* precise FP: EnemyUpdateAll and GeneratorSpawnSpecial report every FP instruction at its raw PC */
#include "game/saved_width.h" /* registers saved by a child on some paths only (save width) */
#include "game/world.h" /* world module called as C (harness owner round 5) */
#include "game/camera.h" /* camera module called as C (harness owner round 5) */
#include "game/enemy_update.h"
#include "engine/gdl_engine.h"
#include "engine/mb_tree.h"
#include "engine/mb_assets.h"
#include "game/anim.h"
#include "game/collision.h"
#include "game/pickups_hud.h"
#include "math/gdl_math.h"
#include "libm/gdl_libm.h"

#define I32(a) GVAR(int32_t, a)
#define U32(a) GVAR(uint32_t, a)
#define I16(a) GVAR(int16_t, a)
#define U16(a) GVAR(uint16_t, a)
#define F32(a) GVAR(float, a)
#define CRF(c, off) GVAR(float, (c) + (off))
#define CRI(c, off) GVAR(int32_t, (c) + (off))
#define CRH(c, off) GVAR(int16_t, (c) + (off))

static inline float fbits(uint32_t u) { return gdl_bits_float(u); }
#define PI_F       fbits(0x40490FDBu)
#define MINUS_PI_F fbits(0xC0490FDBu)
#define TWO_PI_F   fbits(0x40C90FDBu)

/* ---- precise forms (gdl_guest_fp_ops.h): the inline copies inside EnemyUpdateAll / GeneratorSpawnSpecial,
 * every FP instruction at its raw PC in raw order.  MOV.S raises nothing and has no call. ---- */

/* the angle wrap with the store the original does in the delay slot of the first compare (after it, before
 * the SUB / ADD): store may be NULL */
static float wrap_angle_p(float a, float *store, uint32_t pc_lt, uint32_t pc_sub, uint32_t pc_le, uint32_t pc_add)
{
    int above = gfp_lt(PI_F, a, pc_lt);
    if (store)
        *store = a;
    if (above)
        return gfp_sub(a, TWO_PI_F, pc_sub);
    if (gfp_le(a, MINUS_PI_F, pc_le))
        return gfp_add(a, TWO_PI_F, pc_add);
    return a;
}

/* |a - b|, the inline form the original repeats: SUB.S x at pc, SUB y +0x10, MUL y*y +0x20, SUB z +0x24,
 * MADD x +0x28, MADD z +0x2C, SQRT +0x30, C.EQ (NaN test) +0x34; a NaN from SQRT.S traps (Invalid) before the
 * library fallback, which is therefore dead (waived) */
static float dist3_p(const float *a, const float *b, uint32_t pc)
{
    float dx = gfp_sub(a[0], b[0], pc);
    float dy = gfp_sub(a[1], b[1], pc + 0x10u);
    float yy = gfp_mul(dy, dy, pc + 0x20u);
    float dz = gfp_sub(a[2], b[2], pc + 0x24u);
    float sum = gfp_madd(dx, dx, yy, pc + 0x28u);
    float d;

    sum = gfp_madd(dz, dz, sum, pc + 0x2Cu);
    d = gfp_sqrt(sum, pc + 0x30u);
    if (!gfp_eq(d, d, pc + 0x34u))
        d = gdl_sqrtf(sum);
    return d;
}

/* distance from the target of the current game camera to p (dist3_p at pc) */
static float camera_distance_p(const float *p, uint32_t pc)
{
    return dist3_p(GPTR(float, G_GAME_CAMERAS + (uint32_t)I32(G_CUR_CAMERA) * 0x140u + 0xF8u), p, pc);
}

/* ---- bridges to guest code ---- */
static int32_t spawn_creature(gaddr pos, int32_t kind, int32_t level, gaddr dir, float radius, int32_t ai, gaddr item, int32_t silent)
{
    gdl_guest_regs r = { { pos, (uint32_t)kind, (uint32_t)level, dir } };

    r.stack[0] = gdl_fbits(radius);
    r.stack[1] = (uint32_t)ai;
    r.stack[2] = item;
    r.stack[3] = (uint32_t)silent;
    r.stack_words = 4;
    gdl_guest_call(FN_EU_SPAWN, &r);
    return (int32_t)r.v0;
}
static void call1(gaddr fn, uint32_t a0) { gdl_call_i4(fn, a0, 0, 0, 0); }
static void missile(int32_t kind, gaddr pos) { gdl_call_i4(FN_EU_MISSILE, (uint32_t)kind, 0xFFFFFFFFu, pos, 0); }

/* 0x8003D6D4  Whether an item is on screen.  An item already marked on screen
 * (flag 0x4000) whose node is not hidden answers from the drawing of the last
 * frame: the visible bit of its animation root node, or of its node when it has
 * no animation tree (a node that is not an object counts as visible).  Otherwise
 * the sphere at +0x3C with the item radius is tested against the view. */
int32_t EnemyIsOnScreen(gaddr item)
{
    Item *it = ItemAt(item);
    MBNode *node;

    if (!(it->flags & 0x4000) || ((node = GPTR(MBNode, it->node))->flags & MB_NODE_HIDDEN))
        return MBSphereInView(GPTR(float, item + 0x3C), it->radius);
    if (it->atree.root != 0)
        return GPTR(MBNode, GVAR(gaddr, it->atree.root))->frame_result & MB_NODE_RESULT_VISIBLE;
    if (node->type != MB_NODE_OBJECT)
        return 1;
    return node->frame_result & MB_NODE_RESULT_VISIBLE;
}

/* 0x8003D750  Distance from pos to the nearest player in play (1000 when
 * there is none nearer).  In game state 0x8008 the players do not count: the
 * answer is 10 when the eye of camera 0 is within 100 and a sphere of radius 2
 * at pos is in view, else 1000. */
float EnemyNearestPlayerDist(const float *pos)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    float best = 1000.0f;

    if (I32(G_GAME_STATE) == 0x8008) {
        const float *eye = GPTR(float, G_GAME_CAMERAS + 0x4Cu);
        if (gfp_lt(dist3_p(eye, pos, 0x8003D798u), 100.0f, 0x8003D7ECu) && MBSphereInView(pos, 2.0f) != 0)
            best = 10.0f;
        return best;
    }
    for (int32_t p = 0; p < 4; p++) {
        uint32_t rec = G_PLAYERS + (uint32_t)p * PLAYER_SIZE;
        if (I32(rec + PL_STATE) == 1) {
            float d = dist3_p(GPTR(float, rec + PL_POS), pos, 0x8003D844u);
            if (!gfp_le(best, d, 0x8003D88Cu))
                best = d;
        }
    }
    return best;
}

/* 0x8003D8C8  Generator pace for this frame from the game speed: the rate
 * (0.05 .. 0.1 at speeds up to 1; above, the speed minus the extra players,
 * clamped to a window that rises with the speed), halved after level 0.  Sets
 * G_GEN_RATE2 = 2 * rate and the spawn delays 30 / rate and 90 / rate. */
void GeneratorPaceUpdate(void)
{
    float pace = F32(G_PACE_SPEED);
    float rate;

    if (gfp_lt(1.0f, pace, 0x8003D8D8u)) {
        int32_t extra = I32(G_ACTIVE_PLAYERS) - I32(G_PLAYER_COUNT);
        float rise, x, lo, hi, n;

        if (extra < 0)
            extra = 0;
        else if (3 < extra)
            extra = 3;
        rise = gfp_sub(F32(G_PACE_SPEED), 1.0f, 0x8003D934u);
        n = gfp_add(gfp_cvt_s_w(extra, 0x8003D93Cu), 1.0f, 0x8003D940u);
        rise = gfp_mul(rise, 0.05f, 0x8003D950u);
        x = gfp_sub(pace, n, 0x8003D954u);
        lo = gfp_add(0.1f, rise, 0x8003D958u);
        hi = gfp_add(0.7f, rise, 0x8003D95Cu);
        if (gfp_lt(x, lo, 0x8003D964u))
            rate = lo;
        else
            rate = gfp_le(x, hi, 0x8003D970u) ? x : hi;
    } else {
        float x = gfp_mul(pace, 0.1f, 0x8003D988u);
        if (gfp_lt(x, 0.05f, 0x8003D998u))
            rate = 0.05f;
        else
            rate = gfp_le(x, 0.1f, 0x8003D9ACu) ? x : 0.1f;
    }
    if (0 < I32(G_LEVEL_STATE))
        rate = gfp_mul(rate, 0.5f, 0x8003D9CCu);
    {
        /* raw order: the doubled rate is stored after the first delay multiply */
        float twice = gfp_add(rate, rate, 0x8003D9D8u);
        float inv = gfp_div(1.0f, rate, 0x8003D9DCu);
        float lo = gfp_mul(inv, 30.0f, 0x8003D9ECu);
        float hi;
        F32(G_GEN_RATE2) = twice;
        hi = gfp_mul(inv, 90.0f, 0x8003DA00u);
        I16(G_GEN_DELAY_MIN) = (int16_t)gfp_trunc_w(lo, 0x8003DA04u);
        I16(G_GEN_DELAY_MAX) = (int16_t)gfp_trunc_w(hi, 0x8003DA14u);
    }
}

/* 0x8003DA24  Creatures a generator keeps alive: the count of its level
 * (G_GEN_LIMITS, level clamped to 1..3) times the game speed (clamped to
 * 0.25 .. 3, +0.5 in level mode 5, +1 in mode 6), rounded, clamped to 1..10. */
int32_t GeneratorMaxAlive(const ItemGenerator *gen)
{
    int32_t idx = gen->level - 1;
    float pace = F32(G_PACE_SPEED);
    float scale;
    int32_t n;

    if (idx < 0)
        idx = 0;
    else if (2 < idx)
        idx = 2;
    if (gfp_lt(pace, 0.25f, 0x8003DA54u))
        scale = 0.25f;
    else
        scale = gfp_le(pace, 3.0f, 0x8003DA74u) ? pace : 3.0f;
    if (I32(G_LEVEL_MODE) == 5)
        scale = gfp_add(scale, 0.5f, 0x8003DA98u);
    if (I32(G_LEVEL_MODE) == 6)
        scale = gfp_add(scale, 1.0f, 0x8003DAACu);
    n = gfp_trunc_w(gfp_madd(gfp_cvt_s_w(GVAR(int32_t, G_GEN_LIMITS + (uint32_t)idx * 4u), 0x8003DAC8u), scale, 0.5f,
                             0x8003DACCu), 0x8003DAD0u);
    if (n <= 0)
        return 1;
    return (10 < n) ? 10 : n;
}

/* 0x8003DAF8  Count the spawn timer of a generator down by the fields of this
 * frame when it may spawn: not paused, no debug camera, room for a creature
 * (max_alive > 0), on screen if only on-screen generators spawn, not in game
 * state 0x400B, and a player within 50 of pos.  1 when the timer has run out. */
int32_t GeneratorTimerDue(gaddr item, const float *pos, int32_t max_alive, int32_t on_screen)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    ItemGenerator *gen = ItemGen(ItemAt(item));
    uint32_t t;

    {
        saved_width sw; /* the early returns keep s1..s3 (published here, before the distance) */
        saved_width_begin(&sw, 0x000E0000u);
        saved_width_end(&sw);
    }
    if ((I32(G_PAUSED) | I32(G_DEBUG_CAMERA)) != 0)
        return 0;
    if (max_alive <= 0)
        return 0;
    if (I32(G_GEN_ONSCREEN_ONLY) != 0 && on_screen == 0)
        return 0;
    if (I32(G_GAME_STATE) == 0x400B)
        return 0;
    {
        saved_width sw; /* s1..s3 come back sign-extended iff EnemyNearestPlayerDist (it saves them) ran */
        float d;
        saved_width_begin(&sw, 0x000E0000u);
        d = EnemyNearestPlayerDist(pos);
        saved_width_sext(&sw, 0x000E0000u);
        saved_width_end(&sw);
        if (gfp_lt(50.0f, d, 0x8003DB64u))
            return 0;
    }
    t = (uint32_t)(uint16_t)gen->timer - U16(G_FIELDS_THIS_FRAME);
    gen->timer = (int16_t)t;
    return (int32_t)(t << 16) < 1;
}

/* 0x8003DBA4  Restart the spawn timer of a generator: the delay at the current
 * phase between G_GEN_DELAY_MIN and G_GEN_DELAY_MAX, then the phase advances by
 * 1 / (2 * max_alive) and wraps to 0 after 1. */
void GeneratorNextDelay(gaddr item, int32_t max_alive)
{
    ItemGenerator *gen = ItemGen(ItemAt(item));
    float step = gfp_div(1.0f, gfp_cvt_s_w((int32_t)((uint32_t)max_alive << 1), 0x8003DBB4u), 0x8003DBB8u);
    int16_t lo = I16(G_GEN_DELAY_MIN);
    int16_t hi = I16(G_GEN_DELAY_MAX);
    float phase = gen->phase;
    float flo = gfp_cvt_s_w(lo, 0x8003DBD8u);
    float range = gfp_cvt_s_w(hi - lo, 0x8003DBE4u);
    float next = gfp_add(phase, step, 0x8003DBECu);
    int over;

    gen->timer = (int16_t)gfp_trunc_w(gfp_madd(phase, range, flo, 0x8003DBF0u), 0x8003DBF4u);
    over = gfp_lt(1.0f, next, 0x8003DC00u);
    gen->phase = next;
    if (over)
        gen->phase = 0.0f;
}

/* face a creature just spawned like its generator (the spawn's facing plus the
 * generator angle) and remember where it started */
typedef struct FacePcs { uint32_t add, lt, sub, le, add2; } FacePcs;
static const FacePcs FACE_SPECIAL = { 0x8003DCF0u, 0x8003DD00u, 0x8003DD1Cu, 0x8003DD2Cu, 0x8003DD44u };   /* GeneratorSpawnSpecial */
static const FacePcs FACE_GENERATOR = { 0x8003F34Cu, 0x8003F35Cu, 0x8003F36Cu, 0x8003F380u, 0x8003F388u }; /* EnemyUpdateAll class 3 */
static void creature_face(gaddr c, float angle, const FacePcs *pc)
{
    float yaw = gfp_add(angle, CRF(c, CR_YAW_BASE), pc->add);
    float x, y, z;

    yaw = wrap_angle_p(yaw, &CRF(c, CR_YAW), pc->lt, pc->sub, pc->le, pc->add2); /* CR_YAW = the sum, then the wrap */
    x = CRF(c, CR_POS);
    y = CRF(c, CR_POS + 4);
    z = CRF(c, CR_POS + 8);
    CRF(c, CR_YAW) = yaw;
    CRF(c, CR_YAW_WANT) = yaw;
    CRI(c, CR_ANGLES) = 0;
    CRI(c, CR_ANGLES + 8) = 0;
    CRF(c, CR_ANGLES + 4) = yaw;
    CRF(c, CR_HOME) = x;
    CRF(c, CR_HOME + 4) = y;
    CRF(c, CR_HOME + 8) = z;
}

/* 0x8003DC18  Spawn the one creature of a burst generator (mode 11: the
 * creature bursts out, state 9; mode 15: it appears from the ground) unless one
 * was spawned already. */
void GeneratorSpawnSpecial(gaddr item, int32_t mode)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    Item *it = ItemAt(item);
    ItemGenerator *gen = ItemGen(it);
    float radius;
    gaddr pos, dir, c;
    int32_t idx;

    if (gen->spawned != 0)
        return;
    radius = ItemDefAt(it->def)->size_x;
    pos = gdl_guest_alloca(16);
    dir = gdl_guest_alloca(16);
    CopyVec48((const float *)it, GPTR(float, pos));
    CopyVec20((const float *)it, GPTR(float, dir));
    idx = spawn_creature(pos, gen->kind, gen->level, dir, radius, gen->mode, item, 0);
    if (idx < 0)
        return;
    c = CREATURE(idx);
    CRH(c, CR_EMERGE) = (mode == 15) ? 2 : 0;
    CRH(c, CR_SPAWN_MODE) = (int16_t)mode;
    if (mode == 11)
        CRI(c, CR_STATE) = 9;
    creature_face(c, gen->angle, &FACE_SPECIAL);
    gen->spawned = (int8_t)(gen->spawned + 1);
}

/* side step of mode 12: the point 3.5 to the side of the creature, at the
 * generator angle turned by +-pi/2 */
typedef struct SidePcs { uint32_t sum, lt, sub, le, add, x, y, z; } SidePcs;
static const SidePcs SIDE_LEFT = { 0x8003DE30u, 0x8003DE40u, 0x8003DE5Cu, 0x8003DE6Cu, 0x8003DE84u, 0x8003DECCu, 0x8003DEDCu, 0x8003DEECu };
static const SidePcs SIDE_RIGHT = { 0x8003DF38u, 0x8003DF48u, 0x8003DF64u, 0x8003DF74u, 0x8003DF8Cu, 0x8003DFD4u, 0x8003DFE4u, 0x8003DFF4u };
/* turn > 0: ADD.S angle + turn; turn < 0: the original subtracts pi/2 (SUB.S angle - |turn|) */
static void side_step_target(ItemGenerator *gen, gaddr c, float turn, const SidePcs *pc)
{
    float base[3], angles[3], m[12], v[3], out[3];
    float a;

    base[0] = CRF(c, CR_POS);
    base[1] = CRF(c, CR_POS + 4);
    base[2] = CRF(c, CR_POS + 8);
    a = (turn < 0.0f) ? gfp_sub(gen->angle, -turn, pc->sum) : gfp_add(gen->angle, turn, pc->sum);
    a = wrap_angle_p(a, NULL, pc->lt, pc->sub, pc->le, pc->add);
    angles[0] = 0.0f;
    angles[1] = a;
    angles[2] = 0.0f;
    MatFromAngles(m, angles);
    v[0] = 0.0f;
    v[1] = 0.0f;
    v[2] = 3.5f;
    MatRotateVec(v, out, m);
    CRF(c, CR_STEP_POS) = gfp_add(base[0], out[0], pc->x);
    CRF(c, CR_STEP_POS + 4) = gfp_add(base[1], out[1], pc->y);
    CRF(c, CR_STEP_POS + 8) = gfp_add(base[2], out[2], pc->z);
}

/* 0x8003DDA4  Mode 12 (side by side): the first creature of a wave steps 3.5
 * to the left, the second to the right (CR_STEP 1 / 2 when the step is free),
 * later ones stay (CR_STEP 4).  A placed creature counts; once the generator
 * holds its maximum the wave ends (hold 7, step 3). */
void GeneratorPlaceSideStep(ItemGenerator *gen, int32_t creature)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr c = CREATURE(creature);
    int8_t step;

    CRI(c, CR_STEP) = 0;
    step = gen->step;
    if (step == 0) {
        side_step_target(gen, c, fbits(0x3FC90FDBu), &SIDE_LEFT);
        if (gdl_call_i4(FN_EU_STEP_CHECK, (uint32_t)creature, c + CR_STEP_POS, 0, 0) != 0)
            CRI(c, CR_STEP) = 1;
    } else if (step == 1) {
        side_step_target(gen, c, -fbits(0x3FC90FDBu), &SIDE_RIGHT);
        if (gdl_call_i4(FN_EU_STEP_CHECK, (uint32_t)creature, c + CR_STEP_POS, 0, 0) != 0)
            CRI(c, CR_STEP) = 2;
    } else {
        CRI(c, CR_STEP) = 4;
        CRF(c, CR_STEP_POS) = CRF(c, CR_POS);
        CRF(c, CR_STEP_POS + 4) = CRF(c, CR_POS + 4);
        CRF(c, CR_STEP_POS + 8) = CRF(c, CR_POS + 8);
    }
    if (CRI(c, CR_STEP) != 0) {
        int8_t spawned;
        gen->spawned = (int8_t)(gen->spawned + 1);
        gen->step = (int8_t)(gen->step + 1);
        CRF(c, CR_HOME) = CRF(c, CR_POS);
        CRF(c, CR_HOME + 4) = CRF(c, CR_POS + 4);
        CRF(c, CR_HOME + 8) = CRF(c, CR_POS + 8);
        spawned = gen->spawned;
        if (!(spawned < GeneratorMaxAlive(gen))) {
            gen->hold = 7;
            gen->step = 3;
        }
    }
}

/* 0x8003E0AC  Mode 13 (chained): link the new creature behind the one the
 * generator spawned last and count it. */
void GeneratorPlaceChained(ItemGenerator *gen, int32_t creature)
{
    gaddr c = CREATURE(creature);
    int32_t prev = gen->chain;

    if (prev >= 0) {
        CRI(CREATURE(prev), CR_CHAIN_NEXT) = creature;
        prev = gen->chain;
    } else {
        prev = -1;
    }
    CRI(c, CR_CHAIN_PREV) = prev;
    CRI(c, CR_CHAIN_NEXT) = -1;
    gen->chain = (int8_t)creature;
    gen->spawned = (int8_t)(gen->spawned + 1);
    gen->step = (int8_t)(gen->step + 1);
}

/* 0x8003E138  Mode 14 (fanned): turn the new creature by +-pi/4, alternating
 * with the step count, and count it. */
void GeneratorPlaceFanned(ItemGenerator *gen, int32_t creature)
{
    gaddr c = CREATURE(creature);
    float yaw;

    if ((uint8_t)gen->step & 1) {
        yaw = gfp_sub(CRF(c, CR_YAW), fbits(0x3F490FDBu), 0x8003E180u);
        CRI(c, CR_STEP) = -1;
    } else {
        yaw = gfp_add(CRF(c, CR_YAW), fbits(0x3F490FDBu), 0x8003E19Cu);
        CRI(c, CR_STEP) = 1;
    }
    CRF(c, CR_YAW) = yaw;
    yaw = wrap_angle_p(CRF(c, CR_YAW), NULL, 0x8003E1BCu, 0x8003E1D8u, 0x8003E1E8u, 0x8003E200u);
    CRF(c, CR_YAW) = yaw;
    CRF(c, CR_YAW_WANT) = yaw;
    gen->spawned = (int8_t)(gen->spawned + 1);
    gen->step = (int8_t)(gen->step + 1);
}

/* 0x8003E228  Distance from pos to the nearest player in play, 100000 when
 * there is none (any game state). */
float NearestPlayerDistAll(const float *pos)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    float best = 100000.0f;

    for (int32_t p = 0; p < 4; p++) {
        uint32_t rec = G_PLAYERS + (uint32_t)p * PLAYER_SIZE;
        if (I32(rec + PL_STATE) == 1) {
            float d = dist3_p(pos, GPTR(float, rec + PL_POS), 0x8003E27Cu);
            if (!gfp_le(best, d, 0x8003E2C4u))
                best = d;
        }
    }
    return best;
}

/* 0x8003E300  Items in the collision grid around pos (radius) that are in
 * use, not timed out, of a solid definition and of class `type` (0: any; class
 * 4 only when not yet armed), present: the XZ distance from pos to their edge
 * (CopyVec48 position, minus the definition size).  *near_any receives the
 * smallest; the nearest of those flagged 0x4040 (on screen / always active) is
 * returned, its distance in *near_marked (100000 and 0 when there is none). */
gaddr ItemNearestTarget(const float *pos, float radius, int32_t type, float *near_marked, float *near_any)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    float best_any = 100000.0f;
    float best_marked = 100000.0f;
    gaddr found = 0;
    int32_t k;

    CollGridObjectQueryBegin(pos, radius);
    while ((k = CollGridObjectQueryNext()) >= 0) {
        gaddr item = GVAR(gaddr, G_ITEMS) + (uint32_t)k * ITEM_STRIDE;
        Item *it = ItemAt(item);
        ItemDef *def;
        float p[3], dx, dz, d;

        if ((int16_t)it->flags == -1 || (it->flags & 0x100))
            continue;
        def = ItemDefAt(it->def);
        if ((int16_t)def->pad_08 == 0)
            continue;
        if (type != 0) {
            if (def->type != type)
                continue;
            if (type == 4 && (ItemSpawn4(it)->trigger_bits & 1))
                continue;
        }
        if (ItemDefAt(it->def)->type == -1)
            continue;
        if (ITEM_HIDDEN(it) != 0)
            continue;
        CopyVec48((const float *)it, p);
        dx = gfp_sub(p[0], pos[0], 0x8003E40Cu);
        (void)gfp_sub(p[1], pos[1], 0x8003E41Cu); /* the original also forms dy (unused) */
        dz = gfp_sub(p[2], pos[2], 0x8003E42Cu);
        d = gfp_sub(ApproxLength2D(dx, dz), ItemDefAt(it->def)->size_x, 0x8003E440u);
        if (!gfp_le(best_any, d, 0x8003E44Cu))
            best_any = d;
        if ((it->flags & 0x4040) && gfp_lt(d, best_marked, 0x8003E458u)) {
            best_marked = d;
            found = item;
        }
    }
    if (near_marked)
        *near_marked = best_marked;
    if (near_any)
        *near_any = best_any;
    return found;
}

/* 0x8003E4B8  Arm (bit 0 of +0xCC) the nearest flagged class-4 item within 10
 * of pos. */
void ItemMarkNearestPost(const float *pos)
{
    float d;
    gaddr item = ItemNearestTarget(pos, 10.0f, 4, &d, NULL);

    if (item != 0 && gfp_lt(d, 10.0f, 0x8003E4F0u))
        ItemSpawn4(ItemAt(item))->trigger_bits |= 1;
}

/* ---- world objects (G_WOBJS) ----
 * +0x10 u32 flags: 0x100000 / 0x200000 moving down / up, 0x400000 / 0x800000 at the bottom / top,
 *       0x2000000 driven by its own animation, 0x4000000 locked, 0x20000000 moving;
 * +0x14 u16: low byte sound kind (0x14 / 0x16 gates), high byte behaviour (7 triggers, 8 always,
 *       0x10 fades, 0x20 returns); +0x16 state (0x10 moving, 0x20 open / up, low 4 bits players);
 * +0x17 state of the last frame; +0x28 node; +0x35 visibility byte. */
#define WOBJ_FLAGS 0x10u
#define WOBJ_KIND 0x14u
#define WOBJ_STATE 0x16u
#define WOBJ_PREV 0x17u
#define WOBJ_NODE 0x28u
#define WOBJ_SHOW 0x35u

/* 0x8003E518  Move the world objects of the level one frame: sounds on state
 * changes (gates, doors, lifts; one lift start per frame), fading objects,
 * objects that run their own animation (driven by the up / down flags) and
 * lifts that move their node height towards the open or closed height by at
 * most 4 * G_DT.  An object targeted by a player (ItemIsTargeted >= 2) holds
 * unless its behaviour has bit 8. */
void WorldObjectsUpdate(void)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    int32_t lift_started = 0;

    for (int32_t i = 0; i < I32(G_WOBJ_COUNT); i++) {
        gaddr save = gdl_guest_stack_save();
        gaddr w = GVAR(gaddr, G_WOBJS + (uint32_t)i * 4u);
        int32_t st = GVAR(int8_t, w + WOBJ_STATE);
        int32_t prev = GVAR(int8_t, w + WOBJ_PREV);
        int32_t targeted = ItemIsTargeted(w, 1);
        gaddr snd = gdl_guest_alloca(16);
        float *sp = GPTR(float, snd);
        float *height = GPTR(float, G_WOBJ_B + (uint32_t)i * 4u);
        float level;
        uint32_t kind, behaviour;
        int32_t moved;

        sp[0] = F32(GVAR(gaddr, w + WOBJ_NODE) + 0x60);
        sp[1] = F32(GVAR(gaddr, w + WOBJ_NODE) + 0x64);
        sp[2] = F32(GVAR(gaddr, w + WOBJ_NODE) + 0x68);
        kind = U16(w + WOBJ_KIND) & 0xFF;
        behaviour = U16(w + WOBJ_KIND) >> 8;
        level = F32(G_WOBJ_D + (uint32_t)i * 4u);
        if (gfp_le(0.0f, level, 0x8003E5DCu)) {
            if (kind == 0x14 || kind == 0x16) {
                if ((st & 0x20) != (prev & 0x20)) {
                    if (st & 0x20)
                        call1(FN_EU_SOUND_GATE_OPEN, snd);
                    else
                        call1(FN_EU_SOUND_GATE_CLOSE, snd);
                }
            } else if (gfp_le(10.0f, level, 0x8003E634u)) {
                if (gfp_eq(level, 11.0f, 0x8003E648u)) {
                    if ((st & 0x20) && !(prev & 0x20) && (U32(w + WOBJ_FLAGS) & 0xC00000))
                        gdl_call_i4(FN_EU_SOUND_DOOR, snd, (uint32_t)gfp_trunc_w(gfp_sub(level, 10.0f, 0x8003E67Cu), 0x8003E694u), 0, 0);
                } else if ((st & 0x10) != (prev & 0x10)) {
                    gdl_call_i4(FN_EU_SOUND_DOOR, snd, (uint32_t)gfp_trunc_w(gfp_sub(level, 10.0f, 0x8003E690u), 0x8003E694u), 0, 0);
                }
            } else if (st & 0x10) {
                if (lift_started == 0)
                    lift_started = (int32_t)gdl_call_i4(FN_EU_SOUND_LIFT, 0, snd, (uint32_t)gfp_trunc_w(level, 0x8003E6C4u), 0);
            } else if (prev & 0x10) {
                gdl_call_i4(FN_EU_SOUND_LIFT, 2, snd, (uint32_t)gfp_trunc_w(level, 0x8003E6E4u), 0);
            }
        }
        GVAR(int8_t, w + WOBJ_PREV) = (int8_t)st;
        GVAR(uint8_t, w + WOBJ_SHOW) = 0;
        if (behaviour & 0x10) {
            /* fading object: invisible while closed, fades in and out at 8 per field */
            gaddr node;
            if (st == 0)
                GVAR(uint8_t, w + WOBJ_SHOW) = 0xFF;
            node = GVAR(gaddr, w + WOBJ_NODE);
            moved = 0;
            if (node != 0) {
                if (st != 0) {
                    MBNodeClearFlags(node, MB_NODE_HIDDEN, 0);
                    node = GVAR(gaddr, w + WOBJ_NODE);
                    if (GPTR(MBNode, node)->transparency != 0) {
                        uint32_t t = (uint16_t)GPTR(MBNode, node)->transparency - (uint32_t)I32(G_FIELDS_THIS_FRAME) * 8u;
                        GPTR(MBNode, node)->transparency = (int16_t)t;
                        moved = 1;
                        if ((int16_t)t < 0)
                            GPTR(MBNode, GVAR(gaddr, w + WOBJ_NODE))->transparency = 0;
                    }
                } else if (GPTR(MBNode, node)->transparency < 0xF8) {
                    uint32_t t = (uint16_t)GPTR(MBNode, node)->transparency + (uint32_t)I32(G_FIELDS_THIS_FRAME) * 8u;
                    GPTR(MBNode, node)->transparency = (int16_t)t;
                    moved = 1;
                    if ((int16_t)t < 0xF8) {
                        MBNodeClearFlags(GVAR(gaddr, w + WOBJ_NODE), MB_NODE_HIDDEN, 0);
                    } else {
                        MBNodeSetFlags(GVAR(gaddr, w + WOBJ_NODE), MB_NODE_HIDDEN, 0);
                        GPTR(MBNode, GVAR(gaddr, w + WOBJ_NODE))->transparency = 0xFF;
                    }
                }
            }
        } else if (U32(w + WOBJ_FLAGS) & 0x2000000) {
            /* animated object: the flags tell its animation which way to run */
            if (!(behaviour & 8) && targeted >= 2) {
                U32(w + WOBJ_FLAGS) |= 0x300000;
                GVAR(uint8_t, w + WOBJ_STATE) &= 0xEF;
                gdl_guest_stack_restore(save);
                continue;
            }
            moved = 1;
            if (behaviour & 0x20) {
                if (st & 0xF) {
                    st |= 0x30;
                    U32(w + WOBJ_FLAGS) &= 0xFFCFFFFFu;
                } else if (U32(w + WOBJ_FLAGS) & 0x800000) {
                    U32(w + WOBJ_FLAGS) |= 0x300000;
                    st &= ~0x30;
                    moved = 0;
                }
            } else {
                uint32_t f;
                if (st & 0x20)
                    U32(w + WOBJ_FLAGS) = (U32(w + WOBJ_FLAGS) | 0x200000) & 0xFFEFFFFFu;
                else
                    U32(w + WOBJ_FLAGS) = (U32(w + WOBJ_FLAGS) | 0x100000) & 0xFFDFFFFFu;
                f = U32(w + WOBJ_FLAGS);
                if ((f & 0x500000) == 0x500000)
                    moved = 0;
                else if ((f & 0xA00000) == 0xA00000)
                    moved = 0;
            }
        } else {
            /* lift: the node height follows the open or closed height */
            float target, delta, limit;
            if (!(behaviour & 8) && targeted >= 2) {
                F32(GVAR(gaddr, w + WOBJ_NODE) + 0x64) = gfp_add(F32(G_WOBJ_E + (uint32_t)i * 4u), *height, 0x8003E8F0u);
                gdl_guest_stack_restore(save);
                continue;
            }
            target = (st & 0x20) ? F32(G_WOBJ_C + (uint32_t)i * 4u) : F32(G_WOBJ_A + (uint32_t)i * 4u);
            delta = gfp_sub(target, *height, 0x8003E920u);
            moved = 1;
            {
                int up = gfp_lt(fbits(0x3A83126Fu), delta, 0x8003E944u);
                limit = gfp_mul(F32(G_DT), 4.0f, 0x8003E94Cu); /* the delay slot of the branch: always */
                if (up) {
                    if (!gfp_le(delta, limit, 0x8003E950u))
                        delta = limit;
                } else if (gfp_lt(delta, fbits(0xBA83126Fu), 0x8003E968u)) {
                    float neg = gfp_neg(limit);
                    if (!gfp_le(neg, delta, 0x8003E978u))
                        delta = neg;
                } else if (behaviour & 0x20) {
                    st ^= 0x20;
                } else {
                    moved = 0;
                }
            }
            if (moved)
                *height = gfp_add(*height, delta, 0x8003E99Cu);
            F32(GVAR(gaddr, w + WOBJ_NODE) + 0x64) = gfp_add(F32(G_WOBJ_E + (uint32_t)i * 4u), *height, 0x8003E9ACu);
        }
        if (moved) {
            if (!(behaviour & 8))
                GVAR(uint8_t, w + WOBJ_SHOW) = 1;
            st |= 0x10;
            U32(w + WOBJ_FLAGS) |= 0x20000000;
        } else {
            st &= ~0x10;
            U32(w + WOBJ_FLAGS) &= 0xDFFFFFFFu;
        }
        if (!(behaviour & 7)) {
            if (targeted == 0)
                st = 0;
            if (!(behaviour & 0x10))
                st = 0;
        }
        GVAR(int8_t, w + WOBJ_STATE) = (int8_t)st;
        gdl_guest_stack_restore(save);
    }
}

/* ---- EnemyUpdateAll, first pass: presence, timers and animation of every item ---- */

/* hide / show an item for the player count: returns 1 when the item takes part in this frame */
static int32_t item_present(gaddr item, int32_t on_screen, int32_t frozen, int32_t players)
{
    Item *it = ItemAt(item);
    ItemDef *def = ItemDefAt(it->def);
    int32_t type = def->type;
    int32_t need = ((uint32_t)(type - 3) < 2u || type == 8) ? players : I32(G_PLAYER_COUNT);
    int32_t forced = I32(G_FORCED_PLAYERS);

    if (forced == 0) {
        int32_t lone = 0;
        int32_t hidden;
        if (type == 1)
            lone = ItemDefAt(it->def)->subtype == 2;
        hidden = ITEM_HIDDEN(it);
        if (hidden == 1 || (hidden == 2 && lone)) {
            if (on_screen == 0 || lone) {
                if (need < it->min_players)
                    return 0;
                goto show;
            }
            if (!frozen)
                ITEM_HIDDEN(it) = 2;
            return 0;
        }
        if (hidden != 0)
            return 0;
        if (need < it->min_players)
            goto hide_unless_seen;
        return 1;
    } else {
        int32_t hidden = ITEM_HIDDEN(it);
        if (hidden == 1) {
            if (on_screen == 0) {
                if (it->min_players != forced + 1)
                    return 0;
                goto show;
            }
            if (it->min_players != forced + 1)
                return 0;
            ITEM_HIDDEN(it) = 0;
            MBNodeClearFlags(it->node, MB_NODE_HIDDEN, 0);
            return 0;
        }
        if (hidden != 0)
            return 0;
        if (it->min_players != forced + 1)
            goto hide;
        goto hide_unless_seen;
    }
hide_unless_seen:
    if (on_screen != 0)
        return 1;
hide:
    ITEM_HIDDEN(it) = 1;
    MBNodeSetFlags(it->node, MB_NODE_HIDDEN, 0);
    return 0;
show:
    ITEM_HIDDEN(it) = 0;
    MBNodeClearFlags(it->node, MB_NODE_HIDDEN, 0);
    return 1;
}

/* timers and animation of one present item */
static void item_animate(gaddr item, int32_t on_screen)
{
    Item *it = ItemAt(item);
    gaddr atree = item + 0x54;
    uint16_t fl = it->flags;

    if (!((fl & 0x40) || on_screen || ((fl & 4) && ITEM_STATE(it) > 0))) {
        if (ItemDefAt(it->def)->type != 2)
            return;
        if (ITEM_STATE(it) <= 0)
            return;
    }
    if (it->timer > 0)
        it->timer = (int16_t)((uint32_t)(uint16_t)it->timer - U16(G_FIELDS_THIS_FRAME));
    if ((it->flags & 0x100) && it->timer <= 0) {
        ItemFree(item);
        return;
    }
    fl = it->flags;
    if (!(fl & 1)) {
        /* follows its wanted state: class 5 plays 1 when it opens, 3 when it closes */
        int32_t cur, want, mode;
        if (it->atree.root == 0)
            return;
        cur = ITEM_STATE(it);
        want = ITEM_WANT(it);
        mode = (cur == want) ? 0 : 2;
        if (ItemDefAt(it->def)->type == 5) {
            if (cur == 0 && want == 2) {
                want = 1;
            } else if (cur == 2 && want == 0) {
                want = 3;
            }
            mode = 1;
        }
        if (!(AtreeUpdate(atree, want, mode) & 3))
            return;
        ITEM_STATE(it) = ITEM_WANT(it);
        return;
    }
    if (it->atree.root == 0) {
        /* no animation: a timed item toggles its state when the timer runs out */
        if (it->timer > 0)
            return;
        if (fl & 4) {
            int32_t cur = ITEM_STATE(it);
            if (cur == 0 || !(fl & 2)) {
                ItemDef *def;
                int32_t t;
                ITEM_STATE(it) = (int8_t)(cur == 0);
                def = ItemDefAt(it->def);
                t = (cur == 0 ? def->value_4a : def->spread) * 2;
                if (t >= 0) {
                    it->timer = (int16_t)t;
                } else {
                    int32_t n = -t;
                    it->timer = (int16_t)((n >> 1) + RandInt(n));
                }
            }
        }
        if (it->flags & 0x80)
            it->flags &= 0xFFFE;
        return;
    }
    if (it->timer <= 0) {
        /* timed animation: on to the next sequence (wrapping, or holding the last with flag 2) */
        if (fl & 4) {
            uint8_t old = (uint8_t)ITEM_WANT(it);
            int8_t next = (int8_t)(old + 1);
            ITEM_WANT(it) = next;
            if (!(next < it->atree.anim.seq_count))
                ITEM_WANT(it) = (it->flags & 2) ? (int8_t)old : 0;
        }
        if (it->flags & 0x80)
            it->flags &= 0xFFFE;
    }
    {
        int32_t want = ITEM_WANT(it);
        if (!(AtreeUpdate(atree, want, (ITEM_STATE(it) == want) ? 0 : 2) & 3))
            return;
    }
    if (!(it->flags & 0x400)) {
        ItemDef *def = ItemDefAt(it->def);
        int32_t a = (ITEM_WANT(it) != 0 ? def->value_4a : def->spread) * 2;
        float fr = gfp_cvt_s_w(it->atree.anim.frames, 0x8003EF68u);
        int32_t b = (int32_t)((uint32_t)gfp_trunc_w(gfp_madd(fr, it->atree.anim.rate, 0.5f, 0x8003EF6Cu), 0x8003EF70u) << 1);
        if (ItemDefAt(it->def)->type == 8) {
            if (it->atree.anim.seq_count >= 5) {
                if (a < 0) {
                    a = 0;
                    b = 0;
                }
            } else if (a < 0 && gfp_le(2.0f, F32(G_PACE_SPEED), 0x8003EFC4u)) {
                a = (a >> 1) + (a >> 2);
            }
        }
        it->timer = (int16_t)ItemSpread(a, b);
    }
    ITEM_STATE(it) = ITEM_WANT(it);
}

/* ---- EnemyUpdateAll, second pass: one handler per item class ---- */

typedef struct EmitterScan {
    float best_dist;   /* nearest emitter heard, from the camera target */
    float best_volume;
    gaddr best;        /* the emitter to play */
    gaddr looping;     /* an emitter still playing (only one may) */
    int32_t amb_prio;  /* highest ambience priority in range, -1 none */
    int32_t amb_mode;
} EmitterScan;

/* class 2: pick-ups wobble when dropped, their glow follows the animation, a
 * taken pick-up (state 2) is released from every creature that held it */
static void item_pickup(gaddr item)
{
    Item *it = ItemAt(item);
    ItemPickup *pk = ItemPick(it);

    if (ITEM_STATE(it) == 0 && pk->wobble > 0) {
        float ang[3];
        int16_t left;
        ang[0] = 0.0f;
        ang[1] = pk->yaw;
        ang[2] = 0.0f;
        left = (int16_t)((uint32_t)(uint16_t)pk->wobble - U16(G_FIELDS_THIS_FRAME));
        pk->wobble = left;
        if (left <= 0) {
            pk->wobble = 0;
        } else {
            float a = ((left + 4) & 8) ? gfp_add(ang[0], fbits(0xBD567750u), 0x8003F57Cu) : gfp_add(ang[0], fbits(0x3D567750u), 0x8003F56Cu);
            ang[0] = wrap_angle_p(a, &ang[0], 0x8003F58Cu, 0x8003F59Cu, 0x8003F5ACu, 0x8003F5B4u);
            a = ((uint16_t)pk->wobble & 8) ? gfp_add(ang[1], fbits(0x3D8EFA36u), 0x8003F5E8u) : gfp_add(ang[1], fbits(0xBD8EFA36u), 0x8003F5D8u);
            ang[1] = wrap_angle_p(a, &ang[1], 0x8003F5F8u, 0x8003F608u, 0x8003F618u, 0x8003F620u);
        }
        MatFromAngles(it->matrix, ang);
        WorldAttachToNode(item + 4);
    }
    if (pk->glow != 0 && it->atree.root != 0) {
        int32_t st = ITEM_STATE(it);
        gaddr node = GVAR(gaddr, pk->glow + 4);
        if (st < 2) {
            float scale;
            if (st == 0)
                scale = 0.2f;
            else if (it->atree.anim.frames < 2)
                scale = 1.0f;
            else
            {
                float q = gfp_add(it->atree.anim.frame, 1.0f, 0x8003F6A0u);
                q = gfp_div(q, gfp_cvt_s_w(it->atree.anim.frames, 0x8003F6A8u), 0x8003F6ACu);
                scale = gfp_madd(q, 0.8f, 0.2f, 0x8003F6CCu);
            }
            MBNodeSetFlags(node, MB_NODE_HAS_SCALE, 0);
            GPTR(MBNode, node)->scale[0] = scale;
            GPTR(MBNode, node)->scale[1] = scale;
            GPTR(MBNode, node)->scale[2] = scale;
        } else {
            MBNodeClearFlags(node, MB_NODE_HAS_SCALE, 0);
        }
    }
    if (ITEM_STATE(it) != 2)
        return;
    if (pk->glow == 0) {
        int32_t sub = ItemDefAt(it->def)->subtype;
        if (sub != 0x2B && sub != 0x2F)
            ItemFree(item);
    }
    for (int32_t k = 0; k < CREATURE_SLOTS; k++) {
        gaddr c = CREATURE(k);
        if (CRI(c, CR_HELD_INDEX) == k) {
            CRI(c, CR_HELD) = 0;
            CRI(c, CR_HELD_INDEX) = -1;
            CRF(c, CR_HELD_DIST) = 100000.0f;
        }
    }
}

/* class 3: creature generators */
static void item_generator(gaddr item)
{
    Item *it = ItemAt(item);
    ItemGenerator *gen = ItemGen(it);
    int32_t on_screen = EnemyIsOnScreen(item);
    int32_t lvl = I32(G_SPAWN_LEVEL);
    int32_t max_alive, idx;
    float radius;
    gaddr pos, dir, c;

    if (lvl < 2)
        return;
    if (lvl == 2) {
        if (I32(G_GAME_MODE) != 3 || I32(G_SPAWN_D470) == 0 || !(it->flags & 0x40))
            return;
        GeneratorSpawnSpecial(item, 11);
        return;
    }
    if (gen->level <= 0 || gen->kind == -1)
        return;
    max_alive = GeneratorMaxAlive(gen);
    if (gen->mode == 15) {
        GeneratorSpawnSpecial(item, 15);
        return;
    }
    if (!(gen->spawned < max_alive))
        return;
    pos = gdl_guest_alloca(16);
    dir = gdl_guest_alloca(16);
    CopyVec48((const float *)it, GPTR(float, pos));
    if (!GeneratorTimerDue(item, GPTR(float, pos), max_alive, on_screen))
        return;
    radius = ItemDefAt(it->def)->size_x;
    CopyVec20((const float *)it, GPTR(float, dir));
    if (gen->mode == 12 && gen->step >= 3) {
        gen->step = (int8_t)((uint8_t)gen->step - 3);
        gen->hold = 0;
    }
    idx = spawn_creature(pos, gen->kind, gen->level, dir, radius, gen->mode, item, 0);
    if (idx < 0)
        return;
    GeneratorNextDelay(item, max_alive);
    c = CREATURE(idx);
    CRH(c, CR_EMERGE) = 0;
    creature_face(c, gen->angle, &FACE_GENERATOR);
    switch (gen->mode) {
    case 12: GeneratorPlaceSideStep(gen, idx); break;
    case 13: GeneratorPlaceChained(gen, idx); break;
    case 14: GeneratorPlaceFanned(gen, idx); break;
    default:
        gen->spawned = (int8_t)(gen->spawned + 1);
        gen->step = (int8_t)(gen->step + 1);
        break;
    }
}

/* class 4: a creature placed in the level appears once its spot is in view
 * within 50 of the camera target (kinds 26 / 27 only when armed, after a
 * first frame that starts their animation); the item is then released,
 * whether the spawn worked or not */
static void item_placed(gaddr item)
{
    Item *it = ItemAt(item);
    ItemSpawner *sp = ItemSpawn4(it);
    int32_t kind = sp->kind;
    int32_t state = I32(G_GAME_STATE);
    gaddr pos, dir, c;
    int32_t idx;

    if (kind < 0)
        return;
    if ((state & 0x8000) && state != 0x8006 && state != 0x8003)
        return;
    if (I32(G_PLACED_ENABLE) == 0 || I32(G_SPAWN_LEVEL) == 0)
        return;
    if (MBSphereInView(GPTR(float, item + 0x2C), it->radius) == 0)
        return;
    if (sp->kind == 0x1C && I32(G_PLAYER_COUNT) < 2)
        return;
    if (gfp_lt(50.0f, camera_distance_p(GPTR(float, item + 0x2C), 0x8003F83Cu), 0x8003F890u))
        return;
    if ((uint32_t)(kind - 0x1A) < 2u) {
        uint16_t fl;
        if (!(sp->trigger_bits & 1))
            return;
        fl = it->flags;
        if (!(fl & 1)) {
            it->flags = fl | 1;
            ITEM_WANT(it) = 1;
            if (kind == 0x1A)
                call1(FN_EU_SOUND_SPAWN, item + 0x2C);
            return;
        }
        if (it->timer > 0)
            return;
    }
    pos = gdl_guest_alloca(16);
    dir = gdl_guest_alloca(16);
    CopyVec48((const float *)it, GPTR(float, pos));
    CopyVec20((const float *)it, GPTR(float, dir));
    idx = spawn_creature(pos, kind, sp->level, dir, 1.0f, sp->ai, 0, 1);
    if (idx >= 0) {
        float m[12];
        float yaw;
        c = CREATURE(idx);
        CRH(c, CR_EMERGE) = 1;
        CRH(c, CR_SPAWN_FLAG) = 1;
        yaw = gdl_atan2f(GPTR(float, dir)[0], GPTR(float, dir)[2]);
        yaw = wrap_angle_p(yaw, &CRF(c, CR_YAW), 0x8003F99Cu, 0x8003F9ACu, 0x8003F9C0u, 0x8003F9C8u);
        CRF(c, CR_YAW) = yaw;
        CRF(c, CR_YAW_WANT) = yaw;
        CRF(c, CR_ANGLES + 4) = yaw;
        MatFromAngles(m, GPTR(float, c + CR_ANGLES));
        MatCopy3x3(m, GPTR(float, c + CR_MATRIX));
        WorldAttachToNode(c + CR_NODE);
        CRI(c, CR_TARGET) = 0;
        CRF(c, CR_HOME) = CRF(c, CR_POS);
        CRF(c, CR_HOME + 4) = CRF(c, CR_POS + 4);
        CRF(c, CR_HOME + 8) = CRF(c, CR_POS + 8);
        if ((uint32_t)(CRI(c, CR_KIND) - 0x1B) < 2u) {
            if (sp->level < 4)
                CRI(c, CR_WAIT) = 30;
        } else if (sp->level == 0) {
            CRI(c, CR_STATE) = 8;
        } else if (sp->level < 4) {
            CRI(c, CR_WAIT) = 30;
        }
    } else if (idx >= -98 && (sp->level >= 4 || I32(G_SPAWN_LEVEL) >= 2)) {
        gaddr name = GVAR(gaddr, G_CREATURE_NAMES + (uint32_t)kind * 4u);
        if (idx == -5)
            gdl_call_i4(FN_EU_DEBUG_PRINTF, STR_BAD_ENEMYINFO, name, (uint32_t)(int32_t)sp->level, 0);
        else
            gdl_call_i4(FN_EU_DEBUG_PRINTF, STR_NOT_GENERATED, name, (uint32_t)(int32_t)sp->ai,
                        GVAR(gaddr, G_SPAWN_REASONS + (uint32_t)~idx * 4u));
    }
    ItemFree(item);
}

/* class 5: triggers.  The players on the trigger (B6, kept only for players
 * still standing on its world object with flag 0x100) open, latch or time the
 * world object; ITEM_WANT becomes 2 while it is active.  When it becomes active
 * it may shake the camera (0x1000) and arm the nearest class-4 item (0x2000). */
static void item_trigger(gaddr item)
{
    Item *it = ItemAt(item);
    ItemTrigger *tr = ItemTrig(it);
    int32_t was = ITEM_WANT(it);
    int32_t sub = ItemDefAt(it->def)->subtype;
    gaddr w = tr->wobj;
    uint32_t mask = 0;
    int32_t fl;

    if (ITEM_PLAYERS(it) != 0) {
        if (tr->flags & 0x100) {
            uint32_t keep = 0xFFFFFFF0u;
            for (uint32_t p = 0; (int32_t)p < 4; p++) {
                uint32_t rec = G_PLAYERS + p * PLAYER_SIZE;
                if (I32(rec + PL_STATE) == 1) {
                    gaddr t = GVAR(gaddr, rec + PL_TARGET);
                    if (t == w || (t != 0 && GVAR(gaddr, t + 0x18) == w))
                        keep |= 1u << p;
                }
            }
            ITEM_PLAYERS(it) = (uint8_t)(ITEM_PLAYERS(it) & keep);
        }
        mask = ITEM_PLAYERS(it);
    }
    fl = tr->flags;
    if (fl & 0x400) {
        if (mask != U32(G_TRIGGER_MASK)) {
            ITEM_PLAYERS(it) = 0;
            mask = 0;
            if (w == 0)
                goto no_wobj;
            U32(w + WOBJ_FLAGS) &= 0xFBFFFFFFu;
        } else {
            if (w == 0)
                goto no_wobj;
            U32(w + WOBJ_FLAGS) |= 0x4000000u;
        }
    }
    if (w == 0)
        goto no_wobj;
    if (fl & 1) {
        /* toggle */
        if (mask != 0) {
            uint8_t b = GVAR(uint8_t, w + WOBJ_STATE);
            if ((b & 0xF0) != 0x20) {
                ITEM_WANT(it) = 2;
                goto done;
            }
            GVAR(uint8_t, w + WOBJ_STATE) = b & 0xF;
            goto active;
        }
        ITEM_WANT(it) = (int8_t)((!(GVAR(uint8_t, w + WOBJ_STATE) & 0x20)) << 1);
        goto done;
    }
    if (fl & 2) {
        /* latch open */
        if (mask != 0) {
            uint8_t b = GVAR(uint8_t, w + WOBJ_STATE);
            if (!(b & 0xF0))
                GVAR(uint8_t, w + WOBJ_STATE) = (b & 0xF) | 0x20;
            ITEM_WANT(it) = 2;
        } else {
            ITEM_WANT(it) = (int8_t)((GVAR(uint8_t, w + WOBJ_STATE) >> 4) & 2);
        }
        if (sub == 0x17)
            missile(5, item + 0x3C);
        goto done;
    }
    if (fl & 4) {
        /* timed: open while touched and for 2 s after */
        if (mask != 0) {
            uint8_t b = GVAR(uint8_t, w + WOBJ_STATE);
            if (!(b & 0x10)) {
                uint32_t lo = b & 0xF;
                if ((int32_t)lo < (int32_t)(lo | mask))
                    GVAR(uint8_t, w + WOBJ_STATE) = (uint8_t)((b & 0xF0) | mask);
                if (!gfp_lt(tr->until, F32(G_GAME_TIME), 0x8003FCD0u)) {
                    ITEM_WANT(it) = 2;
                    goto done;
                }
                GVAR(uint8_t, w + WOBJ_STATE) = (uint8_t)(((GVAR(uint8_t, w + WOBJ_STATE) ^ 0x20) & 0xF0) | mask);
            }
            tr->until = gfp_add(F32(G_GAME_TIME), 2.0f, 0x8003FD08u);
            goto active;
        }
        ITEM_WANT(it) = 0;
        if (fl & 0x800)
            tr->until = gfp_add(F32(G_GAME_TIME), gfp_cvt_s_w(I32(G_ENEMY_CBD0) - 1, 0x8003FD38u), 0x8003FD3Cu);
        goto done;
    }
    if (mask != 0) {
        GVAR(uint8_t, w + WOBJ_STATE) = (uint8_t)(mask | 0x20);
        goto active;
    }
    ITEM_WANT(it) = (int8_t)((GVAR(uint8_t, w + WOBJ_STATE) >> 4) & 2);
    goto done;
no_wobj:
    if (fl & 4) {
        ITEM_WANT(it) = (mask != 0) ? 2 : 0;
        goto done;
    }
    if (mask == 0)
        goto done;
active:
    ITEM_WANT(it) = 2;
done:
    if (ITEM_WANT(it) != 0 && was == 0) {
        if (fl & 0x1000) {
            CameraShakeStart(0, 0, 0xB4, gdl_bits_float(0x3DCCCCCDu), 100); /* 180 frames, 0.1 */
        }
        if (fl & 0x2000)
            ItemMarkNearestPost(GPTR(float, item + 0x2C));
    }
    it->atree.anim.looping = 0;
    ITEM_PLAYERS(it) = 0;
}

/* class 8: a post whose sound plays while the camera is near (subtype 4, state 1) */
static void item_post(gaddr item)
{
    Item *it = ItemAt(item);

    if (I32(G_ITEMS_FROZEN) != 0) {
        ITEM_STATE(it) = 0;
        ITEM_WANT(it) = 0;
    } else if (*(uint16_t *)&it->value_b0[0] == 1 && ItemDefAt(it->def)->subtype == 4) {
        if (gfp_lt(camera_distance_p(GPTR(float, item + 0x2C), 0x8003F490u), 40.0f, 0x8003F4E4u))
            call1(FN_EU_SOUND_POST, item + 0x2C);
    }
    ITEM_PREV_STATE(it) = ITEM_STATE(it);
}

/* class 9: attract-mode posts.  Subtype 0x32 starts the demo of the first
 * player standing on it; the others step their animation while the players in
 * play stand on them and set the attract stage. */
static void item_attract(gaddr item, int32_t idx)
{
    Item *it = ItemAt(item);
    ItemPost *po = ItemPostOf(it);
    uint32_t mask = 0;
    int32_t joining = 0;
    int32_t st;

    if (ItemDefAt(it->def)->subtype == 0x32) {
        uint32_t players = po->players;
        int32_t p;
        if (players == 0 || I32(G_CHARACTER_SELECT) >= 3 || (it->flags & 1))
            return;
        for (p = 0; p < 4; p++)
            if (players & (1u << p))
                break;
        it->flags |= 1;
        I32(G_CHARACTER_SELECT) = po->demo + 3;
        gdl_call_i4(FN_EU_DEMO_RECORD, (uint32_t)idx, (uint32_t)p, G_PLAYER_POS0 + (uint32_t)p * PLAYER_SIZE, 0);
        PickupPopupsReset();
        return;
    }
    for (uint32_t p = 0; (int32_t)p < 4; p++) {
        int32_t s = I32(G_PLAYERS + p * PLAYER_SIZE + PL_STATE);
        if (s == 1 || s == 6 || s == 7)
            mask |= 1u << p;
    }
    it->flags = (uint16_t)((it->flags | 1) & 0xFBFF);
    for (uint32_t p = 0; (int32_t)p < 4; p++)
        if (I32(G_PLAYERS + p * PLAYER_SIZE + PL_STATE) == 7)
            joining++;
    if (joining != 0) {
        I32(G_ATTRACT_STAGE) = 15;
        goto tail;
    }
    if (mask != 0 && po->players == mask) {
        /* every player in play stands on it */
        if (ITEM_WANT(it) == 0)
            it->timer = 0;
        if (it->timer <= 0 && ITEM_WANT(it) < 4)
            ITEM_WANT(it) = (int8_t)((uint8_t)ITEM_WANT(it) + 1);
        if (ITEM_STATE(it) < 4)
            po->players = 0;
        if (ITEM_STATE(it) == 4 && it->timer <= 0) {
            int32_t p;
            for (p = 0; p < 4; p++)
                if (I32(G_PLAYERS + (uint32_t)p * PLAYER_SIZE + PL_STATE) == 6)
                    break;
            I32(G_ATTRACT_STAGE) = (p < 4) ? 14 : 15;
        } else {
            I32(G_ATTRACT_STAGE) = ITEM_STATE(it) + 10;
        }
        goto tail;
    }
    if (po->players != 0) {
        /* some of them */
        if (it->timer <= 0) {
            int32_t want = ITEM_WANT(it);
            if (want < 3)
                ITEM_WANT(it) = (int8_t)((uint8_t)ITEM_WANT(it) + 1);
            else if (want >= 4)
                ITEM_WANT(it) = 0;
        }
        st = ITEM_STATE(it);
        po->players = 0;
        if (I32(G_ATTRACT_STAGE) < st)
            I32(G_ATTRACT_STAGE) = st;
        ITEM_PREV_STATE(it) = 2;
        goto tail;
    }
    st = ITEM_STATE(it);
    if (st > 0) {
        if (it->timer <= 0) {
            if (ITEM_WANT(it) < 4)
                ITEM_WANT(it) = (int8_t)((uint8_t)ITEM_WANT(it) + 1);
            else
                ITEM_WANT(it) = 0;
        } else if (st == 3) {
            it->timer = 0;
            ITEM_WANT(it) = 4;
            ITEM_STATE(it) = 4;
        }
        st = ITEM_STATE(it);
    }
    po->players = 0;
    if (I32(G_ATTRACT_STAGE) < st)
        I32(G_ATTRACT_STAGE) = st;
    ITEM_PREV_STATE(it) = 0;
tail:
    if (ITEM_STATE(it) == 3) {
        if (ITEM_PREV_STATE(it) == 2)
            it->timer = 0x2D;
        it->flags |= 0x400;
    }
    it->atree.anim.looping = ITEM_WANT(it) == 3;
    ITEM_PREV_STATE(it) = ITEM_STATE(it);
}

/* class 10: decorations.  Subtypes 0x2C / 0x2D fade in (state 1) and release a
 * missile when a player comes within 9 (state 2); 0x28, 0x31, 0x33, 0x34, 0x35
 * spin and fly once started (flag 1), 0x33 is started by the level events. */
static void item_decoration(gaddr item, int32_t idx)
{
    Item *it = ItemAt(item);
    ItemMover *mv = ItemMov(it);
    float *pos = &it->matrix[9];
    float spin_a, spin_b, k, dec, a, b, dt;
    float ang[3];
    int32_t sub;

    MBNodeSetTexOverride(it->node, -1, 0, 0);
    MBNodeClearFlags(it->node, 0x8000, 0);
    sub = ItemDefAt(it->def)->subtype;
    switch (sub) {
    case 0x2C:
    case 0x2D:
        if (ITEM_STATE(it) == 1) {
            int16_t t = it->timer;
            int32_t v;
            if (t >= 0x68)
                return;
            v = 0x100 - gfp_trunc_w(gfp_mul(gfp_cvt_s_w(t - 0x10, 0x800404C8u), 2.83f, 0x800404CCu), 0x800404DCu);
            if (!(v < 0x100))
                v = 0xFF;
            MBNodeSetTransparency(it->node, (int16_t)v, 1);
            return;
        }
        if (ITEM_STATE(it) != 2)
            return;
        if (gfp_le(NearestPlayerDistAll(ITEM_BASE_POS(it)), 9.0f, 0x80040518u))
            missile((ItemDefAt(it->def)->subtype == 0x2C) ? 0x2C : 0x2D, item + 0x3C);
        ItemFree(item);
        return;
    case 0x33: {
        int32_t ev = I32(G_LEVEL_EVENT_COUNT);
        if (ev != I32(G_LEVEL_EVENT_SEEN)) {
            if (ev == 2) {
                mv->vel[1] = gfp_add(RandFloat(15.0f), 30.0f, 0x800405C8u);
            } else if (ev < 3) {
                if (ev == 1)
                    mv->vel[1] = gfp_add(RandFloat(10.0f), 20.0f, 0x800405ACu);
            } else if (ev == 3) {
                const float *t = GPTR(float, G_LEVEL38_TARGET);
                float v[3];
                v[0] = gfp_sub(pos[0], t[0], 0x800405D4u);
                v[1] = gfp_sub(pos[1], t[1], 0x800405E8u);
                v[2] = gfp_sub(pos[2], t[2], 0x800405F8u);
                VecNormalizeXZApprox(v);
                mv->vel[0] = gfp_mul(v[0], 10.0f, 0x80040614u);
                mv->vel[1] = gfp_mul(v[1], 10.0f, 0x80040620u);
                mv->vel[2] = gfp_mul(v[2], 10.0f, 0x8004062Cu);
                mv->vel[1] = gfp_add(RandFloat(100.0f), 50.0f, 0x80040648u);
            }
            it->flags |= 1;
        }
        break;
    }
    case 0x28:
    case 0x31:
    case 0x34:
    case 0x35:
        break;
    default:
        return;
    }
    spin_a = GVAR(float, G_SPIN_STEPS + ((uint32_t)idx & 7) * 4u);
    spin_b = GVAR(float, G_SPIN_STEPS + (~(uint32_t)idx & 7) * 4u);
    if (!(it->flags & 1))
        return;
    MatToAngles(it->matrix, ang);
    sub = ItemDefAt(it->def)->subtype;
    if (sub == 0x31) {
        k = fbits(0x3E32B8C3u);
        dec = 1.0f;
    } else if (sub == 0x35) {
        k = fbits(0x3C8EFA36u);
        dec = 2.0f;
    } else {
        k = fbits(0x3EB2B8C3u);
        dec = 2.0f;
    }
    {
        /* raw order: the new vertical speed is stored after the second MUL.S; the last two MADD.S of the
         * position before their stores */
        uint32_t pc_a = (sub == 0x31) ? 0x800406CCu : 0x80040708u;
        float v1, p1, p2;
        a = gfp_mul(spin_a, k, pc_a);
        v1 = gfp_sub(mv->vel[1], dec, 0x8004070Cu);
        dt = F32(G_DT);
        b = gfp_mul(spin_b, k, 0x80040718u);
        mv->vel[1] = v1;
        ang[0] = gfp_madd(a, dt, ang[0], 0x80040728u);
        ang[2] = gfp_madd(b, dt, ang[2], 0x8004072Cu);
        MatFromAngles(it->matrix, ang);
        dt = F32(G_DT);
        pos[0] = gfp_madd(mv->vel[0], dt, pos[0], 0x80040760u);
        p1 = gfp_madd(mv->vel[1], dt, pos[1], 0x80040770u);
        p2 = gfp_madd(mv->vel[2], dt, pos[2], 0x80040774u);
        pos[1] = p1;
        pos[2] = p2;
    }
    WorldAttachToNode(item + 4);
    if (gfp_lt(pos[1], gfp_sub(F32(G_FLOOR_DEFAULT_Y), 200.0f, 0x80040794u), 0x8004079Cu))
        ItemFree(item);
}

/* class 12: subtype 0 turns its world object at a constant rate, subtype 2
 * turns it until the angle reaches the limit (then stops, flag 0x1000), with
 * the turning sound; subtype 1 holds the camera while a player targets it */
static void item_turner(gaddr item, int32_t idx)
{
    Item *it = ItemAt(item);
    ItemMover *mv = ItemMov(it);
    int32_t sub = ItemDefAt(it->def)->subtype;
    gaddr tgt = mv->target;
    gaddr node;
    float turn;

    if (sub == 0) {
        if (tgt == 0)
            return;
        if (I32(G_CAMERA_CEFC) != 0 && (U32(tgt + 0x10) & 4))
            return;
        {
            float n = gfp_cvt_s_w(I32(G_FIELDS_THIS_FRAME), 0x8003FE3Cu);
            ITEM_WANT(it) = 2; /* stored before the MUL.S */
            turn = gfp_mul(mv->vel[0], n, 0x8003FE4Cu);
        }
        node = GVAR(gaddr, tgt + 0x28);
    } else if (sub == 2) {
        float rate;
        if (tgt == 0)
            return;
        if ((it->flags & 0x1001) != 1)
            return;
        rate = mv->vel[0];
        if ((gfp_le(0.0f, rate, 0x8003FE78u) && gfp_le(mv->vel[1], mv->vel[2], 0x8003FE8Cu)) ||
            (gfp_lt(rate, 0.0f, 0x8003FE98u) && gfp_le(mv->vel[2], gfp_neg(mv->vel[1]), 0x8003FEB0u))) {
            gdl_call_i4(FN_EU_SOUND_TURN, 2, GVAR(gaddr, tgt + 0x28) + 0x60, 0, 0);
            ITEM_WANT(it) = 2;
            it->flags |= 0x1000;
            return;
        }
        gdl_call_i4(FN_EU_SOUND_TURN, 0, GVAR(gaddr, tgt + 0x28) + 0x60, 0, 0);
        turn = gfp_mul(mv->vel[0], gfp_cvt_s_w(I32(G_FIELDS_THIS_FRAME), 0x8003FEFCu), 0x8003FF00u);
        mv->vel[2] = gfp_add(mv->vel[2], turn, 0x8003FF08u);
        ITEM_WANT(it) = 2;
        node = GVAR(gaddr, tgt + 0x28);
    } else if (sub == 1) {
        if (tgt == 0)
            return;
        if (I32(G_ENEMY_CBD0) >= 2 && ItemIsTargeted(tgt, 0) != 0) {
            CameraTrackAdd(item + 4);
            I32(G_CAMERA_FOCUS_ITEM) = idx;
            return;
        }
        CameraTrackRemove(item + 4);
        return;
    } else {
        return;
    }
    if (node == 0)
        return;
    U32(tgt + 0x10) &= ~1u;
    MatRotateY(turn, GPTR(float, node + 0x3C));
}

/* class 13: sound emitters.  An emitter with a priority selects an ambience
 * while the camera target is within its radius; the others compete for the one
 * positional sound: the nearest heard, its volume 1 inside the radius and
 * falling to 0 at 1.5 times it. */
static void item_emitter(gaddr item, EmitterScan *scan)
{
    Item *it = ItemAt(item);
    ItemEmitter *em = ItemEmit(it);
    float radius = em->radius;
    float d, vol;

    if (em->attach != 0)
        MBNodeWorldMatrix(em->attach, it->matrix, NULL);
    d = camera_distance_p(GPTR(float, item + 0x2C), 0x80040328u);
    if (em->prio > 0) {
        int32_t prio;
        if (!gfp_lt(d, radius, 0x8004037Cu))
            return;
        prio = em->prio - 1;
        if (!(scan->amb_prio < prio))
            return;
        scan->amb_prio = prio;
        scan->amb_mode = em->mode;
        return;
    }
    if (em->looping != 0) {
        if (scan->looping != 0)
            gdl_call_i4(FN_EU_DEBUG_PRINTF, STR_MULTI_SOUNDS, 0, 0, 0);
        scan->looping = item;
    }
    if (gfp_lt(d, radius, 0x800403D4u) || gfp_le(radius, 2.0f, 0x800403E8u)) {
        vol = 1.0f;
    } else {
        float t = gfp_msub(radius, 1.5f, d, 0x80040408u);
        vol = gfp_div(gfp_add(t, t, 0x8004040Cu), radius, 0x80040410u);
    }
    if (!gfp_lt(0.0f, vol, 0x80040418u))
        return;
    if (!gfp_lt(d, scan->best_dist, 0x80040424u))
        return;
    scan->best_dist = d;
    scan->best = item;
    scan->best_volume = vol;
}

/* 0x8003EA7C  Per-frame update of the level items.  First pass over every
 * item in use: its on-screen flag (0x4000, kept while not in live play except
 * for class 10), its presence for the number of players, its timer and its
 * animation.  Then the generator pace, and a second pass that runs the class
 * handler of every item that is on screen or always active (0x4040; burst
 * generators and class-12 subtype 2 always run).  Then the emitter sounds, the
 * ambience, the world objects, and the level event count is remembered. */
void EnemyUpdateAll(void)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    EmitterScan scan;
    int32_t frozen = 0;
    int32_t players;
    gaddr base;

    scan.best_dist = 100000.0f;
    scan.best_volume = 0.0f;
    scan.best = 0;
    scan.looping = 0;
    if (I32(G_GAME_STATE) != 0x400F || I32(G_CAMERA_FREEZE) != 0)
        frozen = 1;
    I32(G_GEN_ONSCREEN_ONLY) = 0;
    scan.amb_prio = -1;
    scan.amb_mode = 0;
    U32(G_ITEM_SEED) = U32(G_ITEM_SEED) + 1;
    if (I32(G_CAMERA_FREEZE2) == 0)
        I32(G_ATTRACT_STAGE) = 0;
    if (I32(G_ENEMY_CBD0) == 0)
        gdl_call_i4(FN_EU_MISC_PER_FRAME, 0, 0, 0, 0);
    players = I32(G_ACTIVE_PLAYERS);
    if (players <= 0)
        players = 1;
    else if (4 < players)
        players = 4;

    base = GVAR(gaddr, G_ITEMS);
    for (int32_t i = 0; i < I32(G_ITEM_COUNT); i++) {
        gaddr item = base + (uint32_t)i * ITEM_STRIDE;
        Item *it = ItemAt(item);
        int32_t on_screen;

        if ((int16_t)it->flags == -1 || ItemDefAt(it->def)->type == -1)
            continue;
        on_screen = EnemyIsOnScreen(item);
        if (!frozen || ItemDefAt(it->def)->type == 10)
            it->flags = on_screen ? (uint16_t)(it->flags | 0x4000) : (uint16_t)(it->flags & 0xBFFF);
        if (item_present(item, on_screen, frozen, players))
            item_animate(item, on_screen);
    }

    GeneratorPaceUpdate();
    base = GVAR(gaddr, G_ITEMS);
    I32(G_CAMERA_FOCUS_ITEM) = -1;
    for (int32_t i = 0; i < I32(G_ITEM_COUNT); i++) {
        gaddr save = gdl_guest_stack_save();
        gaddr item = base + (uint32_t)i * ITEM_STRIDE;
        Item *it = ItemAt(item);
        ItemDef *def;
        int32_t type;

        if ((int16_t)it->flags == -1 || (it->flags & 0x100))
            continue;
        WorldAttachFromNode(item + 4, item + 0x9C, item + 0x9C);
        def = ItemDefAt(it->def);
        type = def->type;
        if (type == -1 || ITEM_HIDDEN(it) != 0)
            continue;
        if (!((type == 3 && ItemGen(it)->mode == 15) || (type == 12 && def->subtype == 2)) && !(it->flags & 0x4040))
            continue;
        switch (ItemDefAt(it->def)->type) {
        case 2: item_pickup(item); break;
        case 3: item_generator(item); break;
        case 4: item_placed(item); break;
        case 5: item_trigger(item); break;
        case 8: item_post(item); break;
        case 9: item_attract(item, i); break;
        case 10: item_decoration(item, i); break;
        case 12: item_turner(item, i); break;
        case 13: item_emitter(item, &scan); break;
        default: break;
        }
        gdl_guest_stack_restore(save);
    }

    if (!frozen) {
        if (scan.looping == scan.best)
            scan.looping = 0;
        if (scan.looping != 0) {
            ItemEmit(ItemAt(scan.looping))->looping = 0;
            call1(FN_EU_EMIT_STOP, (uint32_t)ItemEmit(ItemAt(scan.looping))->sound);
        }
        if (scan.best != 0) {
            ItemEmitter *em = ItemEmit(ItemAt(scan.best));
            uint32_t h = gdl_call_i4(FN_EU_EMIT_START, (uint32_t)em->sound, scan.best + 0x2C, gdl_fbits(scan.best_volume),
                                     (uint32_t)(int32_t)em->mode);
            ItemEmit(ItemAt(scan.best))->looping = (int16_t)h;
        }
    }
    if (scan.amb_prio >= 0 && scan.amb_prio != I32(G_AMBIENT_PRIO)) {
        I32(G_AMBIENT_PRIO) = scan.amb_prio;
        I32(G_AMBIENT_MODE) = scan.amb_mode;
    }
    WorldObjectsUpdate();
    I32(G_LEVEL_EVENT_SEEN) = I32(G_LEVEL_EVENT_COUNT);
}
