/* Player module: attached animation trees (level aura, held object), the
 * size of the player model and the nearest pick-up (module player). */
#include "gdl_fp.h"
#include "player.h"

static gaddr chardata_of(Player *p) { return GVAR(gaddr, G_PLAYER_DATA + (uint32_t)p->index * 4u); }
static void node_set_flags(gaddr node, uint32_t mask, int32_t recurse) { gdl_call_i4(FN_MB_NODE_SET_FLAGS, node, mask, (uint32_t)recurse, 0); }
static void node_clear_flags(gaddr node, uint32_t mask, int32_t recurse) { gdl_call_i4(FN_MB_NODE_CLEAR_FLAGS, node, mask, (uint32_t)recurse, 0); }

/* 0x8001A980
 * Number of the nearest pick-up (an item of class 2 that is in use, not
 * hidden, not taken, whose definition kind is -1, 1 or 4) closer than 10
 * units to the player, or -1. */
int32_t PlayerNearestPickup(gaddr player)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    Player *p = GPTR(Player, player);
    float best = 10.0f;
    int32_t found = -1, idx;

    gdl_call_i4(FN_GRID_QUERY_BEGIN, player + 0x34, gdl_fbits(10.0f), 0, 0);
    while ((idx = (int32_t)gdl_call_i4(FN_GRID_QUERY_NEXT, 0, 0, 0, 0)) >= 0) {
        gaddr item = GVAR(gaddr, G_ITEMS) + (uint32_t)idx * ITEM_RECORD_STRIDE;
        gaddr def = GVAR(gaddr, item);
        int32_t kind;
        float dx, dy, dz, sum, d;

        if (GVAR(int16_t, item + 0xAC) == -1 || GVAR(int32_t, def) != 2)
            continue;
        if (GVAR(int8_t, item + 0xB5) != 0 || GVAR(int8_t, item + 0xB0) != 0)
            continue;
        kind = GVAR(int32_t, GVAR(gaddr, G_LEVEL_HEADER + 0x64) + (uint32_t)(int32_t)GVAR(int16_t, item + 0xC4) * 0x50u);
        if (kind != -1 && kind != 4 && kind != 1)
            continue;
        dx = GVAR(float, item + 0x2C) - p->pos[0];
        dy = GVAR(float, item + 0x30) - p->pos[1];
        dz = GVAR(float, item + 0x34) - p->pos[2];
        sum = dz * dz + (dx * dx + dy * dy);
        d = __builtin_sqrtf(sum);
        if (d != d)
            d = gdl_call_f1(FN_SQRTF, sum);
        if (d < best) {
            best = d;
            found = idx;
        }
    }
    return found;
}

/* 0x8001AAF8
 * Release what player index holds: free its animation tree, show its node
 * again (flag 1), and put the held object's tree back under its old parent
 * with the orientation and position it had. */
void PlayerHeldRelease(int32_t index)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr tree = G_PLAYER_TREES + (uint32_t)index * PLAYER_TREE_STRIDE;
    gaddr slot = G_PLAYER_HELD + (uint32_t)index * 4u;
    gaddr src = G_PLAYER_HELD_FROM + (uint32_t)index * 4u;

    if (GVAR(gaddr, tree) != 0)
        gdl_call_i4(FN_ATREE_FREE_TREE, tree, 1, 0, 0);
    node_set_flags(GVAR(gaddr, G_PLAYER_NODE + (uint32_t)index * 4u), 1, 0);
    if (GVAR(gaddr, slot) == 0) {
        GVAR(gaddr, slot) = 0;
        return;
    }
    gdl_call_i4(FN_MB_NODE_REPARENT, GVAR(gaddr, GVAR(gaddr, slot) + 4), GVAR(gaddr, G_PLAYER_HELD_PARENT + (uint32_t)index * 4u), 0, 0);
    gdl_call_i4(FN_MAT_COPY3X3, GVAR(gaddr, src) + 0x3C, GVAR(gaddr, GVAR(gaddr, slot) + 4) + 0x3C, 0, 0);
    /* the position words, each pointer read again */
    GVAR(uint32_t, GVAR(gaddr, GVAR(gaddr, slot) + 4) + 0x60) = GVAR(uint32_t, GVAR(gaddr, src) + 0x60);
    GVAR(uint32_t, GVAR(gaddr, GVAR(gaddr, slot) + 4) + 0x64) = GVAR(uint32_t, GVAR(gaddr, src) + 0x64);
    GVAR(uint32_t, GVAR(gaddr, GVAR(gaddr, slot) + 4) + 0x68) = GVAR(uint32_t, GVAR(gaddr, src) + 0x68);
    GVAR(gaddr, slot) = 0;
}

