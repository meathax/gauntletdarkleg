/* PlayerActionUpdate (0x80033D14): the per-frame action routine of a player record.  See player_action.h.
 *
 * The original keeps its locals in a 0x1C0-byte frame and passes many of them by address to guest routines (the
 * enemy_8003xxxx player group); the C version takes the same frame (gdl_guest_frame) and keeps every such local at
 * the original's offset (FR_*).  Values the original keeps in registers across the routine are in PaState. */
#include "gdl_fp.h"
#include "game/player_action.h"
#include "game/effects_tables.h" /* PlayerRespawnPlace, PlayerDamageStep, G_PLAYERS, G_CREATURES, G_EFFECTS */
#include "game/player.h"         /* PlayerPowerUse, PlayerMagicAttack */
#include "game/level_logic.h"    /* PlayerAttachToNode, PlayerDetachFromNode */
#include "game/enemy.h"          /* PlayerFaceToward, ItemInFront, PlayerLockCheck, PlayerPushBack, PlayerSplashPlace */
#include "game/world.h"          /* WorldAttachFromNode */
#include "game/camera.h"         /* CameraShakeStart */
#include "game/anim.h"           /* AtreeNodeFindByObject */
#include "game/texmod.h"         /* PlayerActionAnimate */
#include "game/effects.h"        /* EffectStart, EffectFree, EffectSetParent */
#include "game/collision.h"      /* EffectSetParams, EffectSetMotion, EffectSetSpin, EffectSetOwner */
#include "game/missiles.h"       /* HelpMessageShow, MissileAimArc, MissileFirePlayer */
#include "engine/mb_core.h"      /* PlayerMoveViewLimit */
#include "engine/mb_assets.h"    /* MBOX_FindObject, MBOX_FindTextureQuiet, MBNodeWorldMatrix */
#include "engine/mb_tree.h"      /* MBNodeReparent, MBNodeSetBrightness, MBNodeSetColour, MBNodeSetFlags */
#include "math/gdl_math.h"
#include "libm/gdl_libm.h"

static inline float fb(uint32_t u) { return gdl_bits_float(u); }
static inline uint32_t bf(float f) { return gdl_fbits(f); }
#define F_PI      fb(0x40490FDBu)
#define F_2PI     fb(0x40C90FDBu)
#define F_MPI     fb(0xC0490FDBu)
#define F_PI_2    fb(0x3FC90FDBu)
#define F_4PI     fb(0x41490FDBu)
#define F_3PI_4   fb(0x4016CBE5u)
#define F_TURN    fb(0x417B53D1u) /* 15.707963: 5 pi per second */
#define F_DECAY   fb(0x3F2AC083u) /* 0.667 */
#define F_0_1     fb(0x3DCCCCCDu)
#define F_0_01    fb(0x3C23D70Au)
#define F_0_02    fb(0x3CA3D70Au)
#define F_0_03    fb(0x3CF5C28Fu)
#define F_0_06    fb(0x3D75C28Fu)
#define F_0_27    fb(0x3E8A3D71u)
#define F_0_3     fb(0x3E99999Au)
#define F_0_333   fb(0x3EAA7EFAu)
#define F_0_8     fb(0x3F4CCCCDu)
#define F_0_866   fb(0x3F5DB22Du)
#define F_0_9     fb(0x3F666666u)
#define F_1E_4    fb(0x38D1B717u)
#define F_PSYS_B  fb(0x3D0B4396u)
#define F_BIG     fb(0x497423F0u) /* 999999.0 */

#define W32(a) GVAR(uint32_t, a)
#define I32(a) GVAR(int32_t, a)
#define F32(a) GVAR(float, a)
#define U16(a) GVAR(uint16_t, a)
#define I16(a) GVAR(int16_t, a)
#define I8(a)  GVAR(int8_t, a)

/* frame locals (byte offsets from the original's stack pointer) */
#define FR_POS      0x020u /* float[3] start of the probes */
#define FR_MOVE     0x030u /* float[3] motion of this frame */
#define FR_WANT     0x040u /* float[3] wanted motion before the probes */
#define FR_DEST     0x050u /* float[3] end of the probes / hit point */
#define FR_TMP      0x060u /* float[3] */
#define FR_FDIR     0x070u /* float[3] facing direction */
#define FR_TDIR     0x080u /* float[3] direction to the target */
#define FR_MAT      0x090u /* float[12] world matrix of the effect node (translation +0x24) */
#define FR_WALL_N   0x0C0u /* float[3] normal of the wall bounced off */
#define FR_AIM      0x0D0u /* float[3] */
#define FR_VEL      0x0E0u /* float[3] */
#define FR_DIR      0x100u /* float[3] */
#define FR_SPIN     0x110u /* float[3] spin of the stump effect */
#define FR_ITEM     0x120u /* gaddr item hit by the item probe */
#define FR_HEADING  0x124u /* float heading chosen by enemy_800332a8 */
#define FR_CREATURE 0x128u /* int32 creature index, -1 none */
#define FR_TITEM    0x12Cu /* gaddr item aimed at */
#define FR_WALL_HIT 0x130u /* int32 */
#define FR_CLOSE    0x134u /* int32 target close (or slow motion) */
#define FR_GRAB     0x138u /* int32 grab attack chosen */
#define FR_CRITTER  0x13Cu /* gaddr critter in the way */
#define FR_DEMO     0x140u /* int32 demo playback (game state 0x8003 / 0x8006) */
#define FR_PUSHED   0x144u /* int32 */
#define FR_BOUNCE   0x148u /* int32 1 turn away, 2 bounce off the wall (0x70) */

typedef struct PaState {
    gaddr p, fr;
    int32_t num;      /* s7 */
    int32_t action;   /* s4: running action at entry */
    int32_t cmd;      /* s6: command */
    int32_t code;     /* s3: probe results, then the move code */
    gaddr creature;   /* s1: creature in the way / targeted */
    float radius;     /* f24 */
    float height;     /* f25 until the target part */
    float facing;     /* f27 */
    float stick;      /* f28 */
    float drive;      /* f26 */
    float heading;    /* f23 */
    float move_dir;   /* f20 */
    float vmax;       /* f21: vertical limit */
    float speed;      /* f22: speed of the stick motion */
    float reach;      /* f21 in the target part */
    float dist;       /* f22 in the target part: distance to the target */
    float extra;      /* f25 in the target part */
} PaState;

#define PF(o)  GVAR(float, s->p + (o))
#define PI(o)  GVAR(int32_t, s->p + (o))
#define PU(o)  GVAR(uint32_t, s->p + (o))
#define PH(o)  GVAR(uint16_t, s->p + (o))
#define PS(o)  GVAR(int16_t, s->p + (o))
#define LF(o)  GVAR(float, s->fr + (o))
#define LI(o)  GVAR(int32_t, s->fr + (o))
#define LU(o)  GVAR(uint32_t, s->fr + (o))
#define FV(o)  GPTR(float, s->fr + (o))   /* frame vector as a host pointer */

#define EFFECT(id)   (G_EFFECTS + (uint32_t)(id) * 0xD8u)
#define CREATURE(i)  (G_CREATURES + (uint32_t)(i) * 0x368u)
#define PLAYER(i)    (G_PLAYERS + (uint32_t)(i) * 0x964u)
#define MOVES(i)     (G_LL_MOVES + (uint32_t)(i) * 0x1Cu)  /* +0 buttons, +0x14 stick heading, +0x18 strength */
#define PDATA(i)     W32(G_PLAYER_DATA + (uint32_t)(i) * 4u)

/* an angle brought back into (-pi, pi] by one turn */
static inline float wrap_pi(float a)
{
    if (F_PI < a) return a - F_2PI;
    if (a <= F_MPI) return a + F_2PI;
    return a;
}

/* ---- guest routines ---- */
static uint32_t gcall(gaddr fn, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t nstack,
                      uint32_t s0, uint32_t s1, uint32_t s2, uint32_t s3, uint32_t *f0)
{
    gdl_guest_regs r = { { a0, a1, a2, a3 } };
    r.stack[0] = s0; r.stack[1] = s1; r.stack[2] = s2; r.stack[3] = s3;
    r.stack_words = nstack;
    gdl_guest_call(fn, &r);
    if (f0) *f0 = r.f0;
    return r.v0;
}
#define G4(fn, a0, a1, a2, a3) gcall(fn, a0, a1, a2, a3, 0, 0, 0, 0, 0, 0)
static void sound1(gaddr fn, uint32_t a0) { G4(fn, a0, 0, 0, 0); }

/* 0x80032554 */
static int32_t probe_items(PaState *s, gaddr from, gaddr to, gaddr out, float radius, int32_t mode, gaddr item_out)
{
    return (int32_t)gcall(FN_PA_ITEMS, s->p, from, to, out, 3, bf(radius), (uint32_t)mode, item_out, 0, 0);
}
/* 0x800322BC */
static int32_t probe_players(PaState *s, gaddr from, gaddr to, gaddr out, float radius, float height, int32_t mode)
{
    return (int32_t)gcall(FN_PA_PLAYERS, s->p, from, to, out, 3, bf(radius), bf(height), (uint32_t)mode, 0, 0);
}
/* 0x80033058 */
static void hit_creature(PaState *s, gaddr cr, float damage, uint32_t mode, gaddr at, int32_t flag)
{
    gcall(FN_PA_HIT_CREATURE, s->p, cr, bf(damage), mode, 2, at, (uint32_t)flag, 0, 0, 0);
}
/* 0x800331B8 */
static void hit_item(PaState *s, gaddr item, float damage, uint32_t mode)
{
    G4(FN_PA_HIT_ITEM, s->p, item, bf(damage), mode);
}
/* 0x80033600 */
static void touch_surface(PaState *s, gaddr surface, gaddr pos, gaddr point)
{
    G4(FN_PA_TOUCH, s->p, surface, pos, point);
}
/* 0x80032B18 */
static float find_target(PaState *s, gaddr from, gaddr dir, gaddr out)
{
    uint32_t f0;
    gcall(FN_PA_TARGET, s->p, from, dir, out, 2, s->fr + FR_CREATURE, s->fr + FR_TITEM, 0, 0, &f0);
    return fb(f0);
}
/* 0x80033994 */
static float aim_speed(PaState *s, gaddr dir, gaddr out, float dist, float rise, uint32_t flags)
{
    uint32_t f0;
    gcall(FN_PA_AIM, s->p, dir, out, bf(dist), 4, bf(rise), flags, LU(FR_CREATURE), LU(FR_TITEM), &f0);
    return fb(f0);
}
/* 0x8008B014 */
static void help(PaState *s, int32_t msg) { HelpMessageShow(msg, s->num, s->p + PA_CENTRE); }

/* The partner a throw / carry action holds hits an item, player or creature: its "hit" DAMG entry (PDAT +0x1E)
 * is stepped once over (-1, 1) with this player as target and the hit point as extra. */
static void partner_hit_step(PaState *s)
{
    gaddr partner = PU(PA_PARTNER);
    int32_t idx = partner ? I16(PDATA(I32(partner)) + 0x1Eu) : -1;
    if (idx >= 0) PlayerDamageStep(PU(PA_PARTNER), idx, -1.0f, 1.0f, s->p, s->fr + FR_DEST);
}

/* ======================================================================== */
/* 1. command, stick and wanted motion (0x80033D14 .. 0x800342DC)           */
/* ======================================================================== */

