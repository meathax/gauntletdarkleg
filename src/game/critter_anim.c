/* Module "critter" (0x80092FA4 .. 0x8009C044), part 7: the animation side of
 * a critter's moves.  A move (type +0x100, 0x80 bytes) names its animation
 * sequence (+0x54), the frames of its two events (+0x58..+0x62: event 1
 * from +0x58 to +0x60, event 2 from +0x5A to +0x62), the effects the events
 * start (+0x5C, +0x5E) and two more timed effects (+0x74 at frame +0x76,
 * +0x78 at frame +0x7A).  The record keeps the fired events in +0x1A0
 * (bit 0 event 1, bit 1 event 2) and the timed effects in +0x1A2.  See
 * critter.h. */
#include "gdl_fp.h"
#include "game/critter.h"
#include "game/anim.h"
#include "game/effects.h"

#define I16(a) GVAR(int16_t, a)
#define U16(a) GVAR(uint16_t, a)
#define I32(a) GVAR(int32_t, a)
#define U32(a) GVAR(uint32_t, a)
#define F32(a) GVAR(float, a)

static inline gaddr crit_type(gaddr c) { return U32(c + CRT_TYPE); }
static inline gaddr move_at(gaddr c, int32_t i) { return U32(crit_type(c) + CTY_MOVES) + (uint32_t)i * 0x80u; }

void PlayerGetDir(int32_t index, gaddr out); /* 0x8001E8C0 (player.h) */

#define FN_COLL_8007606C 0x8007606Cu /* collision_8007606c(obj, a, b, c, float d, e): called with zeros each frame [I] */
#define FN_CRITTER_KILLFX 0x800954B8u /* critter_CritterKillfx_54b8(crit, effect, a, b, c): starts a move effect */
#define FN_CRITTER_EVENT  0x80095FA4u /* critter_80095fa4(crit, effect, event, first): the effect of a move event */
#define STR_SEQ_BELOW_0 0x80132DA4u  /* "Critter has seq < 0 (shouldn't happen)" */
#define F_THIRTIETH gdl_bits_float(0x3D088889u) /* 1/30: frames to seconds */

/* 0x800965AC  The move that comes next: the following step of the chosen
 * move group (+0x106) while one is chosen and the step (+0x108) is below 8
 * and names a move, else the chosen move (+0x102). */
int32_t CritterNextMove(gaddr crit)
{
    int32_t g = I16(crit + 0x106u);

    if (g >= 0) {
        uint32_t step = U16(crit + CRT_GROUP_STEP);

        if (step < 8u) {
            int16_t m = I16(U32(crit_type(crit) + CTY_GROUPS) + (uint32_t)g * 0x44u + (uint32_t)(int16_t)step * 2u + 0x16u);

            if (m >= 0)
                return m;
        }
    }
    return I16(crit + CRT_NEXT_MOVE);
}

/* 0x80096600  Start move `move` after the current one ended.  The stump
 * tutorial mode (G_STUMP_MODE_CRT) advances 1 -> 2 when the move ending is a
 * kind-0x10 move without an event, 3 -> 4 after a kind-0x22 move.  In a move
 * group (+0x104) the step advances (a part follows its main record's group
 * and does nothing); past the last step the group ends for the record and
 * all its parts.  Without a group a chosen group (+0x106) starts at step 0
 * and gets its last-use time, else the move's own last-use time becomes now
 * plus its recovery (int16 +0x6C frames).  A running effect (+0x276) is
 * freed, the move becomes current and its timer (+0x1A8) is cleared. */