static void node_reparent(gaddr node, gaddr parent) { gdl_call_i4(FN_MB_NODE_REPARENT, node, parent, 0, 0); }

/* 0x8001AC08
 * Show the pick-up nearest to player (PlayerNearestPickup) above the player
 * while it is in view and no other player shows it: the object's node is
 * moved under the player's display node (its old parent, orientation and
 * position kept, the previous object put back first), a small copy of the
 * object's tree (scale 0.65, flag 8) is built when the kind changes, and the
 * display node is shown.  A random pick-up (kind -1) is resolved first; kind
 * 4 shows the DEATH_ICON tree.  Without a pick-up the display is released
 * (PlayerHeldRelease). */
void PlayerPickupPreview(gaddr player)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    int32_t index = GVAR(int32_t, player);
    uint32_t i = (uint32_t)index;
    gaddr item = 0, def, tree, held = G_PLAYER_HELD + i * 4u, from = G_PLAYER_HELD_FROM + i * 4u;
    gaddr slot = G_PLAYER_TREES + i * PLAYER_TREE_STRIDE, last = G_PLAYER_HELD_KIND + i * 4u;
    int32_t found, kind, k, changed;
    int16_t def_index = 0;

    if (GVAR(gaddr, G_ITEMS) == 0)
        return;
    found = PlayerNearestPickup(player);
    if (found >= 0) {
        item = GVAR(gaddr, G_ITEMS) + (uint32_t)found * ITEM_RECORD_STRIDE;
        if (gdl_call_i4(FN_MB_SPHERE_IN_VIEW, item + 0x3C, gdl_fbits(GVAR(float, GVAR(gaddr, item) + 0xC) + GVAR(float, GVAR(gaddr, item) + 0xC)), 0, 0) == 0)
            item = 0;
    }
    if (item == 0)
        goto none;
    def_index = GVAR(int16_t, item + 0xC4);
    def = GVAR(gaddr, G_LEVEL_HEADER + 0x64) + (uint32_t)(int32_t)def_index * 0x50u;
    if (GVAR(int32_t, def) == -1) {
        do {
            k = (int32_t)gdl_call_i4(FN_ITEM_RANDOM, (uint32_t)found, GVAR(uint32_t, def + 4), 0, 0);
            def_index = GVAR(int16_t, def + 8 + (uint32_t)k * 2u);
            def = GVAR(gaddr, G_LEVEL_HEADER + 0x64) + (uint32_t)(int32_t)def_index * 0x50u;
        } while (GVAR(int32_t, def) == -1);
    }
    kind = GVAR(int32_t, def);
    tree = kind == 4 ? GVAR(gaddr, G_DEATH_ICON_TREE) : GVAR(gaddr, def + 0x4C);
    for (k = 0; k < PLAYER_COUNT; k++)
        if (k != index && GVAR(gaddr, G_PLAYER_HELD + (uint32_t)k * 4u) == item)
            tree = 0;
    if (tree == 0)
        goto none;

    changed = 0;
    if (GVAR(gaddr, held) != item) {
        if (GVAR(gaddr, held) != 0) {
            node_reparent(GVAR(gaddr, GVAR(gaddr, held) + 4), GVAR(gaddr, G_PLAYER_HELD_PARENT + i * 4u));
            gdl_call_i4(FN_MAT_COPY3X3, GVAR(gaddr, from) + 0x3C, GVAR(gaddr, GVAR(gaddr, held) + 4) + 0x3C, 0, 0);
            GVAR(uint32_t, GVAR(gaddr, GVAR(gaddr, held) + 4) + 0x60) = GVAR(uint32_t, GVAR(gaddr, from) + 0x60);
            GVAR(uint32_t, GVAR(gaddr, GVAR(gaddr, held) + 4) + 0x64) = GVAR(uint32_t, GVAR(gaddr, from) + 0x64);
            GVAR(uint32_t, GVAR(gaddr, GVAR(gaddr, held) + 4) + 0x68) = GVAR(uint32_t, GVAR(gaddr, from) + 0x68);
        }
        GVAR(gaddr, G_PLAYER_HELD_PARENT + i * 4u) = GVAR(gaddr, GVAR(gaddr, item + 4) + 0x18);
        node_reparent(GVAR(gaddr, from), GVAR(gaddr, GVAR(gaddr, item + 4) + 0x18));
        gdl_call_i4(FN_MAT_COPY3X3, GVAR(gaddr, item + 4) + 0x3C, GVAR(gaddr, from) + 0x3C, 0, 0);
        GVAR(uint32_t, GVAR(gaddr, from) + 0x60) = GVAR(uint32_t, GVAR(gaddr, item + 4) + 0x60);
        GVAR(uint32_t, GVAR(gaddr, from) + 0x64) = GVAR(uint32_t, GVAR(gaddr, item + 4) + 0x64);
        GVAR(uint32_t, GVAR(gaddr, from) + 0x68) = GVAR(uint32_t, GVAR(gaddr, item + 4) + 0x68);
        gdl_call_i4(FN_MAT_COPY3X4, G_IDENTITY_3X4, GVAR(gaddr, item + 4) + 0x3C, 0, 0);
        changed = 1;
        GVAR(gaddr, held) = item;
    }
    if ((changed && GVAR(gaddr, slot) == 0) || def_index != GVAR(int32_t, last)) {
        GVAR(int32_t, last) = def_index;
        if (GVAR(gaddr, slot) != 0)
            gdl_call_i4(FN_ATREE_FREE_TREE, slot, 0, 0, 0);
        GVAR(gaddr, slot) = gdl_call_i4(FN_ATREE_BUILD, tree, slot, 0, 0x80);
        gdl_call_i4(FN_MB_NODE_SET_FLAGS, GVAR(gaddr, GVAR(gaddr, slot)), 8, 0, 0);
        GVAR(uint32_t, GVAR(gaddr, GVAR(gaddr, slot)) + 0x30) = 0x3F266666u; /* 0.65 */
        GVAR(uint32_t, GVAR(gaddr, GVAR(gaddr, slot)) + 0x34) = 0x3F266666u;
        GVAR(uint32_t, GVAR(gaddr, GVAR(gaddr, slot)) + 0x38) = 0x3F266666u;
        changed = 1;
    }
    if (changed) {
        node_reparent(GVAR(gaddr, G_PLAYER_NODE + i * 4u), 0);
        node_reparent(GVAR(gaddr, GVAR(gaddr, held) + 4), 0);
        node_reparent(GVAR(gaddr, GVAR(gaddr, slot)), GVAR(gaddr, from));
        node_reparent(GVAR(gaddr, G_PLAYER_NODE + i * 4u), GVAR(gaddr, from));
        node_reparent(GVAR(gaddr, GVAR(gaddr, held) + 4), GVAR(gaddr, from));
        gdl_call_i4(FN_SOUND_PREVIEW, i, 0, 0, 0);
    }
    gdl_call_i4(FN_MB_NODE_CLEAR_FLAGS, GVAR(gaddr, G_PLAYER_NODE + i * 4u), 1, 0, 0);
    goto check;