/* the command of the frame; magic requests (command 15) are refused without potions or in some actions */
static void pa_command(PaState *s)
{
    if (PH(PA_MAGIC_FLAGS) & 1) {
        s->cmd = 0xF;
    } else {
        s->cmd = (int32_t)G4(FN_PA_INPUT, s->p, 0, 0, 0);
        if (s->cmd == 0xF) {
            if ((PI(PA_MAGIC_COUNT) != 0 || I32(G_PA_OPT_D468) != 0) && PI(PA_STATE_C8) == 1 &&
                !(PH(PA_MAGIC_FLAGS) & 1) && s->action != 0x5C && s->action != 0x5D && PI(PA_REQUEST) != 0x5C &&
                !(PU(PA_WEAPON) & 0x400)) {
                PH(PA_MAGIC_FLAGS) |= 1;
            } else {
                s->cmd = 1;
                if (PI(PA_MAGIC_COUNT) == 0 && I32(G_PA_OPT_D468) == 0) help(s, 6);
            }
        } else if (PH(PA_MAGIC_FLAGS) & 0x10) {
            PH(PA_MAGIC_FLAGS) = 0;
        }
    }
    if (PH(PA_MAGIC_FLAGS) & 1) {
        gaddr mv = MOVES(s->num);
        if (W32(mv) & 0x800) PH(PA_MAGIC_FLAGS) |= 2;
        if (W32(mv) & 0x400) PH(PA_MAGIC_FLAGS) |= 4;
    }
}

/* facing, stick strength and heading, the wanted motion in FR_MOVE */
static void pa_wanted_motion(PaState *s)
{
    float *mv = FV(FR_MOVE);
    gaddr moves;
    float dt, y;

    s->facing = gdl_atan2f(PF(PA_FACE_X), PF(PA_FACE_Z));
    /* a carried player (action 0x76) is steered by the carrier's stick while that one is pushed */
    if (PI(PA_ACTION) == 0x76 && PU(PA_PARTNER) != 0 &&
        (moves = MOVES(I32(PU(PA_PARTNER))), s->stick = F32(moves + 0x18u), 0.0f < s->stick)) {
        /* partner's stick */
    } else {
        moves = MOVES(s->num);
        s->stick = F32(moves + 0x18u);
    }
    s->drive = s->stick * PF(PA_STICK_92C);
    if (I32(G_STUMP_MODE) == 2) {
        /* walk towards the boss */
        gaddr boss = W32(G_BOSS_FIGHT);
        mv[0] = F32(boss + 0x30u) - PF(PA_POS);
        mv[1] = F32(boss + 0x34u) - PF(PA_POS + 4);
        mv[2] = F32(boss + 0x38u) - PF(PA_POS + 8);
        s->drive = 0.0f;
        s->heading = gdl_atan2f(mv[0], mv[2]);
        s->move_dir = s->heading;
    } else if (PH(PA_FLAGS_8FE) & 0x700) {
        s->heading = PF(PA_GOAL);
        s->move_dir = wrap_pi(F32(moves + 0x14u) + F32(G_PA_CAM_HEADING));
    } else if (0.0f < s->drive) {
        s->heading = wrap_pi(F32(moves + 0x14u) + F32(G_PA_CAM_HEADING));
        s->move_dir = s->heading;
    } else {
        s->heading = PF(PA_GOAL);
        s->move_dir = s->heading;
        if ((uint32_t)(s->action - 0x2F) < 9) s->drive = 0.5f;
    }

    /* carried and knock-back velocity, unless the shown action is of class >= 7 */
    if (PI(PA_CLASS) < 7 || (PU(PA_SURF_864) & 0x8000)) {
        dt = F32(G_DT);
        mv[0] = (PF(PA_VEL) + PF(PA_KNOCK)) * dt;
        mv[1] = PF(PA_KNOCK + 4) * dt;
        mv[2] = (PF(PA_VEL + 8) + PF(PA_KNOCK + 8)) * dt;
    } else {
        mv[0] = 0.0f; mv[1] = 0.0f; mv[2] = 0.0f;
    }
    dt = F32(G_DT);
    s->vmax = PF(PA_SPEED) * dt * 1.5f;
    if (PU(PA_SURF_864) & 0x18060u) s->vmax = dt * 40.0f;
    y = mv[1];
    if (y < 0.0f) y = 0.0f;
    else if (s->vmax < y) y = s->vmax;
    mv[1] = y;

    if (s->action == 0x70) {
        /* thrown: fixed speed along the move direction */
        s->speed = F32(G_DT) * 30.0f;
        mv[0] = s->speed * gdl_sinf(s->move_dir);
        mv[2] = s->speed * gdl_cosf(s->move_dir);
    } else if (s->cmd == 0x12) {
        s->speed = PF(PA_SPEED) * s->drive * F32(G_DT) * 4.0f;
        mv[0] = s->speed * gdl_sinf(s->move_dir);
        if (s->drive == 0.0f) mv[1] = F32(G_DT) * 15.0f;
        else mv[1] = 0.0f;
        mv[2] = s->speed * gdl_cosf(s->move_dir);
    } else {
        float x, z;
        s->speed = PF(PA_SPEED) * s->drive * F32(G_DT) * PF(PA_SPEED_924);
        mv[0] = s->speed * gdl_sinf(s->move_dir) + mv[0];
        mv[2] = s->speed * gdl_cosf(s->move_dir) + mv[2];
        x = mv[0];
        if (x < -s->vmax) x = -s->vmax;
        else if (s->vmax < x) x = s->vmax;
        mv[0] = x;
        z = mv[2];
        if (z < -s->vmax) z = -s->vmax;
        else if (s->vmax < z) z = s->vmax;
        mv[2] = z;
    }
}

/* ======================================================================== */
/* 2. the motion against the world (0x80034370 .. 0x80034F94)              */
/* ======================================================================== */

/* the motion hits a player (0x800344C0 .. 0x80034740) */
static void pa_hit_players(PaState *s)
{
    float *pos = FV(FR_POS), *mv = FV(FR_MOVE), *dst = FV(FR_DEST);
    int32_t r, hit;
    gaddr other;

    pos[0] = PF(PA_TRACE_POS); dst[0] = pos[0] + mv[0];
    pos[1] = PF(PA_TRACE_POS + 4); dst[1] = pos[1] + mv[1];
    pos[2] = PF(PA_TRACE_POS + 8); dst[2] = pos[2] + mv[2];
    r = probe_players(s, s->fr + FR_POS, s->fr + FR_DEST, s->fr + FR_DEST, s->radius, s->height, 0);
    if (r < 0) return;
    hit = r;
    if (s->action == 0x70 && PU(PA_PARTNER) == PLAYER(r)) {
        /* the thrower is hit only 1.5 s after the throw */
        hit = -1;
        if (PF(PA_ATTACK_TIME) + 1.5f <= F32(G_PA_GAME_TIME)) hit = r;
    }
    if (hit < 0) return;
    other = PLAYER(hit);
    if (I16(other + PA_GRAB_LOCK) == 0) {
        /* push the other player by the motion, at most half the walking speed */
        float x = mv[0] * F32(G_PA_INV_DT), z, spd = PF(PA_SPEED), lim = -spd * 0.5f;
        if (x < lim) x = lim;
        else { lim = spd * 0.5f; if (!(x <= lim)) x = lim; }
        z = mv[2] * F32(G_PA_INV_DT);
        spd = PF(PA_SPEED);
        lim = -spd * 0.5f;
        if (z < lim) z = lim;
        else { float l2 = spd * 0.5f; lim = l2; if (z <= l2) lim = z; z = lim; }
        U16(other + PA_FLAGS_8FE) |= 4;
        F32(other + PA_PUSH) = F32(other + PA_PUSH) + x;
        F32(other + PA_PUSH + 8) = F32(other + PA_PUSH + 8) + z;
    }
    mv[0] = dst[0] - pos[0];
    mv[2] = dst[2] - pos[2];
    if (s->action == 0x70) LI(FR_BOUNCE) = 1;
    if (PH(PA_IT_TIME) >= 0x3D) {
        /* tag: the other player is "it" */
        U16(other + PA_IT_TIME) = 1;
        PH(PA_IT_TIME) = 0;
        I32(G_IT_PLAYER) = hit;
        HelpMessageShow(0x32, I32(other + PA_NUM), other + PA_CENTRE);
        sound1(FN_PA_SND_IT, PLAYER(I32(G_IT_PLAYER)) + PA_CENTRE);
    }
}

/* the motion hits a creature (0x80034D0C .. 0x80034F14) */
static void pa_hit_creatures(PaState *s)
{
    float *pos = FV(FR_POS), *mv = FV(FR_MOVE), *dst = FV(FR_DEST);
    float r2 = s->radius;
    int32_t c;

    if (s->action == 0x70) r2 = 4.0f;
    else if (s->action == 0x76) r2 = 3.0f;
    dst[0] = pos[0] + mv[0];
    dst[1] = pos[1] + mv[1];
    dst[2] = pos[2] + mv[2];
    c = (int32_t)gcall(FN_PA_CREATURES, s->p, s->fr + FR_POS, s->fr + FR_DEST, s->fr + FR_DEST, 2, bf(r2),
                       bf(s->height), 0, 0, 0);
    LI(FR_CREATURE) = c;
    if (c < 0) return;
    s->creature = CREATURE(c);
    if (s->code != 0) {
        /* standing on a platform: the creature is crushed */
        hit_creature(s, s->creature, 10000.0f, 0, 0, 0);
        s->creature = 0;
    } else if (s->action == 8 && c != I32(G_BOSS_CREATURE)) {
        mv[0] = mv[0] * 0.75f;
        mv[2] = mv[2] * 0.75f;
    } else if (s->action == 0x70 || s->action == 0x76) {
        if (LI(FR_CREATURE) != I32(G_BOSS_CREATURE)) {
            /* a thrown / carried player hits each creature at most once a second */
            gaddr slot = s->creature + ((uint32_t)s->num + 1u) * 4u + 0x290u;
            if (F32(slot) <= F32(G_PA_GAME_TIME)) {
                hit_creature(s, s->creature, s->action == 0x70 ? 50.0f : 20.0f, 0x20, s->fr + FR_DEST, 0);
                F32(slot) = F32(G_PA_GAME_TIME) + 1.0f;
                partner_hit_step(s);
            }
        } else {
            mv[0] = 0.0f;
            mv[2] = 0.0f;
        }
    } else {
        mv[0] = 0.0f;
        mv[2] = 0.0f;
    }
}

