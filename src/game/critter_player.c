/* Module "critter" (0x80092FA4 .. 0x8009C044), part 13 (wave 1): critter
 * effects and the critters' dealings with players (damage and grabs), and the
 * choice of a boss-level generator.  See critter.h.
 *
 * Not yet verified for the ledger: compared only in a private build with call-logging models of the callees
 * (docs/symbols/evidence/dc_critter/README.md, wave 1). */
#include "gdl_fp.h"
#include "game/critter.h"
#include "engine/mb_assets.h"
#include "game/missiles.h"
#include "math/gdl_math.h"

#define I16(a) GVAR(int16_t, a)
#define U32(a) GVAR(uint32_t, a)
#define F32(a) GVAR(float, a)

#define FN_EFFECT_START_CRT   0x800746F0u /* EffectStart(effect, pos, duration, flags, stack: build flags) */
#define FN_EFFECT_PARENT_CRT  0x80074B48u /* EffectSetParent(effect, node) */
#define FN_EFFECT_XFORM_CRT   0x80074BA8u /* EffectSetTransform(effect, matrix, 0) */
#define FN_KILLFX_CRT         0x800954B8u /* critter_CritterKillfx_54b8(crit, fx, pos, a3, stack: -1) (not decompiled) */
#define FN_PLAYER_DAMAGE_CRT  0x8001EC5Cu /* PlayerDamage(player, damage, 1, flags, stack: extra) */
#define FN_PLAYER_GRAB_CRT    0x80024410u /* grab the player record by node (record, node, vector) */
#define FN_PLAYER_RELEASE_CRT 0x80024504u /* release a grabbed player (record) */
#define FN_PLAYER_PICK_CRT    0x8009B04Cu /* critter_8009b04c(crit, def, 0): the player to grab (not decompiled) */
#define FN_ITEM_HIDDEN_CRT    0x8003D210u /* item query on generator index (0: usable) */
#define FN_ITEM_NODE_CRT      0x8003D2F0u /* node of a generator item */
#define FN_LINE_BLOCKER_CRT   0x80040AACu /* ItemLineBlocker(from, to, target, radius, first): modelled */
#define G_CRT_EFFECT_MODE     0x8021CE90u /* int32: 8 selects the other effect flag for 0x8000 */
#define G_CRT_FX_PARENT       0x8021D180u /* gaddr: node effects with flag 0x2000 attach to */

/* 0x800952EC  Start the effect of SFXX entry `sfx` (+8 effect, +0x40 duration) for a critter at `pos` with the
 * effect flags `flags` (bits 4: build flags 0x80880, 0x100000: +0x80040, 0x1000: +0x800000, 0x80000: +0x40000000,
 * 0x2000: no 0x800; effect flags 0x10: 0x200000, 0x8000: 0x10000 or, in mode 8, 0x8000000, 0x10000: 0x400000,
 * 0x20000: 0x2000000, 0x400000: 0x4000000, 0x800000: 0x20000000).  Returns the effect, -1 for an unbound entry.
 * Placement: flag 0x2000 parents it to G_CRT_FX_PARENT, 0x40 puts it at the critter node's matrix, else (with `attach`)
 * to the model's parent node (0x800), the model (1) or the flash node. */