none:
    GVAR(int32_t, last) = -1;
check:
    if (GVAR(int32_t, last) == -1)
        PlayerHeldRelease(index);
}

/* 0x8001B078
 * Make sure the tree slot holds a tree of set: a tree of another set (or any
 * tree when set is 0) is freed.  A new tree is built, hidden (flag 0x10), put
 * under parent and made opaque.  Returns 1 when a tree was built. */
int32_t PlayerTreeEnsure(gaddr slot, gaddr set, gaddr parent, uint32_t flags)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gaddr t;
    if (GVAR(gaddr, slot) != 0) {
        if (set == 0 || GVAR(int32_t, slot + 8) != GVAR(int32_t, set + 4))
            gdl_call_i4(FN_ATREE_FREE_TREE, slot, 0, 0, 0);
        if (GVAR(gaddr, slot) != 0)
            return 0;
    }
    if (set == 0)
        return 0;
    t = gdl_call_i4(FN_ATREE_BUILD, set, slot, 0, flags);
    GVAR(gaddr, slot) = t;
    node_set_flags(GVAR(gaddr, t), 0x10, 0);
    gdl_call_i4(FN_MB_NODE_REPARENT, GVAR(gaddr, GVAR(gaddr, slot)), parent, 0, 0);
    gdl_call_i4(FN_MB_NODE_SET_TRANSPARENCY, GVAR(gaddr, GVAR(gaddr, slot)), 0, 1, 0);
    return 1;
}

