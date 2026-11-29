/* Module "critter" (0x80092FA4 .. 0x8009C044), part 3: the move state of the
 * behaviour-kind-4 critters (the bosses: CritterUpdate 0x80098158 and its
 * helpers).  A type has a table of moves (type +0x100, 0x80 bytes each,
 * type +0xEC of them): +0x00 move kind, +0x04 uint16 flags (4: never chosen,
 * 8: model hidden), +0x68 float recovery time.  The record keeps per move
 * the game time it was last used (float array at +0x1AC).  See critter.h. */
#include "game/precise_fp.h" /* FP instructions that can trap report at their original address */
#include "gdl_fp.h"
#include "game/critter.h"
#include "game/boss_hud.h"
#include "game/anim.h"
#include "engine/mb_tree.h"
#include "engine/mb_assets.h"
#include "os/gdl_os.h"
#include "math/gdl_math.h"
#include "libm/gdl_libm.h"

static inline float fbits(uint32_t u) { return gdl_bits_float(u); }
#define F_IDLE_HEALTH fbits(0x3F4CCCCDu) /* 0.8 */
#define F_NO_TARGET    fbits(0x6258D727u) /* 1e21 */
#define F_0_25_B      fbits(0x3E800000u) /* 0.25 */
#define FMT_NO_MOVE   0x80132D80u        /* DebugPrintf format: no move of the kind */

#define I16(a) GVAR(int16_t, a)
#define U16(a) GVAR(uint16_t, a)
#define I32(a) GVAR(int32_t, a)
#define U32(a) GVAR(uint32_t, a)
#define F32(a) GVAR(float, a)

static inline gaddr crit_type(gaddr c) { return U32(c + CRT_TYPE); }

/* items.h / gdl_math.h (declared here: items.h repeats player.h macros with other values) */
int32_t ItemFindGenerators(int32_t *out, int32_t max, int32_t hide); /* 0x8003CFB0 */
void ItemRestore(int32_t index);                                     /* 0x8003D198 */
void PlayerGetDir(int32_t index, gaddr out);                         /* 0x8001E8C0 (player.h) */

/* 0x8009A14C  Clear the per-player attacker counts G_CRT_ATTACKERS (before
 * the boss behaviour runs). */
void CritterFrameWordsClear(void)
{
    for (int32_t k = 3; k >= 0; k--)
        U32(G_CRT_ATTACKERS + 4u * (uint32_t)k) = 0;
}

/* 0x8009B774  Damage scale of a record: type +0xCC divided by the health,
 * or type +0xCC + 1 when the health is gone; kept at +0xFC. */
void CritterDamageScale(gaddr crit)
{
    float h = F32(crit + CRT_HEALTH);
    float s;

    if (h <= 0.0f)
        s = F32(crit_type(crit) + CTY_DAMAGE_BASE) + 1.0f;
    else
        s = F32(crit_type(crit) + CTY_DAMAGE_BASE) / h;
    F32(crit + CRT_DAMAGE_SCALE) = s;
}

/* 0x8009AE64  Distance of the farthest target (critter_target.c); 1e21
 * when none is positive. */
float CritterTargetFarthest(gaddr crit)
{
    int32_t n = I16(crit + CRT_TARGET_COUNT);
    float m = 0.0f;

    for (int32_t k = 0; k < n; k++) {
        float v = F32(crit + CRT_TARGETS + 8u + 0x20u * (uint32_t)k);

        if (!(v <= m))
            m = v;
    }
    if (m <= 0.0f)
        m = F_NO_TARGET;
    return m;
}

/* 0x80097E28  The fight begins: state 3 for the critter and all its parts;
 * a kind-4 critter starts the boss fight (BossFightStart mode 1). */
void CritterFightBegin(gaddr crit)
{
    U32(crit + CRT_STATE) = 3u;
    for (gaddr p = U32(crit + CRT_PART_NEXT); p != 0; p = U32(p + CRT_PART_NEXT))
        U32(p + CRT_STATE) = 3u;
    if (I16(U32(crit_type(crit) + CTY_FILE) + 0x18u) == 4)
        BossFightStart(crit, 1);
}

/* 0x80096C24  No move chosen yet this frame: +0x102, +0x106, +0x10E = -1. */
void CritterMoveClear(gaddr crit)
{
    I16(crit + CRT_NEXT_MOVE) = -1;
    I16(crit + 0x106u) = -1;
    I16(crit + 0x10Eu) = -1;
}