int32_t CritterEffectStart(gaddr crit, gaddr sfx, gaddr pos, int32_t attach, uint32_t flags)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    uint32_t build = 0x800u, eflags;
    gdl_guest_regs r = { { 0 } };
    gaddr fx;
    gaddr parent;

    gdl_guest_frame(0x30);
    if ((int32_t)U32(sfx + 8u) < 0) {
        gdl_guest_frame_release();
        return -1;
    }
    if ((flags & 4u) != 0)
        build = 0x80880u;
    if ((flags & 0x100000u) != 0)
        build |= 0x80040u;
    if ((flags & 0x1000u) != 0)
        build |= 0x800000u;
    if ((flags & 0x80000u) != 0)
        build |= 0x40000000u;
    if ((flags & 0x2000u) != 0)
        build &= 0xFFFFF7FFu;
    eflags = (flags & 0x10u) != 0 ? 0x200000u : 0u;
    if ((flags & 0x8000u) != 0)
        eflags |= U32(G_CRT_EFFECT_MODE) == 8u ? 0x8000000u : 0x10000u;
    if ((flags & 0x10000u) != 0)
        eflags |= 0x400000u;
    if ((flags & 0x20000u) != 0)
        eflags |= 0x2000000u;
    if ((flags & 0x400000u) != 0)
        eflags |= 0x4000000u;
    if ((flags & 0x800000u) != 0)
        eflags |= 0x20000000u;
    r.a[0] = U32(sfx + 8u);
    r.a[1] = pos;
    r.a[2] = U32(sfx + 0x40u);
    r.a[3] = eflags;
    r.stack[0] = build;
    r.stack_words = 1;
    gdl_guest_call(FN_EFFECT_START_CRT, &r);
    fx = r.v0;
    if ((flags & 0x2000u) != 0) {
        parent = U32(G_CRT_FX_PARENT);
    } else if ((flags & 0x40u) != 0) {
        gdl_call_i4(FN_EFFECT_XFORM_CRT, fx, U32(crit + CRT_NODE) + 0x3Cu, 0, 0);
        gdl_guest_frame_release();
        return (int32_t)fx;
    } else if (attach == 0) {
        gdl_guest_frame_release();
        return (int32_t)fx;
    } else if ((flags & 0x800u) != 0) {
        parent = U32(U32(crit + CRT_MODEL) + 0x18u);
    } else if ((flags & 1u) != 0) {
        parent = U32(crit + CRT_MODEL);
    } else {
        parent = U32(crit + 0xB4u);
    }
    gdl_call_i4(FN_EFFECT_PARENT_CRT, fx, parent, 0, 0);
    gdl_guest_frame_release();
    return (int32_t)fx;
}

/* 0x8009AEB8  Hurt a player with a critter's damage definition `def`: damage +0x2C, flags +4 | `flags`; with `apply`
 * and a definition effect (+0x3E) the critter effect is started at the player's position and flag 0x1000000 is added.
 * Afterwards the player record's word +0x898 is cleared and its +0x874 set to the game time + 0.1. */
void CritterHitPlayer(gaddr player, gaddr crit, gaddr def, uint32_t flags, uint32_t extra, uint32_t unused, int32_t apply)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    float damage = F32(def + 0x2Cu);
    uint32_t idx;
    uint32_t pf = U32(def + 4u) | flags;
    gdl_guest_regs r = { { 0 } };

    (void)unused;
    gdl_guest_frame(0x30);
    idx = U32(player);
    if (apply != 0 && I16(def + 0x3Eu) >= 0) {
        r.a[0] = crit;
        r.a[1] = (uint32_t)(int32_t)I16(def + 0x3Eu);
        r.a[2] = player + 0x34u;
        r.a[3] = 0;
        r.stack[0] = 0xFFFFFFFFu;
        r.stack_words = 1;
        gdl_guest_call(FN_KILLFX_CRT, &r);
        pf |= 0x1000000u;
    }
    {
        gdl_guest_regs d = { { 0 } };

        d.a[0] = idx;
        d.a[1] = gdl_fbits(damage);
        d.a[2] = 1;
        d.a[3] = pf;
        d.stack[0] = extra;
        d.stack_words = 1;
        gdl_guest_call(FN_PLAYER_DAMAGE_CRT, &d);
    }
    U32(G_PLAYERS_CRT + idx * PLAYER_SIZE_CRT + 0x898u) = 0;
    F32(G_PLAYERS_CRT + idx * PLAYER_SIZE_CRT + 0x874u) = F32(G_GAME_TIME_CRT) + 0.1f;
    gdl_guest_frame_release();
}

/* 0x8009B588  Let a critter's attack grab a player: when the record holds none (+0x110 < 0), the player to take is
 * chosen (critter_8009b04c), the player grabbed at the model node (+0xB4) with the vector at def +0x20, +0x110 set,
 * and a definition effect (+0x3E) attached to the player's node (+0xC).  Returns the held / chosen player index. */