void CritterMoveStart(gaddr crit, int32_t move)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    int32_t cur = I16(crit + CRT_MOVE);
    gaddr m = 0;

    if (cur >= 0)
        m = move_at(crit, cur);
    if (m != 0) {
        if (I32(m) == 0x10) {
            if (I16(m + 0x64u) < 0 && I32(G_STUMP_MODE_CRT) == 1)
                I32(G_STUMP_MODE_CRT) = 2;
        } else if (I32(m) == 0x22) {
            if (I32(G_STUMP_MODE_CRT) == 3)
                I32(G_STUMP_MODE_CRT) = 4;
        }
    }
    if (I16(crit + CRT_GROUP) >= 0) {
        gaddr parent = U32(crit + CRT_PARENT);

        if (parent == 0 || I16(parent + CRT_GROUP) < 0) {
            int32_t step, next = -1;

            U16(crit + CRT_GROUP_STEP) = (uint16_t)(U16(crit + CRT_GROUP_STEP) + 1u);
            step = I16(crit + CRT_GROUP_STEP);
            if (step < 8)
                next = I16(U32(crit_type(crit) + CTY_GROUPS) + (uint32_t)I16(crit + CRT_GROUP) * 0x44u + (uint32_t)step * 2u + 0x14u);
            if (next < 0) {
                gaddr p = U32(crit + CRT_PART_NEXT);

                I16(crit + CRT_GROUP) = -1;
                I16(crit + CRT_GROUP_STEP) = -1;
                for (; p != 0; p = U32(p + CRT_PART_NEXT)) {
                    I16(p + CRT_GROUP) = -1;
                    I16(p + CRT_GROUP_STEP) = -1;
                }
            }
        }
    } else if (I16(crit + 0x106u) >= 0) {
        GPTR(float, U32(crit + CRT_GROUP_USED))[I16(crit + 0x106u)] = F32(G_GAME_TIME_CRT);
        U16(crit + CRT_GROUP_STEP) = 0;
        U16(crit + CRT_GROUP) = U16(crit + 0x106u);
    } else {
        GPTR(float, U32(crit + CRT_MOVE_USED))[move] =
            (float)I16(crit + 0x6Cu) * F_THIRTIETH + F32(G_GAME_TIME_CRT);
    }
    if (I16(crit + 0x276u) >= 0)
        EffectFree((uint32_t)(int32_t)I16(crit + 0x276u));
    I16(crit + CRT_MOVE) = (int16_t)move;
    U32(crit + 0x1A8u) = 0;
    I16(crit + 0x276u) = -1;
}

/* 0x800967C8  Animate the record: blend from the current move (+0x100) to
 * the next one (CritterNextMove) in the animation tree (+0x58, and the
 * extra trees chained from +0xA0, which clamp the sequence to their count
 * +0x10).  The blend mode is 3 (start now) when the next move may cut in
 * (model viewer, same move, a next move with priority +0x06 >= 0xF00, or a
 * current move that cannot be cut, +0x66 = 0); otherwise the current move
 * holds while its timer (+0x1A8) runs, and CritterMovePrefer decides.  A
 * frozen record (+0x280 > 0) only advances its tree time (+0x7C).  When the
 * tree reports the end of the sequence (bits 0..1, kept in +0x10A) the next
 * move starts (CritterMoveStart); a record without a next move whose
 * animation is idle drops its move. */