/* 0x800963FC  The move of kind `kind` to start: the one that is ready
 * (last use + recovery time <= now) and has waited longest; mode != 0
 * also takes moves that are not ready yet (the soonest), mode 2 the first
 * one found.  Moves flagged 4 are never taken.  -1 for none (mode 0); with
 * mode != 0 a missing move is reported and move 0 is returned. */
int32_t CritterMoveFind(gaddr crit, int32_t kind, int32_t mode)
{
    gaddr type = crit_type(crit);
    int32_t n = I16(type + CTY_MOVE_COUNT);
    int32_t best = -1;
    float best_t = 0.0f;

    if (n > 0) {
        gaddr m = U32(type + CTY_MOVES);

        for (int32_t i = 0; i < n; i++, m += 0x80u) {
            float t;

            if (U16(m + 4u) & 4u)
                continue;
            if (I32(m) != kind)
                continue;
            t = GPTR(float, U32(crit + CRT_MOVE_USED))[i] + F32(m + 0x68u) - F32(G_GAME_TIME_CRT);
            if (!(t <= 0.0f) && mode == 0)
                continue;
            if (best >= 0 && !(t < best_t))
                continue;
            best = i;
            best_t = t;
            if (mode == 2)
                break;
        }
    }
    if (best < 0 && mode != 0) {
        gdl_call_i4(FN_DEBUG_PRINTF_CRT, FMT_NO_MOVE, (uint32_t)kind, (uint32_t)mode, 0); /* one %d: the kind */
        best = 0;
    }
    return best;
}

/* 0x800973E4  Choose a move of kind 0x21 (only below 0.8 of +0xF4, and only
 * when ready), else of kind 0x20 (any), as the next move (+0x102). */
void CritterMoveIdle(gaddr crit)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    int32_t m = -1;

    if (F32(crit + 0xF4u) < F_IDLE_HEALTH)
        m = CritterMoveFind(crit, 0x21, 0);
    if (m >= 0)
        I16(crit + CRT_NEXT_MOVE) = (int16_t)m;
    else
        I16(crit + CRT_NEXT_MOVE) = (int16_t)CritterMoveFind(crit, 0x20, 1);
}

/* 0x800975DC  A part takes the main record's group move (+0x104 group,
 * +0x108 step) when its type has that group (type +0xF0 groups, table at
 * type +0x104, 0x44 bytes each: int16 moves from +0x14); its next move is
 * the group's entry for the step. */
void CritterPartGroupMove(gaddr main, gaddr part)
{
    gaddr ptype = crit_type(part);

    if (I16(main + CRT_GROUP) < I16(ptype + CTY_GROUP_COUNT)) {
        uint16_t step;

        U16(part + CRT_GROUP) = U16(main + CRT_GROUP);
        step = U16(main + CRT_GROUP_STEP);
        U16(part + CRT_GROUP_STEP) = step;
        U16(part + CRT_NEXT_MOVE) = U16((uint32_t)(int32_t)I16(part + CRT_GROUP) * 0x44u + U32(crit_type(part) + CTY_GROUPS) +
                                        (uint32_t)((int32_t)(int16_t)step << 1) + 0x14u);
    }
}

/* 0x80096A44  A part without a move of its own shows the main record's
 * animation frame (sequence +0x6A, frame +0x74 rounded) and has no move,
 * group or step; it takes the main record's +0x10A. */
void CritterPartPoseFromMain(gaddr main, gaddr part)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    AtreeSetFrame(GPTR(Atree, part + CRT_ATREE), I16(main + 0x6Au), (int32_t)(F32(main + 0x74u) + 0.5f), 1);
    {
        uint16_t v = U16(main + 0x10Au);

        I16(part + CRT_MOVE) = -1;
        I16(part + CRT_GROUP) = -1;
        I16(part + CRT_GROUP_STEP) = -1;
        U16(part + 0x10Au) = v;
    }
}

/* The pain reaction: once 20 damage have been taken since the last one, a
 * move of kind 0x22 when the damage reaches 40 x the factor of the player
 * count (find mode `mode22`), else a move of kind 0x40 (ready only); the
 * damage and the hit record are cleared. */
