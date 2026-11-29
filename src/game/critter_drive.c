/* Module "critter" (0x80092FA4 .. 0x8009C044), part 6: per-frame helpers of
 * the behaviour-kind-4 critters (the bosses) that CritterUpdate 0x80098158
 * runs for the main record and each part: the target list, the step of a
 * walking move.  See critter.h. */
#include "gdl_fp.h"
#include "game/critter.h"
#include "math/gdl_math.h"
#include "libm/gdl_libm.h"
#include "game/anim.h"
#include "game/camera.h"
#include "engine/mb_tree.h"

static inline float fbits(uint32_t u) { return gdl_bits_float(u); }
#define F_BIG_DAMAGE fbits(0x497423F0u) /* 1e6: start of the smallest-damage search */
#define F_TOO_FAR_T  fbits(0x6258D727u) /* 1e21: CritterAttackScorePoint "no score" bound */
#define F_MILLI      fbits(0x3A83126Fu) /* 0.001 */

#define I16(a) GVAR(int16_t, a)
#define U16(a) GVAR(uint16_t, a)
#define I32(a) GVAR(int32_t, a)
#define U32(a) GVAR(uint32_t, a)
#define F32(a) GVAR(float, a)

static inline gaddr crit_type(gaddr c) { return U32(c + CRT_TYPE); }
static inline gaddr player_at(int32_t i) { return G_PLAYERS_CRT + (uint32_t)i * PLAYER_SIZE_CRT; }

#define G_CRT_FORCE_PLAYER 0x801570A0u /* int32 [I] debug: player that G_CRT_FORCE_ON makes the target */
#define PL_STATE_CRT   0x0C8u /* int32 player state (1: in play) */
#define PL_AIM_POS_CRT 0x050u /* float[3] player aim point (position, y raised) */
#define PL_SHIELD_CRT  0x874u /* float game time until which the player is shielded [I] */

/* 0x8009A564  Rebuild the record's target list (+0x112 count, entries from
 * +0x114) for this frame.  A living record scores every player in play with
 * CritterAttackScorePoint on the type's default attack (type +0x6C); the key
 * grows a thousandfold while the player's shield time (+0x874) runs, by
 * twenty times the excess when the player has done more than one point of
 * damage above the least-damaging player, and by the fourth power of
 * 1/CritterDamageFactor (1000 for a factor up to 0.001); players scoring
 * 1e21 or more are skipped.  The debug force switch adds its player once
 * more (with the factor of player index 4, an original slip).  Each target
 * then counts as one attacker of its player (G_CRT_ATTACKERS). */
