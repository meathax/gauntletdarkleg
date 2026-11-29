/* Player module: the per-frame effects of the timed power-ups (module player). */
#include "gdl_fp.h"
#include "player.h"

static float stat_scale(gaddr fn, float v) { return gdl_call_f1(fn, v); }
static gaddr find_object(gaddr name) { return gdl_call_i4(FN_MBOX_FIND_OBJECT_QUIET, name, 0, 0, 0); }
static void node_remove(gaddr node) { gdl_call_i4(FN_MB_REMOVE_NODE, node, 0, 0, 0); }
static void node_set_flags(gaddr node, uint32_t mask) { gdl_call_i4(FN_MB_NODE_SET_FLAGS, node, mask, 0, 0); }
static void node_clear_flags(gaddr node, uint32_t mask) { gdl_call_i4(FN_MB_NODE_CLEAR_FLAGS, node, mask, 0, 0); }
static void set_transparency(gaddr node, int32_t t) { gdl_call_i4(FN_MB_NODE_SET_TRANSPARENCY, node, (uint32_t)t, 1, 0); }

/* An attached object node at rec+slot under the node at rec+parent_off: the
 * object named name (MBSetObject when the node exists, else a new node with
 * the given flags) */
static void attach_object(gaddr rec, uint32_t slot, uint32_t parent_off, gaddr name, uint32_t flags)
{
    gaddr obj = find_object(name);
    if (GVAR(gaddr, rec + slot) != 0)
        gdl_call_i4(FN_MB_SET_OBJECT, GVAR(gaddr, rec + slot), obj, 0, 0);
    else
        GVAR(gaddr, rec + slot) = gdl_call_i4(FN_MB_NEW_OBJECT_NODE, obj, 0, GVAR(gaddr, rec + parent_off), flags);
}
static void detach_object(gaddr rec, uint32_t slot)
{
    if (GVAR(gaddr, rec + slot) != 0)
        node_remove(GVAR(gaddr, rec + slot));
    GVAR(gaddr, rec + slot) = 0;
}

/* blinking during the last three seconds: shown when t is outside 0..3 or
 * on odd eighths of a second */
static int blink_on(float t) { return t < 0.0f || 3.0f < t || ((int32_t)(t * 8.0f) & 1) != 0; }

/* the object model of a character: +0x18 of the model node for characters 1
 * and 5, the node itself for 7; set or clear its flag 1 */
static void model_flag1(gaddr rec, int set)
{
    int32_t ch = GVAR(int32_t, rec + 4);
    gaddr n;
    if (ch == 1 || ch == 5)
        n = GVAR(gaddr, GVAR(gaddr, rec + 0x624) + 0x18);
    else if (ch == 7)
        n = GVAR(gaddr, rec + 0x624);
    else
        return;
    if (set)
        GVAR(uint32_t, n + 4) |= 1u;
    else
        GVAR(uint32_t, n + 4) &= ~1u;
}

static float clampf(float v, gaddr range)
{
    float r = GVAR(float, range);
    if (!(v < r)) {
        r = GVAR(float, range + 4);
        if (v <= r)
            r = v;
    }
    return r;
}

/* 0x8001B554
 * Per-frame power-up effects of a player record: the statistics are scaled
 * (StatScale0..3), then every timed power-up counts down (G_DT) and adds its
 * effect: kind 5 the tree index (low four bits of the strongest) and flags of
 * +0xF4, kind 6 flags of +0xF8 (0x10000 / 0x100000 metal flash), kind 7 and 8
 * strength added to stat 3 / stat 2, kind 9 flags of +0xFC (0x80000: rage
 * to 100, the power-up ends; 0x4: horns blink).  With a model node, the flags
 * choose: the pick-up preview (0x2), the model transparency, the gold or
 * silver flash, the shield (+0x684), horns or mask (+0x68C), gauntlet or
 * weapon (+0x688), the power tree (+0x63C), the aura tree (+0x6E8, faded out
 * by the last fading power-up), the level aura, the death arc (+0x690), the
 * IT sign (+0x698), the hidden model flag 2 of 0x400, the size, and the
 * level-99 head scale (2.0 for the initials "MSP" when passports are on,
 * else 1.5).  +0xFC flags of the previous frame drive the end sounds.  The
 * statistic scales are clamped to G_STAT_SCALE_RANGES at the end. */