static void pain_move(gaddr crit, int32_t mode22)
{
    float f;

    if (!(20.0f <= F32(crit + CRT_HITREC)))
        return;
    f = F32(G_CRT_PAIN_FACTOR + (uint32_t)I32(G_CRITTER_PLAYERS) * 4u) * 40.0f;
    I16(crit + CRT_NEXT_MOVE) = -1;
    if (f <= F32(crit + CRT_HITREC))
        I16(crit + CRT_NEXT_MOVE) = (int16_t)CritterMoveFind(crit, 0x22, mode22);
    if (I16(crit + CRT_NEXT_MOVE) < 0)
        I16(crit + CRT_NEXT_MOVE) = (int16_t)CritterMoveFind(crit, 0x40, 0);
    U32(crit + CRT_HITREC) = 0;
    U32(crit + CRT_HITREC + 4u) = 0;
    U32(crit + CRT_HITREC_T) = 0;
    U32(crit + CRT_HITREC + 8u) = 0;
    U32(crit + CRT_HITREC + 12u) = 0;
    U32(crit + CRT_HITREC + 16u) = 0;
}

/* 0x80096C38  Choose the next move (+0x102) of a main record: without a
 * move, before the fight (state 0) or in state 2 any move of kind 0; after
 * a kind-0 move one of kind 0x10 (ready only); the move's own follow-up
 * (+0x64) when it has one; while G_STUMP_MODE is 1 or 2 kind 0x20, while it
 * is 3 kind 0x22; when dying (state 1) kind 0x11; after a kind-0x10 move
 * kind 0x20 (ready only); otherwise a move forced by the debug words
 * 0x80157098 / 0x8015709C (used once) or the pain reaction.  A chosen move
 * ends the move group of the critter and its parts. */
void CritterMoveChoose(gaddr crit)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr move = U32(crit_type(crit) + CTY_MOVES) + ((uint32_t)(int32_t)I16(crit + CRT_MOVE) << 7);
    uint32_t state;
    int32_t kind, mode;

    if (I16(crit + CRT_MOVE) < 0 || (state = U32(crit + CRT_STATE)) == 0 || state == 2u) {
        kind = 0;
        mode = 1;
    } else if (I32(move) == 0) {
        kind = 0x10;
        mode = 0;
    } else if (I16(move + 0x64u) >= 0) {
        U16(crit + CRT_NEXT_MOVE) = U16(move + 0x64u);
        goto chosen;
    } else if ((uint32_t)I32(G_STUMP_MODE_CRT) - 1u < 2u) {
        kind = 0x20;
        mode = 1;
    } else if (I32(G_STUMP_MODE_CRT) == 3) {
        kind = 0x22;
        mode = 1;
    } else if (state == 1u) {
        kind = 0x11;
        mode = 1;
    } else if (I32(move) == 0x10) {
        kind = 0x20;
        mode = 0;
    } else {
        if (I32(G_CRT_FORCE_ON) != 0 && I32(G_CRT_FORCE_KIND) >= 0) {
            I16(crit + CRT_NEXT_MOVE) = (int16_t)CritterMoveFind(crit, I32(G_CRT_FORCE_KIND), 1);
            I32(G_CRT_FORCE_KIND) = -1;
        } else {
            pain_move(crit, 1);
        }
        goto chosen;
    }
    I16(crit + CRT_NEXT_MOVE) = (int16_t)CritterMoveFind(crit, kind, mode);
chosen:
    if (I16(crit + CRT_NEXT_MOVE) >= 0 && I16(crit + CRT_GROUP) >= 0) {
        gaddr p = U32(crit + CRT_PART_NEXT);

        I16(crit + CRT_GROUP) = -1;
        I16(crit + CRT_GROUP_STEP) = -1;
        for (; p != 0; p = U32(p + CRT_PART_NEXT)) {
            I16(p + CRT_GROUP) = -1;
            I16(p + CRT_GROUP_STEP) = -1;
        }
    }
}

/* 0x80096E58  Choose the next move of a part: dying (state 1) kind 0x11,
 * else the move's follow-up (+0x64), else the pain reaction (kind 0x22 ready
 * only).  A chosen move marks +0x106 = -2. */
void CritterPartMoveChoose(gaddr part)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr move = U32(crit_type(part) + CTY_MOVES) + ((uint32_t)(int32_t)I16(part + CRT_MOVE) << 7);

    if (U32(part + CRT_STATE) == 1u)
        I16(part + CRT_NEXT_MOVE) = (int16_t)CritterMoveFind(part, 0x11, 1);
    else if (I16(move + 0x64u) >= 0)
        U16(part + CRT_NEXT_MOVE) = U16(move + 0x64u);
    else
        pain_move(part, 0);
    if (I16(part + CRT_NEXT_MOVE) >= 0)
        I16(part + 0x106u) = -2;
}