/* the motion: items, players, walls, floor, platforms, creatures, critters */
static void pa_collide(PaState *s)
{
    float *pos = FV(FR_POS), *mv = FV(FR_MOVE), *dst = FV(FR_DEST);
    int32_t item_hit, floor;

    /* items in the way (0x80034370) */
    dst[0] = pos[0] + mv[0];
    dst[1] = pos[1] + mv[1];
    dst[2] = pos[2] + mv[2];
    LI(FR_PUSHED) = 0;
    item_hit = probe_items(s, s->fr + FR_POS, s->fr + FR_DEST, s->fr + FR_DEST, s->radius, 0, s->fr + FR_ITEM);
    s->code = item_hit;
    if (item_hit) {
        gaddr it = LU(FR_ITEM);
        if (I8(it + 0xB7) >= 0 && I16(it + 0xB8) > 0 && (s->cmd == 0xB || PI(PA_CLASS) != 0)) {
            mv[0] = 0.0f;
            mv[2] = 0.0f;
        } else {
            mv[0] = dst[0] - pos[0];
            mv[2] = dst[2] - pos[2];
        }
        if (s->action == 0x70 || s->action == 0x76) {
            hit_item(s, LU(FR_ITEM), s->action == 0x70 ? 50.0f : 10.0f, 0x20);
            partner_hit_step(s);
            LI(FR_BOUNCE) = 1;
        }
    }

    pa_hit_players(s);
    if (PH(PA_IT_TIME) != 0) PH(PA_IT_TIME) = (uint16_t)(PH(PA_IT_TIME) + U16(G_FIELDS_THIS_FRAME));

    /* walls, one unit up (0x80034758) */
    pos[1] = pos[1] + 1.0f;
    LI(FR_WALL_HIT) = (int32_t)G4(FN_PA_WALLS, s->p, s->fr + FR_POS, s->fr + FR_MOVE, bf(s->radius));
    if (LI(FR_WALL_HIT) != 0) {
        PU(PA_WALL) = W32(G_PA_WALL_SURF);
        touch_surface(s, W32(G_PA_WALL_SURF), s->fr + FR_POS, G_PA_WALL_POINT);
        if (s->action == 0x70) {
            float nx = F32(G_PA_WALL_NORMAL), nz = F32(G_PA_WALL_NORMAL + 8);
            LI(FR_BOUNCE) = 2;
            LU(FR_WALL_N + 4) = 0;
            LF(FR_WALL_N) = nx;
            LF(FR_WALL_N + 8) = nz;
        }
    } else {
        PU(PA_WALL) = 0;
    }

    /* floor (0x800347E4) */
    pos[1] = pos[1] - 1.0f;
    floor = (int32_t)gcall(FN_PA_FLOOR, s->p, s->fr + FR_POS, s->fr + FR_MOVE, bf(s->radius), 2, bf(s->height),
                           LU(FR_WALL_HIT), 0, 0, 0);
    if (W32(G_PA_FLOOR_SURF) != 0) {
        float *t = FV(FR_TMP);
        t[0] = pos[0]; t[1] = pos[1]; t[2] = pos[2];
        t[1] = PF(PA_FLOOR_Y);
        touch_surface(s, W32(G_PA_FLOOR_SURF), s->fr + FR_POS, s->fr + FR_TMP);
        PF(PA_FLOOR_Y2) = F32(G_PA_FLOOR_Y2);
    } else {
        PF(PA_FLOOR_Y2) = PF(PA_FLOOR_Y);
    }
    if (PU(PA_SURFACE) != 0) touch_surface(s, PU(PA_SURFACE), s->fr + FR_POS, G_PA_FLOOR_POINT);
    /* follow the floor down (at most 16 units per second) */
    if (floor > 0 ||
        (floor == 0 && (PU(PA_SURFACE) == 0 || !(W32(PU(PA_SURFACE) + 0x10u) & 0x1000))) ||
        (floor == -2 && (PU(PA_SURFACE) == 0 || (PU(PA_SURF_860) & 0x8000)))) {
        float d = PF(PA_FLOOR_Y) - PF(PA_POS + 4), lim = F32(G_DT) * -16.0f;
        if (!(lim <= d)) d = lim;
        mv[1] = mv[1] + d;
    }
    if (floor != 1) LI(FR_WALL_HIT) = 1;

    /* the screen edge (0x80034914) */
    if (!(PU(PA_SURF_864) & 0x8000)) {
        float y = mv[1];
        PI(PA_VIEW_LIMIT) = PlayerMoveViewLimit(s->p, s->fr + FR_MOVE, LI(FR_WALL_HIT) == 0);
        mv[1] = y;
        if (PI(PA_VIEW_LIMIT) == 5 && s->action == 0x70) LI(FR_BOUNCE) = 1;
        if (LI(FR_WALL_HIT) != 0) PI(PA_VIEW_LIMIT) = -PI(PA_VIEW_LIMIT);
    } else {
        PI(PA_VIEW_LIMIT) = 0;
    }
    /* rising: keep the horizontal speed */
    if (s->speed * F_0_1 < mv[1]) {
        float len = ApproxLength2D(s->speed, mv[1]);
        if (F_0_01 < len) {
            float k = s->speed / len;
            mv[0] = mv[0] * k;
            mv[2] = mv[2] * k;
        }
    }
    if (floor > 0) LI(FR_PUSHED) = (int32_t)G4(FN_PA_SLIDE, G_PA_FLOOR_PROBE, s->p, s->fr + FR_MOVE, 0);

    /* items at the body (0x800349F8) */
    if (LI(FR_PUSHED) == 0) {
        uint32_t saved = PU(PA_SAVED_83C);
        pos[0] = PF(PA_POS); dst[0] = pos[0] + mv[0];
        pos[1] = PF(PA_POS + 4); dst[1] = pos[1] + mv[1];
        pos[2] = PF(PA_POS + 8); dst[2] = pos[2] + mv[2];
        if (probe_items(s, s->fr + FR_POS, s->fr + FR_DEST, s->fr + FR_TMP, s->radius * F_0_9, 1, s->fr + FR_ITEM) &&
            ItemInFront(LU(FR_ITEM), FV(FR_POS), FV(FR_WANT))) {
            if (s->cmd == 0xB || PI(PA_CLASS) != 0 || PI(PA_VIEW_LIMIT) != 0) {
                mv[0] = 0.0f;
                mv[2] = 0.0f;
            } else {
                PlayerPushBack(s->p, (int32_t)(s->fr + FR_POS), FV(FR_MOVE), FV(FR_DEST), FV(FR_TMP));
            }
            if (s->action == 0x70 || s->action == 0x76) {
                hit_item(s, LU(FR_ITEM), s->action == 0x70 ? 50.0f : 10.0f, 0x20);
                partner_hit_step(s);
                LI(FR_BOUNCE) = 1;
            }
        }
        if (item_hit != 0) PU(PA_SAVED_83C) = saved;
    }

    /* platforms (0x80034B7C) */
    s->code = (int32_t)gcall(FN_PA_PLATFORMS, s->p, s->fr + FR_POS, s->fr + FR_MOVE, bf(s->radius), 1,
                             bf(s->height), 0, 0, 0, 0);
    G4(FN_PA_AFTER_MOVE, s->p, 0, 0, 0);
    if (LI(FR_PUSHED) == 0 && s->code != 1) {
        if (s->code != 0) {
            pos[0] = PF(PA_TRACE_POS) + mv[0];
            pos[1] = PF(PA_TRACE_POS + 4) + mv[1];
            pos[2] = PF(PA_TRACE_POS + 8) + mv[2];
            dst[0] = pos[0]; dst[1] = pos[1]; dst[2] = pos[2];
        } else {
            pos[0] = PF(PA_TRACE_POS); dst[0] = pos[0] + mv[0];
            pos[1] = PF(PA_TRACE_POS + 4); dst[1] = pos[1] + mv[1];
            pos[2] = PF(PA_TRACE_POS + 8); dst[2] = pos[2] + mv[2];
        }
        if (probe_players(s, s->fr + FR_POS, s->fr + FR_DEST, s->fr + FR_TMP, s->radius * F_0_9, s->height, 1) >= 0) {
            if (s->code != 0) {
                mv[0] = 0.0f; mv[1] = 0.0f; mv[2] = 0.0f;
            } else if (s->action != 0x70) {
                PlayerPushBack(s->p, (int32_t)(s->fr + FR_POS), FV(FR_MOVE), FV(FR_DEST), FV(FR_TMP));
            } else if (PF(PA_ATTACK_TIME) + 1.5f < F32(G_PA_GAME_TIME)) {
                LI(FR_BOUNCE) = 1;
                PlayerPushBack(s->p, (int32_t)(s->fr + FR_POS), FV(FR_MOVE), FV(FR_DEST), FV(FR_TMP));
            }
            s->code = 0;
        }
    }

    /* creatures (0x80034CF8) */
    s->creature = 0;
    if (LI(FR_PUSHED) != 0 || s->code == 1) LI(FR_CREATURE) = -1;
    else pa_hit_creatures(s);

    /* critters (0x80034F18) */
    if (LI(FR_PUSHED) != 0 || s->code == 1) {
        LU(FR_CRITTER) = 0;
    } else {
        LU(FR_CRITTER) = gcall(FN_PA_CRITTERS, s->p, s->fr + FR_POS, s->fr + FR_DEST, s->fr + FR_DEST, 2,
                               bf(s->radius), bf(s->height), 0, 0, 0);
        if (LU(FR_CRITTER) != 0) {
            mv[0] = 0.0f;
            mv[2] = 0.0f;
        }
    }
    if (s->code == 2) {
        /* on a platform */
        float y = F32(G_PA_PLATFORM_Y);
        PF(PA_FLOOR_Y) = y;
        if (W32(G_PA_FLOOR_SURF) != 0) y = F32(G_PA_FLOOR_Y2);
        PF(PA_FLOOR_Y2) = y;
    }
    /* 0x80034F9C..0x80034FFC: a second floor trace and slide that the original never reaches (its condition
     * register is cleared on both paths into the test) */
}

/* ======================================================================== */
/* 3. target, automatic attack, rage, hold (0x8003502C .. 0x800359FC)      */
/* ======================================================================== */

/* the target in front and the choice of a grab / hold / shock / automatic attack (0x80035298 .. 0x800357A8) */
static void pa_target(PaState *s)
{
    float *fdir = FV(FR_FDIR);
    float ang, d;
    int32_t c;

    fdir[0] = gdl_sinf(s->heading);
    fdir[1] = 0.0f;
    fdir[2] = gdl_cosf(s->heading);
    LU(FR_TITEM) = PU(PA_TARGET_ITEM);
    s->dist = find_target(s, s->fr + FR_DEST, s->fr + FR_FDIR, s->fr + FR_TDIR);
    ang = gdl_atan2f(LF(FR_TDIR), LF(FR_TDIR + 8));
    d = ang - s->facing;
    PF(PA_TARGET_ANGLE) = d;
    d = wrap_pi(d);
    LI(FR_CLOSE) = 0;
    PF(PA_TARGET_ANGLE) = d;
    c = LI(FR_CREATURE);
    if (c >= 0) {
        int32_t close = 1;
        s->creature = CREATURE(c);
        if (2.0f < F32(s->creature + 0x220u)) close = 0;
        if (!(1.0f <= F32(G_PA_SLOW_FACTOR))) close = 1;
        LI(FR_CLOSE) = close;
    } else if (LU(FR_TITEM) != 0) {
        s->creature = 0;
        LI(FR_CLOSE) = (3.5f < F32(W32(LU(FR_TITEM)) + 0x10u)) ? 0 : 1;
    }
    /* reach of an attack */
    if (s->creature != 0 && I32(s->creature) != 0x1B) {
        s->reach = s->radius + F32(s->creature + 0x21Cu) + 1.0f;
    } else if (LU(FR_TITEM) != 0) {
        float r = F32(W32(LU(FR_TITEM)) + 0xCu);
        if (r < 5.0f) s->reach = s->radius + r;
        else s->reach = s->radius + 5.0f;
    } else {
        s->reach = s->radius;
        if (LU(FR_CRITTER) != 0) s->reach = F32(W32(LU(FR_CRITTER)) + 0x90u) * 1.5f + s->radius;
    }

    /* grab a creature of type 0x1B in front */
    if ((PU(PA_FLAGS_F8) & 0x80000) && s->creature != 0 && I32(s->creature) == 0x1B &&
        __builtin_fabsf(PF(PA_TARGET_ANGLE)) < F_PI_2) {
        s->cmd = 1;
        s->heading = ang;
        gcall(FN_PA_CREATURE_HIT, s->creature, bf(1.0f), (uint32_t)s->num, 0, 3, 0, 0, (uint32_t)s->cmd, 0, 0);
        if (PS(PA_GRAB_SOUND) == 0) {
            sound1(FN_PA_SND_GRAB, (uint32_t)s->num);
            PH(PA_GRAB_SOUND) = (uint16_t)s->cmd;
        }
        sound1(FN_PA_SND_GRAB_HIT, s->creature + 0x48u);
        PH(PA_PENDING) = 2;
        PU(PA_FLAGS_100) |= 1;
        return;
    }
    if (!(s->dist < s->reach + 1.0f)) return;
    if ((PU(PA_FLAGS_F8) & 0x200000) && s->creature != 0) {
        /* hold */
        if (s->cmd == 1) s->cmd = 8;
        if (s->cmd != 8) return;
        hit_creature(s, s->creature, 3.0f, 1, s->fr + FR_DEST, 0);
        return;
    }
    if ((PU(PA_FLAGS_F8) & 0x400000) && s->creature != 0) {
        /* shock, once a second per creature */
        gaddr slot = s->creature + ((uint32_t)s->num + 1u) * 4u + 0x290u;
        if (F32(slot) <= F32(G_PA_GAME_TIME)) {
            float *t = FV(FR_TMP);
            gaddr e;
            hit_creature(s, s->creature, 20.0f, 0x22, s->fr + FR_DEST, 0);
            F32(slot) = F32(G_PA_GAME_TIME) + 1.0f;
            e = EFFECT(gcall(FN_PA_EFFECT_AT, 0x28, 0, 0, 0, 0, 0, 0, 0, 0, 0));
            t[0] = F32(s->creature + 0x2Cu) - PF(PA_POS);
            t[1] = F32(s->creature + 0x30u) - PF(PA_POS + 4);
            t[2] = F32(s->creature + 0x34u) - PF(PA_POS + 8);
            MatLookAlong(GPTR(float, W32(e) + 0x3Cu), FV(FR_TMP), 0);
            MBNodeWorldMatrix(PU(PA_FX_NODE), FV(FR_MAT), 0);
            F32(W32(e) + 0x60u) = LF(FR_MAT + 0x24);
            F32(W32(e) + 0x64u) = LF(FR_MAT + 0x28);
            F32(W32(e) + 0x68u) = LF(FR_MAT + 0x2C);
        }
        return;
    }
    if (s->action == 8 && s->creature != 0 && LI(FR_CREATURE) != I32(G_BOSS_CREATURE)) {
        gaddr slot = s->creature + ((uint32_t)s->num + 1u) * 4u + 0x290u;
        if (F32(slot) <= F32(G_PA_GAME_TIME)) {
            hit_creature(s, s->creature, 3.0f, 0x20, s->fr + FR_DEST, 0);
            F32(slot) = F32(G_PA_GAME_TIME) + 1.0f;
        }
        return;
    }
    /* a hold command next to a creature, a breakable item or a critter becomes a grab attack */
    if ((uint32_t)(s->cmd - 8) < 2 && PI(PA_ATTACK_AGAIN) == 0 && !((uint32_t)(s->action - 0x17) < 0x45)) {
        int32_t grab = 0;
        if (s->creature != 0 &&
            (LI(FR_CREATURE) != I32(G_BOSS_CREATURE) || I32(G_LEVEL_STATE) == 0x21 || I32(G_LEVEL_STATE) == 0x25)) {
            grab = 1;
        } else {
            gaddr it = LU(FR_TITEM);
            if (it != 0 && I32(W32(it)) == 3 && I8(it + 0xB7) >= 0) grab = 1;
            else if (LU(FR_CRITTER) != 0) grab = 1;
        }
        if (grab) {
            s->cmd = 0xB;
            s->extra = 0.0f;
            LI(FR_GRAB) = 1;
        }
    }
}