void PlayerPowersUpdate(gaddr player)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    Player *p = GPTR(Player, player);
    int32_t index = p->index, k;
    float flash = 0.0f, blink = 0.0f, best5 = -1.0f, fade = -1.0f, dt;
    uint32_t old_fc;
    int had_shield;

    p->stat_scale[0] = stat_scale(FN_STAT_SCALE0, p->stats[0]);
    p->stat_scale[1] = stat_scale(FN_STAT_SCALE1, p->stats[1]);
    p->stat_scale[2] = stat_scale(FN_STAT_SCALE2, p->stats[2]);
    p->stat_scale[3] = stat_scale(FN_STAT_SCALE3, p->stats[3]);
    dt = GVAR(float, G_DT);
    old_fc = p->flags_fc;
    GVAR(uint32_t, player + 0xF4) = 0;
    p->flags_f8 = 0;
    p->flags_fc = 0;
    for (k = 0; k < PLAYER_POWER_COUNT; k++) {
        gaddr s = player + 0x108u + 0x10u * (uint32_t)k; /* +0 seconds left, +4 kind, +8 strength, +0xC flags */
        float t = GVAR(float, s);
        uint32_t fl;

        if (t == 0.0f)
            continue;
        if (0.0f < t) {
            GVAR(float, s) = t - dt;
            if (t - dt < 0.0f)
                GVAR(float, s) = 0.0f;
        }
        t = GVAR(float, s);
        switch (GVAR(int32_t, s + 4)) {
        case 5:
            fl = GVAR(uint32_t, s + 0xC);
            if ((fl & 0xF) == 0) {
                GVAR(uint32_t, player + 0xF4) |= fl;
                continue;
            }
            if (best5 < 0.0f || (0.0f < t && best5 < t)) {
                GVAR(uint32_t, player + 0xF4) &= ~0xFu;
                best5 = t;
                GVAR(uint32_t, player + 0xF4) |= GVAR(uint32_t, s + 0xC);
            }
            GVAR(uint32_t, player + 0xF4) |= GVAR(uint32_t, s + 0xC) & ~0xFu;
            continue;
        case 6:
            p->flags_f8 |= GVAR(uint32_t, s + 0xC);
            if (GVAR(uint32_t, s + 0xC) & 0x10000u) {
                if (t < 0.0f)
                    flash = t;
                else if (flash < t)
                    flash = t;
            }
            fl = GVAR(uint32_t, s + 0xC) & 0x200000u;
            break;
        case 7:
            p->stat_scale[3] = p->stat_scale[3] + GVAR(float, s + 8);
            p->flags_fc |= 0x10000u;
            continue;
        case 8:
            p->stat_scale[2] = p->stat_scale[2] + GVAR(float, s + 8);
            continue;
        case 9:
            p->flags_fc |= GVAR(uint32_t, s + 0xC);
            if (GVAR(uint32_t, s + 0xC) & 0x80000u) {
                p->rage = p->rage + 100.0f;
                if (100.0f < p->rage)
                    p->rage = 100.0f;
                GVAR(float, s) = 0.0f; /* t keeps the value read before */
            }
            if (GVAR(uint32_t, s + 0xC) & 4u) {
                if (t < 0.0f)
                    blink = t;
                else if (blink < t)
                    blink = t;
            }
            fl = GVAR(uint32_t, s + 0xC) & 0x4F1u;
            break;
        default:
            continue;
        }
        if (fl != 0 && !(t <= fade))
            fade = t;
    }

    if (p->node != 0) {
        if (p->flags_fc & 2u)
            PlayerPickupPreview(player);
        else if (old_fc & 2u)
            PlayerHeldRelease(index);

        /* transparency of the model */
        if (GVAR(int32_t, player + 0x228) == 0x79) {
            set_transparency(p->node, 0x5F);
        } else if (p->flags_fc & 4u) {
            float v = 0.0f;
            if (blink_on(blink)) {
                float s = gdl_call_f1(FN_SINF, blink * 6.2831855f);
                v = (float)((int32_t)(s * 16.0f) + 0xA0);
            }
            set_transparency(p->node, (int32_t)v);
        } else if (p->node != 0) {
            set_transparency(p->node, 0);
        }

        /* metal flash */
        {
            gaddr tex = 0;
            int go = 0;
            if (p->flags_f8 & 0x100000u) {
                if (blink_on(flash)) { tex = GVAR(gaddr, G_EFFECT_TEX_GOLD); go = 1; }
            } else if (p->flags_f8 & 0x10000u) {
                if (blink_on(flash)) { tex = GVAR(gaddr, G_EFFECT_TEX_SILVER); go = 1; }
            }
            if (go) {
                gdl_guest_regs r = { { player + 0x734, tex, 1, 0x3F800000u } };
                r.stack[0] = 1;
                r.stack_words = 1;
                gdl_guest_call(FN_FLASH_STATE_INIT, &r);
            }
        }

        /* shield */
        had_shield = GVAR(gaddr, player + 0x684) != 0;
        if (p->flags_fc & 0x8000u)
            attach_object(player, 0x684, 0x624, STR_BOSSGAUNTL, 0x10);
        else if (p->flags_f8 & 0x20000u)
            attach_object(player, 0x684, 0x624, STR_RF_SHLD, 0x810);
        else if (p->flags_f8 & 0x200000u)
            attach_object(player, 0x684, 0x624, STR_FW_SHLD, 0x810);
        else if (p->flags_f8 & 0x400000u)
            attach_object(player, 0x684, 0x624, STR_L_SHLD, 0x810);
        else
            detach_object(player, 0x684);
        if (GVAR(gaddr, player + 0x684) != 0) {
            if (!had_shield)
                model_flag1(player, 1);
        } else if (had_shield) {
            model_flag1(player, 0);
        }

        /* head */
        if (p->flags_fc & 0x1000u)
            attach_object(player, 0x68C, 0x62C, STR_BOSSHORNS, 0x10);
        else if (p->flags_fc & 0x2000u)
            attach_object(player, 0x68C, 0x62C, STR_BOSSMASK, 0x10);
        else if (p->flags_f8 & 0x80000u)
            attach_object(player, 0x68C, 0x62C, STR_HEAD_HALO, 0x810);
        else if (p->flags_fc & 2u)
            attach_object(player, 0x68C, 0x62C, STR_HEAD_XRAY, 0x810);
        else
            detach_object(player, 0x68C);

        /* weapon hand */
        if (GVAR(int32_t, G_STUMP_MODE) == 0 || GVAR(int32_t, player + 0x7C4) == 0) {
            if (p->flags_fc & 0x4000u)
                attach_object(player, 0x688, 0x628, STR_BOSSGAUNTR, 0x10);
            else if (GVAR(uint32_t, player + 0xF4) & 0x100000u)
                attach_object(player, 0x688, 0x628, STR_SUPERXBOW, 0x810);
            else if (GVAR(uint32_t, player + 0xF4) & 0x10000000u)
                attach_object(player, 0x688, 0x628, STR_HAMMER_HD, 0x10);
            else
                detach_object(player, 0x688);
        }

        /* the power tree of a kind-5 power-up (hidden while a weapon object is shown) */
        if (GVAR(gaddr, player + 0x688) != 0) {
            if (GVAR(gaddr, player + 0x638) != 0)
                node_set_flags(GVAR(gaddr, player + 0x638), 2);
            gdl_call_i4(FN_ATREE_FREE_TREE, player + 0x63C, 0, 0, 0);
        } else {
            uint32_t sel = GVAR(uint32_t, player + 0xF4) & 0xFu;
            int update;
            if (sel != 0) {
                PlayerTreeEnsure(player + 0x63C, GVAR(gaddr, G_POWER_TREE_SETS + ((uint32_t)index * 5u + sel) * 4u),
                                 GVAR(gaddr, player + 0x628), 0x81880u);
                update = 1;
            } else if (GVAR(gaddr, player + 0x63C) != 0) {
                gdl_call_i4(FN_ATREE_FREE_TREE, player + 0x63C, 0, 0, 0);
                update = 1;
            } else {
                update = 0;
            }
            /* the original tests the power tree and updates the aura tree */
            if (update && GVAR(gaddr, player + 0x63C) != 0)
                gdl_call_i4(FN_ATREE_UPDATE, player + 0x6E8, 0, 0, 0);
            if (GVAR(gaddr, player + 0x638) != 0)
                node_clear_flags(GVAR(gaddr, player + 0x638), 2);
        }

        /* aura tree */
        {
            gaddr set = 0, parent = 0;
            uint32_t fc = p->flags_fc;
            int ensure = 1;
            if (fc & 0x400u) {
                set = GVAR(gaddr, G_AURA_TREE_400); parent = p->node;
            } else if ((p->flags_f8 & 0x200000u) && GVAR(int32_t, player + 0x228) == 0xE) {
                set = GVAR(gaddr, G_AURA_TREE_FW); parent = p->node;
            } else if (fc & 0x80u) {
                set = GVAR(gaddr, G_AURA_TREE_80); parent = p->node;
            } else if (fc & 0x10u) {
                set = GVAR(gaddr, G_AURA_TREE_10); parent = GVAR(gaddr, player + 0x62C);
            } else if (fc & 0x20u) {
                set = GVAR(gaddr, G_AURA_TREE_20); parent = GVAR(gaddr, player + 0x62C);
            } else if (fc & 0x40u) {
                set = GVAR(gaddr, G_AURA_TREE_40); parent = GVAR(gaddr, player + 0x62C);
            } else if (fc & 1u) {
                set = GVAR(gaddr, G_AURA_TREE_1); parent = GVAR(gaddr, GVAR(gaddr, p->node + 0x1C) + 0x1C);
            } else {
                ensure = 0;
            }
            if (ensure)
                PlayerTreeEnsure(player + 0x6E8, set, parent, 0x800);
            else if (GVAR(gaddr, player + 0x6E8) != 0)
                gdl_call_i4(FN_ATREE_FREE_TREE, player + 0x6E8, 0, 0, 0);
            else
                goto aura_done;
            if (GVAR(gaddr, player + 0x6E8) != 0) {
                int32_t anim = 0, mode = 0;
                if (p->flags_fc & 0x400u) {
                    switch (GVAR(int32_t, player + 0x228)) {
                    case 8: case 9: case 10: case 11: case 12: case 14: case 17: case 18:
                        anim = 1;
                        break;
                    case 0x53:
                        anim = 3; mode = 2;
                        break;
                    case 0x13: case 0x66: case 0x67: case 0x68: case 0x69: case 0x6A: case 0x6C: case 0x6E: case 0x7B:
                        anim = 4; mode = 2;
                        break;
                    case 0x64:
                        anim = 5; mode = 2;
                        break;
                    default:
                        break;
                    }
                    if (p->flags_88c & 0x20000000u) {
                        anim = 2;
                        mode = 2;
                    }
                    p->flags_88c &= 0xDFFFFFFFu;
                } else if ((p->flags_88c & 0x10000000u) && !(GVAR(int16_t, player + 0x6F8) < 2)) {
                    anim = 1;
                    mode = 2;
                }
                gdl_call_i4(FN_ATREE_UPDATE, player + 0x6E8, (uint32_t)anim, GVAR(int16_t, player + 0x6FA) != 0 ? (uint32_t)mode : 2u, 0);
                if (0.0f <= fade && fade < 1.0f)
                    set_transparency(GVAR(gaddr, GVAR(gaddr, player + 0x6E8)), (int32_t)((1.0f - fade) * 255.0f));
            }
        }
    aura_done:
        PlayerAuraUpdate(player);

        if (GVAR(gaddr, player + 0x690) != 0) {
            node_remove(GVAR(gaddr, player + 0x690));
            GVAR(gaddr, player + 0x690) = 0;
        }
        if (GVAR(uint32_t, player + 0x100) & 1u) {
            GVAR(gaddr, player + 0x690) = gdl_call_i4(FN_MB_NEW_OBJECT_NODE_BY_NAME, STR_DEATH_ARC, 0, p->node, 0x10);
            gdl_call_i4(FN_SOUND_DEATH_ARC, player + 0x34, (uint32_t)index, 0, 0);
        } else if (GVAR(uint32_t, player + 0x104) & 1u) {
            gdl_call_i4(FN_SOUND_47B94, 0, 0, 0, 0);
        }

        if (GVAR(uint16_t, player + 0x8F0) != 0 && (GVAR(uint16_t, player + 0x8FE) & 2u) == 0) {
            if (GVAR(gaddr, player + 0x698) == 0)
                GVAR(gaddr, player + 0x698) = gdl_call_i4(FN_MB_NEW_OBJECT_NODE_BY_NAME, STR_IT_SIGN, 0, p->node, 0x10);
        } else {
            detach_object(player, 0x698);
        }

        if (p->flags_fc & 0x400u) {
            node_set_flags(GVAR(gaddr, GVAR(gaddr, player + 0x5C)), 2);
        } else {
            node_clear_flags(GVAR(gaddr, GVAR(gaddr, player + 0x5C)), 2);
            if (old_fc & 0x400u)
                gdl_call_i4(FN_SOUND_4B02C, (uint32_t)index, 0, 0, 0);
        }
        PlayerSizeUpdate(player, 1, old_fc);
        if (!(p->flags_fc & 1u) && (old_fc & 1u))
            gdl_call_i4(FN_SOUND_4B0F4, (uint32_t)index, 0, 0, 0);

        if (!(p->level < 99)) {
            float s;
            node_set_flags(GVAR(gaddr, player + 0x62C), 8);
            if (GVAR(int32_t, G_PASSPORTS_ON) > 0 && gdl_call_i4(FN_STRCMP, player + 0x208, STR_MSP, 0, 0) == 0)
                s = 2.0f;
            else
                s = 1.5f;
            GVAR(float, GVAR(gaddr, player + 0x62C) + 0x30) = s;
            GVAR(float, GVAR(gaddr, player + 0x62C) + 0x34) = s;
            GVAR(float, GVAR(gaddr, player + 0x62C) + 0x38) = s;
        }
    }

    GVAR(uint32_t, player + 0x104) = GVAR(uint32_t, player + 0x100);
    GVAR(uint32_t, player + 0x100) = 0;
    if (!(p->flags_f8 & 0x80000u))
        GVAR(int16_t, player + 0x8F8) = 0;
    GVAR(int16_t, player + 0x8FA) = (p->flags_fc & 8u) ? 1 : 0;
    p->stat_scale[0] = clampf(p->stat_scale[0], G_STAT_RANGES + 0x00);
    p->stat_scale[1] = clampf(p->stat_scale[1], G_STAT_RANGES + 0x08);
    p->stat_scale[2] = clampf(p->stat_scale[2], G_STAT_RANGES + 0x10);
    p->stat_scale[3] = clampf(p->stat_scale[3], G_STAT_RANGES + 0x18);
}