void CritterTargetsUpdate(gaddr crit)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x78);
    gaddr pos = frame + 0x10u, entry = frame + 0x30u;
    float least = F_BIG_DAMAGE;
    int32_t i;

    I16(crit + CRT_TARGET_COUNT) = 0;
    if (F32(crit + CRT_HEALTH) <= 0.0f) {
        gdl_guest_frame_release();
        return;
    }
    for (i = 0; i < 4; i++)
        if (I32(player_at(i) + PL_STATE_CRT) == 1) {
            float d = GPTR(const float, G_BOSS_DAMAGE_CRT)[i];

            if (!(least <= d))
                least = d;
        }
    for (i = 0; i < 4; i++) {
        gaddr p = player_at(i);
        float score, excess;

        if (I32(p + PL_STATE_CRT) != 1)
            continue;
        F32(pos) = F32(p + PL_AIM_POS_CRT);
        F32(pos + 4u) = F32(p + PL_AIM_POS_CRT + 4u);
        F32(pos + 8u) = F32(p + PL_AIM_POS_CRT + 8u);
        score = CritterAttackScorePoint(crit, crit_type(crit) + 0x6Cu, pos, entry);
        if (F32(G_GAME_TIME_CRT) < F32(p + PL_SHIELD_CRT))
            F32(entry + 0x0Cu) = F32(entry + 0x0Cu) * 1000.0f;
        excess = GPTR(const float, G_BOSS_DAMAGE_CRT)[i] - least;
        if (1.0f < excess)
            F32(entry + 0x0Cu) = F32(entry + 0x0Cu) * (excess * 20.0f);
        if (score < F_TOO_FAR_T) {
            float w, f, w2;

            I32(entry) = i;
            f = CritterDamageFactor(crit, i);
            w = 1000.0f;
            if (F_MILLI < f)
                w = 1.0f / f;
            F32(entry + 0x10u) = w;
            w2 = w * w;
            w2 = w2 * w2;
            F32(entry + 0x0Cu) = F32(entry + 0x0Cu) * w2;
            CritterTargetInsert(crit, entry);
        }
    }
    if (I32(G_CRT_FORCE_ON) != 0) {
        int32_t who = I32(G_CRT_FORCE_PLAYER);
        gaddr p = player_at(who);
        float f, w;

        I32(entry) = who;
        F32(pos) = F32(p + PL_AIM_POS_CRT);
        F32(pos + 4u) = F32(p + PL_AIM_POS_CRT + 4u);
        F32(pos + 8u) = F32(p + PL_AIM_POS_CRT + 8u);
        CritterAttackScorePoint(crit, crit_type(crit) + 0x6Cu, pos, entry);
        f = CritterDamageFactor(crit, i); /* i is 4 here, as in the original */
        if (F_MILLI < f)
            w = 1.0f / f;
        else
            w = 1000.0f;
        F32(entry + 0x0Cu) = F32(entry + 0x0Cu) * w;
        F32(entry + 0x10u) = w;
        CritterTargetInsert(crit, entry);
    }
    for (i = 0; i < I16(crit + CRT_TARGET_COUNT); i++) {
        int32_t who = I32(crit + CRT_TARGETS + (uint32_t)i * 0x20u);

        if (who >= 0)
            GPTR(float, G_CRT_ATTACKERS)[who] = GPTR(float, G_CRT_ATTACKERS)[who] + 1.0f;
    }
    gdl_guest_frame_release();
}

/* 0x80097B6C  Step of a walking move (`move`): the record (type +0xA0 > 0:
 * its leash radius around the home point +0x22C) moves by the move's speed
 * (+0x6C per second) along a direction given by the move kind: 0x38 towards
 * the aim point (+0x194); 0x32 to the left of the facing, 0x33 to the right,
 * 0x35 backwards, 0x36 diagonally, any other forwards (the facing is +0x1FC
 * for a type flagged 0x40, else +0x24, flattened).  The distance from home
 * goes to +0x238 (not for state 1, which is not held on the leash), and the
 * offset from home is limited to the radius: per axis for a type flagged
 * 0x20, else by scaling the x/z offset down. */