static void pa_choose(PaState *s)
{
    float *pos = FV(FR_POS), *mv = FV(FR_MOVE), *dst = FV(FR_DEST);

    PF(PA_KNOCK) = PF(PA_KNOCK) * F_DECAY;
    PF(PA_KNOCK + 4) = PF(PA_KNOCK + 4) * F_DECAY;
    PF(PA_KNOCK + 8) = PF(PA_KNOCK + 8) * F_DECAY;
    LF(FR_HEADING) = s->heading;
    s->code = (int32_t)G4(FN_PA_CHOOSE, s->p, s->fr + FR_HEADING, bf(s->facing), 0);
    if (s->code < 300) {
        if (s->action == 0x6A) s->code = 0x14;
        else if (s->action == 0x6C) s->code = 0xB;
        else if (s->code < 10 && s->action == 0x69) s->code = 10;
        else if (F32(G_PA_GAME_TIME) < PF(PA_STUN_UNTIL) && s->cmd == 1) s->code = 100;
        else if (s->code <= 0) {
            if (s->action == 0x68) s->code = 3;
            else if (s->action == 0x66) s->code = 2;
        }
    }
    s->extra = 0.0f;
    if (s->cmd == 0xB) s->extra = 1.0f;
    s->reach = s->radius;
    dst[0] = pos[0] + mv[0];
    dst[1] = pos[1] + mv[1];
    dst[2] = pos[2] + mv[2];
    s->dist = 999.0f;
    LI(FR_GRAB) = 0;
    if (s->code >= 2) {
        LF(FR_TDIR) = PF(PA_FACE_X);
        LF(FR_TDIR + 4) = PF(PA_FACE_Y);
        LF(FR_TDIR + 8) = PF(PA_FACE_Z);
    }
    switch (s->code) {
    case 300: s->cmd = 0x1E; break;
    case 301: s->cmd = 0x18; break;
    case 200: if (s->cmd != 7) s->cmd = 0x16; break;
    case 100:
        s->cmd = 0x15;
        mv[0] = 0.0f; mv[1] = 0.0f; mv[2] = 0.0f;
        break;
    case 30: case 31: s->heading = LF(FR_HEADING); s->cmd = 0x1A; break;
    case 0x15: s->heading = LF(FR_HEADING); s->cmd = 0x18; break;
    case 0x14: s->heading = LF(FR_HEADING); s->cmd = 0x19; break;
    case 10: case 11: s->heading = LF(FR_HEADING); s->cmd = 0x17; break;
    case 2: case 3:
        mv[0] = 0.0f; mv[1] = 0.0f; mv[2] = 0.0f;
        if (s->action == 0x66 || s->action == 0x68) {
            s->cmd = 1;
            s->code = 0;
        } else {
            s->cmd = 0x14;
        }
        break;
    default:
        pa_target(s);
        break;
    }

    /* a pending command (0x800357AC) */
    if ((uint32_t)s->cmd < 0x14) {
        int16_t pend = PS(PA_PENDING);
        if (pend == 2) { s->cmd = 0x10; PH(PA_PENDING) = 0; }
        else if (pend == 3) { s->cmd = 0x15; PH(PA_PENDING) = 0; }
        else if (pend == 1 && I32(G_REALM_IS_12) == 0) { s->cmd = 10; PH(PA_PENDING) = 0; }
    }
}

/* rage: drained by actions 2..8, otherwise regained; help messages 0x6E / 0x6F (0x800357F8) */
static void pa_rage(PaState *s)
{
    if (PI(PA_CLASS) >= 7) return;
    if ((uint32_t)(s->action - 2) < 7) {
        float rate = s->action == 8 ? 50.0f : 10.0f;
        PF(PA_RAGE) = -(F32(G_DT) * rate - PF(PA_RAGE));
        if (PF(PA_RAGE) < 0.0f) PF(PA_RAGE) = 0.0f;
    } else {
        float r = PF(PA_RAGE);
        if (r < 100.0f) {
            float dt = F32(G_DT);
            if (I32(G_GAME_MODE) < 3) PF(PA_RAGE) = r + (dt + dt);
            else PF(PA_RAGE) = dt * 15.0f + r;
        }
        r = PF(PA_RAGE);
        if (100.0f <= r) {
            if (I32(G_LL_CREATURE_CD38) < 15) {
                PF(PA_RAGE) = 100.0f;
            } else {
                help(s, 0x6E);
                PF(PA_RAGE) = 100.0f;
            }
        } else if (60.0f <= r && !(I32(G_PA_PLAYERS_N) < 2) && !(I32(G_LL_CREATURE_CD38) < 15)) {
            help(s, 0x6F);
        }
    }
}

/* the hold command 8 turns into 9 after half a second (or in a level state); boss defeated: command 0x11
 * (not checked in the frame a young hold continues). */
static void pa_hold(PaState *s)
{
    if (s->cmd == 8) {
        float t = PF(PA_HOLD_TIME) + F32(G_DT);
        PF(PA_HOLD_TIME) = t;
        if (!(0.5f < t) && I32(G_LEVEL_STATE) < 0) return;
        s->cmd = 9;
    } else if (s->cmd == 9) {
        float t = PF(PA_HOLD_TIME);
        if (t < 0.5f && I32(G_LEVEL_STATE) < 0) s->cmd = 8;
        PF(PA_HOLD_TIME) = t + F32(G_DT);
    } else {
        PU(PA_HOLD_TIME) = 0;
    }
    if (I32(G_LEVEL_STATE) >= 0 && I32(G_BOSS_CREATURE) >= 0 && I32(G_WORLD_CE9C) < 2 &&
        I32(G_PA_BOSS_DEFEATED) != 0 && !(PH(PA_FLAGS_8FE) & 0x800)) {
        s->cmd = 0x11;
    }
}

/* ======================================================================== */
/* 4. the action request (0x80035A84 .. 0x80036004)                        */
/* ======================================================================== */

/* command 11 / 12 (no rage): the attack by weapon and target (0x80035D4C) */
static int32_t pa_attack_request(PaState *s)
{
    if (LI(FR_GRAB) == 0) {
        uint32_t w = PU(PA_WEAPON);
        if ((w & 0x1000) || (w & 0x2000)) return 0x53;
        if (w & 0x8000) return 0x57;
        if (w & 0x4000) return 0x59;
        if (PU(PA_POWER_FLAGS) & 0x100000) return 0x50;
        if (PU(PA_POWER_FLAGS) & 0x10000000) return 0x55;
        if (w & 0x70) return 0x53;
    }
    if (s->cmd == 0xC && 30.0f <= PF(PA_RAGE)) {
        int32_t a = 0x3F;
        if (!(s->dist < s->reach + 1.0f)) {
            a = 0x41;
            if (!(s->dist < s->reach + 2.0f)) a = 0x43;
        }
        PF(PA_RAGE_HOLD) = 30.0f;
        return a;
    }
    if (LI(FR_GRAB) == 0 && (PU(PA_POWER_FLAGS) & 0x480000)) return 0x4A;
    if (s->dist < s->reach + 2.0f + s->extra && LI(FR_CLOSE) == 0 && !(s->stick == 0.0f)) return 0x2F;
    if (s->dist < s->reach + 1.0f + s->extra) {
        if (LI(FR_CLOSE) == 0) return 0x17;
        if (LI(FR_GRAB) != 0) return 0x3B;
        return 0x38;
    }
    if (LI(FR_GRAB) == 0) return 0x4A;
    if (LI(FR_CLOSE) == 0) return 0x17;
    return 0x3B;
}