void CritterAnimate(gaddr crit)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    int32_t cur_i = I16(crit + CRT_MOVE), next_i, seq, mode, done;
    gaddr cur = 0, next = 0, t;

    next_i = CritterNextMove(crit);
    if (cur_i >= 0)
        cur = move_at(crit, cur_i);
    if (next_i >= 0)
        next = move_at(crit, next_i);
    if (next == 0) {
        seq = I16(cur + 0x54u);
        mode = 0;
    } else if (I32(G_GAME_MODE_CRT) == 2 || next == cur || I16(next + 6u) < 0xF00 || (cur != 0 && I16(cur + 0x66u) == 0)) {
        if (F32(G_GAME_TIME_CRT) < F32(crit + 0x1A8u)) {
            seq = -1;
            if (cur != 0)
                seq = I16(cur + 0x54u);
            next_i = cur_i;
            mode = 0;
        } else if (I32(G_GAME_MODE_CRT) == 2) {
            seq = 0;
            if (next != 0)
                seq = I16(next + 0x54u);
            mode = 3;
            if (cur != 0)
                mode = (cur != next && I32(cur) == 1) ? 3 : 1;
        } else {
            seq = I16(next + 0x54u);
            mode = cur != 0 ? CritterMovePrefer(cur, next) : 3;
        }
    } else {
        seq = I16(next + 0x54u);
        mode = 3;
    }
    if (seq < 0)
        gdl_call_i4(FN_FATAL_ERROR, STR_SEQ_BELOW_0, 0, 0, 0);
    if (cur != next && mode == 0 && F32(crit + 0x1A8u) < F32(G_GAME_TIME_CRT))
        mode = AnimIsBusy_c040(GPTR(const uint8_t, crit + 0x5Cu)) != 0;
    if (I16(crit + CRT_TINT) > 0) {
        F32(crit + 0x7Cu) = F32(crit + 0x7Cu) + F32(G_DT_CRT);
        done = 0;
    } else {
        done = AtreeUpdate(crit + CRT_ATREE, seq, mode);
    }
    if (cur != 0 && cur == next && I32(cur) == 0)
        done = 0;
    for (t = U32(crit + 0xA0u); t != 0; t = U32(t + 0x50u)) {
        if (!(seq < I16(t + 0x10u)))
            seq = 0;
        AtreeUpdate(t, seq, mode);
    }
    done = done & 3;
    U16(crit + 0x10Au) = (uint16_t)done;
    if (done != 0)
        CritterMoveStart(crit, next_i);
    else if (next_i < 0 && AnimIsBusy_c040(GPTR(const uint8_t, crit + 0x5Cu)) != 0)
        I16(crit + CRT_MOVE) = -1;
}

/* 0x80096AB0  Events of move `move` at animation frame `frame`: bit 0 when
 * event 1 is due, bit 1 for event 2.  Kinds 0x80, 0x83, 0x85 test windows
 * (frames +0x58..+0x60 and +0x5A..+0x62) every frame; kind 0x81 fires event 1
 * inside its window, the others once from frame +0x58 on (unless already
 * fired, +0x1A0 bit 0); kind 0x87 then also aims (PlayerGetDir of the
 * target player +0x10C into +0x194) and fires event 2 only after event 1.
 * Event 2 otherwise fires once from frame +0x5A on (+0x1A0 bit 1). */
int32_t CritterMoveEvents(gaddr crit, gaddr move, int32_t frame)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    int32_t r = 0, e2;

    switch (I32(move)) {
    case 0x80:
    case 0x83:
    case 0x85:
        if (!(frame < I16(move + 0x58u)) && !(I16(move + 0x60u) < frame))
            r |= 1;
        e2 = I16(move + 0x5Au);
        if (e2 < 0 || frame < e2)
            return r;
        if (!(I16(move + 0x62u) < frame))
            r |= 2;
        return r;
    case 0x81:
        if (!(frame < I16(move + 0x58u)) && !(I16(move + 0x60u) < frame))
            r |= 1;
        break;
    case 0x87:
        if ((U16(crit + 0x1A0u) & 1u) == 0 && !(frame < I16(move + 0x58u)) && I16(crit + 0x10Cu) >= 0) {
            PlayerGetDir(I16(crit + 0x10Cu), crit + CRT_AIM_POS);
            r |= 1;
        }
        e2 = I16(move + 0x5Au);
        if (e2 < 0)
            return r;
        if ((U16(crit + 0x1A0u) & 1u) == 0)
            return r;
        if ((U16(crit + 0x1A0u) & 2u) != 0)
            return r;
        if (!(frame < e2))
            r |= 2;
        return r;
    default:
        if ((U16(crit + 0x1A0u) & 1u) == 0 && !(frame < I16(move + 0x58u)))
            r |= 1;
        break;
    }
    e2 = I16(move + 0x5Au);
    if (e2 < 0)
        return r;
    if ((U16(crit + 0x1A0u) & 2u) != 0)
        return r;
    if (!(frame < e2))
        r |= 2;
    return r;
}

