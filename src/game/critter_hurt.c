/* Module "critter" (0x80092FA4 .. 0x8009C044), part 15 (wave 1, round 2): damage dealt to a critter.  See critter.h. */
#include "gdl_fp.h"
#include "game/critter.h"
#include "game/effects.h"
#include "game/missiles.h"
#include "engine/mb_core.h"
#include "engine/mb_tree.h"
#include "engine/mb_assets.h"
#include "math/gdl_math.h"

#define I16(a) GVAR(int16_t, a)
#define U16(a) GVAR(uint16_t, a)
#define U32(a) GVAR(uint32_t, a)
#define F32(a) GVAR(float, a)

#define G_LEVEL_KIND_HU   0x8021D460u /* int32: 3 = the final fight (all damage kills) */
#define G_PAIN_SCALE_HU   0x801570B8u /* float[] damage factor by players in play (kind-4 critters) */
#define G_PLAYER_BOSS_DMG 0x802375A0u /* float[4] damage dealt to the boss by each player (G_CRT_PLAYER_SCALE) */
#define FN_KILLFX_HU      0x800954B8u /* CritterKillfx(crit, fx, pos, a3, stack: -1): modelled for this module */
#define FN_FIND_OBJECT_HU 0x800A67B8u /* MBOX_FindObject(name, first, last, mode): modelled */
#define FN_SPRINTF_HU     0x8011BA20u /* sprintf(buf, fmt, ...) */
#define FN_HIT_FX_HU      0x80074864u /* EffectStartHit(pos, element, dying, target_kind, stack: scale): reaches the (modelled) EffectStart */
#define STR_ZONE_OBJECT   0x80132ED4u /* "%sD%s": the object name of a destroyed hit zone */

/* 0x80098EB4  Hurt a critter: `damage` (adjusted for the critter's resistance, 10000 in the final fight, scaled by the
 * players in play for a kind-4 critter outside stump mode 1..4) is added to the hit record (+0x240); for a player
 * >= 0 the player is credited (experience of the share of the critter's health taken, boss damage list); the
 * zone found by the last query (+0x274) takes its share (zone health +0x44 / +0x48, definition factor +0x3C; a zone
 * that runs out plays its destruction: effect +0x46, object swap, nodes, the zone's node) unless the flags are
 * 0x100220; then the critter's health (+0x23C) and its main record's drop and the parts' shares (half the damage
 * divided over the parts in play).  A critter whose health runs out dies (CritterDie, returns 1).  Else the hit
 * effect plays at `pos` (default: +0x40) with the flags (not with 0x01000000) and the zone / critter flashes.
 * `push` (3 floats) is added to the hit record's vector (+0x248).  Returns -1 for a free / inactive record, 1 for
 * a kill, else 0. */