static void pa_request(PaState *s)
{
    int32_t req;
    gaddr partner;

    switch ((uint32_t)(s->cmd - 1) < 30 ? s->cmd : 0) {
    case 1: {
        float len = ApproxLength2D(LF(FR_MOVE), LF(FR_MOVE + 8));
        if (F_0_01 < len && (PH(PA_FLAGS_8FE) & 8)) {
            PI(PA_REQUEST) = 0x12;
            s->heading = gdl_atan2f(LF(FR_MOVE), LF(FR_MOVE + 8));
            return;
        }
        if (s->code == 3) { s->heading = LF(FR_HEADING); req = 0x68; }
        else if (s->code == 0) req = 0;
        else { s->heading = LF(FR_HEADING); req = 0x13; }
        break;
    }
    case 2: req = 1; break;
    case 3: req = 4; break;
    case 4: req = 5; break;
    case 5: req = 6; break;
    case 6: req = 7; break;
    case 7: req = 8; break;
    case 8: req = 9; break;
    case 9: req = 0xB; break;
    case 10: req = 0x65; break;
    case 11: req = pa_attack_request(s); break;
    case 12:
        if (PU(PA_WEAPON) & 0x400) {
            if (30.0f <= PF(PA_RAGE)) {
                PF(PA_RAGE_HOLD) = 30.0f;
                PI(PA_REQUEST) = 0x53;
                return;
            }
            req = pa_attack_request(s);
        } else {
            float r = PF(PA_RAGE);
            if (100.0f <= r) {
                PI(PA_REQUEST) = 0x46;
                PF(PA_RAGE_HOLD) = 100.0f;
                return;
            }
            if (60.0f <= r && (I32(G_LEVEL_STATE) < 0 || I32(G_LEVEL_STATE) == 0x21 || I32(G_LEVEL_STATE) == 0x25)) {
                PI(PA_REQUEST) = 0x45;
                PF(PA_RAGE_HOLD) = 60.0f;
                return;
            }
            req = pa_attack_request(s);
        }
        break;
    case 13:
        PI(PA_REQUEST) = 0x47;
        PF(PA_RAGE_HOLD) = 60.0f;
        return;
    case 14: req = 0x48; break;
    case 15:
        /* magic */
        if (PI(PA_MAGIC_COUNT) != 0 || I32(G_PA_OPT_D468) != 0) {
            if (PH(PA_MAGIC_FLAGS) & 4) {
                if (I32(G_GAME_STATE) == 0x8003) help(s, 0x5E);
                req = 0x5E;
            } else {
                req = 0x5C;
            }
        } else {
            help(s, 6);
            PI(PA_REQUEST) = 0;
            PH(PA_MAGIC_FLAGS) = 0;
            return;
        }
        break;
    case 16: req = 0x14; break;
    case 17: req = 0x61; break;
    case 20: req = s->code == 3 ? 0x68 : 0x66; break;
    case 21: req = 0x60; break;
    case 22: req = 0x67; break;
    case 23: s->heading = LF(FR_HEADING); req = 0x69; break;
    case 24: s->heading = LF(FR_HEADING); req = 0x6A; break;
    case 25: s->heading = LF(FR_HEADING); req = 0x6C; break;
    case 26: s->heading = LF(FR_HEADING); req = 0x6E; break;
    case 27:
        /* thrown, by the thrower's kind */
        partner = PU(PA_PARTNER);
        req = 0;
        if (partner != 0) {
            static const int32_t by_kind[8] = { 0x6F, 0x72, 0x73, 0x74, 0x75, 0x78, 0x79, 0x7A };
            uint32_t kind = W32(partner + PA_KIND);
            if (kind < 8) req = by_kind[kind];
        }
        break;
    case 28:
        partner = PU(PA_PARTNER);
        req = 0;
        if (partner != 0) {
            uint32_t kind = W32(partner + PA_KIND);
            if (kind == 0) req = 0x70;
            else if (kind == 4) req = 0x76;
        }
        break;
    case 30: req = 0x7B; break;
    default: req = 0; break;
    }
    PI(PA_REQUEST) = req;
}

/* the stump sequence of the boss levels: the light effect, states 2 -> 3 -> 4, then the walk / reach actions
 * (0x80036008 .. 0x80036290) */
static void pa_stump_states(PaState *s)
{
    int32_t lvl;

    if (PI(PA_STUMP) == 0 || I32(G_LEVEL_STATE) < 0) return;
    lvl = I32(G_LEVEL_STATE);
    if (I32(G_PA_STUMP_LIGHT) < 0 && PI(PA_STUMP) < 4) {
        int32_t id;
        if (lvl < 0x24 && !(lvl < 0x1E)) {
            id = EffectStart(0x40, 0, F_BIG, 0, 0x800);
            I32(G_PA_STUMP_LIGHT) = id;
            if (id >= 0) {
                MBNodeSetBrightness(W32(EFFECT(id)), 0x1FF, 1);
                EffectSetParent(I32(G_PA_STUMP_LIGHT), PU(PA_STUMP_NODE));
                PU(PA_LIGHT_NODE) = W32(EFFECT(I32(G_PA_STUMP_LIGHT)));
            }
        } else {
            float *t = FV(FR_TMP);
            t[0] = 0.0f; t[2] = 0.0f; t[1] = 8.0f;
            id = EffectStart(0x40, s->fr + FR_TMP, F_BIG, 0, 0x880);
            I32(G_PA_STUMP_LIGHT) = id;
            if (id >= 0) {
                MBNodeSetBrightness(W32(EFFECT(id)), 0x1FF, 1);
                EffectSetParent(I32(G_PA_STUMP_LIGHT), PU(PA_NODE));
            }
        }
    }
    if (PI(PA_STUMP) == 2) {
        int32_t e = (int32_t)G4(FN_PA_FLASH_AT, s->p + PA_CENTRE, PU(PA_NUM), PU(PA_NUM), 0);
        if (e >= 0) F32(EFFECT(e) + 0x30u) = F_0_333;
        PI(PA_STUMP) = 3;
        PH(PA_TIMER_1B6) = 0x3C;
        G4(FN_PA_SND_STUMP, 0, s->p + PA_CENTRE, 0, 0);
    }
    if (PI(PA_STUMP) == 3 && PS(PA_TIMER_1B6) <= 0) {
        PI(PA_STUMP) = 4;
        G4(FN_PA_SND_STUMP, 1, s->p + PA_CENTRE, 0, 0);
    }
    if (PI(PA_STUMP) >= 4 && (PU(PA_EVENTS) & ~1u) == 0) {
        switch (I32(G_LEVEL_STATE)) {
        case 0x20: case 0x21:
            if (PI(PA_ACTION) != 0x50) { PI(PA_ACTION) = 0; PI(PA_REQUEST) = 0x50; }
            break;
        case 0x1E: case 0x1F: case 0x22: case 0x23:
            if (!((uint32_t)(PI(PA_ACTION) - 0x43) < 2)) { PI(PA_ACTION) = 0; PI(PA_REQUEST) = 0x43; }
            break;
        default:
            if (!((uint32_t)(PI(PA_ACTION) - 0x5C) < 2)) { PI(PA_ACTION) = 0; PI(PA_REQUEST) = 0x5C; }
            break;
        }
    }
}

/* ======================================================================== */
/* 5. end of the stump sequence: the boss effect (0x800362AC .. 0x80036B78) */
/* ======================================================================== */

static void pa_stump_finish(PaState *s)
{
    gaddr boss, owner = 0;
    int32_t eff = -1, tex = -1, lvl;
    uint32_t flags = 0, name = 0;
    float param = 0.0f, radius = 2.0f, speed = 0.0f, life = 0.0f;
    float *t = FV(FR_TMP), *spin = FV(FR_SPIN);
    int find_texture = 0;

    PlayerSplashPlace(s->p, s->p + PA_MATRIX);
    if ((PU(PA_EVENTS) & ~1u) == 0) return;
    lvl = I32(G_LEVEL_STATE);
    if (lvl >= 0x1E && (lvl < 0x24 || lvl == 0x25) && I32(G_PA_STUMP_LIGHT) >= 0) {
        EffectFree((uint32_t)I32(G_PA_STUMP_LIGHT));
        I32(G_PA_STUMP_LIGHT) = -1;
        PU(PA_LIGHT_NODE) = 0;
    }
    PI(PA_STUMP) = 0;
    PU(PA_EVENTS) = 0;
    G4(FN_PA_SND_STUMP, 2, s->p + PA_CENTRE, 0, 0);
    LU(FR_SPIN) = 0; LU(FR_SPIN + 4) = 0; LU(FR_SPIN + 8) = 0;
    switch (I32(G_LEVEL_STATE)) {
    case 0x1E:
        name = STR_PA_PARTICLE1_A;
        speed = 20.0f; param = 500.0f;
        owner = W32(W32(G_BOSS_FIGHT) + 0xA4u);
        LU(FR_SPIN + 4) = 0;
        spin[0] = F_4PI;
        spin[2] = F_PI_2;
        find_texture = 1;
        break;
    case 0x1F:
        boss = W32(G_BOSS_FIGHT);
        owner = W32(W32(W32(boss + 0x224u) + 0x224u) + 0xACu);
        while (W32(owner + 0x1Cu) != 0) owner = W32(owner + 0x1Cu);
        name = STR_PA_CHIMKEY_PART;
        speed = 20.0f; param = 2000.0f;
        LU(FR_SPIN + 4) = 0;
        spin[0] = F_4PI;
        spin[2] = F_PI_2;
        find_texture = 1;
        break;
    case 0x22:
        flags = 0x20000;
        name = STR_PA_PARTICLE1_A;
        speed = 20.0f; param = 500.0f;
        owner = W32(W32(G_BOSS_FIGHT) + 0xB0u);
        find_texture = 1;
        break;
    case 0x20:
        boss = W32(G_BOSS_FIGHT);
        speed = 20.0f; radius = 5.0f; param = 500.0f;
        t[0] = F32(boss + 0x40u);
        t[1] = F32(boss + 0x44u);
        t[2] = F32(boss + 0x48u);
        t[1] = t[1] + 0.0f;
        life = radius;
        break;
    case 0x25:
        boss = W32(G_BOSS_FIGHT);
        t[0] = F32(boss + 0x208u);
        t[1] = F32(boss + 0x20Cu);
        t[2] = F32(boss + 0x210u);
        eff = EffectStart(0x41, s->fr + FR_TMP, 0.0f, 0, 0x1000000);
        if (eff >= 0) EffectSetSpin(eff, 0x3E, 0, 5.0f);
        gcall(FN_PA_CRITTER_HIT, W32(G_BOSS_FIGHT), bf(700.0f), PU(PA_NUM), 0, 3, 0, 0, 0, 0, 0);
        break;
    case 0x23:
        boss = W32(G_BOSS_FIGHT);
        t[0] = F32(boss + 0x208u);
        t[0] = t[0] - 7.0f;
        t[1] = F32(boss + 0x20Cu) - 5.0f;
        t[2] = F32(boss + 0x210u) + 85.0f;
        eff = EffectStart(0x3E, s->fr + FR_TMP, 0.0f, 0, 0x80000);
        if (eff >= 0) {
            EffectSetSpin(eff, 0x3F, 0, 30.0f);
            MBNodeSetBrightness(W32(EFFECT(eff)), 0x1FF, 1);
            I32(G_STUMP_EFFECT) = eff;
        }
        speed = 20.0f;
        gcall(FN_PA_CRITTER_HIT, W32(G_BOSS_FIGHT), bf(500.0f), PU(PA_NUM), 0, 3, 0, 0, 0, 0, 0);
        boss = W32(G_BOSS_FIGHT);
        F32(boss + 0x284u) = 0.5f;
        t[0] = F32(boss + 0x208u);
        t[1] = F32(boss + 0x20Cu);
        t[2] = F32(boss + 0x210u);
        t[1] = t[1] + 10.0f;
        life = 10.0f;
        break;
    case 0x24:
        boss = W32(G_BOSS_FIGHT);
        t[0] = F32(boss + 0x208u);
        t[1] = F32(boss + 0x20Cu);
        t[1] = t[1] - 5.0f;
        t[2] = F32(boss + 0x210u) + 10.0f;
        eff = EffectStart(0x41, s->fr + FR_TMP, 0.0f, 0, 0x880);
        if (eff >= 0) {
            EffectSetSpin(eff, 0x3E, 0, 30.0f);
            I32(G_STUMP_EFFECT) = eff;
        }
        gcall(FN_PA_CRITTER_HIT, W32(G_BOSS_FIGHT), bf(500.0f), PU(PA_NUM), 0, 3, 0, 0, 0, 0, 0);
        F32(W32(G_BOSS_FIGHT) + 0x284u) = 0.25f;
        break;
    case 0x26:
        boss = W32(G_BOSS_FIGHT);
        t[0] = F32(boss + 0x208u);
        t[1] = F32(boss + 0x20Cu);
        t[1] = t[1] + 17.0f;
        t[2] = F32(boss + 0x210u) + 3.0f;
        eff = EffectStart(0x41, s->fr + FR_TMP, 0.0f, 0, 0x880);
        if (eff >= 0) {
            EffectSetSpin(eff, 0x3E, 0, 30.0f);
            I32(G_STUMP_EFFECT) = eff;
        }
        gcall(FN_PA_CRITTER_HIT, W32(G_BOSS_FIGHT), bf(500.0f), PU(PA_NUM), 0, 3, 0, 0, 0, 0, 0);
        F32(W32(G_BOSS_FIGHT) + 0x284u) = F_0_1;
        break;
    case 0x21:
        LU(FR_TMP) = 0;
        LU(FR_TMP + 4) = 0;
        t[2] = 5.0f;
        eff = EffectStart(0x41, s->fr + FR_TMP, t[0], 0, 0x80880);
        if (eff >= 0) {
            EffectSetParent(eff, PU(PA_NODE));
            EffectSetSpin(eff, 0x3E, 0, 3.0f);
        }
        boss = W32(G_BOSS_FIGHT);
        MBNodeSetFlags(W32(boss + 8u), 0x108, 1);
        MBNodeSetColour(W32(W32(G_BOSS_FIGHT) + 8u), 0xFF40FF40u, 1);
        boss = W32(G_BOSS_FIGHT);
        F32(W32(boss + 8u) + 0x30u) = F_0_8;
        F32(W32(boss + 8u) + 0x34u) = F_0_8;
        F32(W32(boss + 8u) + 0x38u) = F_0_8;
        gcall(FN_PA_CRITTER_HIT, boss, bf(500.0f), PU(PA_NUM), 0, 3, 0, 0, 0, 0, 0);
        F32(W32(G_BOSS_FIGHT) + 0x284u) = 0.5f;
        break;
    default:
        break;
    }
    if (find_texture) tex = MBOX_FindTextureQuiet(name, 0);

    /* the effect that flies from the player to the boss (0x800368AC) */
    if (0.0f < speed) {
        if (owner == 0) {
            float *dir = FV(FR_DIR);
            dir[0] = t[0] - PF(PA_CENTRE);
            dir[1] = t[1] - PF(PA_CENTRE + 4);
            dir[2] = t[2] - PF(PA_CENTRE + 8);
            VecNormalizeApprox(dir);
            t[0] = dir[0] + PF(PA_CENTRE);
            t[1] = dir[1] + PF(PA_CENTRE + 4);
            t[1] = t[1] + 2.0f;
            t[2] = dir[2] + PF(PA_CENTRE + 8);
            eff = EffectStart(0x41, s->fr + FR_TMP, 6.0f, flags | 8, 0);
            dir[0] = dir[0] * speed;
            dir[1] = dir[1] * speed;
            dir[2] = dir[2] * speed;
            EffectSetMotion(eff, s->fr + FR_DIR, s->fr + FR_SPIN, life, radius);
        } else {
            t[0] = PF(PA_FACE_X) + PF(PA_CENTRE);
            t[1] = PF(PA_FACE_Y) + PF(PA_CENTRE + 4);
            t[1] = t[1] + 2.0f;
            t[2] = PF(PA_FACE_Z) + PF(PA_CENTRE + 8);
            eff = EffectStart(0x41, s->fr + FR_TMP, 6.0f, flags | 8, 0);
            EffectSetMotion(eff, 0, s->fr + FR_SPIN, 0.0f, radius);
            EffectSetOwner(eff, owner, speed);
        }
        EffectSetParams(eff, param, 0, 0.0f, 0.0f, PI(PA_NUM));
    }
    if (eff >= 0) {
        gaddr e = EFFECT(eff);
        MBNodeSetBrightness(W32(e), 0x1FF, 1);
        if (tex >= 0) {
            gaddr ps = G4(FN_PA_PSYS_CREATE, G_MAT_IDENTITY_T, W32(e), 0, 1);
            if (ps != 0) {
                MBNodeSetFlags(ps, 0x880, 1);
                G4(FN_PA_PSYS_RATES, ps, bf(0.5f), bf(0.5f), 0);
                gcall(FN_PA_PSYS_PARM, ps, 3, bf(1.0f), bf(1.0f), 2, bf(1.0f), 0, 0, 0, 0);
                gcall(FN_PA_PSYS_PARM, ps, 4, bf(2.0f), bf(2.0f), 2, bf(2.0f), bf(2.0f), 0, 0, 0);
                G4(FN_PA_PSYS_TEXTURE, ps, (uint32_t)tex, 0, 0);
                gcall(FN_PA_PSYS_SPEEDS, ps, bf(30.0f), bf(30.0f), bf(30.0f), 1, bf(30.0f), 0, 0, 0, 0);
                G4(FN_PA_PSYS_LIFE, ps, bf(3.0f), bf(F_PSYS_B), 0);
                G4(FN_PA_PSYS_SCALE, ps, bf(1.0f), 0, 0);
            }
        }
    }
}