/* 0x80096F6C  Choose an attack: the next step of the running move group
 * (up to 8 steps); else the group or the move (kinds 0x7F .. 0xEF) unused
 * longest among those that are ready and have a target (CritterTargetFind,
 * any = 0): groups flagged 0x1000 never, flagged 2 only while all parts are
 * alive; moves flagged 4 never, flagged 2 likewise, flagged 0x10 only with a
 * node (+0x56); a move of kind 0x81 is taken at once while +0x110 holds a
 * target.  Between moves used equally long ago, CritterMovePrefer decides.
 * A group sets +0x106 (group), its first step as the next move and its
 * target (+0x10E); a move sets the next move and the target. */
void CritterAttackChoose(gaddr crit)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    float oldest = fbits(0x497423F0u); /* 999999 */
    int32_t group = -1, move = -1, target = -1;
    gaddr type, groups, moves_base;

    if (I16(crit + CRT_GROUP) >= 0) {
        int32_t step = I16(crit + CRT_GROUP_STEP) + 1;

        if (step < 8) {
            uint16_t m = U16((uint32_t)(int32_t)I16(crit + CRT_GROUP) * 0x44u + U32(crit_type(crit) + CTY_GROUPS) +
                             (uint32_t)step * 2u + 0x14u);

            U16(crit + CRT_NEXT_MOVE) = m;
            if ((int16_t)m >= 0) {
                U16(crit + 0x106u) = U16(crit + CRT_GROUP);
                return;
            }
        }
    }
    type = crit_type(crit);
    groups = U32(type + CTY_GROUPS);
    for (int32_t i = 0; i < I16(crit_type(crit) + CTY_GROUP_COUNT); i++) {
        gaddr g = groups + (uint32_t)i * 0x44u;
        uint16_t fl;

        if (i == I16(crit + CRT_GROUP))
            continue;
        fl = U16(g);
        if ((fl & 2u) && GVAR(int8_t, crit + 0x222u) != GVAR(int8_t, crit + CRT_PARTS_ALIVE))
            continue;
        if (fl & 0x1000u)
            continue;
        if (F32(G_GAME_TIME_CRT) < GPTR(float, U32(crit + CRT_GROUP_USED))[i] + F32(g + 0x24u))
            continue;
        {
            int32_t t = CritterTargetFind(crit, g + 0x28u, 0);
            float u;

            if (t < 0)
                continue;
            u = GPTR(float, U32(crit + CRT_GROUP_USED))[i];
            if (u < oldest) {
                group = i;
                target = t;
                oldest = u;
            }
        }
    }
    type = crit_type(crit);
    moves_base = U32(type + CTY_MOVES);
    for (int32_t i = 0; i < I16(crit_type(crit) + CTY_MOVE_COUNT); i++) {
        gaddr m;
        uint32_t kind;
        uint16_t fl;

        if (i == I16(crit + CRT_MOVE))
            continue;
        m = moves_base + ((uint32_t)i << 7);
        kind = U32(m);
        if (kind < 0x7Fu || kind >= 0xF0u)
            continue;
        fl = U16(m + 4u);
        if (fl & 4u)
            continue;
        if ((fl & 2u) && GVAR(int8_t, crit + 0x222u) != GVAR(int8_t, crit + CRT_PARTS_ALIVE))
            continue;
        if ((fl & 0x10u) && I16(m + 0x56u) < 0)
            continue;
        if (I16(crit + 0x110u) >= 0 && kind == 0x81u) {
            move = i;
            target = I16(crit + 0x110u);
            group = -1;
            break;
        }
        if (F32(G_GAME_TIME_CRT) < GPTR(float, U32(crit + CRT_MOVE_USED))[i] + F32(m + 0x68u))
            continue;
        {
            int32_t t = CritterTargetFind(crit, m + 0x38u, 0);
            float u;

            if (t < 0)
                continue;
            u = GPTR(float, U32(crit + CRT_MOVE_USED))[i];
            if (u < oldest) {
                move = i;
                target = t;
                oldest = u;
                group = -1;
                continue;
            }
            if (group >= 0)
                continue;
            if (move >= 0 && CritterMovePrefer(moves_base + ((uint32_t)move << 7), m) < 2)
                continue;
            move = i;
            target = t;
            group = -1;
            oldest = GPTR(float, U32(crit + CRT_MOVE_USED))[i];
        }
    }
    if (group >= 0) {
        I16(crit + 0x106u) = (int16_t)group;
        I16(crit + 0x10Eu) = (int16_t)target;
        U16(crit + CRT_NEXT_MOVE) = U16((uint32_t)group * 0x44u + U32(crit_type(crit) + CTY_GROUPS) + 0x14u);
    } else if (move >= 0) {
        I16(crit + CRT_NEXT_MOVE) = (int16_t)move;
        I16(crit + 0x10Eu) = (int16_t)target;
    }
}