/* 0x8009763C  Effects of move `move` at frame `frame`: the record's attached
 * collision object (+0xB8) is updated; the events of the move (if it has
 * any, +0x58 >= 0) are marked in +0x1A0 and start their effects (+0x5C,
 * +0x5E; the last argument says whether the event fires for the first
 * time); the two timed effects (+0x74 at frame +0x76, +0x78 at +0x7A) start
 * once each (+0x1A2), unless event 1's effect is a held effect (flag 0x4000
 * of its definition, type +0x10C -> +0x44, 0x48 bytes each) of a kind other
 * than 1 that is still running (+0x284 > 0). */
void CritterMoveEffects(gaddr crit, gaddr move, int32_t frame)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    int32_t fx;

    gdl_guest_frame(0x30); /* the original frame: bridged callees run at its stack pointer */
    if (U32(crit + 0xB8u) != 0) {
        gdl_guest_regs r = { { U32(crit + 0xB8u), 0, 0, 0 } };

        r.stack[0] = 0;
        r.stack[1] = 0;
        r.stack_words = 2;
        gdl_guest_call(FN_COLL_8007606C, &r);
    }
    if (I16(move + 0x58u) >= 0) {
        int32_t ev = CritterMoveEvents(crit, move, frame);
        uint32_t old_u = U16(crit + 0x1A0u);
        int32_t old_s = I16(crit + 0x1A0u);

        if ((ev & 1) != 0) {
            U16(crit + 0x1A0u) = (uint16_t)(old_u | 1u);
            if (I16(move + 0x5Cu) >= 0)
                gdl_call_i4(FN_CRITTER_EVENT, crit, (uint32_t)(int32_t)I16(move + 0x5Cu), 1, ((uint32_t)old_s ^ 1u) & 1u);
        }
        if ((ev & 2) != 0) {
            U16(crit + 0x1A0u) = (uint16_t)(U16(crit + 0x1A0u) | 2u);
            if (I16(move + 0x5Eu) >= 0)
                gdl_call_i4(FN_CRITTER_EVENT, crit, (uint32_t)(int32_t)I16(move + 0x5Eu), 2, (((uint32_t)old_s >> 1) ^ 1u) & 1u);
        }
    }
    fx = I16(move + 0x5Cu);
    if (fx >= 0) {
        gaddr def = U32(U32(crit_type(crit) + 0x10Cu) + 0x44u) + (uint32_t)fx * 0x48u;

        if ((U16(def + 2u) & 0x4000u) != 0 && 0.0f < F32(crit + 0x284u) && I16(def) != 1) {
            gdl_guest_frame_release();
            return;
        }
    }
    {
        uint32_t done = U16(crit + 0x1A2u);

        if ((done & 1u) == 0 && I16(move + 0x74u) >= 0 && !(frame < I16(move + 0x76u))) {
            gdl_guest_regs r = { { crit, 0, 0, 1 } };

            U16(crit + 0x1A2u) = (uint16_t)(done | 1u);
            r.a[1] = (uint32_t)(int32_t)I16(move + 0x74u);
            r.stack[0] = 0xFFFFFFFFu;
            r.stack_words = 1;
            gdl_guest_call(FN_CRITTER_KILLFX, &r);
            done = U16(crit + 0x1A2u);
        }
        if ((done & 2u) == 0 && I16(move + 0x78u) >= 0 && !(frame < I16(move + 0x7Au))) {
            gdl_guest_regs r = { { crit, 0, 0, 1 } };

            U16(crit + 0x1A2u) = (uint16_t)(done | 2u);
            r.a[1] = (uint32_t)(int32_t)I16(move + 0x78u);
            r.stack[0] = 0xFFFFFFFFu;
            r.stack_words = 1;
            gdl_guest_call(FN_CRITTER_KILLFX, &r);
        }
    }
    gdl_guest_frame_release();
}