/* ======================================================================== */
/* 6. after the animation: attack events, the new position and facing      */
/*    (0x80036B7C .. 0x80037A94)                                           */
/* ======================================================================== */

/* bit 24: the shield effect of the weapon (0x80036CBC) */
static void pa_shield_event(PaState *s)
{
    uint32_t w = PU(PA_WEAPON);
    int32_t e = -1;

    if (w & 0x3000) {
        e = EffectStart(0x29, 0, 0.0f, 0x2A, 0x800);
        EffectSetParams(e, 50.0f, 0x21, 20.0f, 0.0f, s->num + 1);
        if (PU(PA_WEAPON) & 0x1000) sound1(FN_PA_SND_SHIELD_A, (uint32_t)s->num);
        else sound1(FN_PA_SND_SHIELD_B, (uint32_t)s->num);
    } else if (w & 0x410) {
        e = EffectStart(0x25, 0, 0.0f, 0x2A, 0x800);
        EffectSetParams(e, 40.0f, 0x21, 20.0f, 0.0f, s->num + 1);
        sound1(FN_PA_SND_SHIELD, (uint32_t)s->num);
    } else if (w & 0x20) {
        e = EffectStart(0x26, 0, 0.0f, 0x2A, 0x800);
        EffectSetParams(e, 40.0f, 0x24, 20.0f, 0.0f, s->num + 1);
        sound1(FN_PA_SND_SHIELD, (uint32_t)s->num);
    } else if (w & 0x40) {
        e = EffectStart(0x27, 0, 0.0f, 0x2A, 0x800);
        EffectSetParams(e, 40.0f, 0x22, 20.0f, 0.0f, s->num + 1);
        sound1(FN_PA_SND_SHIELD, (uint32_t)s->num);
    }
    if (e >= 0) {
        if ((PU(PA_WEAPON) & 0x400) && PU(PA_POWER_TREE) != 0) {
            /* on the power-up model's head */
            int32_t obj = MBOX_FindObject(STR_PA_POJOBODY1, I32(G_POWERUPS_TEXMOD), I32(G_POWERUPS_TEXMOD), 1);
            gaddr n = AtreeNodeFindByObject(PU(PA_POWER_TREE), (uint32_t)obj);
            float r;
            if (n != 0) EffectSetParent(e, W32(n));
            r = PF(PA_RAGE) - PF(PA_RAGE_HOLD);
            PU(PA_RAGE_HOLD) = 0;
            PF(PA_RAGE) = r;
            G4(FN_PA_SND_SHIELD2, PU(PA_NUM), 0, 0, 0);
        } else {
            EffectSetParent(e, PU(PA_SHIELD_NODE));
        }
        F32(EFFECT(e) + 0x88u) = F_0_866;
        PlayerPowerUse(s->p, 9, 0x70, 1.0f);
    }
    PU(PA_EVENTS) &= 0xFEFFFFFFu;
}

/* bit 28: throw a missile from the hand (PDAT +0x7C offset) (0x80036F34) */
static void pa_throw_event(PaState *s)
{
    float *aim = FV(FR_AIM), *vel = FV(FR_VEL);
    float k, g;

    if ((PU(PA_WEAPON) & 0x80) || PU(PA_AURA) != 0) {
        MatTransformPoint(GPTR(float, PDATA(PI(PA_NUM)) + 0x7Cu), FV(FR_TMP), GPTR(float, s->p + PA_MATRIX));
        aim[0] = LF(FR_TDIR); aim[1] = LF(FR_TDIR + 4); aim[2] = LF(FR_TDIR + 8);
        k = aim_speed(s, s->fr + FR_FDIR, s->fr + FR_AIM, s->dist, F_0_03, PU(PA_POWER_FLAGS));
        vel[0] = aim[0] * k;
        vel[1] = aim[1] * k;
        vel[2] = aim[2] * k;
        if (I32(G_LEVEL_STATE) >= 0) {
            g = 0.0f;
            MissileAimArc(vel, 50.0f, F_0_02, g, g);
        } else {
            g = 10.0f;
            MissileAimArc(vel, 50.0f, F_0_02, g, -0.5f);
        }
        if (PU(PA_WEAPON) & 0x80) {
            gcall(FN_PA_THROW, 4, (uint32_t)s->num, s->fr + FR_TMP, s->fr + FR_VEL, 3, bf(35.0f), bf(10.0f), bf(g),
                  0, 0);
        } else {
            float dmg = (float)(PI(PA_LEVEL) - 25) * F_0_1 + 2.5f;
            gcall(FN_PA_THROW, (uint32_t)s->num, (uint32_t)s->num, s->fr + FR_TMP, s->fr + FR_VEL, 3, bf(35.0f),
                  bf(dmg), bf(g), 0, 0);
        }
    }
    PU(PA_EVENTS) &= 0xEFFFFFFFu;
}

/* bits 1..7: a hit in front (0x80037164) */
static void pa_hit_event(PaState *s)
{
    float *pos = FV(FR_POS), *fdir = FV(FR_FDIR), *dst = FV(FR_DEST);
    float dmg = PF(PA_HIT_DAMAGE), far, r2;
    uint32_t mode = PU(PA_POWER_FLAGS), ev;
    gaddr cr;

    if (LU(FR_CRITTER) != 0) {
        float k = s->radius * 1.5f;
        dst[0] = fdir[0] * k + pos[0];
        dst[1] = fdir[1] * k + pos[1];
        dst[2] = fdir[2] * k + pos[2];
        gcall(FN_PA_CRITTER_HIT, LU(FR_CRITTER), bf(dmg), (uint32_t)s->num, mode, 3, s->fr + FR_DEST, s->fr + FR_FDIR,
              1, 0, 0);
        return;
    }
    if (PU(PA_TARGET_ITEM) == 0 && F32(G_PA_STICK_P0) == 0.0f) {
        float *t = FV(FR_TMP);
        r2 = PF(PA_RADIUS) + PF(PA_RADIUS);
        t[0] = fdir[0] * r2 + pos[0];
        r2 = PF(PA_RADIUS) + PF(PA_RADIUS);
        t[1] = fdir[1] * r2 + pos[1];
        r2 = PF(PA_RADIUS) + PF(PA_RADIUS);
        t[2] = fdir[2] * r2 + pos[2];
        probe_items(s, s->fr + FR_POS, s->fr + FR_TMP, 0, PF(PA_RADIUS), 0, 0);
    }
    s->dist = find_target(s, s->fr + FR_DEST, s->fr + FR_FDIR, s->fr + FR_TDIR);
    cr = LI(FR_CREATURE) >= 0 ? CREATURE(LI(FR_CREATURE)) : 0;
    if (cr != 0) {
        s->reach = s->radius + F32(cr + 0x21Cu) + 1.0f;
    } else {
        s->reach = s->radius;
        if (LU(FR_TITEM) != 0) s->reach = s->radius + F32(W32(LU(FR_TITEM)) + 0xCu);
    }
    ev = PU(PA_EVENTS);
    if (ev & 0xF0) {
        /* rage hit: double damage */
        dmg = dmg + dmg;
        if (LI(FR_CREATURE) != I32(G_BOSS_CREATURE)) mode |= 0x20;
        r2 = PF(PA_RAGE) - PF(PA_RAGE_HOLD);
        PU(PA_RAGE_HOLD) = 0;
        PF(PA_RAGE) = r2;
    } else if (ev & 4) {
        mode |= 0x10;
        dmg = dmg * 1.5f;
    } else if ((ev & 8) && cr != 0 && F32(cr + 0x220u) <= 2.0f) {
        mode |= 0x20;
    }
    if (PU(PA_EVENTS) & 2) far = s->reach + 1.0f + 1.0f;
    else far = s->reach + 2.0f;
    s->reach = s->radius + 2.0f;
    dst[0] = fdir[0] * s->reach + pos[0];
    dst[1] = fdir[1] * s->reach + pos[1];
    dst[2] = fdir[2] * s->reach + pos[2];
    if (cr != 0 && s->dist < far) hit_creature(s, cr, dmg, mode, s->fr + FR_DEST, 1);
    else if (LU(FR_TITEM) != 0 && s->dist < far) hit_item(s, LU(FR_TITEM), dmg, mode);
}