/* 0x80097298  For a critter with ranged attacks (type flag 0x10000) and a
 * target (its position goes to +0x194): the ready move of kind 0x30 .. 0x39
 * with the best CritterAttackScorePoint at that position (kind 0x38 only
 * while +0x10C holds a node; moves flagged 4 never) becomes the next move. */
void CritterRangedChoose(gaddr crit)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    gaddr type = crit_type(crit);
    float best = F_NO_TARGET;
    int32_t n = I16(type + CTY_MOVE_COUNT);
    gaddr m = U32(type + CTY_MOVES);
    int32_t pick = -1;

    if (!(U32(type + CTY_FLAGS) & 0x10000u))
        return;
    if (CritterTargetPos(crit, crit + CRT_AIM_POS) == 0)
        return;
    for (int32_t i = 0; i < n; i++, m += 0x80u) {
        uint32_t kind = U32(m);
        float s;

        if (kind < 0x30u || kind >= 0x3Au)
            continue;
        if (kind == 0x38u && I16(crit + 0x10Cu) < 0)
            continue;
        if (U16(m + 4u) & 4u)
            continue;
        if (F32(G_GAME_TIME_CRT) < GPTR(float, U32(crit + CRT_MOVE_USED))[i] + F32(m + 0x68u))
            continue;
        s = CritterAttackScorePoint(crit, m + 0x38u, crit + CRT_AIM_POS, 0);
        if (s < best) {
            pick = i;
            best = s;
        }
    }
    if (pick >= 0)
        I16(crit + CRT_NEXT_MOVE) = (int16_t)pick;
}

/* 0x80097448  Move choice in the model viewer (G_GAME_MODE 2): the moves are
 * shown one after the other.  Without a move, move 0; the follow-up of the
 * move when it has one; a kind-1 move waits until every part with a move has
 * run through all of its own (the parts step one move each frame, -1 at the
 * end).  Otherwise the next move in the table (wrapping; moves of kind 0xF0
 * and moves whose follow-up is the current one are skipped), the parts
 * start again, and leaving a kind-0x11 move shows the model again (node
 * flag 1 and flag 2 of its child cleared). */
void CritterMoveCycle(gaddr crit)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr type = crit_type(crit);
    gaddr moves_base = U32(type + CTY_MOVES);
    int32_t count = I16(type + CTY_MOVE_COUNT);
    gaddr m = moves_base + ((uint32_t)(int32_t)I16(crit + CRT_MOVE) << 7);

    if (I16(crit + CRT_MOVE) < 0) {
        I16(crit + CRT_NEXT_MOVE) = 0;
        return;
    }
    if (I16(m + 0x64u) >= 0) {
        U16(crit + CRT_NEXT_MOVE) = U16(m + 0x64u);
        return;
    }
    if (I32(m) == 1) {
        int32_t done = 1;

        for (gaddr p = U32(crit + CRT_PART_NEXT); p != 0; p = U32(p + CRT_PART_NEXT)) {
            uint16_t v;

            if (I16(p + CRT_MOVE) < 0 && I16(p + CRT_NEXT_MOVE) < 0)
                continue;
            v = (uint16_t)(U16(p + CRT_MOVE) + 1u);
            U16(p + CRT_NEXT_MOVE) = v;
            if ((int16_t)v < I16(crit_type(p) + CTY_MOVE_COUNT)) {
                done = 0;
            } else {
                I16(p + CRT_NEXT_MOVE) = -1;
                if (I16(p + CRT_MOVE) >= 0)
                    done = 0;
            }
        }
        if (!done) {
            U16(crit + CRT_NEXT_MOVE) = U16(crit + CRT_MOVE);
            return;
        }
    }
    U16(crit + CRT_NEXT_MOVE) = (uint16_t)(U16(crit + CRT_MOVE) + 1u);
    for (;;) {
        int16_t nx = I16(crit + CRT_NEXT_MOVE);
        gaddr e;

        if (!(nx < count)) {
            I16(crit + CRT_NEXT_MOVE) = 0;
            continue;
        }
        e = moves_base + ((uint32_t)(int32_t)nx << 7);
        if (I32(e) == 0xF0 || I16(e + 0x64u) == I16(crit + CRT_MOVE)) {
            U16(crit + CRT_NEXT_MOVE) = (uint16_t)((uint16_t)nx + 1u);
            continue;
        }
        break;
    }
    for (gaddr p = U32(crit + CRT_PART_NEXT); p != 0; p = U32(p + CRT_PART_NEXT))
        I16(p + CRT_NEXT_MOVE) = -1;
    if (I16(crit + CRT_MOVE) >= 0 && I32(moves_base + ((uint32_t)(int32_t)I16(crit + CRT_MOVE) << 7)) == 0x11) {
        MBNodeClearFlags(U32(crit + CRT_MODEL), 1u, 0);
        MBNodeClearFlags(U32(U32(crit + CRT_MODEL) + 0x1Cu), 2u, 2);
    }
}