int32_t CritterGrabPlayer(gaddr crit, gaddr def)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    int32_t held = I16(crit + 0x110u);
    int32_t pick;

    gdl_guest_frame(0x30);
    if (held >= 0) {
        gdl_guest_frame_release();
        return held;
    }
    pick = (int32_t)gdl_call_i4(FN_PLAYER_PICK_CRT, crit, def, 0, 0);
    if (pick >= 0) {
        gaddr p = G_PLAYERS_CRT + (uint32_t)pick * PLAYER_SIZE_CRT;

        gdl_call_i4(FN_PLAYER_GRAB_CRT, p, U32(crit + 0xB4u), def + 0x20u, 0);
        I16(crit + 0x110u) = (int16_t)pick;
        if (I16(def + 0x3Eu) >= 0) {
            gdl_guest_regs r = { { 0 } };

            r.a[0] = crit;
            r.a[1] = (uint32_t)(int32_t)I16(def + 0x3Eu);
            r.a[2] = 0;
            r.a[3] = 0;
            r.stack[0] = 0xFFFFFFFFu;
            r.stack_words = 1;
            gdl_guest_call(FN_KILLFX_CRT, &r);
            gdl_call_i4(FN_EFFECT_PARENT_CRT, r.v0, U32(p + 0xCu), 0, 0);
        }
    }
    gdl_guest_frame_release();
    return pick;
}

/* 0x8009B654  Throw off the player a critter holds (+0x110 >= 0): release it, then hurt it (CritterHitPlayer, flags
 * 0x8050) with a push vector along the critter node's facing (+0x54, -0.1, +0x5C, normalised, times def +0x30);
 * +0x110 becomes -1.  Returns the old index. */
int32_t CritterGrabRelease(gaddr crit, gaddr def)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    int32_t held = I16(crit + 0x110u);
    gaddr frame = gdl_guest_frame(0x48);

    if (held < 0) {
        gdl_guest_frame_release();
        return held;
    }
    {
        gaddr p = G_PLAYERS_CRT + (uint32_t)held * PLAYER_SIZE_CRT;
        float *v = GPTR(float, frame + 0x20u);

        gdl_call_i4(FN_PLAYER_RELEASE_CRT, p, 0, 0, 0);
        v[0] = F32(U32(crit + CRT_NODE) + 0x54u);
        v[1] = F32(U32(crit + CRT_NODE) + 0x58u);
        v[2] = F32(U32(crit + CRT_NODE) + 0x5Cu);
        v[1] = -0.1f;
        VecNormalizeApprox(v);
        v[0] = v[0] * F32(def + 0x30u);
        v[1] = v[1] * F32(def + 0x30u);
        v[2] = v[2] * F32(def + 0x30u);
        CritterHitPlayer(p, crit, def, 0x8050u, frame + 0x20u, gdl_fbits(0.5f), 0);
    }
    I16(crit + 0x110u) = -1;
    gdl_guest_frame_release();
    return held;
}

/* 0x8009BD9C  Choose a boss-level generator: for a negative `player` the next usable one after the rotating pick
 * (G_CRT_GEN_PICK + i + 1 modulo the count; the first generator index whose item query is 0), else the usable
 * generator nearest to the player's position (+0x34 of its record), by ground-plane distance (best below 1e21).
 * Returns the generator number, -1 for none. */
int32_t CritterGeneratorFind(int32_t player)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    int32_t count = (int32_t)U32(G_CRT_GEN_COUNT);
    int32_t best = -1;
    int32_t i;
    float best_d = 1.0e21f;
    gaddr frame = gdl_guest_frame(0x80);

    if (player < 0) {
        for (i = 0; i < count;) {
            int32_t r;

            r = ((int32_t)U32(G_CRT_GEN_PICK) + (i + 1)) % count;
            if (gdl_call_i4(FN_ITEM_HIDDEN_CRT, U32(G_CRT_GENS + (uint32_t)i * 4u), 0, 0, 0) == 0) {
                gdl_guest_frame_release();
                return r;
            }
            i++;
        }
        gdl_guest_frame_release();
        return -1;
    }
    {
        gaddr pr = G_PLAYERS_CRT + (uint32_t)player * PLAYER_SIZE_CRT;
        float px = F32(pr + 0x34u), pz = F32(pr + 0x3Cu);
        float *m = GPTR(float, frame + 0x10u);

        for (i = 0; i < count; i++) {
            if (gdl_call_i4(FN_ITEM_HIDDEN_CRT, U32(G_CRT_GENS + (uint32_t)i * 4u), 0, 0, 0) == 0) {
                gaddr node = gdl_call_i4(FN_ITEM_NODE_CRT, U32(G_CRT_GENS + (uint32_t)i * 4u), 0, 0, 0);

                if (node != 0) {
                    float dx, dz, d;

                    MBNodeWorldMatrix(node, m, 0);
                    dx = m[9] - px;
                    dz = m[11] - pz;
                    d = ApproxLength2D(dx, dz);
                    if (d < best_d) {
                        best = i;
                        best_d = d;
                    }
                }
            }
        }
    }
    gdl_guest_frame_release();
    return best;
}