/* bits 8..15: missiles (0x800374AC) */
static void pa_missile_event(PaState *s, uint32_t ev)
{
    uint32_t pf = PU(PA_POWER_FLAGS), w;
    int32_t kind = 1;
    float rise, power, k;

    if (ev & 0x6000) {
        rise = F_0_06; power = 1.0f; kind = 0;
    } else if (ev & 0x1000) {
        float r;
        pf |= 0x2000010u;
        r = PF(PA_RAGE) - PF(PA_RAGE_HOLD);
        rise = F_0_06; power = 2.0f; kind = 2;
        PF(PA_RAGE) = r;
    } else if (ev & 0x800) {
        pf |= 0x100000u;
        power = 1.0f;
        rise = 0.0f;
        PlayerPowerUse(s->p, 5, 0x100000, power);
        kind = 0;
    } else {
        rise = (F32(G_PA_GAME_TIME) - PF(PA_ATTACK_TIME)) - F_0_27;
        power = 1.0f;
        if (!(0.0f <= rise)) rise = 0.0f;
        if (!(rise <= F_0_1)) rise = F_0_1;
    }
    k = aim_speed(s, s->fr + FR_FDIR, s->fr + FR_TDIR, s->dist, rise, pf);
    MissileFirePlayer(s->p, s->fr + FR_TDIR, k, power, pf, kind);
    w = PU(PA_WEAPON);
    if (w & 0x8000) sound1(FN_PA_SND_SHOT_8000, (uint32_t)s->num);
    else if (w & 0x4000) sound1(FN_PA_SND_SHOT_4000, (uint32_t)s->num);
    else sound1(FN_PA_SND_SHOT, (uint32_t)s->num);
    PU(PA_EVENTS) = (PU(PA_EVENTS) & 0xFFFF00FFu) | 0x10000000u;
}

static void pa_after_animate(PaState *s)
{
    float *pos = FV(FR_POS), *mv = FV(FR_MOVE), *dst = FV(FR_DEST);
    uint32_t ev;
    float m, f;

    if ((uint32_t)(PI(PA_ACTION) - 0x17) < 0x44 && s->drive == 0.0f)
        s->heading = gdl_atan2f(LF(FR_TDIR), LF(FR_TDIR + 8));
    dst[0] = pos[0] + mv[0];
    dst[1] = pos[1] + mv[1];
    dst[2] = pos[2] + mv[2];

    if (PU(PA_EVENTS) & 0x2000000) {
        /* rage blast */
        int32_t e = EffectStart(0x16, 0, 0.0f, 0x2A, 0x880);
        EffectSetParent(e, PU(PA_NODE));
        EffectSetParams(e, 100.0f, 0x20, 35.0f, F_0_1, s->num + 1);
        PU(PA_EVENTS) &= 0xFDFFFFFFu;
        PlayerPowerUse(s->p, 5, 0x10000000, 1.0f);
        CameraShakeStart(0, 0, 0x1E, F_0_3, 200);
        sound1(FN_PA_SND_RAGE, PU(PA_NUM));
    }
    if (PU(PA_EVENTS) & 0x1000000) pa_shield_event(s);

    LF(FR_FDIR) = gdl_sinf(s->facing);
    LF(FR_FDIR + 4) = 0.0f;
    LF(FR_FDIR + 8) = gdl_cosf(s->facing);
    if (PU(PA_EVENTS) & 0x10000000) pa_throw_event(s);

    ev = PU(PA_EVENTS);
    if (ev & 0xFF) {
        if (ev & 0xFE) pa_hit_event(s);
        if (PU(PA_EVENTS) & 1) {
            PF(PA_ATTACK_TIME) = F32(G_PA_GAME_TIME);
            if (PU(PA_WEAPON) & 0x400) PU(PA_EVENTS) |= 0x20000000u;
        }
        PU(PA_EVENTS) &= ~0xFFu;
        ev = PU(PA_EVENTS);
    }
    if (ev & 0xFF00) pa_missile_event(s, ev);

    if (PU(PA_EVENTS) & 0x10000) {
        /* spark at the light position */
        int32_t e = (int32_t)G4(FN_PA_SPARK, G_LL_ATTACH_DEFAULT, 0, 0, 0);
        if (e >= 0) {
            gaddr parent = PU(PA_FX_NODE);
            if (parent != 0) MBNodeReparent(W32(EFFECT(e)), parent);
            MBNodeSetFlags(W32(EFFECT(e)), 0x4000000, 0);
        }
        PU(PA_EVENTS) &= 0xFFFEFFFFu;
    }
    ev = PU(PA_EVENTS);
    if (ev & 0x60000) {
        /* magic */
        int32_t kind, n;
        if (ev & 0x40000) {
            kind = (W32(MOVES(s->num)) & 0x400) ? 3 : 2;
        } else {
            kind = 0;
            if (PH(PA_MAGIC_FLAGS) & 2) {
                sound1(FN_PA_SND_MAGIC, PU(PA_NUM));
                kind = 1;
            }
        }
        n = PI(PA_MAGIC_COUNT);
        if (n > 0) {
            n = n - 1;
            PI(PA_MAGIC_COUNT) = n;
            PlayerMagicAttack(s->num, s->p + PA_POS, 1.0f, PU(PA_MAGIC_KINDS + (uint32_t)n * 4u), kind);
        } else {
            PlayerMagicAttack(s->num, s->p + PA_POS, 1.0f, 0, kind);
        }
        PH(PA_MAGIC_FLAGS) = 0;
        PU(PA_EVENTS) &= 0xFFF9FFFFu;
    }

    /* the new position (0x800377A4) */
    PF(PA_PREV_POS) = PF(PA_POS);
    PF(PA_PREV_POS + 4) = PF(PA_POS + 4);
    PF(PA_PREV_POS + 8) = PF(PA_POS + 8);
    PF(PA_POS) = PF(PA_POS) + mv[0];
    PF(PA_POS + 4) = PF(PA_POS + 4) + mv[1];
    PF(PA_POS + 8) = PF(PA_POS + 8) + mv[2];
    m = mv[1] * mv[1];
    m = mv[0] * mv[0] + m;
    m = mv[2] * mv[2] + m;
    if (F_1E_4 < m) PH(PA_FLAGS_8FE) |= 1;

    /* the facing */
    if (LI(FR_BOUNCE) != 0 && PS(PA_BOUNCE_TIME) <= 0) {
        if (LI(FR_BOUNCE) == 2) {
            /* bounce off the wall */
            VecNormalizeXZApprox(FV(FR_WALL_N));
            VecReflectXZ(GPTR(float, s->p + PA_FACE_X), FV(FR_WALL_N), FV(FR_TMP));
            s->heading = gdl_atan2f(LF(FR_TMP), LF(FR_TMP + 8));
        } else {
            s->heading = PF(PA_GOAL) + F_3PI_4;
        }
        f = wrap_pi(s->heading);
        PF(PA_GOAL) = f;
        PH(PA_BOUNCE_TIME) = 10;
    } else {
        float turn = F32(G_DT) * F_TURN * PF(PA_TURN_928);
        float d = wrap_pi(s->heading - s->facing);
        if (turn < d) {
            f = s->facing + turn;
        } else {
            f = s->heading;
            if (d < -turn) f = s->facing - turn;
        }
        if ((uint32_t)(s->cmd - 0x17) < 2) PF(PA_GOAL) = s->heading;
        else PF(PA_GOAL) = f;
    }
    if (F_1E_4 < __builtin_fabsf(PF(PA_HEADING) - f)) PH(PA_FLAGS_8FE) |= 1;
    PF(PA_HEADING) = f;
    MatFromAngles(GPTR(float, s->p + PA_MATRIX), GPTR(float, s->p + PA_ANGLES));
    PlayerSplashPlace(s->p, s->p + PA_MATRIX);
    {
        gaddr at = PU(PA_ATREE);
        if (PU(PA_WEAPON) & 1) F32(W32(at) + 0x64u) = F32(at + 0x50u) + 1.5f;
        else F32(W32(at) + 0x64u) = F32(at + 0x50u);
    }
    if (PH(PA_STEP_EVENTS) & 3) {
        /* footsteps */
        int32_t kind = 4;
        if (!(PF(PA_FLOOR_Y) < PF(PA_FLOOR_Y2))) {
            kind = 3;
            if (!(PU(PA_FLAGS_F8) & 0x10000)) kind = (int32_t)((PU(PA_SURF_FLAGS) >> 2) & 2);
        }
        if (!(PU(PA_WEAPON) & 1))
            G4(FN_PA_SND_STEP, (uint32_t)s->num, (PH(PA_STEP_EVENTS) >> 1) & 1u, (uint32_t)kind, 0);
        PH(PA_STEP_EVENTS) &= 0xFFFC;
    }
}

/* ======================================================================== */
/* 7. grab / throw partners (0x80037A98 .. 0x80037E64)                     */
/* ======================================================================== */

/* drop the partner (+0x610 cleared on both sides); flag 0x10 of the partner is cleared */
static void partner_free(PaState *s, gaddr detach, int32_t restore)
{
    if (detach) PlayerDetachFromNode(detach, restore);
    U16(PU(PA_PARTNER) + PA_FLAGS_8FE) &= 0xFFEF;
    W32(PU(PA_PARTNER) + PA_PARTNER) = 0;
    PU(PA_PARTNER) = 0;
}