/* aura tree size: three floats of the character data (+0x70..+0x78) times
 * scale, into the tree (+0xAC..+0xB4) and its node position (+0x60..+0x68);
 * every pointer is read again for each word, as in the original */
static void aura_size(Player *p, int scaled)
{
    static const uint32_t tree_off[3] = { 0xAC, 0xB0, 0xB4 }, node_off[3] = { 0x60, 0x64, 0x68 };
    int k;
    for (k = 0; k < 3; k++) {
        float v = GVAR(float, chardata_of(p) + 0x70u + 4u * (uint32_t)k);
        if (scaled)
            v = v * 1.2f;
        GVAR(float, p->aura + tree_off[k]) = v;
    }
    for (k = 0; k < 3; k++) {
        float v = GVAR(float, chardata_of(p) + 0x70u + 4u * (uint32_t)k);
        if (scaled)
            v = v * 1.2f;
        GVAR(float, GVAR(gaddr, p->aura) + node_off[k]) = v;
    }
}

/* 0x8001B14C
 * Level aura of a player: the character's first aura from level 30, the
 * second from level 80 (20% larger at level 99), none below 30.  The aura
 * node is hidden in game state 0x400F when flags_fc has 0x80, otherwise shown
 * and animated. */
void PlayerAuraUpdate(gaddr player)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    Player *p = GPTR(Player, player);
    gaddr aura_slot = player + 0x6A0;
    int32_t built = 0, a, b;

    if (p->level >= 80)
        built = PlayerTreeEnsure(aura_slot, GVAR(gaddr, G_AURA_SETS + (uint32_t)p->index * 8u + 4u), p->node, 0x800);
    else if (p->level >= 30)
        built = PlayerTreeEnsure(aura_slot, GVAR(gaddr, G_AURA_SETS + (uint32_t)p->index * 8u), p->node, 0x800);
    else if (p->aura != 0)
        gdl_call_i4(FN_ATREE_FREE_TREE, aura_slot, 0, 0, 0);
    if (built != 0) {
        if (p->aura == 0)
            return;
        aura_size(p, p->level >= 99);
    }
    if (p->aura == 0)
        return;
    if (GVAR(int32_t, G_GAME_STATE) == 0x400F && (p->flags_fc & 0x80u) != 0) {
        node_set_flags(GVAR(gaddr, p->aura), 2, 0);
        return;
    }
    node_clear_flags(GVAR(gaddr, p->aura), 2, 0);
    a = 0;
    b = 0;
    if (p->flags_88c & 0x10000000u) {
        a = 1;
        b = 2;
    }
    gdl_call_i4(FN_ATREE_UPDATE, aura_slot, (uint32_t)a, (uint32_t)b, 0);
}