void CritterMoveStep(gaddr crit, gaddr move)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr type = crit_type(crit);
    float radius = F32(type + 0xA0u);
    float step = F32(move + 0x6Cu) * F32(G_DT_CRT);
    float dx, dz, vx, vy, vz;

    if (radius <= 0.0f)
        return;
    if (I32(move) == 0x38) {
        gaddr v = gdl_guest_alloca(0x20);

        F32(v) = F32(crit + CRT_AIM_POS) - F32(crit + CRT_POS);
        F32(v + 4u) = F32(crit + CRT_AIM_POS + 4u) - F32(crit + CRT_POS + 4u);
        F32(v + 8u) = F32(crit + CRT_AIM_POS + 8u) - F32(crit + CRT_POS + 8u);
        CritterFlatDir(v, v + 0x10u, v + 0x14u);
        dx = F32(v + 0x10u) * step;
        dz = step * F32(v + 0x14u);
    } else {
        gaddr v = gdl_guest_alloca(0x10);
        float fx, fz;

        CritterFlatDir((U32(type + CTY_FLAGS) & 0x40u) != 0 ? crit + 0x1FCu : crit + 0x24u, v, v + 4u);
        fx = F32(v);
        fz = F32(v + 4u);
        switch (I32(move)) {
        case 0x32: /* left */
            dx = -step * fz;
            dz = step * fx;
            break;
        case 0x33: /* right */
            dx = step * fz;
            dz = -step * fx;
            break;
        case 0x35: /* back */
            dx = -step * fx;
            dz = -step * fz;
            break;
        case 0x36: /* diagonal */
            dx = -step * fz + step * fx;
            dz = step * fz + step * fx;
            break;
        default: /* forwards (0x34, 0x37 and every other kind) */
            dx = step * fx;
            dz = step * fz;
            break;
        }
    }
    vx = (F32(crit + CRT_POS) + dx) - F32(crit + 0x22Cu);
    vy = F32(crit + CRT_POS + 4u) - F32(crit + 0x230u);
    vz = (F32(crit + CRT_POS + 8u) + dz) - F32(crit + 0x234u);
    if (I32(crit + CRT_STATE) != 1) {
        float len = ApproxLength2D(vx, vz);

        F32(crit + 0x238u) = len;
        if ((U32(type + CTY_FLAGS) & 0x20u) != 0) {
            float lo = -radius;

            if (radius < vx)
                vx = radius;
            if (vx < lo)
                vx = lo;
            if (radius < vz)
                vz = radius;
            if (vz < lo)
                vz = lo;
        } else if (radius < len) {
            float k = radius / len;

            vx = vx * k;
            vz = vz * k;
        }
    }
    F32(crit + CRT_POS) = F32(crit + 0x22Cu) + vx;
    F32(crit + CRT_POS + 4u) = F32(crit + 0x230u) + vy;
    F32(crit + CRT_POS + 8u) = F32(crit + 0x234u) + vz;
}

#define FN_SPRINTF_CRT   0x8011BA20u /* sprintf(buf, fmt, ...) (guest libc) */
#define FN_DEBUG_TEXT_CRT 0x800C4310u /* debug text line (flags, column, row, fmt, ...): game_services_800c4310 */
#define STR_P_D         0x80132E08u /* "P%d" */
#define STR_MV          0x80132E0Cu /* "MV" */
#define STR_BAD_MOVE    0x80132E10u /* "Bad Critter move: %d" */
#define STR_CRIT_LINE   0x80132E28u /* "CRIT HT:%.0f D:%.2f %s:%s FR:%05.1f TGT:%d DST:%.1f ANG:%3.0f    " */
#define STR_PART_LINE   0x80132E6Cu /* "CHLD %d HT:%.0f D:%.2f %s:%s FR:%05.1f TGT:%d DST:%.1f ANG:%3.0f    " */
#define STR_MINUS_ONE   0x80132EB4u /* "-1" */
#define G_GAME_FLAGS_CRT 0x8021CCF0u /* uint32 (boss_camera.h G_GAME_FLAGS): 2 = debug text */
#define G_CRT_FADING    0x8021D130u /* int32 [C] set while a dead boss fades out */
#define F_1_PI          fbits(0x3EA2F983u) /* 1/pi */

/* 0x8009804C  Debug values of a record (the debug text of CritterUpdate):
 * the angle in degrees to its first target (acos of the target's cosine,
 * clamped to [-1, 1]; -1 without a target), the target distance (-1 without
 * one or when it is 1e21 or more), and "P<group>" or "MV" in `str`. */