static void pa_partner(PaState *s, float frame)
{
    int32_t kind = (PU(PA_WEAPON) & 0x400) ? -1 : PI(PA_KIND);
    uint32_t act = PU(PA_ACTION);
    int grabbing;
    gaddr q;
    uint16_t f;

    if (act < 0x49) {
        if (act < 0x47) {
            PU(PA_PARTNER_NEW) = 0;
        } else if ((q = PU(PA_PARTNER_NEW)) != 0) {
            /* take the partner over */
            float r;
            PU(PA_PARTNER) = q;
            U16(q + PA_FLAGS_8FE) |= 0x10;
            W32(PU(PA_PARTNER) + PA_PARTNER) = s->p;
            r = PF(PA_RAGE) - PF(PA_RAGE_HOLD);
            PU(PA_PARTNER_NEW) = 0;
            PU(PA_RAGE_HOLD) = 0;
            PF(PA_RAGE) = r;
        }
    } else {
        PU(PA_PARTNER_NEW) = 0;
    }
    act = PU(PA_ACTION);
    grabbing = act < 0x49 && !(act < 0x47);

    switch ((uint32_t)kind < 8 ? kind : -1) {
    case 2: case 5: case 6: case 7:
        /* the grabber carries the partner on its grab node */
        if (grabbing) {
            q = PU(PA_PARTNER);
            if (q != 0 && !(U16(q + PA_FLAGS_8FE) & 0x20)) {
                PlayerAttachToNode(q, PU(PA_GRAB_NODE), 0);
                return;
            }
            if (kind != 7) return;
        }
        q = PU(PA_PARTNER);
        if (q == 0) return;
        f = U16(q + PA_FLAGS_8FE);
        if (!(f & 0x10)) return;
        partner_free(s, (f & 0x20) ? q : 0, 1);
        return;
    case 1: case 3:
        /* the grabber rides on the partner */
        if (grabbing) {
            q = PU(PA_PARTNER);
            if (q == 0 || (PH(PA_FLAGS_8FE) & 0x20)) return;
            PlayerFaceToward(q, s->p, F_PI);
            PlayerAttachToNode(s->p, W32(PU(PA_PARTNER) + PA_GRAB_NODE), 0);
            return;
        }
        q = PU(PA_PARTNER);
        if (q == 0 || !(U16(q + PA_FLAGS_8FE) & 0x10)) return;
        partner_free(s, (PH(PA_FLAGS_8FE) & 0x20) ? s->p : 0, 1);
        return;
    case 0:
        /* carried until frame 30 of the grab, then released for 240 frames */
        if (PI(PA_ACTION) == 0x47 && frame < 30.0f) {
            q = PU(PA_PARTNER);
            if (q != 0 && !(U16(q + PA_FLAGS_8FE) & 0x20)) {
                PlayerAttachToNode(q, PU(PA_GRAB_NODE), 0);
                F32(PU(PA_PARTNER) + PA_ATTACK_TIME) = F32(G_PA_GAME_TIME);
            }
            return;
        }
        q = PU(PA_PARTNER);
        if (q == 0) return;
        f = U16(q + PA_FLAGS_8FE);
        if (f & 0x10) {
            if (f & 0x20) PlayerDetachFromNode(q, 0);
            U16(PU(PA_PARTNER) + PA_FLAGS_8FE) &= 0xFFEF;
            U16(PU(PA_PARTNER) + PA_FLAGS_8FE) |= 0x40;
            PH(PA_TIMER_1B6) = 0xF0;
            q = PU(PA_PARTNER);
            f = U16(q + PA_FLAGS_8FE);
        }
        if ((f & 0x40) && PS(PA_TIMER_1B6) <= 0) {
            U16(q + PA_FLAGS_8FE) = f & 0xFFBF;
            W32(PU(PA_PARTNER) + PA_PARTNER) = 0;
            PU(PA_PARTNER) = 0;
            PH(PA_FLAGS_8FE) &= 0xFF7F;
        }
        return;
    case 4:
        /* the grabber holds on to the partner during the grab */
        if (PI(PA_ACTION) == 0x47) {
            q = PU(PA_PARTNER);
            if (q != 0 && !(PH(PA_FLAGS_8FE) & 0x20)) {
                PlayerFaceToward(q, s->p, F_PI);
                PlayerAttachToNode(s->p, W32(PU(PA_PARTNER) + PA_GRAB_NODE), 0);
                PH(PA_FLAGS_8FE) |= 0x80;
                F32(PU(PA_PARTNER) + PA_ATTACK_TIME) = F32(G_PA_GAME_TIME);
            }
            PH(PA_TIMER_1B6) = 0xF0;
            return;
        }
        q = PU(PA_PARTNER);
        if (q == 0) return;
        f = U16(q + PA_FLAGS_8FE);
        if (f & 0x10) {
            U16(q + PA_FLAGS_8FE) = f & 0xFFEF;
            U16(PU(PA_PARTNER) + PA_FLAGS_8FE) |= 0x40;
            return;
        }
        if (!(f & 0x40) || PS(PA_TIMER_1B6) > 0) return;
        if (PH(PA_FLAGS_8FE) & 0x20) PlayerDetachFromNode(s->p, 0);
        U16(PU(PA_PARTNER) + PA_FLAGS_8FE) &= 0xFFBF;
        PH(PA_FLAGS_8FE) &= 0xFF7F;
        W32(PU(PA_PARTNER) + PA_PARTNER) = 0;
        PU(PA_PARTNER) = 0;
        return;
    default:
        return;
    }
}

/* ======================================================================== */
/* 8. the DAMG entries of the attack actions (0x80037E68 .. 0x80038088)    */
/* ======================================================================== */

static void pa_damage_steps(PaState *s, float frame)
{
    gaddr pd = PDATA(s->num);
    int32_t d1 = -1, d2 = -1, thrown = 0;

    switch (PI(PA_ACTION)) {
    case 0x3D: d1 = I16(pd + 0x0Eu); break;
    case 0x3F: d1 = I16(pd + 0x0Cu); break;
    case 0x41: d1 = I16(pd + 0x10u); break;
    case 0x43: d1 = I16(pd + 0x12u); break;
    case 0x45: d1 = I16(pd + 0x14u); break;
    case 0x46: d1 = I16(pd + 0x16u); d2 = I16(pd + 0x18u); break;
    case 0x47: d1 = I16(pd + 0x1Au); thrown = 1; break;
    case 0x49: d1 = I16(pd + 0x1Cu); break;
    case 0x61: d1 = I16(pd + 0x20u); break;
    default: break;
    }
    if (thrown && 0.0f <= frame && PF(PA_PREV_FRAME) < 0.0f) {
        /* the grab starts: flash at the partner */
        int32_t k = PI(PA_KIND);
        if (k == 4 || k == 7) {
            float *t = FV(FR_TMP);
            t[0] = PF(PA_HELD_POS) + PF(PA_HELD_OFS);
            t[1] = PF(PA_HELD_POS + 4) + PF(PA_HELD_OFS + 4);
            t[2] = PF(PA_HELD_POS + 8) + PF(PA_HELD_OFS + 8);
            G4(FN_PA_FLASH_AT, s->fr + FR_TMP, PU(PA_NUM), W32(PU(PA_PARTNER)), 0);
        } else {
            G4(FN_PA_FLASH_AT, s->p + PA_CENTRE, PU(PA_NUM), W32(PU(PA_PARTNER)), 0);
        }
    }
    if (d1 >= 0) PlayerDamageStep(s->p, d1, PF(PA_PREV_FRAME), frame, PU(PA_PARTNER), 0);
    if (d2 >= 0) PlayerDamageStep(s->p, d2, PF(PA_PREV_FRAME), frame, PU(PA_PARTNER), 0);
}

/* ======================================================================== */

/* 0x80033D14  Per-frame action routine of player record `player` (see player_action.h). */
void PlayerActionUpdate(gaddr player)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    PaState st = { 0 }, *s = &st;
    float frame;

    s->p = player;
    s->fr = gdl_guest_frame(0x1C0);
    LI(FR_CREATURE) = -1;
    LI(FR_CLOSE) = 0;
    LU(FR_CRITTER) = 0;
    LI(FR_BOUNCE) = 0;
    LI(FR_DEMO) = 0;
    LU(FR_TITEM) = 0;
    s->radius = PF(PA_RADIUS);
    s->height = PF(PA_HEIGHT);
    s->num = PI(PA_NUM);
    s->creature = 0;
    if (I32(G_GAME_STATE) == 0x8003 || I32(G_GAME_STATE) == 0x8006) LI(FR_DEMO) = 1;
    PH(PA_FLAGS_8FE) &= 0xFFFE;
    s->action = PI(PA_ACTION);

    pa_command(s);
    pa_wanted_motion(s);

    if (PF(PA_POS + 4) <= F32(G_FLOOR_DEFAULT_Y)) PlayerRespawnPlace(s->num);
    {
        float *mv = FV(FR_MOVE), *pos = FV(FR_POS);
        LF(FR_WANT) = mv[0]; LF(FR_WANT + 4) = mv[1]; LF(FR_WANT + 8) = mv[2];
        PF(PA_MOVE) = mv[0];
        PF(PA_MOVE + 4) = mv[1];
        PF(PA_MOVE + 8) = mv[2];
        pos[0] = PF(PA_POS); pos[1] = PF(PA_POS + 4); pos[2] = PF(PA_POS + 8);
    }
    if (PH(PA_FLAGS_8FE) & 0x20) {
        /* attached to a node: follow it */
        WorldAttachFromNode(s->p + PA_NODE, s->p + PA_DEMO_OFS, s->p + PA_HELD_OFS);
        PlayerLockCheck(s->p);
    } else if (s->cmd == 0x12) {
        /* free fall to the default floor */
        PU(PA_SURFACE) = 0;
        MBNodeReparent(PU(PA_NODE), W32(G_PLAYERS_NODE));
        PH(PA_FLAGS_8FE) |= 1;
        PF(PA_FLOOR_Y) = F32(G_FLOOR_DEFAULT_Y);
        PF(PA_FLOOR_Y2) = F32(G_FLOOR_DEFAULT_Y);
    } else {
        pa_collide(s);
    }

    /* 0x8003502C */
    if (PH(PA_FLAGS_8FE) & 0x20) s->code = 0;
    if ((PH(PA_FLAGS_8FE) & 0x20) && !(PU(PA_SURF_860) & 0x4000)) {
        s->reach = 0.0f;
        s->dist = F_BIG;
        LI(FR_GRAB) = 0;
        s->extra = s->reach;
    } else {
        pa_choose(s);
        pa_rage(s);
        pa_hold(s);
    }

    /* demo playback replaces the motion (0x800359FC) */
    if (LI(FR_DEMO) != 0) {
        float *mv = FV(FR_MOVE), *pos = FV(FR_POS), *dst = FV(FR_DEST), d;
        G4(FN_PA_DEMO_RECORD, (uint32_t)s->num, s->fr + FR_DEST, 0, 0);
        d = dst[1] - PF(PA_FLOOR_Y);
        PF(PA_FLOOR_Y) = PF(PA_FLOOR_Y) + d;
        PF(PA_FLOOR_Y2) = PF(PA_FLOOR_Y2) + d;
        dst[0] = dst[0] + PF(PA_DEMO_OFS);
        dst[1] = dst[1] + PF(PA_DEMO_OFS + 4);
        dst[2] = dst[2] + PF(PA_DEMO_OFS + 8);
        mv[0] = dst[0] - pos[0];
        mv[1] = dst[1] - pos[1];
        mv[2] = dst[2] - pos[2];
    }

    PI(PA_COMMAND) = s->cmd;
    if (!(PI(PA_STUMP) < 2)) s->cmd = 1;
    pa_request(s);
    pa_stump_states(s);
    PlayerActionAnimate(s->p);

    if (!(PI(PA_STUMP) < 4)) {
        pa_stump_finish(s);
        PF(PA_GOAL) = s->heading;
        PF(PA_HEADING) = s->heading;
        MatFromAngles(GPTR(float, s->p + PA_MATRIX), GPTR(float, s->p + PA_ANGLES));
        PH(PA_FLAGS_8FE) |= 1;
    } else if (PH(PA_FLAGS_8FE) & 0x20) {
        PlayerSplashPlace(s->p, s->p + PA_MATRIX);
    } else {
        pa_after_animate(s);
    }

    /* 0x80037A98 */
    frame = PF(PA_ANIM_FRAME);
    pa_partner(s, frame);
    if (PI(PA_STUMP) < 2) pa_damage_steps(s, frame);
    PF(PA_PREV_FRAME) = frame;
    gdl_guest_frame_release();
}