/* 0x8009B04C  Choose the player a critter's grab / cone attack aims at.  The attack's reach is the definition's
 * vector (+0x20, turned by the critter matrix +0x1B4) from the critter's points (+0x1D8, +0x214); `apply` (the
 * attack hurts: definition +0x2C > 0) also skips a player who was hurt less than +0x874 seconds ago and hurts every
 * player the segment reaches (CritterHitPlayer with twice the sum of the hit direction and the direction from
 * the critter).  Returns the index of the nearest player the segment reaches (the distance is from the critter's
 * centre +0x4C), -1 for none.
 *
 * The original keeps the "hurts" flag in a stack word and reads it back as a float (0 < the denormal 1): true
 * for 1 on the port's no-flush float model; kept as that read. */
int32_t CritterPlayerPick(gaddr crit, gaddr def, int32_t apply)
{
    gaddr frame = gdl_guest_frame(0xC0);
    gaddr B = frame + 0x20u, A = frame + 0x30u, W = frame + 0x40u, D = frame + 0x50u, E = frame + 0x60u, T = frame + 0x70u;
    float f21 = 0.0f, f22, f20 = gdl_bits_float(0x62D8D727u);
    volatile uint32_t hurt;
    int32_t best = -1, i;
    gaddr pl;

    if (apply != 0)
        f21 = F32(def + 0x2Cu);
    f22 = F32(def + 0xCu);
    MatRotateVec2(GPTR(const float, def + 0x20u), GPTR(float, W), GPTR(const float, crit + 0x1B4u));
    F32(A) = F32(crit + 0x214u) + F32(W);
    F32(A + 4u) = F32(crit + 0x218u) + F32(W + 4u);
    F32(A + 8u) = F32(crit + 0x21Cu) + F32(W + 8u);
    F32(B) = F32(crit + 0x1D8u) + F32(W);
    F32(B + 4u) = F32(crit + 0x1DCu) + F32(W + 4u);
    F32(B + 8u) = F32(crit + 0x1E0u) + F32(W + 8u);
    hurt = (0.0f < f21) ? 1u : 0u;
    for (i = 0, pl = G_PLAYERS_CRT; i < 4; i++, pl += PLAYER_SIZE_CRT) {
        float rad, h;

        if (U32(pl + 0xC8u) != 1u)
            continue;
        if (0.0f < gdl_bits_float(hurt) && F32(G_GAME_TIME_CRT) < F32(pl + 0x874u))
            continue;
        U32(T) = U32(pl + 0x50u);
        U32(T + 4u) = U32(pl + 0x54u);
        U32(T + 8u) = U32(pl + 0x58u);
        rad = F32(pl + 0x7E0u) + f22;
        h = F32(pl + 0x7E4u) + f22;
        if (MissileSegmentHit(T, B, B, W, rad, h, 0) == 0)
            continue;
        F32(D) = F32(B) - F32(A);
        F32(D + 4u) = F32(B + 4u) - F32(A + 4u);
        F32(D + 8u) = F32(B + 8u) - F32(A + 8u);
        F32(E) = F32(T) - F32(crit + 0x4Cu);
        F32(E + 4u) = 1.0f;
        F32(E + 8u) = F32(T + 8u) - F32(crit + 0x54u);
        VecNormalizeApprox(GPTR(float, D));
        {
            float d = VecNormalizeApprox(GPTR(float, E));

            if (d < f20) {
                best = i;
                f20 = d;
            }
        }
        if (0.0f < gdl_bits_float(hurt)) {
            float f3 = F32(D) + F32(E), f1 = F32(D + 4u) + F32(E + 4u), f2 = F32(D + 8u) + F32(E + 8u);

            F32(W) = f3 + f3;
            F32(W + 4u) = f1 + f1;
            F32(W + 8u) = f2 + f2;
            CritterHitPlayer(pl, crit, def, 0, W, 0x40000000u, 1);
        }
    }
    gdl_guest_frame_release();
    return best;
}