void CritterDebugInfo(gaddr crit, gaddr angle_out, gaddr dist_out, gaddr str)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    float dist = -1.0f, ang = -1.0f;

    if (I16(crit + CRT_TARGET_COUNT) > 0) {
        float c;

        dist = F32(crit + 0x11Cu);
        if (!(dist < F_TOO_FAR_T))
            dist = ang;
        c = F32(crit + 0x118u);
        if (!(c < ang)) {
            ang = 1.0f;
            if (!(1.0f < c))
                ang = c;
        }
        ang = gdl_acosf(ang) * 180.0f * F_1_PI;
    }
    if (I16(crit + CRT_GROUP) >= 0) {
        gdl_call_i4(FN_SPRINTF_CRT, str, STR_P_D, (uint32_t)(int32_t)I16(crit + CRT_GROUP), 0);
        F32(angle_out) = ang;
    } else {
        GVAR(uint8_t, str) = GVAR(uint8_t, STR_MV);
        GVAR(uint8_t, str + 1u) = GVAR(uint8_t, STR_MV + 1u);
        GVAR(uint8_t, str + 2u) = GVAR(uint8_t, STR_MV + 2u);
        F32(angle_out) = ang;
    }
    F32(dist_out) = dist;
}

/* the per-frame steps of one record's current move */
static void move_frame(gaddr crit, gaddr move, int32_t frame)
{
    CritterAttackNode(crit, move);
    CritterMoveEffects(crit, move, frame);
    CritterMoveStep(crit, move);
    CritterTurn(crit, move);
}

/* 0x80098158  Behaviour of a kind-4 critter (a boss) for one frame, the
 * main record with its parts; 0 when the critter was removed.  Targets,
 * damage and fight scales of every record are renewed and balanced, the
 * boss level's generators ticked.  A boss not yet fighting (state 0) starts
 * its fight 2 s after it appeared (landing bosses, type flag 0x80, are
 * started by CritterUpdateOne) once a target is within the type's range
 * (+0xD4; none: at once).  A held target shakes the camera edge.  Then the
 * next moves are chosen (model viewer: cycled): the main record's move,
 * else an attack, the parts' moves (a part without one attacks or idles;
 * parts that attack make the main record pick a kind-1 move), else a
 * ranged attack or an idle move.  The records animate (parts that follow
 * the main record's group or a kind-1 move animate themselves, the others
 * copy its pose), the move timer (+0x1A8) runs: a dead boss (move kind
 * 0x11) fades out over its last half second and is freed at its end.  The
 * stump tutorial advances as in CritterMoveStart; the moves run their
 * attack nodes, effects, steps, turns and head look.  With debug text on
 * (G_GAME_FLAGS bit 1) one line per record is drawn. */