/* 0x8001B434
 * Size of the player model: 1.6 for character data 12, 1.3 when big (flag
 * 0x100, if allowed), 1.2 at level 99, each with node flag 8; otherwise 1.0
 * without flag 8, and the size sound when flags has 0x100. */
void PlayerSizeUpdate(gaddr player, int32_t allow_big, uint32_t flags)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    Player *p = GPTR(Player, player);
    float s;

    if (p->character == 12) {
        node_set_flags(p->node, 8, 0);
        s = 1.6f;
    } else if (allow_big != 0 && (p->flags_fc & 0x100u) != 0) {
        node_set_flags(p->node, 8, 0);
        s = 1.3f;
    } else if (p->level >= 99) {
        node_set_flags(p->node, 8, 0);
        s = 1.2f;
    } else {
        node_clear_flags(p->node, 8, 0);
        GVAR(float, p->node + 0x30) = 1.0f;
        GVAR(float, p->node + 0x34) = 1.0f;
        GVAR(float, p->node + 0x38) = 1.0f;
        if (flags & 0x100u)
            gdl_call_i4(FN_SOUND_4B07C, (uint32_t)p->index, 0, 0, 0);
        return;
    }
    GVAR(float, p->node + 0x30) = s;
    GVAR(float, p->node + 0x34) = s;
    GVAR(float, p->node + 0x38) = s;
}

/* 0x8001D118
 * Kill every creature in use (+0x9C = 1, +0x2B4 = 0) closer than 10 units to
 * pos: 999 damage through enemy_80027220. */
void PlayerClearCreaturesNear(gaddr pos)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    float radius = 10.0f;
    int32_t idx;

    gdl_call_i4(FN_CREATURE_QUERY_BEGIN, pos, gdl_fbits(radius), 0, 0);
    while ((idx = (int32_t)gdl_call_i4(FN_CREATURE_QUERY_NEXT, 0, 0, 0, 0)) >= 0) {
        gaddr c = G_CREATURES + (uint32_t)idx * CREATURE_RECORD_STRIDE;
        float dx, dy, dz, sum, d;

        if (GVAR(int32_t, c + 0x9C) != 1 || GVAR(int16_t, c + 0x2B4) != 0)
            continue;
        dx = GVAR(float, pos) - GVAR(float, c + 0x2C);
        dy = GVAR(float, pos + 4) - GVAR(float, c + 0x30);
        dz = GVAR(float, pos + 8) - GVAR(float, c + 0x34);
        sum = dz * dz + (dx * dx + dy * dy);
        d = __builtin_sqrtf(sum);
        if (d != d)
            d = gdl_call_f1(FN_SQRTF, sum);
        if (d < radius) {
            gdl_guest_regs r = { { c, gdl_fbits(999.0f), 0xFFFFFFFFu, 0 } };
            r.stack[0] = 0;
            r.stack[1] = 0;
            r.stack[2] = 0;
            r.stack_words = 3;
            gdl_guest_call(FN_CREATURE_DAMAGE, &r);
        }
    }
}

/* 0x800216D0
 * Cast a magic attack of player index (or of no player, index < 0) at pos
 * with the given power: its strength is power times the player's third scaled
 * statistic (10% more for the player missiles_8008d1d0 names), or 20 times the
 * power without a player; levels 30..32 scale the area by the game speed.
 * Flags without a colour (bits 0..3) get the next of four colours.  Kind 2
 * and 3 (players only) cast a beam from 2 units ahead of the player, kind 1 a
 * ring attached to the player's node, otherwise a blast at pos; the player's
 * casts make the magic sound. */