int32_t CritterHurt(gaddr crit, float damage, int32_t player, uint32_t flags, gaddr pos, gaddr push)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x60);
    gaddr dmg = frame + 0x64u, flg = frame + 0x6Cu, buf = frame + 0x18u;
    gaddr type = U32(crit);
    float f20;

    F32(dmg) = damage;
    U32(flg) = flags;
    if (type == 0 || U32(crit + 4u) < 2u) {
        gdl_guest_frame_release();
        return -1;
    }
    DamageAdjust(GPTR(float, dmg), GPTR(uint32_t, flg), 0, F32(type + 0xC8u));
    if (U32(G_LEVEL_KIND_HU) == 3u)
        F32(dmg) = gdl_bits_float(0x461C4000u);
    F32(crit + 0x240u) = F32(crit + 0x240u) + F32(dmg);
    type = U32(crit);
    if (I16(U32(type + 0xFCu) + 0x18u) == 4 && !((U32(G_STUMP_MODE_CRT) - 1u) < 4u))
        F32(dmg) = F32(dmg) * F32(G_PAIN_SCALE_HU + U32(G_CRITTER_PLAYERS) * 4u);
    if (player >= 0) {
        float d = F32(dmg), r;

        if (d < 0.0f) {
            f20 = 0.0f;
        } else {
            f20 = F32(crit + CRT_HEALTH);
            if (d <= F32(crit + CRT_HEALTH))
                f20 = d;
        }
        r = f20 / F32(type + 0xCCu);
        if (!(r <= 1.0f))
            r = 1.0f;
        r = r * F32(type + 0xD0u);
        r = r * (float)(int32_t)U32(G_CRITTER_PLAYERS);
        CritterXpReward(player, r);
        F32(G_PLAYER_BOSS_DMG + (uint32_t)player * 4u) = F32(G_PLAYER_BOSS_DMG + (uint32_t)player * 4u) + f20;
    }
    if ((U32(flg) & 0x100220u) == 0 && I16(crit + CRT_ZONE_HIT) >= 0) {
        gaddr zone = U32(crit + CRT_ZONES) + (uint32_t)(int32_t)I16(crit + CRT_ZONE_HIT) * CZN_SIZE;

        if (F32(zone + 0x44u) <= F32(zone + 0x48u)) {
            U32(dmg) = 0;
        } else {
            float scaled = F32(dmg) * F32(U32(zone) + 0x3Cu);
            float sum = F32(zone + 0x48u) + scaled;
            float cap = F32(zone + 0x44u);

            F32(dmg) = scaled;
            if (cap < sum) {
                F32(dmg) = cap - F32(zone + 0x48u);
                if ((U16(U32(zone) + 0x44u) & 2u) != 0) {
                    gaddr file = U32(U32(crit) + 0xFCu);
                    int32_t first, obj;

                    if (I16(U32(zone) + 0x46u) >= 0)
                        CritterEventFx(crit, I16(U32(zone) + 0x46u), 0, zone + 0x30u);
                    first = I16(file + 0x1Au);
                    gdl_call_i4(FN_SPRINTF_HU, buf, STR_ZONE_OBJECT, file + 0x10u, U32(zone));
                    obj = (int32_t)gdl_call_i4(FN_FIND_OBJECT_HU, buf, (uint32_t)first, (uint32_t)first, 1);
                    if (U32(zone + 4u) != 0 && obj >= 0)
                        MBSetObject(GPTR(MBNode, U32(zone + 4u)), obj);
                    if ((U16(U32(zone) + 0x44u) & 4u) != 0)
                        CritterZoneNodesRemove(crit, zone);
                    if (U32(zone + 0x3Cu) != 0) {
                        MBRemoveNode(U32(zone + 0x3Cu), 1);
                        U32(zone + 0x3Cu) = 0;
                    }
                }
            }
            F32(zone + 0x48u) = F32(zone + 0x48u) + F32(dmg);
        }
    }
    if (F32(dmg) <= 0.0f) {
        gdl_guest_frame_release();
        return 0;
    }
    U32(crit + 0x244u) = U32(crit + 0x244u) | U32(flg);
    if (push != 0) {
        F32(crit + 0x248u) = F32(push) + F32(crit + 0x248u);
        F32(crit + 0x24Cu) = F32(push + 4u) + F32(crit + 0x24Cu);
        F32(crit + 0x250u) = F32(push + 8u) + F32(crit + 0x250u);
    }
    F32(crit + CRT_HITREC_T) = F32(G_GAME_TIME_CRT);
    if (pos == 0)
        pos = crit + 0x40u;
    {
        float health = F32(crit + CRT_HEALTH);

        F32(crit + CRT_HEALTH) = health - F32(dmg);
        if (F32(crit + CRT_HEALTH) <= 0.0f) {
            CritterDie(crit);
            gdl_guest_frame_release();
            return 1;
        }
    }
    if (U32(crit + CRT_PARENT) != 0) {
        gaddr parent = U32(crit + CRT_PARENT);

        F32(parent + CRT_HEALTH) = F32(parent + CRT_HEALTH) - F32(dmg);
        parent = U32(crit + CRT_PARENT);
        if (F32(parent + CRT_HEALTH) <= 0.0f) {
            CritterDie(parent);
            gdl_guest_frame_release();
            return 1;
        }
    }
    if ((int32_t)(int8_t)GVAR(uint8_t, crit + 0x222u) > 0) {
        float parts = 0.0f;
        gaddr p;

        for (p = U32(crit + CRT_PART_NEXT); p != 0; p = U32(p + CRT_PART_NEXT))
            if (U32(p + 4u) >= 2u)
                parts = parts + 1.0f;
        if (0.0f < parts) {
            float share = (F32(dmg) / parts) * 0.5f;

            for (p = U32(crit + CRT_PART_NEXT); p != 0; p = U32(p + CRT_PART_NEXT)) {
                if (U32(p + 4u) < 2u)
                    continue;
                F32(p + CRT_HEALTH) = F32(p + CRT_HEALTH) - share;
                if (F32(p + CRT_HEALTH) <= 0.0f)
                    CritterDie(p);
            }
        }
    }
    if ((U32(flg) & 0x01000000u) != 0) {
        gdl_guest_frame_release();
        return 0;
    }
    type = U32(crit);
    if ((U32(flg) & 0xFu) == 0 && I16(type + 0xDCu) >= 0) {
        gdl_guest_regs r = { { 0 } };

        r.a[0] = crit;
        r.a[1] = (uint32_t)(int32_t)I16(type + 0xDCu);
        r.a[2] = pos;
        r.a[3] = 0;
        r.stack[0] = 0xFFFFFFFFu;
        r.stack_words = 1;
        gdl_guest_call(FN_KILLFX_HU, &r);
    } else {
        gdl_guest_regs r = { { pos, U32(flg), 0, (uint32_t)(int32_t)I16(U32(type + 0xFCu) + 0x18u) } };

        r.stack[0] = U32(type + CTY_HEIGHT);
        r.stack_words = 1;
        gdl_guest_call(FN_HIT_FX_HU, &r);
    }
    if ((U32(flg) & 0x100220u) != 0) {
        I16(crit + CRT_WHITE) = 2;
    } else if (I16(crit + CRT_ZONE_HIT) >= 0) {
        U32(U32(crit + CRT_ZONES) + (uint32_t)(int32_t)I16(crit + CRT_ZONE_HIT) * CZN_SIZE + 0x40u) = 2;
    }
    gdl_guest_frame_release();
    return 0;
}