int32_t CritterUpdate(gaddr crit)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x70);
    gaddr p, move;
    int32_t busy, frame_no;
    float dur;

    CritterFrameWordsClear();
    CritterTargetsUpdate(crit);
    CritterDamageScale(crit);
    CritterFightScale(crit);
    for (p = U32(crit + CRT_PART_NEXT); p != 0; p = U32(p + CRT_PART_NEXT)) {
        CritterTargetsUpdate(p);
        CritterDamageScale(p);
        CritterFightScale(p);
    }
    CritterTargetsBalance(crit);
    CritterGeneratorsTick();
    if (U32(crit + CRT_STATE) == 0) {
        float delay = F32(G_CRT_FIGHT_DELAY);

        if (delay == 0.0f) {
            if ((U32(crit_type(crit) + CTY_FLAGS) & 0x80u) == 0)
                F32(G_CRT_FIGHT_DELAY) = F32(G_GAME_TIME_CRT) + 2.0f;
        } else if (delay <= F32(G_GAME_TIME_CRT)) {
            float range = F32(crit_type(crit) + 0xD4u);
            float far = CritterTargetFarthest(crit);

            if (range <= 0.0f || far < range || I32(G_CRT_FORCE_ON) != 0)
                CritterFightBegin(crit);
        }
    }
    if (I16(crit + 0x110u) >= 0)
        CameraEdgeNotify(0x1E, 2);
    move = U32(crit_type(crit) + CTY_MOVES);
    if (I16(crit + CRT_MOVE) >= 0)
        move = move + (uint32_t)I16(crit + CRT_MOVE) * 0x80u;
    if (I32(G_GAME_MODE_CRT) == 2) {
        CritterMoveCycle(crit);
    } else {
        CritterMoveClear(crit);
        CritterMoveChoose(crit);
        if (I32(G_CRT_FORCE_ON) == 0) {
            if (I16(crit + CRT_NEXT_MOVE) >= 0)
                goto animate;
            CritterAttackChoose(crit);
            p = U32(crit + CRT_PART_NEXT);
            if (p != 0) {
                int32_t attacking = 0;

                do {
                    CritterMoveClear(p);
                    if (I16(crit + CRT_GROUP) >= 0) {
                        CritterPartGroupMove(crit, p);
                    } else if (I16(crit + CRT_NEXT_MOVE) < 0) {
                        CritterPartMoveChoose(p);
                        if (I16(p + CRT_NEXT_MOVE) < 0) {
                            CritterAttackChoose(p);
                            if (I16(p + CRT_NEXT_MOVE) < 0) {
                                CritterMoveIdle(p);
                                goto next_part;
                            }
                        }
                        if (I16(p + CRT_GROUP) >= 0)
                            attacking++;
                        else if (!(U32(U32(crit_type(p) + CTY_MOVES) + (uint32_t)I16(p + CRT_NEXT_MOVE) * 0x80u) < 0x7Fu))
                            attacking++;
                    }
                next_part:
                    p = U32(p + CRT_PART_NEXT);
                } while (p != 0);
                if (attacking != 0)
                    I16(crit + CRT_NEXT_MOVE) = (int16_t)CritterMoveFind(crit, 1, 1);
            }
        }
        if (I16(crit + CRT_NEXT_MOVE) < 0) {
            if (U32(move) < 0x7Fu)
                CritterRangedChoose(crit);
            if (I16(crit + CRT_NEXT_MOVE) < 0)
                CritterMoveIdle(crit);
        }
    }
animate:
    CritterAnimate(crit);
    if (I16(crit + CRT_MOVE) < 0)
        gdl_call_i4(FN_FATAL_ERROR, STR_BAD_MOVE, (uint32_t)(int32_t)I16(crit + CRT_MOVE), 0, 0);
    move = U32(crit_type(crit) + CTY_MOVES) + (uint32_t)I16(crit + CRT_MOVE) * 0x80u;
    for (p = U32(crit + CRT_PART_NEXT); p != 0; p = U32(p + CRT_PART_NEXT)) {
        if (U32(p + CRT_STATE) == 1) {
            I16(p + CRT_NEXT_MOVE) = (int16_t)CritterMoveFind(p, 0x11, 1);
            CritterAnimate(p);
        } else if ((U32(move) == 1 || I16(crit + CRT_GROUP) >= 0) && !((uint32_t)(I32(G_STUMP_MODE_CRT) - 2) < 2u) &&
                   (I16(p + CRT_MOVE) >= 0 || I16(p + CRT_NEXT_MOVE) >= 0)) {
            CritterAnimate(p);
        } else {
            CritterPartPoseFromMain(crit, p);
            if (U32(move) == 1)
                I16(p + CRT_NEXT_MOVE) = 0;
        }
    }
    frame_no = (int32_t)F32(crit + 0x74u);
    dur = F32(move + 0x7Cu);
    busy = AnimIsBusy_c040(GPTR(const uint8_t, crit + 0x5Cu));
    if (0.0f < dur) {
        if (U32(move) == 0x11) {
            if (busy != 0) {
                float timer = F32(crit + 0x1A8u);

                if (timer <= F32(G_GAME_TIME_CRT)) {
                    if (I32(G_GAME_MODE_CRT) != 2) {
                        CritterFree(crit);
                        gdl_guest_frame_release();
                        return 0;
                    }
                } else if (I32(G_GAME_MODE_CRT) != 2) {
                    float left = timer - F32(G_GAME_TIME_CRT);

                    I32(G_CRT_FADING) = 1;
                    if (left < 0.5f) {
                        float a = left * 255.0f;

                        MBNodeSetTransparency(U32(crit + CRT_MODEL), (int16_t)(0xFF - (int32_t)(a + a)), 1);
                    }
                }
                goto timer_done;
            }
        } else if (busy != 0 && F32(crit + 0x1A8u) != 0.0f) {
            goto timer_done;
        }
        F32(crit + 0x1A8u) = F32(G_GAME_TIME_CRT) + dur;
    } else {
        F32(crit + 0x1A8u) = 0.0f;
    }