/* 0x8009B7B4  Fight scale of a record (+0xF4) and its inverse (+0xF8): with a
 * type +0xD8 and players in play, the share of the fight damage the players
 * have not dealt yet times the damage scale (+0xFC), at least 5 / 2.5 / 1 /
 * 0.25 for a damage scale of 10 / 4 / 2 / less and at most 5; else 1. */
void CritterFightScale(gaddr crit)
{
    float lo = F_0_25_B, total = 0.0f, dealt = 0.0f, r;

    if (!(F32(crit_type(crit) + CTY_DAMAGE_TOTAL) <= 0.0f)) {
        gaddr p = G_PLAYERS_CRT, d = G_BOSS_DAMAGE_CRT;

        for (int32_t k = 0; k < 4; k++, p += PLAYER_SIZE_CRT, d += 4u) {
            if (I32(p + 0xC8u) == 1) {
                dealt = dealt + F32(d);
                total = total + F32(crit_type(crit) + CTY_DAMAGE_TOTAL);
            }
        }
        if (!(total <= 0.0f)) {
            float s = F32(crit + CRT_DAMAGE_SCALE);

            if (10.0f <= s)
                lo = 5.0f;
            else if (4.0f <= s)
                lo = 5.0f * 0.5f;
            else if (2.0f <= s)
                lo = 1.0f;
            r = (total - dealt) / total * s;
            if (r < lo)
                r = lo;
            else
                r = r <= 5.0f ? r : 5.0f;
            goto done;
        }
    }
    r = 1.0f;
done:
    F32(crit + CRT_FIGHT_SCALE) = r;
    F32(crit + CRT_FIGHT_SCALE + 4u) = 1.0f / r;
}

/* 0x80097F18  The creature generators of the boss level: on the first call
 * find up to 16 special generators (ItemFindGenerators, hidden when
 * G_CRT_GEN_HIDE is set), clear their timers and draw a random one
 * (G_CRT_GEN_PICK); -1 when there are none.  Afterwards count the running
 * timers down by the frame time and restore a generator whose timer runs out. */
void CritterGeneratorsTick(void)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    if (I32(G_CRT_GEN_COUNT) == 0) {
        int32_t n = ItemFindGenerators(GPTR(int32_t, G_CRT_GENS), 0x10, I32(G_CRT_GEN_HIDE));

        I32(G_CRT_GEN_COUNT) = n;
        for (int32_t i = 0; i < n; i++)
            U32(G_CRT_GEN_TIMERS + 4u * (uint32_t)i) = 0;
        if (I32(G_CRT_GEN_COUNT) <= 0)
            I32(G_CRT_GEN_COUNT) = -1;
        else
            I32(G_CRT_GEN_PICK) = RandInt(I32(G_CRT_GEN_COUNT));
        return;
    }
    if (I32(G_CRT_GEN_COUNT) <= 0)
        return;
    for (int32_t i = 0; i < I32(G_CRT_GEN_COUNT); i++) {
        float t = F32(G_CRT_GEN_TIMERS + 4u * (uint32_t)i);

        if (0.0f < t) {
            t = t - F32(G_DT_CRT);
            F32(G_CRT_GEN_TIMERS + 4u * (uint32_t)i) = t;
            if (t <= 0.0f)
                ItemRestore(I32(G_CRT_GENS + 4u * (uint32_t)i));
        }
    }
}

/* 0x8009A874  Spread the parts over the players: while more parts than
 * allowed (2 for a player target weighted above 0.8, 3 above 0.67, else 4)
 * have a player in G_CRT_ATTACKERS, the part without a move group that keeps
 * that player with the largest sort key forgets it (entry removed, the
 * count of the player one less).  Only for a main record with living parts
 * and no move group of its own. */