/* 0x8009B30C  The cone attack of a critter: every player in play (not recently hurt, +0x874) whose ground
 * distance from the attack origin (+0x1D8 plus the definition vector +0x20 turned by +0x1B4) lies between the
 * definition's +0x10 and +0xC, and whom the segment of length +0xC along the critter's direction (+0x1CC, turned
 * by +0x14 about y and +0x1C about x) reaches, is hurt unless a blocker is in the way (ItemLineBlocker): the hit
 * direction is the segment's, flattened and normalised, with the definition's +8 as the player's reach margin. */
void CritterConeAttack(gaddr crit, gaddr def)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0xA8);
    gaddr B = frame + 0x20u, C = frame + 0x30u, V = frame + 0x40u, W = frame + 0x50u, E = frame + 0x60u;
    float f20 = F32(def + 0xCu), f21 = F32(def + 8u), f22 = F32(def + 0x10u);
    float f3, f4, f2;
    int32_t i;
    gaddr pl;

    U32(V) = U32(crit + 0x1CCu);
    U32(V + 4u) = U32(crit + 0x1D0u);
    U32(V + 8u) = U32(crit + 0x1D4u);
    VecNormalizeApprox(GPTR(float, V));
    VecRotateY(GPTR(const float, V), GPTR(float, V), F32(def + 0x14u));
    VecTilt(GPTR(const float, V), GPTR(float, V), F32(def + 0x1Cu));
    MatRotateVec2(GPTR(const float, def + 0x20u), GPTR(float, W), GPTR(const float, crit + 0x1B4u));
    f3 = F32(crit + 0x1D8u) + F32(W);
    F32(B) = f3;
    f4 = F32(crit + 0x1DCu) + F32(W + 4u);
    F32(B + 4u) = f4;
    f2 = F32(crit + 0x1E0u) + F32(W + 8u);
    F32(C) = f3 + (F32(V) * f20);
    F32(C + 4u) = f4 + (F32(V + 4u) * f20);
    F32(C + 8u) = f2 + (F32(V + 8u) * f20);
    F32(B + 8u) = f2;
    for (i = 0, pl = G_PLAYERS_CRT; i < 4; i++, pl += PLAYER_SIZE_CRT) {
        uint32_t state = U32(pl + 0xC8u);
        float dx, dy, dz, d;

        if (state != 1u)
            continue;
        if (F32(G_GAME_TIME_CRT) < F32(pl + 0x874u))
            continue;
        U32(E) = U32(pl + 0x50u);
        dx = F32(pl + 0x50u) - F32(B);
        U32(E + 4u) = U32(pl + 0x54u);
        dy = F32(pl + 0x54u) - F32(B + 4u);
        U32(E + 8u) = U32(pl + 0x58u);
        dz = F32(pl + 0x58u) - F32(B + 8u);
        F32(V) = dx;
        F32(V + 4u) = dy;
        F32(V + 8u) = dz;
        d = ApproxLength2D(dx, dz);
        if (d < f22)
            continue;
        if (f20 < d)
            continue;
        if (MissileSegmentHit(E, B, C, W, F32(pl + 0x7E0u) + f21, F32(pl + 0x7E4u) + f21, 0) == 0)
            continue;
        {
            gdl_guest_regs r = { { B, E, E, 0x3F000000u } };

            r.stack[0] = state;
            r.stack_words = 1;
            gdl_guest_call(FN_LINE_BLOCKER_CRT, &r);
            if ((int32_t)r.v0 >= 0)
                continue;
        }
        F32(V) = F32(C) - F32(B);
        F32(V + 4u) = F32(C + 4u) - F32(B + 4u);
        F32(V + 8u) = F32(C + 8u) - F32(B + 8u);
        VecNormalizeXZApprox(GPTR(float, V));
        CritterHitPlayer(pl, crit, def, 0, V, 0x3DCCCCCDu, (int32_t)state);
    }
    gdl_guest_frame_release();
}