timer_done:
    if (U32(move) == 0x10) {
        if (I16(move + 0x64u) < 0 && busy != 0 && I32(G_STUMP_MODE_CRT) == 1)
            I32(G_STUMP_MODE_CRT) = 2;
    } else if (U32(move) == 0x22) {
        if (busy != 0 && I32(G_STUMP_MODE_CRT) == 3)
            I32(G_STUMP_MODE_CRT) = 4;
    }
    if (I32(G_STUMP_MODE_CRT) < 4 && !(I32(G_STUMP_MODE_CRT) < 2))
        I16(crit + CRT_FADE) = 0xFF;
    move_frame(crit, move, frame_no);
    CritterLookUpdate(crit, move);
    for (p = U32(crit + CRT_PART_NEXT); p != 0; p = U32(p + CRT_PART_NEXT)) {
        gaddr pm = 0;

        if (I16(p + CRT_MOVE) >= 0) {
            int32_t pf = (int32_t)F32(p + 0x74u);

            pm = U32(crit_type(p) + CTY_MOVES) + (uint32_t)I16(p + CRT_MOVE) * 0x80u;
            move_frame(p, pm, pf);
        }
        CritterLookUpdate(p, pm);
    }
    if ((U32(G_GAME_FLAGS_CRT) & 2u) != 0) {
        gaddr ang = frame + 0x40u, dist = frame + 0x44u, str = frame + 0x38u;
        int32_t i = 0;

        CritterDebugInfo(crit, ang, dist, str);
        {
            gdl_guest_regs r = { { 0x800, 1, 0x18, STR_CRIT_LINE } };

            r.stack[0] = U32(crit + CRT_HEALTH);
            r.stack[1] = U32(crit + 0xF4u);
            r.stack[2] = str;
            r.stack[3] = U32(crit_type(crit) + CTY_MOVES) + (uint32_t)I16(crit + CRT_MOVE) * 0x80u + 8u;
            r.stack[4] = U32(crit + 0x74u);
            r.stack[5] = (uint32_t)(int32_t)I16(crit + 0x10Cu);
            r.stack[6] = U32(dist);
            r.stack[7] = U32(ang);
            r.stack_words = 8;
            gdl_guest_call(FN_DEBUG_TEXT_CRT, &r);
        }
        for (p = U32(crit + CRT_PART_NEXT); p != 0; p = U32(p + CRT_PART_NEXT), i++) {
            gdl_guest_regs r = { { 0x800, 1, 0xFFFFFFFFu, STR_PART_LINE } };

            CritterDebugInfo(p, ang, dist, str);
            r.stack[0] = (uint32_t)i;
            r.stack[1] = U32(p + CRT_HEALTH);
            r.stack[2] = U32(p + 0xF4u);
            r.stack[3] = str;
            r.stack[4] = I16(p + CRT_MOVE) >= 0 ? U32(crit_type(p) + CTY_MOVES) + (uint32_t)I16(p + CRT_MOVE) * 0x80u + 8u
                                                : STR_MINUS_ONE;
            r.stack[5] = I16(p + CRT_MOVE) >= 0 ? U32(p + 0x74u) : 0xBF800000u;
            r.stack[6] = (uint32_t)(int32_t)I16(p + 0x10Cu);
            r.stack[7] = U32(dist);
            r.stack[8] = U32(ang);
            r.stack_words = 9;
            gdl_guest_call(FN_DEBUG_TEXT_CRT, &r);
        }
    }
    gdl_guest_frame_release();
    return 1;
}