void CritterTargetsBalance(gaddr crit)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    if (GVAR(int8_t, crit + CRT_PARTS_ALIVE) <= 0 || I16(crit + CRT_GROUP) >= 0)
        return;
    for (int32_t k = 0; k < I16(crit + CRT_TARGET_COUNT); k++) {
        gaddr t = crit + CRT_TARGETS + (uint32_t)k * 0x20u;
        float w = F32(t + 0x10u);
        int32_t player = I32(t);
        int32_t lim = 2;
        gaddr cnt;
        float limf;

        if (!(fbits(0x3F4CCCCDu) < w)) { /* 0.8 */
            lim = 4;
            if (!(w <= fbits(0x3F2B851Fu))) /* 0.67 */
                lim = 3;
        }
        cnt = G_CRT_ATTACKERS + (uint32_t)player * 4u;
        limf = (float)lim;
        if (!(limf < F32(cnt)))
            continue;
        do {
            gaddr best = 0;
            float best_key = 0.0f;
            int32_t bi = 0;

            for (gaddr p = U32(crit + CRT_PART_NEXT); p != 0; p = U32(p + CRT_PART_NEXT)) {
                int32_t n;

                if (I16(p + CRT_GROUP) >= 0)
                    continue;
                n = I16(p + CRT_TARGET_COUNT);
                for (int32_t j = 0; j < n; j++) {
                    gaddr e = p + CRT_TARGETS + (uint32_t)j * 0x20u;

                    if (I32(e) != player)
                        continue;
                    if (best != 0 && !(best_key < F32(e + 0x0Cu)))
                        continue;
                    best = p;
                    best_key = F32(e + 0x0Cu);
                    bi = j;
                    break;
                }
            }
            if (best == 0)
                break;
            for (int32_t a = bi; a < I16(best + CRT_TARGET_COUNT) - 1; a++) {
                gaddr dst = best + CRT_TARGETS + (uint32_t)a * 0x20u, src = dst + 0x20u;

                for (uint32_t h = 0; h < 0x20u; h += 0x10u) {
                    uint32_t w0 = U32(src + h), w1 = U32(src + h + 4u), w2 = U32(src + h + 8u), w3 = U32(src + h + 12u);

                    U32(dst + h) = w0;
                    U32(dst + h + 4u) = w1;
                    U32(dst + h + 8u) = w2;
                    U32(dst + h + 12u) = w3;
                }
            }
            U16(best + CRT_TARGET_COUNT) = (uint16_t)(U16(best + CRT_TARGET_COUNT) - 1u);
            F32(cnt) = F32(cnt) - 1.0f;
        } while (limf < F32(cnt));
    }
}

/* 0x80097AEC  The x/z direction of `v`: x and z divided by their length
 * (ApproxLength2D) when it is positive, else copied; into *out_x / *out_z. */
void CritterFlatDir(gaddr v, gaddr out_x, gaddr out_z)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    float x = F32(v), z = F32(v + 8u);
    float len = ApproxLength2D(x, z);

    if (0.0f < len) {
        float inv = 1.0f / len;

        x = x * inv;
        z = z * inv;
    }
    F32(out_x) = x;
    F32(out_z) = z;
}

/* 0x8009791C  Turn the record towards its goal for move `move`: a move
 * flagged 0x20 turns to the wanted yaw (+0xDC); otherwise, while a target
 * player (+0x10C) is set and no target is held (+0x110), the wanted yaw
 * moves towards that player by at most type +0xB0 (only for a move with a
 * turn rate +0x70 > 0).  The yaw (+0xE0) then turns by at most the rate per
 * second (a tenth while +0x282 runs) along the shorter way, and the matrix
 * becomes the rotation about y by the yaw. */