void PlayerMagicAttack(int32_t index, gaddr pos, float power, uint32_t flags, int32_t kind)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x70), rec = 0;
    float area = 1.0f, strength;
    uint32_t colour;

    if (index >= 0) {
        rec = PlayerAddr(index);
        strength = GPTR(Player, rec)->stat_scale[2] * power;
        if (index == (int32_t)gdl_call_i4(FN_MISSILE_OWNER, flags, 0, 0, 0)) {
            area = 1.1f;
            strength = strength * area;
        }
    } else {
        strength = power * 20.0f;
        area = 0.8f;
    }
    if ((uint32_t)(GVAR(int32_t, G_LEVEL_STATE) - 30) < 3u) {
        float speed = GVAR(float, G_PACE_SPEED);
        if (speed < 0.5f)
            speed = 0.5f;
        else if (!(speed <= 2.0f))
            speed = 2.0f;
        area = 3.0f - speed;
    }
    colour = flags & 0xF;
    if (colour == 0) {
        int32_t n = GVAR(int32_t, G_MAGIC_COLOUR_NEXT);
        GVAR(int32_t, G_MAGIC_COLOUR_NEXT) = n + 1;
        colour = (uint32_t)(n % 4 + 1);
        flags |= colour;
    }
    if (!(-1 < index))
        kind = 0;
    flags |= 0x200;
    if (kind >= 2) {
        Player *p = GPTR(Player, rec);
        gaddr a = frame + 0x20, b = frame + 0x30;
        float len = kind == 3 ? 50.0f : 30.0f, s = gdl_bits_float(0x3F34FDF4u); /* 0.707107 */
        gdl_guest_regs r = { { a, b, gdl_fbits(100.0f), 0 } };
        float *A = GPTR(float, a), *B = GPTR(float, b);

        area = area * 40.0f;
        A[0] = (p->dir28[0] + p->dir28[0]) + GVAR(float, pos);
        A[1] = ((p->dir28[1] + p->dir28[1]) + GVAR(float, pos + 4)) + 4.0f;
        A[2] = (p->dir28[2] + p->dir28[2]) + GVAR(float, pos + 8);
        B[0] = p->dir28[0] * s * len;
        B[1] = len * s;
        B[2] = p->dir28[2] * s * len;
        r.a[3] = gdl_fbits(area);
        r.stack[0] = gdl_fbits(strength * 0.75f);
        r.stack[1] = flags;
        r.stack[2] = (uint32_t)index;
        r.stack[3] = colour + 7;
        r.stack_words = 4;
        gdl_guest_call(FN_MAGIC_BEAM, &r);
    } else if (kind == 1) {
        gdl_guest_regs r = { { 0, 0, 0, flags } };
        int32_t e;
        area = area * 25.0f;
        strength = strength * 0.25f;
        r.a[1] = gdl_fbits(area);
        r.a[2] = gdl_fbits(strength);
        r.stack[0] = (uint32_t)index;
        r.stack_words = 1;
        gdl_guest_call(FN_MAGIC_RING, &r);
        e = (int32_t)r.v0;
        gdl_call_i4(FN_MB_NODE_REPARENT, GVAR(gaddr, G_EFFECTS + (uint32_t)e * 0xD8u), GPTR(Player, rec)->node, 0, 0);
        if (index >= 0)
            gdl_call_i4(FN_SOUND_MAGIC, colour, pos, 1, 0);
    } else {
        gdl_guest_regs r = { { pos, 0, 0, flags } };
        area = area * 40.0f;
        r.a[1] = gdl_fbits(area);
        r.a[2] = gdl_fbits(strength);
        r.stack[0] = (uint32_t)index;
        r.stack_words = 1;
        gdl_guest_call(FN_MAGIC_BLAST, &r);
        if (index >= 0)
            gdl_call_i4(FN_SOUND_MAGIC, colour, pos, 0, 0);
    }
    gdl_guest_frame_release();
}