void CritterTurn(gaddr crit, gaddr move)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    float rate = F32(move + 0x70u);
    float maxstep = F32(crit_type(crit) + CTY_TURN_MAX);
    float d;

    /* every FP instruction reports at its address (game/precise_fp.h); neg.s / mov.s raise no event */
    if (U16(move + 4u) & 0x20u) {
        d = pfp_sub(F32(crit + CRT_YAW_WANT), F32(crit + CRT_YAW), 0x800979F4u);
    } else if (I16(crit + 0x110u) >= 0 || I16(crit + 0x10Cu) < 0 || !pfp_lt(0.0f, rate, 0x8009797Cu)) {
        d = 0.0f;
    } else {
        gaddr frame = gdl_guest_frame(0x50);
        float *v = GPTR(float, frame + 0x20u); /* the original's local at sp+0x20 */
        float want, a;

        PlayerGetDir(I16(crit + 0x10Cu), frame + 0x20u);
        v[0] = pfp_sub(v[0], F32(crit + CRT_POS), 0x80097998u);
        v[1] = pfp_sub(v[1], F32(crit + CRT_POS + 4u), 0x800979A8u);
        v[2] = pfp_sub(v[2], F32(crit + CRT_POS + 8u), 0x800979B8u);
        a = gdl_atan2f(v[0], v[2]);
        gdl_guest_frame_release();
        want = F32(crit + CRT_YAW_WANT);
        a = pfp_sub(a, want, 0x800979C8u);
        if (pfp_lt(a, -maxstep, 0x800979D0u))
            want = pfp_add(want, -maxstep, 0x800979D8u);
        else
            want = pfp_add(want, pfp_le(a, maxstep, 0x800979E0u) ? a : maxstep, 0x800979E8u);
        d = pfp_sub(want, F32(crit + CRT_YAW), 0x800979F4u);
    }
    if (pfp_eq(d, 0.0f, 0x80097A00u))
        return;
    if (pfp_lt(fbits(0x40490FDBu), d, 0x80097A18u)) /* pi */
        d = pfp_sub(d, fbits(0x40C90FDBu), 0x80097A34u);
    else if (pfp_le(d, fbits(0xC0490FDBu), 0x80097A44u))
        d = pfp_add(d, fbits(0x40C90FDBu), 0x80097A5Cu);
    {
        float step = pfp_mul(rate, F32(G_DT_CRT), 0x80097A70u), lim;

        if (I16(crit + 0x282u) > 0)
            step = pfp_mul(step, fbits(0x3DCCCCCDu), 0x80097A80u); /* 0.1 */
        if (pfp_lt(d, -step, 0x80097A8Cu))
            lim = -step;
        else
            lim = pfp_le(d, step, 0x80097A9Cu) ? d : step;
        F32(crit + CRT_YAW) = pfp_add(F32(crit + CRT_YAW), lim, 0x80097AACu);
    }
    MatCopy3x3(GPTR(const float, G_MAT_IDENTITY_CRT), GPTR(float, crit + CRT_MATRIX));
    MatRotateY(F32(crit + CRT_YAW), GPTR(float, crit + CRT_MATRIX));
}

/* 0x80097824  The target player and the attack node of the record for move
 * `move`: while +0x10A is set (a new move) or no target player (+0x10C) is
 * kept, the target becomes -1 during the slow turn (+0x282 > 0), else the
 * chosen target (+0x10E) or CritterTargetFind for the running move's attack
 * (any).  A new move also clears +0x1A0 / +0x1A2, removes the old attack
 * object (+0xB8) and takes the move's node (+0x56; default the model) as
 * the attack node (+0xB4).  Then the last attack point (+0x214) keeps the
 * previous one and the attack matrix (+0x1B4) is the node's world matrix. */
void CritterAttackNode(gaddr crit, gaddr move)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr attack = 0;

    if (I16(crit + CRT_MOVE) >= 0)
        attack = U32(crit_type(crit) + CTY_MOVES) + ((uint32_t)(int32_t)I16(crit + CRT_MOVE) << 7) + 0x38u;
    if (I16(crit + 0x10Cu) < 0 || I16(crit + 0x10Au) != 0) {
        if (I16(crit + 0x282u) > 0)
            I16(crit + 0x10Cu) = -1;
        else if (I16(crit + 0x10Eu) >= 0)
            U16(crit + 0x10Cu) = U16(crit + 0x10Eu);
        else
            I16(crit + 0x10Cu) = (int16_t)CritterTargetFind(crit, attack, 1);
        if (I16(crit + 0x10Au) != 0) {
            I16(crit + 0x1A0u) = 0;
            I16(crit + 0x1A2u) = 0;
            if (U32(crit + 0xB8u) != 0) {
                MBRemoveNode(U32(crit + 0xB8u), 1);
                U32(crit + 0xB8u) = 0;
            }
            U32(crit + 0xB4u) = CritterPartNode(crit, I16(move + 0x56u), U32(crit + CRT_MODEL));
        }
    }
    U32(crit + 0x214u) = U32(crit + 0x1D8u);
    U32(crit + 0x218u) = U32(crit + 0x1DCu);
    U32(crit + 0x21Cu) = U32(crit + 0x1E0u);
    MBNodeWorldMatrix(U32(crit + 0xB4u), GPTR(float, crit + 0x1B4u), 0);
}
