/* Effects: the effect definition table, the 48 effect slots, their
 * allocation, start and release, and the trail quad of a moving effect.
 * Module effects (0x800711BC .. 0x80074C70). */
#include "gdl_fp.h"
#include "game/precise_fp.h"
#include "effects.h"
#include "texmod.h" /* texmod module called as C (harness owner round 5) */
#include "rt_movie.h" /* BossSpawnGuards */
#include "anim.h"
#include "engine/mb_tree.h"
#include "math/gdl_math.h"
#include "libc/gdl_libc.h"

#include "engine/mb_core.h" /* MBPolyFree, MBPolySetVerts */
#include "collision.h"       /* CollProbeVertical, collision queries, EffectSetScalePercent */
#include "engine/mb_assets.h" /* MBNodeWorldMatrix, MBMatrixToNodeSpace, MBOX_FindTexture */
#include "items.h"           /* ItemAddByName */

/* ---- original routines called through the bridge ---- */
#define FN_DEBUG_PRINTF 0x800C4784u    /* void DebugPrintf(const char *fmt, ...) */
#define FN_SPRINTF 0x8011BA20u         /* int sprintf(char *, const char *, ...) */
#define FN_ATREE_BUILD 0x8006D7A0u     /* gaddr AtreeBuild(gaddr set, Atree *atree, const char *name, u32 flags) */
#define FN_MBOX_FIND_TEXTURE 0x800A6CE8u /* int MBOX_FindTexture(const char *name, int, int set, int set, int report) */
#define FN_LEVEL_NAME_IS 0x8004F6D8u   /* int world_8004f6d8(const char *level name) */
#define FN_MISSILE_EVENT 0x8008B014u   /* void missiles_8008b014(int event, int player, void *player_data) */
#define FN_SOUND_AT 0x8004A854u        /* void game_sound_8004a854(int sound, const float *pos) */

/* ---- strings ---- */
#define STR_STUMPL 0x8012E204u          /* "STUMPL" */
#define STR_FMT_S_Q 0x8012E20Cu         /* "%sQ" */
#define STR_UNABLE_TO_FIND 0x8012E210u  /* "Unable to find effect '%s'" */
#define STR_MAX_CUSTOM 0x8012E22Cu      /* "> Max = %d custon effects" */
#define STR_NOT_FOUND 0x8012E248u       /* "Effect %s not found" */
#define STR_SUICIDEEXP 0x8012E25Cu
#define STR_GENFX1 0x8012E268u
#define STR_GENFX2 0x8012E270u
#define STR_GENFX3 0x8012E278u
#define STR_TREEHIT 0x8012E280u
#define STR_TREEDIE 0x8012E288u
#define STR_ATK1FX 0x8012E290u
#define STR_ATK2FX 0x8012E298u
#define STR_DEATHFX1 0x8012E2A0u
#define STR_DEATHFX2 0x8012E2ACu
#define STR_LEGENDFX 0x8012E2B8u
#define STR_LEGENDFX2 0x8012E2C4u
#define STR_LEGENDPRJ 0x8012E2D0u
#define STR_LEGENDHLD 0x8012E2DCu
#define STR_LEVEL_B6 0x8012E2E8u        /* "B6" */
#define STR_LEVEL_I5 0x8012E2ECu        /* "I5" */
#define STR_SAFEREXP 0x8012E2F0u
#define STR_WORLD_EXP 0x8012E2FCu
#define STR_FX_AAAWHITE 0x8012E308u
#define STR_CHROMESILVER 0x8012E314u
#define STR_CHROMEGOLD 0x8012E324u
#define STR_DEATHLIGHT 0x8012E330u
#define STR_SPLASH 0x8012E33Cu
#define STR_DEATHMAGIC 0x8012E344u
#define STR_DEATHBLOOD 0x8012E350u
#define STR_DEATHFIRE 0x8012E35Cu
#define STR_DEATHELEC 0x8012E368u
#define STR_DEATHACID 0x8012E374u
#define STR_DEATHGOLEM 0x8012E380u
#define STR_DEATHALT 0x8012E38Cu
#define STR_BAD_EFFECT_TYPE 0x8012E3BCu /* "Bad Effect type: %d" */

static void debug_printf(gaddr fmt, uint32_t a1) { gdl_call_i4(FN_DEBUG_PRINTF, fmt, a1, 0, 0); }
static gaddr atree_build(gaddr set, Effect *e, uint32_t flags)
{
    return gdl_call_i4(FN_ATREE_BUILD, set, gdl_guest(&e->atree), 0, flags);
}
static int32_t mbox_find_texture(gaddr name, uint32_t set, uint32_t report)
{
    gdl_guest_regs r = { { name, 0, set, set } };
    r.stack[0] = report;
    r.stack_words = 1;
    gdl_guest_call(FN_MBOX_FIND_TEXTURE, &r);
    return (int32_t)r.v0;
}
static int32_t texmod_find(gaddr file, gaddr name) { return TexmodFind(file, name, 0); }
static gaddr root_mbnode(const Effect *e) { return GPTR(AtreeNode, e->atree.root)->mbnode; }

/* 0x800711BC
 * Add a custom effect definition: the atree `name` is looked up in `file`,
 * then in the weapons, powerups, common items and level items files.  A free
 * custom entry is reused, otherwise the table grows (at most 0x4F entries).
 * Returns the definition index, or -1.  On level 31 with the stump mode on,
 * "STUMPL" becomes "STUMPLQ". */
int32_t EffectAddCustom(gaddr file, gaddr name, int32_t depth_bias, int32_t transparency)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    gaddr tree = 0;
    int32_t i, n, slot;
    EffectDef *def;

    if (name == 0 || *GPTR(int8_t, name) == 0)
        return -1;
    /* the level is tested for >= 0 and then for == 31, as in the original */
    if (GVAR(int32_t, G_STUMP_MODE) != 0 && GVAR(int32_t, G_LEVEL_STATE) >= 0 && GVAR(int32_t, G_LEVEL_STATE) == 31) {
        if (gdl_strcmp(GPTR(const char, name), GPTR(const char, STR_STUMPL)) == 0) {
            gaddr buf = gdl_guest_alloca(0x38);
            gdl_call_i4(FN_SPRINTF, buf, STR_FMT_S_Q, name, 0);
            name = buf;
        }
    }
    if (file != 0)
        tree = AtreeMatch(file, name, 0);
    if (tree == 0) {
        if (GVAR(gaddr, G_WEAPONS_TREE) != 0)
            tree = AtreeMatch(GVAR(gaddr, G_WEAPONS_TREE), name, 0);
        if (tree == 0) {
            if (GVAR(gaddr, G_POWERUPS_TREE) != 0)
                tree = AtreeMatch(GVAR(gaddr, G_POWERUPS_TREE), name, 0);
            if (tree == 0) {
                if (GVAR(gaddr, G_ITEMS_TREE_COMMON) != 0)
                    tree = AtreeMatch(GVAR(gaddr, G_ITEMS_TREE_COMMON), name, 0);
                if (tree == 0) {
                    if (GVAR(gaddr, G_ITEMS_TREE_LEVEL) != 0)
                        tree = AtreeMatch(GVAR(gaddr, G_ITEMS_TREE_LEVEL), name, 0);
                    if (tree == 0) {
                        debug_printf(STR_UNABLE_TO_FIND, name);
                        return -1;
                    }
                }
            }
        }
    }
    /* first free custom entry */
    i = 0;
    n = GVAR(int32_t, G_EFFECT_CUSTOM_COUNT);
    if (n > 0) {
        for (i = 0; i < n; i++)
            if (EffectDefAt(EFFECT_DEF_CUSTOM + i)->tree == 0)
                break;
        if (i < GVAR(int32_t, G_EFFECT_CUSTOM_COUNT)) {
            slot = i + EFFECT_DEF_CUSTOM;
            goto store;
        }
    }
    n = GVAR(int32_t, G_EFFECT_CUSTOM_COUNT);
    if (!(n < EFFECT_CUSTOM_MAX)) {
        debug_printf(STR_MAX_CUSTOM, (uint32_t)n);
        return -1;
    }
    GVAR(int32_t, G_EFFECT_CUSTOM_COUNT) = n + 1;
    slot = i + EFFECT_DEF_CUSTOM; /* i is 0 when the table was empty, else the old count */
store:
    def = EffectDefAt(slot);
    def->tree = tree;
    def->depth_bias = depth_bias;
    def->transparency = transparency;
    return slot;
}

/* 0x800713CC
 * Clear a definition (the index is not checked). */
void EffectDefClear(int32_t index)
{
    EffectDefAt(index)->tree = 0;
}

/* 0x800713EC
 * Fill definition `index` with the atree `name` of `file` and the node
 * settings.  An absent file or an empty name clears it; a name that is not
 * found is reported when `report` is set.  Returns 1 when the definition has a
 * tree. */
int32_t EffectFind(int32_t index, gaddr file, gaddr name, int32_t depth_bias, int32_t transparency, int32_t report)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    EffectDef *def = EffectDefAt(index);

    if (file == 0 || name == 0 || *GPTR(int8_t, name) == 0) {
        def->tree = 0;
    } else {
        gaddr tree = AtreeMatch(file, name, 0);
        def->tree = tree;
        if (tree == 0 && report != 0)
            debug_printf(STR_NOT_FOUND, name);
    }
    def->depth_bias = depth_bias;
    def->transparency = transparency;
    return def->tree != 0;
}

/* 0x800714D4
 * Level start: empty the slots, make the effect root node, fill the built-in
 * definitions from the weapons file, the level effects (SUICIDEEXP, GENFX1..3,
 * tree and legend effects) from the level files, and look up the textures and
 * texture modifiers the effects use. */
void EffectsInit(void)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    int32_t i;
    gaddr root;
    const EffectDefName *src;

    for (i = 0; i < EFFECT_SLOTS; i++) {
        Effect *e = EffectAt(i);
        e->node = 0;
        e->atree.root = 0;
        e->trail = 0;
    }
    GVAR(int32_t, G_EFFECT_COUNT) = 0;
    GVAR(int32_t, G_EFFECT_CUSTOM_COUNT) = 0;
    root = MBNewNode(0, G_MAT3_IDENTITY, 0xB);
    GVAR(gaddr, G_EFFECT_ROOT) = root;
    MBNodeSetFlags(root, 4, 0);
    MBOrderNodes(GVAR(gaddr, G_MB_FLUSH_SORT_NODE), GVAR(gaddr, G_EFFECT_ROOT));

    src = GPTR(const EffectDefName, G_EFFECT_NAMES);
    for (i = 0; i < 0x34; i++, src++)
        EffectFind(i, GVAR(gaddr, G_WEAPONS_TREE), gdl_guest(src->name), src->depth_bias, src->transparency, 1);
    for (; i < EFFECT_DEFS; i++)
        EffectFind(i, 0, 0, 0, 0, 0);

    for (i = 0; i < 0x29; i++) {
        gaddr *file = GPTR(gaddr, G_LEVEL_FILES + 4u * (uint32_t)i);
        int32_t *genfx = GPTR(int32_t, G_LEVEL_FILE_GENFX + 4u * (uint32_t)i);

        *genfx = 0;
        if (*file == 0)
            continue;
        if (GVAR(int32_t, G_LEVEL_FILE_KIND + 4u * (uint32_t)i) != 4 && EffectDefAt(0x34)->tree == 0)
            EffectFind(0x34, *file, STR_SUICIDEEXP, -0x200, 0, 0);
        if (EffectDefAt(0x35)->tree == 0) {
            EffectFind(0x35, *file, STR_GENFX1, -0x200, 0, 0);
            *genfx = 1;
        }
        if (EffectDefAt(0x36)->tree == 0) {
            EffectFind(0x36, *file, STR_GENFX2, -0x200, 0, 0);
            *genfx = 1;
        }
        if (EffectDefAt(0x37)->tree == 0) {
            EffectFind(0x37, *file, STR_GENFX3, -0x200, 0, 0);
            *genfx = 1;
        }
        if (i == 0xB || i == 0x15) {
            EffectFind(0x38, *file, STR_TREEHIT, -0x200, 0, 1);
            EffectFind(0x39, *file, STR_TREEDIE, -0x200, 0, 1);
        }
        if (i == 0x18) {
            gaddr legend = G_LEVEL_FILES + 0x60u; /* the slot itself */
            EffectFind(0x3A, GVAR(gaddr, legend), STR_ATK1FX, -0x200, 0, 1);
            EffectFind(0x3B, GVAR(gaddr, legend), STR_ATK2FX, -0x200, 0, 1);
            EffectFind(0x3C, GVAR(gaddr, legend), STR_DEATHFX1, -0x200, 0, 1);
            EffectFind(0x3D, GVAR(gaddr, legend), STR_DEATHFX2, -0x200, 0, 1);
        }
    }
    if (GVAR(int32_t, G_LEVEL_STATE) >= 0) {
        EffectFind(0x3E, GVAR(gaddr, G_ITEMS_TREE_LEVEL), STR_LEGENDFX, 0, 0, 0);
        EffectFind(0x3F, GVAR(gaddr, G_ITEMS_TREE_LEVEL), STR_LEGENDFX2, 0, 0, 0);
        EffectFind(0x41, GVAR(gaddr, G_ITEMS_TREE_LEVEL), STR_LEGENDPRJ, 0, 0, 0);
        EffectFind(0x40, GVAR(gaddr, G_ITEMS_TREE_LEVEL), STR_LEGENDHLD, 0, 0, 0);
    }
    /* GENFX2 and GENFX3 fall back to GENFX1 */
    if (EffectDefAt(0x36)->tree == 0)
        *EffectDefAt(0x36) = *EffectDefAt(0x35);
    if (EffectDefAt(0x37)->tree == 0)
        *EffectDefAt(0x37) = *EffectDefAt(0x35);
    if (gdl_call_i4(FN_LEVEL_NAME_IS, STR_LEVEL_B6, 0, 0, 0) != 0 || gdl_call_i4(FN_LEVEL_NAME_IS, STR_LEVEL_I5, 0, 0, 0) != 0)
        EffectFind(0x17, GVAR(gaddr, G_ITEMS_TREE_LEVEL), STR_SAFEREXP, 0, 0, 1);
    if (EffectFind(0x42, GVAR(gaddr, G_ITEMS_TREE_COMMON), STR_WORLD_EXP, -0x200, 0, 0) == 0)
        EffectFind(0x42, GVAR(gaddr, G_ITEMS_TREE_LEVEL), STR_WORLD_EXP, -0x200, 0, 0);

    GVAR(int32_t, G_EFFECT_TEX_WHITE) = mbox_find_texture(STR_FX_AAAWHITE, GVAR(uint32_t, G_POWERUPS_TEXMOD), 1);
    GVAR(int32_t, G_EFFECT_TEX_SILVER) = mbox_find_texture(STR_CHROMESILVER, GVAR(uint32_t, G_WEAPONS_TEXMOD), 1);
    GVAR(int32_t, G_EFFECT_TEX_GOLD) = mbox_find_texture(STR_CHROMEGOLD, GVAR(uint32_t, G_WEAPONS_TEXMOD), 1);
    GVAR(int32_t, G_EFFECT_TEXMOD_LIGHT) = texmod_find(GVAR(gaddr, G_WEAPONS_TREE), STR_DEATHLIGHT);
    GVAR(int32_t, G_EFFECT_TEX_SPLASH) = mbox_find_texture(STR_SPLASH, GVAR(uint32_t, G_POWERUPS_TEXMOD), 0);
    GPTR(int32_t, G_EFFECT_TEXMOD_DEATH)[0] =
        texmod_find(GVAR(gaddr, G_WEAPONS_TREE), GVAR(int32_t, G_NO_BLOOD) != 0 ? STR_DEATHMAGIC : STR_DEATHBLOOD);
    GPTR(int32_t, G_EFFECT_TEXMOD_DEATH)[1] = texmod_find(GVAR(gaddr, G_WEAPONS_TREE), STR_DEATHFIRE);
    GPTR(int32_t, G_EFFECT_TEXMOD_DEATH)[2] = texmod_find(GVAR(gaddr, G_WEAPONS_TREE), STR_DEATHELEC);
    GPTR(int32_t, G_EFFECT_TEXMOD_DEATH)[3] = texmod_find(GVAR(gaddr, G_WEAPONS_TREE), STR_DEATHLIGHT);
    GPTR(int32_t, G_EFFECT_TEXMOD_DEATH)[4] = texmod_find(GVAR(gaddr, G_WEAPONS_TREE), STR_DEATHACID);
    if (GPTR(gaddr, G_LEVEL_FILES)[0x1A] != 0)
        GVAR(int32_t, G_EFFECT_TEXMOD_GOLEM) = texmod_find(GPTR(gaddr, G_LEVEL_FILES)[0x1A], STR_DEATHGOLEM);
    else
        GVAR(int32_t, G_EFFECT_TEXMOD_GOLEM) = 0;
    if (GPTR(gaddr, G_LEVEL_FILES)[0x0B] != 0)
        GVAR(int32_t, G_EFFECT_TEXMOD_ALT) = texmod_find(GPTR(gaddr, G_LEVEL_FILES)[0x0B], STR_DEATHALT);
    else if (GPTR(gaddr, G_LEVEL_FILES)[0x05] != 0)
        GVAR(int32_t, G_EFFECT_TEXMOD_ALT) = texmod_find(GPTR(gaddr, G_LEVEL_FILES)[0x05], STR_DEATHALT);
    else
        GVAR(int32_t, G_EFFECT_TEXMOD_ALT) = -1;
}

/* 0x80071B58
 * Clear the motion state of a slot: position, velocity, timers, sound and
 * user words; the node rotation goes back to identity unless the effect
 * keeps it, and the trail quad is freed. */
void EffectReset(int32_t id)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    Effect *e = EffectAt(id);

    e->pos[0] = 0.0f; e->pos[1] = 0.0f; e->pos[2] = 0.0f;
    e->vel[0] = 0.0f; e->vel[1] = 0.0f; e->vel[2] = 0.0f;
    if (e->node != 0 && (e->flags & EFFECT_KEEP_MATRIX) == 0)
        MatCopy3x3(GPTR(const float, G_MAT3_IDENTITY), GPTR(MBNode, e->node)->matrix);
    e->lifetime = 0.0f;
    e->f90 = 0.0f;
    e->f94 = 0.0f;
    e->sound = 0;
    e->spin_a = 0;
    e->spin_b = 0;
    e->user_b8 = 0;
    e->user_bc = 0;
    e->size_rate = 0.0f;
    e->radius = 1.0f;
    if (e->trail != 0)
        MBPolyFree(GPTR(MBPoly, e->trail));
    e->trail = 0;
    e->word_5c = 0;
}

/* 0x80071C1C
 * Release a slot (ids 0..47; others are ignored).  A potion effect tells its
 * owning player it has gone (missile event 0x12) unless keep_owner is set; the
 * atree is freed, effects attached below the node are released with it and
 * the node is removed with its children. */
void EffectFree(uint32_t id)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    Effect *e;

    if (!(id < EFFECT_SLOTS))
        return;
    e = EffectAt((int32_t)id);
    if (e->keep_owner == 0 && e->type < 0x1D && !(e->type < 0x19) && e->param_a8 > 0) {
        int32_t owner = e->param_a8;
        gdl_call_i4(FN_MISSILE_EVENT, 0x12, (uint32_t)(owner - 1), G_PLAYER_STATE + (uint32_t)owner * 0x964u + 0x38u, 0);
    }
    e->type = 0;
    e->keep_owner = 0;
    if (e->atree.root != 0)
        AtreeFreeTree(&e->atree.root);
    if (e->node != 0) {
        if (GPTR(MBNode, e->node)->child != 0)
            EffectsKillAttached(e->node, 0, -1);
        gdl_call_i4(FN_MB_REMOVE_NODE, e->node, 1, 0, 0);
    }
    e->node = 0;
    e->extra_node = 0;
    e->end_time = 0.0f;
    e->param_b4 = 0.0f;
    e->spin_rate = 0.0f;
    e->param_64 = 0.0f;
    e->duration = 0.0f;
    e->flags = 0;
    e->mode = 0;
    e->param_a4 = 0.0f;
    e->param_98 = 0.0f;
    e->param_a8 = 0;
    e->scale_node = 0;
    e->owner = 0;
    e->param_9c = 1.0f;
    e->gravity = -1.0f;
    EffectReset((int32_t)id);
}

/* 0x80071D6C
 * Release slot `id` when its node hangs directly below `node`, or when it
 * belongs to player `owner` (owner >= 0).  mode 0 tests `node` only, mode 1
 * also its subtree, mode 2 (the recursion) `node`, its following siblings and
 * their subtrees.  Returns 1 when the slot was released. */
int32_t EffectKillAttached(int32_t id, gaddr node, int32_t owner, int32_t mode)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    Effect *e = EffectAt(id);

    if (node == 0)
        return 0;
    for (;;) {
        if (GPTR(MBNode, e->node)->parent == node || (owner >= 0 && owner == e->param_a8 - 1)) {
            EffectFree((uint32_t)id);
            return 1;
        }
        if (mode != 0) {
            gaddr child = GPTR(MBNode, node)->child;
            if (child != 0 && EffectKillAttached(id, child, owner, 2) != 0)
                return 1;
        }
        if (mode != 2)
            return 0;
        node = GPTR(MBNode, node)->sibling;
        if (node == 0)
            return 0;
    }
}

/* 0x80071E60
 * EffectKillAttached for every slot that has a node. */
void EffectsKillAttached(gaddr node, int32_t mode, int32_t owner)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    int32_t i;

    for (i = 0; i < GVAR(int32_t, G_EFFECT_COUNT); i++)
        if (EffectAt(i)->node != 0)
            EffectKillAttached(i, node, owner, mode);
}

/* 0x80071EFC
 * Rebuild the atree of a running effect from definition `def`; the node keeps
 * the flags 0x890 and the brightness of the old root, plus `flags`. */
void EffectSetDef(int32_t id, int32_t def_index, uint32_t flags)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    Effect *e = EffectAt(id);
    gaddr def_addr = G_EFFECT_DEFS + (uint32_t)def_index * 0xCu;
    const EffectDef *def = GPTR(const EffectDef, def_addr);
    const MBNode *old;
    int16_t brightness;

    if (def_addr == 0 || def->tree == 0)
        return;
    if (e->extra_node != 0) {
        MBRemoveNode(e->extra_node, 1);
        e->extra_node = 0;
    }
    old = GPTR(const MBNode, root_mbnode(e));
    brightness = old->brightness;
    flags |= old->flags & 0x890u;
    AtreeFreeTree(&e->atree.root);
    e->atree.root = atree_build(def->tree, e, 0);
    MBNodeReparent(root_mbnode(e), e->node);
    MBNodeSetDepthBias(e->node, (int16_t)def->depth_bias, 1);
    MBNodeSetTransparency(e->node, (int16_t)def->transparency, 1);
    if (brightness != 0)
        MBNodeSetBrightness(e->node, brightness, 1);
    MBNodeSetFlags(e->node, flags, 1);
}

/* 0x80072028
 * Put an effect (its node matrix, or `matrix`) on the floor below it: on a
 * hit the matrix becomes the probe's floor matrix raised by 0.1, otherwise
 * its rotation is reset. */
void EffectSnapToFloor(int32_t id, gaddr matrix)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    Effect *e = EffectAt(id);

    if (matrix == 0)
        matrix = e->node + 0x3C;
    if (CollProbeVertical(matrix + 0x24, 0, e->radius, e->radius, -10.0f, 1, 0) != 0) {
        MatCopy3x4(GPTR(const float, G_COLL_PROBE_RESULT), GPTR(float, matrix));
        GPTR(float, matrix)[10] = GPTR(float, matrix)[10] + gdl_bits_float(0x3DCCCCCDu); /* 0.1 */
    } else {
        MatCopy3x3(GPTR(const float, G_MAT3_IDENTITY), GPTR(float, matrix));
    }
}

/* 0x800720E0 */
gaddr EffectNode(int32_t id)
{
    return EffectAt(id)->node;
}

/* 0x80072108
 * Take a slot: the first free one (end_time <= 0), else a new one, else the
 * one that ends first (the first of equal ones).  The slot is released and
 * its type cleared before it is returned. */
int32_t EffectAlloc(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    int32_t i = 0, oldest = 0, n = GVAR(int32_t, G_EFFECT_COUNT);
    float best = 0.0f;

    for (i = 0; i < n; i++) {
        float t = EffectAt(i)->end_time;
        if (t <= 0.0f)
            break;
        if (best == 0.0f || t < best) {
            best = t;
            oldest = i;
        }
    }
    if (i < EFFECT_SLOTS) {
        if (i == GVAR(int32_t, G_EFFECT_COUNT))
            GVAR(int32_t, G_EFFECT_COUNT) = i + 1;
    } else {
        i = oldest;
    }
    EffectAt(i)->type = 0;
    EffectFree((uint32_t)i);
    return i;
}

/* 0x800721E4
 * Rebuild the trail quad of an effect moving along e->pos from `origin`: the
 * quad lies across the view (cross product with the third row of camera 0's
 * rotation, its length clamped to at least 0.25), its near edge trails the
 * origin by the elapsed time (at most 0.5 s) and its far edge leads by
 * trail_param per 1/30 s. */
void EffectTrailUpdate(Effect *e, const float *origin)
{
    const GameCamera *cam = GPTR(const GameCamera, G_GAME_CAMERA_0);
    float dir[3], side[3], verts[12];
    float wide, narrow, back, s, lead;
    float a[3], b[3];
    int k;

    dir[0] = e->pos[0];
    dir[1] = e->pos[1];
    dir[2] = e->pos[2];
    wide = e->trail_width * gdl_bits_float(0x3F4CCCCDu);   /* 0.8 */
    back = e->duration - (e->end_time - GVAR(float, G_ANIM_TIME));
    narrow = e->trail_width * gdl_bits_float(0x3DCCCCCDu); /* 0.1 */
    if (!(back <= 0.5f))
        back = 0.5f;
    VecNormalizeApprox(dir);
    side[0] = dir[1] * cam->rotation[8] - dir[2] * cam->rotation[7];
    side[1] = dir[2] * cam->rotation[6] - dir[0] * cam->rotation[8];
    side[2] = dir[0] * cam->rotation[7] - dir[1] * cam->rotation[6];
    s = VecNormalizeApprox(side);
    if (s < 0.0f && -0.25f < s)
        s = -0.25f;
    else if (0.0f <= s && !(0.25f <= s))
        s = 0.25f;
    side[0] = side[0] * s;
    side[1] = side[1] * s;
    side[2] = side[2] * s;
    lead = gdl_bits_float(0x3D088889u); /* 1/30 */
    for (k = 0; k < 3; k++)
        a[k] = e->pos[k] * (e->trail_param * lead) + origin[k];
    for (k = 0; k < 3; k++)
        b[k] = e->pos[k] * -back + origin[k];
    for (k = 0; k < 3; k++) {
        verts[0 + k] = side[k] * -narrow + b[k];
        verts[3 + k] = side[k] * -wide + a[k];
        verts[6 + k] = side[k] * wide + a[k];
        verts[9 + k] = side[k] * narrow + b[k];
    }
    MBPolySetVerts(GPTR(MBPoly, e->trail), 4, verts);
    gdl_guest_saved_mark(0x00030000u); /* raw SW/LW s0 s1 (0x80072438) on the return path only (save-width accumulator) */
}

/* 0x80072454
 * Which hit flag counts for an item: 0x1000 for class 3, class 2 subtype 0x2B
 * and class 10 except subtype 0x29; 0x100 otherwise.  Returns 1 when that bit
 * is set in `flags`. */
int32_t EffectHitFlag(gaddr item, uint32_t flags)
{
    const int32_t *def = GPTR(const int32_t, GVAR(gaddr, item));
    int32_t type = def[0];

    if (type == 3 || (type == 10 && def[1] != 0x29) || (type == 2 && def[1] == 0x2B))
        return (flags & 0x1000u) != 0;
    return (flags & 0x100u) != 0;
}

/* ---- EffectsUpdate: original routines called through the bridge ---- */
#define FN_PLAYER_HIT 0x8001EC5Cu        /* int player_8001ec5c(gaddr player, float damage, int, u32 mode, float *push) */
#define FN_ENEMY_HIT 0x80027220u         /* int enemy_80027220(creature, float damage, int attacker, u32 mode, float *at, float *push, int) */
#define FN_PLAYER_IN_SIGHT 0x80040AACu   /* int item_effects_80040aac(from, to, to, float 0.1, int) */
#define FN_OBJECT_TRACE 0x80040D38u      /* float item_effects_80040d38(object, from, to, float *hit, float radius) */
#define FN_OBJECT_TRACE_ANY 0x8004197Cu  /* gaddr item_effects_8004197c(from, to, float *hit, float radius, int, int attacker) */
#define FN_OBJECT_DAMAGE 0x80043058u     /* float item_effects_Barexp0_3058(object, float damage, u32 mode) */
#define FN_SOUND_DEFLECT 0x80049C3Cu     /* void game_sound_80049c3c(int, const float *pos) */
#define FN_SOUND_WORLD_HIT 0x8004B004u   /* void game_sound_8004b004(const float *pos) */
#define FN_SOUND_STUMP 0x8004BB4Cu       /* void game_sound_8004bb4c(int, const float *pos) */
#define FN_SURFACE_KIND 0x8004D184u      /* u32 world_8004d184(gaddr surface) */
#define FN_SURFACE_HIT 0x8004E438u       /* void world_8004e438(gaddr surface, const float *pos) */
#define FN_COLARC_RELEASE 0x80075E00u    /* void collision_Colarc_5e00(int effect) */
#define FN_PLAYER_TRACE 0x8008CF50u      /* gaddr missiles_8008cf50(from, to, float *hit, float radius) */
#define FN_CREATURE_TRACE 0x8008D034u    /* int missiles_8008d034(from, to, float *hit, float radius, int, int) */
#define FN_MISSILE_OBJECT_HIT 0x8008D3D4u   /* void missiles_8008d3d4(gaddr player, gaddr object, int killed) */
#define FN_MISSILE_CREATURE_HIT 0x8008D538u /* void missiles_8008d538(gaddr player, gaddr creature, int type, int result, int) */
#define FN_CRITTER_HIT 0x80098EB4u       /* int critter_80098eb4(critter, float damage, int attacker, u32 mode, float *at, float *push, int) */
#define FN_CRITTER_QUERY 0x80099950u     /* void set_802041c0_9950(const float *pos, float radius) */
#define FN_CRITTER_QUERY_NEXT 0x80099BB4u /* gaddr critter_80099bb4(pos, float radius, dir, float cone, float *push, int effect, float wait) */
#define FN_CRITTER_TRACE 0x80099F48u     /* gaddr critter_80099f48(from, to, float *hit, float radius, int effect, float wait) */
#define FN_PSYS_START 0x800BD328u        /* void mb_psys_800bd328(int, gaddr node, float, float, int count, u32 colour, u32 colour, u32, float, float, float) */

/* bridged call with `n` stack argument words (the original writes exactly those at sp+0x10) */
static gdl_guest_regs fx_call(gaddr fn, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t n,
                              uint32_t s0, uint32_t s1, uint32_t s2)
{
    gdl_guest_regs r = { { a0, a1, a2, a3 } };
    r.stack[0] = s0; r.stack[1] = s1; r.stack[2] = s2;
    r.stack_words = n;
    gdl_guest_call(fn, &r);
    return r;
}
static float fx_dt(void) { return GVAR(float, G_DT); }
static float fx_now(void) { return GVAR(float, G_ANIM_TIME); }
/* the per-frame cone test of an area effect: `cone` (> -1) is the cosine limit between the facing
 * direction (x, z) and the direction to the target, widened by 0.85 close in */
static int fx_outside_cone(float cone, float dist, float reach, float near_factor, const float *to, const float *dir)
{
    float dot;

    if (!(-1.0f < cone))
        return 0;
    dot = to[0] * dir[0] + to[2] * dir[2];
    if (dist < reach * near_factor)
        cone = cone * gdl_bits_float(0x3F59999Au); /* 0.85 */
    return dot < cone;
}
/* end the effect within 10 s, or one second earlier than planned (after a bounce or deflection) */
static void fx_shorten(Effect *e)
{
    float t = fx_now() + 10.0f;

    if (t < e->end_time)
        e->end_time = t;
    else
        e->end_time = e->end_time - 1.0f;
}
/* time of the end of one pass of the current animation (frames * fps / 900 s) */
static float fx_anim_end(const Effect *e)
{
    const AnimSeq *seq = GPTR(const AnimSeq, e->atree.anim.seqs);

    return (float)seq->frames * (float)seq->fps * gdl_bits_float(0x3A91A2AAu) /* 1/900 */ + fx_now();
}

/* 0x800724C4
 * Per-frame update of every effect slot: motion (velocity, acceleration, homing on a target node,
 * spin), fade and grow, the trail, then the hits of a damaging effect (mode bit 1: players, 8:
 * creatures and critters, 2: objects, 4: level geometry, 0x40: settle on the floor), the switch
 * to its impact effect, the end of its time (chained definitions, BOSSGEN item, movie trigger,
 * release) and finally the animation and the node matrix.
 *
 * The slot fields used here beyond their names in gdl_structs.h (see the evidence README):
 * pos = velocity, vel = spin rates, lifetime/f90/f94 = acceleration (y, x, z; lifetime is also the
 * homing speed), radius = hit radius of a moving effect, gravity = facing cone, param_64 = time
 * an area effect stays, size_rate = time before the end at which an ending area effect stops
 * growing, param_98 = damage, param_9c = node scale after the impact, mode = hit mode (low
 * nibble element), param_a4 = area radius (impact or burst), param_a8 = owner player + 1, sound =
 * impact effect definition, spin_a / spin_b = chained definitions, spin_rate = chained
 * duration, keep_owner = hit counter, param_b4 = fade time, user_b8 / user_bc = sounds of a
 * strong / weak impact, word_5c = (float bits) time before which impacts are ignored,
 * owner = target node of a homing effect.
 *
 * Kept from the original: the "moved" flag that writes the matrix back is set once and never
 * cleared between slots, so every slot after the first moving one rewrites its node matrix; the
 * "hit again later" timers of the area hits test an int 0/1 read as a float (the denormal 1e-45,
 * which is greater than zero: the port and the harness never set flush-to-zero or denormals-are-zero),
 * so the timers are set exactly when the flag is 1. */
void EffectsUpdate(void)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr F;
    float *M, *M2, *start, *P, *H, *T, *D;
    int32_t moved = 0; /* sp+0xF8 */
    int32_t id;

    if ((GVAR(int32_t, G_PAUSED) | GVAR(int32_t, G_HELP_PAUSE)) != 0)
        return;
    F = gdl_guest_frame(0x190);
    M = GPTR(float, F + 0x30);      /* world matrix of the effect node */
    M2 = GPTR(float, F + 0x60);     /* world matrix of the target node */
    start = GPTR(float, F + 0x90);  /* position at the start of the frame */
    P = GPTR(float, F + 0xA0);      /* new position */
    H = GPTR(float, F + 0xB0);      /* hit position */
    T = GPTR(float, F + 0xC0);      /* direction to a target / push */
    D = GPTR(float, F + 0xD0);      /* facing direction in x, z */

    for (id = 0; id < GVAR(int32_t, G_EFFECT_COUNT); id++) {
        Effect *e = EffectAt(id);
        int32_t result = 0;      /* s5: 0 nothing, 1 weak impact, 2 hit, 3 kill, -1 end, -2 burst */
        int32_t world_sound = 0; /* sp+0xF4 */
        int32_t shape;           /* sp+0xF0: 0 moving, 1 ending area, 2 timed area, 4 staying area */
        uint32_t pierce;         /* s8: mode 0x100000, the effect goes on after a hit */
        float remain, wait, wait_long, reach, damage;

        /* guest scratch taken by C callees (collision traces) is released for every slot, so bridged
         * calls run at the frame again */
        gdl_guest_stack_restore(F);
        if (e->end_time <= 0.0f || e->node == 0)
            continue;
        MBNodeWorldMatrix(e->node, M, NULL);
        start[0] = M[9];
        start[1] = M[10];
        start[2] = M[11];

        /* ---- motion ---- */
        if ((e->flags & EFFECT_HAS_OWNER) != 0 && e->owner != 0) {
            /* homing: velocity towards the target node at speed `lifetime` */
            float dt;
            MBNodeWorldMatrix(e->owner, M2, NULL);
            T[0] = M2[9] - M[9];
            T[1] = M2[10] - M[10];
            T[2] = M2[11] - M[11];
            VecNormalizeApprox(T);
            e->pos[0] = T[0] * e->lifetime;
            e->pos[1] = T[1] * e->lifetime;
            e->pos[2] = T[2] * e->lifetime;
            dt = fx_dt();
            P[0] = e->pos[0] * dt + start[0];
            P[1] = e->pos[1] * dt + start[1];
            moved = 1;
            P[2] = e->pos[2] * dt + start[2];
        } else if ((e->flags & 0xC000u) == 0xC000u) {
            P[0] = start[0];
            P[1] = start[1];
            P[2] = start[2];
        } else {
            float dt;
            if (e->pos[0] != 0.0f || e->pos[1] != 0.0f || e->pos[2] != 0.0f) {
                dt = fx_dt();
                P[0] = e->pos[0] * dt + start[0];
                P[1] = e->pos[1] * dt + start[1];
                moved = 1;
                P[2] = e->pos[2] * dt + start[2];
            } else {
                P[0] = start[0];
                P[1] = start[1];
                P[2] = start[2];
            }
            dt = fx_dt();
            e->pos[0] = -(e->f90 * dt - e->pos[0]);
            e->pos[1] = -(e->lifetime * dt - e->pos[1]);
            e->pos[2] = -(e->f94 * dt - e->pos[2]);
        }
        if (P[1] + (e->radius + e->radius) < GVAR(float, G_FLOOR_DEFAULT_Y) - 25.0f) {
            e->type = 0; /* fell out of the level: released without the owner notification */
            EffectFree((uint32_t)id);
            continue;
        }
        if ((e->flags & EFFECT_KEEP_MATRIX) != 0) {
            MatLookAlong(M, e->pos, GPTR(const float, G_LOOK_UP));
            moved = 1;
        } else {
            if (e->vel[0] != 0.0f) {
                moved = 1;
                MatRotateX(-e->vel[0] * fx_dt(), M);
            }
            if (e->vel[1] != 0.0f) {
                moved = 1;
                MatRotateY(e->vel[1] * fx_dt(), M);
            }
            if (e->vel[2] != 0.0f) {
                moved = 1;
                MatRotateZ(e->vel[2] * fx_dt(), M);
            }
        }

        /* ---- shape, reach and damage ---- */
        remain = e->end_time - fx_now();
        if ((e->flags & EFFECT_HAS_SCALE_NODE) != 0) {
            if ((e->flags & 0x10u) != 0) {
                shape = 2;
                wait = 1.0f;
                if (remain <= 1.0f)
                    wait = remain;
            } else {
                shape = 1;
                wait = remain + gdl_bits_float(0x3D8888B5u); /* 1/15 */
            }
        } else if (0.0f < e->param_64) {
            shape = 4;
            wait = 0.0f;
        } else {
            wait = 0.25f;
            shape = 0;
        }
        {
            int32_t next = e->sound;
            if (next > 0) {
                gaddr tree = EffectDefAt(next)->tree;
                if (tree != 0 && (e->flags & EFFECT_HAS_SCALE_NODE) == 0 && (e->mode & 0x100000u) == 0) {
                    /* a moving effect with an impact effect waits for the impact animation */
                    float frames = (float)GPTR(const AnimSeq, GVAR(gaddr, tree))->frames;
                    if (0.0f < frames)
                        wait = frames * gdl_bits_float(0x3D088889u); /* 1/30 */
                }
            }
        }
        pierce = e->mode & 0x100000u;
        if ((e->flags & 0x800000u) != 0)
            wait_long = 0.0f;
        else if (pierce != 0)
            wait_long = wait + 3.0f;
        else if ((e->flags & EFFECT_HAS_SCALE_NODE) != 0 && wait < 1.0f)
            wait_long = 1.0f;
        else {
            wait_long = gdl_bits_float(0x3E4CCCCDu); /* 0.2 */
            if (gdl_bits_float(0x3E4CCCCDu) <= wait)
                wait_long = wait;
        }
        if (shape == 2 || shape == 4) {
            reach = e->param_a4;
            damage = e->param_98;
        } else if (shape == 0) {
            reach = e->radius;
            damage = e->param_98;
        } else {
            /* ending area: grows to full size, then fades out over its last 0.33 */
            float span = e->duration - e->size_rate, f;
            if (span < remain)
                f = 0.0f;
            else {
                f = 1.0f;
                if (!(span <= gdl_bits_float(0x3D088889u))) /* 1/30 */
                    f = remain / span;
            }
            if (gdl_bits_float(0x3EA8F5C3u) < f) { /* 0.33 */
                reach = e->param_a4 * ((1.0f - f) + gdl_bits_float(0x3EA8F5C3u));
                damage = e->param_98 * ((f - gdl_bits_float(0x3EA8F5C3u)) * 1.5f);
            } else {
                reach = 0.0f;
                damage = reach;
            }
        }
        if (e->scale_node != 0)
            EffectSetScalePercent(id, reach);

        /* ---- fade and grow ---- */
        if (0.0f < e->param_b4 && e->sound <= 0 && remain < e->param_b4)
            MBNodeSetTransparency(e->node, (int16_t)(int32_t)((1.0f - remain / e->param_b4) * 255.0f), 1);
        if ((e->flags & 0x08410000u) != 0)
            MBNodeClearFlags(e->node, 8, 0);
        {
            int scale_it = 0;
            float s = 0.0f;
            if ((e->flags & 0x08000000u) != 0) {
                float dur = e->duration, inv = 1.0f / dur;
                s = dur - remain;
                if (s < inv) {
                    s = s * gdl_bits_float(0x3F7D70A4u) * dur + gdl_bits_float(0x3C23D70Au); /* 0.99, 0.01 */
                    scale_it = 1;
                }
            } else if ((e->flags & 0x10000u) != 0) {
                s = e->duration - remain;
                if (s < gdl_bits_float(0x3DCCCCCDu)) { /* 0.1 */
                    s = s * 5.0f + 0.5f;
                    scale_it = 1;
                }
            }
            if (scale_it) {
                MBNodeSetFlags(e->node, 8, 0);
                GPTR(MBNode, e->node)->scale[0] = s;
                GPTR(MBNode, e->node)->scale[1] = s;
                GPTR(MBNode, e->node)->scale[2] = s;
            }
        }
        if ((e->flags & 0x400000u) != 0 && e->sound == 0 && remain < gdl_bits_float(0x3E4CCCCDu)) { /* 0.2 */
            float s = remain * 5.0f + gdl_bits_float(0x3A83126Fu); /* 0.001 */
            MBNodeSetFlags(e->node, 8, 0);
            GPTR(MBNode, e->node)->scale[0] = s;
            GPTR(MBNode, e->node)->scale[1] = s;
            GPTR(MBNode, e->node)->scale[2] = s;
        }
        if (e->trail != 0)
            EffectTrailUpdate(e, P);
        D[0] = M[6];
        D[1] = M[7];
        D[2] = M[8];
        VecNormalizeXZApprox(D);

        /* ---- players ---- */
        if ((e->flags & 1u) != 0) {
            if (shape != 0) {
                if (0.0f < reach && (e->flags & 0x200u) == 0) {
                    uint32_t mode = e->mode;
                    int32_t i;
                    gaddr p = G_PLAYERS;
                    if (damage < 5.0f)
                        mode = (mode & 0xFFFFFF8Fu) | 0x1000000u;
                    GVAR(int32_t, F + 0xFC) = 2.0f < damage;
                    for (i = 0; i < 4; i++, p += 0x964u) {
                        int32_t state = GVAR(int32_t, p + 0xC8);
                        float dist, r;
                        if (state != 1)
                            continue;
                        if (GVAR(float, G_GAME_TIME) < GVAR(float, p + 0x874))
                            continue;
                        T[0] = GVAR(float, p + 0x50) - P[0];
                        T[1] = GVAR(float, p + 0x54) - P[1];
                        T[2] = GVAR(float, p + 0x58) - P[2];
                        dist = VecNormalizeXZApprox(T);
                        r = reach + GVAR(float, p + 0x7E0);
                        if (r < dist)
                            continue;
                        if (10.0f < dist &&
                            (int32_t)fx_call(FN_PLAYER_IN_SIGHT, F + 0xA0, p + 0x50, p + 0x50, 0x3DCCCCCDu, 1, (uint32_t)state, 0, 0).v0 >= 0)
                            continue;
                        if (fx_outside_cone(e->gravity, dist, r, gdl_bits_float(0x3E99999Au) /* 0.3 */, T, D))
                            continue;
                        T[0] = T[0] * 0.25f;
                        T[2] = T[2] * 0.25f;
                        T[1] = 0.0f;
                        fx_call(FN_PLAYER_HIT, GVAR(gaddr, p), gdl_fbits(damage), 1, mode, 1, F + 0xC0, 0, 0);
                        if (0.0f < *(volatile float *)GPTR(float, F + 0xFC))
                            GVAR(float, p + 0x874) = GVAR(float, G_GAME_TIME) + wait;
                    }
                }
            } else {
                float r = (e->flags & 0x200u) != 0 ? gdl_bits_float(0x3C23D70Au) /* 0.01 */ : reach;
                gaddr pl = fx_call(FN_PLAYER_TRACE, F + 0x90, F + 0xA0, F + 0xB0, gdl_fbits(r), 0, 0, 0, 0).v0;
                if (pl != 0) {
                    if (GVAR(int32_t, pl) == e->param_a8 - 1) {
                        /* its own player: ends unless it has just started */
                        if (!(e->duration - remain <= gdl_bits_float(0x3E4CCCCDu)))
                            result = -1;
                    } else if ((e->flags & 0x200u) != 0) {
                        if (!(e->duration - remain <= gdl_bits_float(0x3DCCCCCDu)))
                            result = -1;
                    } else if ((GVAR(uint32_t, pl + 0xF8) & 0x1020000u) != 0) {
                        /* deflected: turn round */
                        float dt;
                        fx_call(FN_SOUND_DEFLECT, 0, F + 0xB0, 0, 0, 0, 0, 0, 0);
                        dt = fx_dt();
                        e->pos[0] = -e->pos[0];
                        e->pos[2] = -e->pos[2];
                        e->flags = (e->flags | 8u) & 0xFFFFF3FFu;
                        e->pos[1] = -e->pos[1];
                        P[0] = e->pos[0] * dt + P[0];
                        P[1] = e->pos[1] * dt + P[1];
                        moved = 1;
                        P[2] = e->pos[2] * dt + P[2];
                        if ((e->flags & EFFECT_KEEP_MATRIX) != 0)
                            MatLookAlong(M, e->pos, GPTR(const float, G_LOOK_UP));
                        fx_shorten(e);
                    } else {
                        int32_t killed;
                        T[0] = e->pos[0];
                        T[1] = e->pos[1];
                        T[2] = e->pos[2];
                        VecNormalizeApprox(T);
                        if ((e->flags & 0x2000u) != 0)
                            killed = (int32_t)fx_call(FN_PLAYER_HIT, GVAR(gaddr, pl), 0, 0, e->mode | 0x80u, 1, F + 0xC0, 0, 0).v0;
                        else
                            killed = (int32_t)fx_call(FN_PLAYER_HIT, GVAR(gaddr, pl), gdl_fbits(damage), 1, e->mode, 1, F + 0xC0, 0, 0).v0;
                        if (2.0f < damage)
                            GVAR(float, pl + 0x874) = GVAR(float, G_GAME_TIME) + wait;
                        if (pierce != 0 && (e->mode & 0x200000u) != 0) {
                            int32_t next = e->sound;
                            if (next >= 0 && 2.0f < damage) {
                                int32_t k = EffectStart((uint32_t)next, pl + 0x44, 0.0f, 0, 0x880);
                                if ((e->flags & 0x300000u) != 0)
                                    EffectSnapToFloor(k, 0);
                            }
                        } else {
                            P[0] = H[0];
                            P[1] = H[1];
                            P[2] = H[2];
                            moved = 1;
                        }
                        result = killed != 0 ? 3 : 2;
                    }
                }
                if (pierce != 0)
                    result = 0;
            }
            if (result != 0)
                goto resolve;
        }

        /* ---- creatures and critters ---- */
        if ((e->flags & 8u) != 0) {
            int32_t owner = e->param_a8;
            gaddr player = G_PLAYER_BASE + (uint32_t)owner * 0x964u;
            uint32_t slot = (uint32_t)owner < 5 ? (uint32_t)owner : 0; /* per-player hit-again timer of a creature */

            if (shape != 0) {
                if (0.0f < reach && (e->flags & 0x400u) == 0) {
                    int32_t c;
                    GVAR(int32_t, F + 0x100) = 2.0f < damage;
                    CollGridCreatureQueryBegin(P, reach);
                    while ((c = CollGridCreatureQueryNext()) >= 0) {
                        gaddr cr = G_CREATURES + (uint32_t)c * 0x368u;
                        int32_t type = GVAR(int32_t, cr + 0x9C), ctype, r;
                        float dist, rr;
                        if (type != 1 && type != 8)
                            continue;
                        if (type == 8 && (e->flags & 0x100u) != 0)
                            continue;
                        if ((e->flags & 0x1000000u) == 0 && GVAR(float, G_GAME_TIME) < GVAR(float, cr + slot * 4u + 0x290))
                            continue;
                        T[0] = GVAR(float, cr + 0x48) - P[0];
                        T[1] = GVAR(float, cr + 0x4C) - P[1];
                        T[2] = GVAR(float, cr + 0x50) - P[2];
                        dist = VecNormalizeXZApprox(T);
                        rr = reach + GVAR(float, cr + 0x21C);
                        if (rr < dist)
                            continue;
                        if (fx_outside_cone(e->gravity, dist, rr, gdl_bits_float(0x3E4CCCCDu) /* 0.2 */, T, D))
                            continue;
                        e->keep_owner = (int16_t)(e->keep_owner + 1);
                        ctype = 0.0f < GVAR(float, cr + 0x1E4) ? GVAR(int32_t, cr + 0x9C) : 0;
                        r = (int32_t)fx_call(FN_ENEMY_HIT, cr, gdl_fbits(damage), (uint32_t)(e->param_a8 - 1), e->mode, 3, 0, F + 0xC0, 2).v0;
                        if (r < 0)
                            continue;
                        if (0.0f < *(volatile float *)GPTR(float, F + 0x100) && (e->flags & 0x800000u) == 0)
                            GVAR(float, cr + slot * 4u + 0x290) = GVAR(float, G_GAME_TIME) + wait_long;
                        GVAR(int32_t, cr + 0x2A4) = id;
                        if (e->param_a8 > 0)
                            fx_call(FN_MISSILE_CREATURE_HIT, player, cr, (uint32_t)ctype, (uint32_t)r, 1, 0, 0, 0);
                        if (e->sound >= 0)
                            EffectStart((uint32_t)(int32_t)e->sound, cr + 0x3C, 0.0f, 0, 0x880);
                    }
                }
            } else {
                int32_t c = (int32_t)fx_call(FN_CREATURE_TRACE, F + 0x90, F + 0xA0, F + 0xB0, gdl_fbits(reach), 2, slot,
                                             ((e->flags >> 24) & 1u) ^ 1u, 0).v0;
                if (c >= 0) {
                    gaddr cr = G_CREATURES + (uint32_t)c * 0x368u;
                    if ((e->flags & 0x400u) != 0) {
                        if (!(e->duration - remain <= gdl_bits_float(0x3D889A02u))) /* 0.0667 */
                            result = -1;
                    } else {
                        int32_t ctype, r;
                        T[0] = e->pos[0];
                        T[1] = e->pos[1];
                        T[2] = e->pos[2];
                        e->keep_owner = (int16_t)(e->keep_owner + 1);
                        VecNormalizeApprox(T);
                        ctype = 0.0f < GVAR(float, cr + 0x1E4) ? GVAR(int32_t, cr + 0x9C) : 0;
                        r = (int32_t)fx_call(FN_ENEMY_HIT, cr, gdl_fbits(damage), (uint32_t)(e->param_a8 - 1), e->mode, 3, F + 0xB0, F + 0xC0, 2).v0;
                        if (r < 0)
                            result = 2;
                        else {
                            if (2.0f < damage && (e->flags & 0x800000u) == 0) {
                                GVAR(float, cr + slot * 4u + 0x290) = GVAR(float, G_GAME_TIME) + wait_long;
                                e->flags &= 0xFEFFFFFFu;
                            }
                            if (e->param_a8 > 0)
                                fx_call(FN_MISSILE_CREATURE_HIT, player, cr, (uint32_t)ctype, (uint32_t)r, 1, 0, 0, 0);
                            result = r != 0 ? 3 : 2;
                        }
                        if (pierce == 0) {
                            P[0] = H[0];
                            P[1] = H[1];
                            P[2] = H[2];
                            moved = 1;
                        }
                    }
                }
                if (pierce != 0)
                    result = 0;
                if (result != 0)
                    goto resolve;
            }
        }
        if ((e->flags & 8u) != 0 && GVAR(int32_t, G_CRITTERS_ON) != 0) {
            if (shape != 0) {
                if (0.0f < reach && (e->flags & 0x400u) == 0) {
                    gaddr k;
                    fx_call(FN_CRITTER_QUERY, F + 0xA0, gdl_fbits(reach), 0, 0, 0, 0, 0, 0);
                    while ((k = fx_call(FN_CRITTER_QUERY_NEXT, F + 0xA0, gdl_fbits(reach), F + 0xD0, gdl_fbits(e->gravity), 3,
                                        F + 0xC0, (uint32_t)id, gdl_fbits(wait_long)).v0) != 0) {
                        if (GVAR(int16_t, GVAR(gaddr, GVAR(gaddr, k) + 0xFC) + 0x18) == 4 && (e->flags & 0x800u) != 0)
                            continue;
                        e->keep_owner = (int16_t)(e->keep_owner + 1);
                        fx_call(FN_CRITTER_HIT, k, gdl_fbits(damage), (uint32_t)(e->param_a8 - 1), e->mode, 3, 0, F + 0xC0, 2);
                    }
                }
            } else {
                gaddr k;
                fx_call(FN_CRITTER_QUERY, F + 0xA0, gdl_fbits(reach), 0, 0, 0, 0, 0, 0);
                k = fx_call(FN_CRITTER_TRACE, F + 0x90, F + 0xA0, F + 0xB0, gdl_fbits(reach), 2, (uint32_t)id, gdl_fbits(wait_long), 0).v0;
                if (k != 0) {
                    int32_t kind = GVAR(int16_t, GVAR(gaddr, GVAR(gaddr, k) + 0xFC) + 0x18);
                    if (kind == 4)
                        pierce = 0; /* kind 4 always stops the effect */
                    if ((e->flags & 0x400u) != 0 || (kind == 4 && (e->flags & 0x800u) != 0)) {
                        if (!(e->duration - remain <= gdl_bits_float(0x3D889A02u))) /* 0.0667 */
                            result = -1;
                    } else {
                        int32_t r;
                        T[0] = e->pos[0];
                        T[1] = e->pos[1];
                        T[2] = e->pos[2];
                        e->keep_owner = (int16_t)(e->keep_owner + 1);
                        VecNormalizeApprox(T);
                        r = (int32_t)fx_call(FN_CRITTER_HIT, k, gdl_fbits(damage), (uint32_t)(e->param_a8 - 1), e->mode, 3, F + 0xB0, F + 0xC0, 2).v0;
                        result = 2;
                        if (r >= 0 && r != 0)
                            result = 3;
                        if (pierce == 0) {
                            P[0] = H[0];
                            P[1] = H[1];
                            P[2] = H[2];
                            moved = 1;
                        }
                        if ((uint32_t)(GVAR(int32_t, G_STUMP_MODE) - 2) < 2u) {
                            /* the stump of levels 0x1E, 0x20 and 0x22 */
                            int32_t level = GVAR(int32_t, G_LEVEL_STATE);
                            if (level == 0x20) {
                                gaddr S = F + 0xE0;
                                int32_t fx;
                                GVAR(int16_t, k + 0x282) = 0x708;
                                GVAR(uint32_t, S) = 0;
                                GVAR(uint32_t, S + 8) = 0;
                                GVAR(float, S + 4) = 6.0f;
                                fx = EffectStart(0x3E, S, 28.0f, 0, 0x400880);
                                EffectSetParent(fx, GVAR(gaddr, k + 0xA4));
                                GVAR(int32_t, G_STUMP_EFFECT) = fx;
                                GVAR(int32_t, G_STUMP_MODE) = 4;
                            } else if (level < 0x21) {
                                if (level == 0x1E) {
                                    GVAR(int32_t, k + 0x27C) = MBOX_FindTexture(STR_SEETHROUGH, 0, GVAR(int32_t, G_ITEMS_TEXMOD_LEVEL),
                                                                                 GVAR(int32_t, G_ITEMS_TEXMOD_LEVEL), 1);
                                    GVAR(int16_t, k + 0x280) = 0x4B0;
                                    GVAR(int32_t, G_STUMP_MODE) = 4;
                                }
                            } else if (level == 0x22) {
                                int32_t obj = MBOX_FindObjectQuiet(STR_PBOSSQEYEBALL);
                                MBSetObject(GPTR(MBNode, GVAR(gaddr, GVAR(gaddr, k + 0xB0) + 0x1C)), obj);
                                GVAR(int16_t, k + 0x282) = 18000;
                            }
                            fx_call(FN_SOUND_STUMP, 3, F + 0xA0, 0, 0, 0, 0, 0, 0);
                            if (!(1 < result))
                                result = 2;
                        }
                    }
                }
                if (pierce != 0)
                    result = 0;
            }
            if (result != 0)
                goto resolve;
        }

        /* ---- objects ---- */
        if ((e->flags & 2u) != 0) {
            if (shape == 0) {
                gaddr ob = fx_call(FN_OBJECT_TRACE_ANY, F + 0x90, F + 0xA0, F + 0xB0, gdl_fbits(reach), 2, 1,
                                   (uint32_t)(e->param_a8 - 1), 0).v0;
                if (ob != 0) {
                    int32_t immune = EffectHitFlag(ob, e->flags);
                    if ((e->mode & 0x800u) != 0)
                        immune = 1;
                    if (immune != 0)
                        result = 1;
                    else {
                        int32_t killed = 1;
                        float left;
                        if (pierce == 0) {
                            P[0] = H[0];
                            P[1] = H[1];
                            P[2] = H[2];
                            moved = 1;
                        }
                        e->keep_owner = (int16_t)(e->keep_owner + 1);
                        left = gdl_bits_float(fx_call(FN_OBJECT_DAMAGE, ob, gdl_fbits(damage), e->mode, 0, 0, 0, 0, 0).f0);
                        if (!(left == 0.0f))
                            killed = 0;
                        if (0.0f <= left && e->param_a8 > 0)
                            fx_call(FN_MISSILE_OBJECT_HIT, G_PLAYER_BASE + (uint32_t)e->param_a8 * 0x964u, ob, (uint32_t)killed, 0, 0, 0, 0, 0);
                        if (2.0f < damage && (e->flags & 0x800000u) == 0)
                            GVAR(float, ob + 0xC0) = GVAR(float, G_GAME_TIME) + wait;
                        if (left < -1.0f)
                            result = -1;
                        else if (left < 0.0f)
                            result = 1;
                        else
                            result = killed != 0 ? 3 : 2;
                    }
                    if (pierce != 0) {
                        /* only a class-10 object of subtype 0x29 with hit points left stops it; the impact effect is dropped */
                        if (GVAR(int32_t, GVAR(gaddr, ob)) != 10 || GVAR(int16_t, ob + 0xC4) != 0x29)
                            result = 0;
                        else if (GVAR(int16_t, ob + 0xB8) > 0)
                            e->sound = -1;
                        else
                            result = 0;
                    }
                }
                if (result != 0)
                    goto resolve;
            } else if (0.0f < reach) {
                int32_t o;
                GVAR(int32_t, F + 0x104) = 2.0f < damage;
                CollGridObjectQueryBegin(P, reach);
                while ((o = CollGridObjectQueryNext()) >= 0) {
                    gaddr ob = GVAR(gaddr, G_ITEMS) + (uint32_t)o * 0xD8u;
                    int32_t always = 0, killed;
                    float dist, rr, left;
                    if (GVAR(int32_t, GVAR(gaddr, ob)) == 2) {
                        int32_t it = GVAR(int16_t, ob + 0xC4);
                        if (it >= 0)
                            always = GVAR(int32_t, (uint32_t)it * 0x50u + GVAR(gaddr, G_ITEM_TYPES)) == 4;
                    }
                    if (!always) {
                        if (EffectHitFlag(ob, e->flags) != 0)
                            continue;
                        if (GVAR(int8_t, ob + 0xB7) < 0 && (e->mode & 0x200u) == 0)
                            continue;
                    }
                    if ((e->flags & 0x1000000u) == 0 && GVAR(float, G_GAME_TIME) < GVAR(float, ob + 0xC0))
                        continue;
                    if ((e->mode & 0x800u) != 0)
                        continue;
                    T[0] = GVAR(float, ob + 0x48) - P[0];
                    T[1] = GVAR(float, ob + 0x4C) - P[1];
                    T[2] = GVAR(float, ob + 0x50) - P[2];
                    dist = VecNormalizeXZApprox(T);
                    rr = reach + GVAR(float, GVAR(gaddr, ob) + 0xC);
                    if (rr < dist)
                        continue;
                    if (fx_outside_cone(e->gravity, dist, rr, gdl_bits_float(0x3E4CCCCDu) /* 0.2 */, T, D))
                        continue;
                    if (!(0.0f <= gdl_bits_float(fx_call(FN_OBJECT_TRACE, ob, F + 0x90, F + 0xA0, F + 0xB0, 1, gdl_fbits(reach), 0, 0).f0)))
                        continue;
                    killed = 1;
                    e->keep_owner = (int16_t)(e->keep_owner + 1);
                    left = gdl_bits_float(fx_call(FN_OBJECT_DAMAGE, ob, gdl_fbits(damage), e->mode, 0, 0, 0, 0, 0).f0);
                    if (!(left == 0.0f))
                        killed = 0;
                    if (0.0f <= left && e->param_a8 > 0)
                        fx_call(FN_MISSILE_OBJECT_HIT, G_PLAYER_BASE + (uint32_t)e->param_a8 * 0x964u, ob, (uint32_t)killed, 0, 0, 0, 0, 0);
                    if (0.0f < *(volatile float *)GPTR(float, F + 0x104) && (e->flags & 0x800000u) == 0)
                        GVAR(float, ob + 0xC0) = GVAR(float, G_GAME_TIME) + wait;
                }
            }
        }

        /* ---- level geometry ---- */
        if ((e->flags & 4u) != 0) {
            gaddr surf;
            surf = (gaddr)CollTraceAll(F + 0x90, F + 0xA0, F + 0xB0, gdl_fbits(reach * 0.5f));
            if (surf != 0) {
                uint32_t kind = fx_call(FN_SURFACE_KIND, surf, 0, 0, 0, 0, 0, 0, 0).v0;
                moved = 1;
                P[0] = H[0];
                P[1] = H[1];
                P[2] = H[2];
                if (GVAR(int32_t, G_WORLD_HIT_SOUND) != 0)
                    world_sound = 1;
                if ((GVAR(uint32_t, surf + 0x10) & 4u) != 0)
                    P[1] = H[1] + 2.0f;
                kind &= 0xF0000u;
                if (kind == 0x40000u || kind == 0x50000u)
                    fx_call(FN_SURFACE_HIT, surf, F + 0xB0, 0, 0, 0, 0, 0, 0);
                if ((e->mode & 0x200000u) == 0)
                    result = 1;
                else {
                    /* bounce */
                    if (e->user_bc != 0 && e->param_a8 > 0)
                        fx_call(FN_SOUND_DEFLECT, 0, F + 0xB0, 0, 0, 0, 0, 0, 0);
                    VecReflect(e->pos, GPTR(const float, G_WORLD_HIT_NORMAL), e->pos);
                    if (0.0f < e->pos[1])
                        e->pos[1] = e->pos[1] * gdl_bits_float(0x3ECCCCCDu); /* 0.4 */
                    if ((e->flags & EFFECT_KEEP_MATRIX) != 0) {
                        MatLookAlong(M, e->pos, GPTR(const float, G_LOOK_UP));
                        moved = 1;
                    }
                    fx_shorten(e);
                }
            }
            if (result != 0)
                goto resolve;
        }
        if ((e->flags & 0x40u) != 0 && e->pos[1] < gdl_bits_float(0x3DCCCCCDu)) {
            /* settle on the floor */
            float floor = CollFloorHeight(F + 0xA0, GVAR(float, G_FLOOR_DEFAULT_Y), reach, 0);
            float y = floor + gdl_bits_float(0x3DCCCCCDu);
            if (P[1] - y < gdl_bits_float(0x3DCCCCCDu)) {
                moved = 1;
                e->pos[0] = 0.0f;
                e->pos[1] = 0.0f;
                e->pos[2] = 0.0f;
                P[1] = y;
                e->lifetime = 0.0f;
            }
        }

    resolve:
        /* ---- burst at the end of an area effect ---- */
        if (0.0f < e->param_a4 && (e->flags & 0x4020u) == 0 && e->end_time - gdl_bits_float(0x3D087A8Du) <= fx_now()) { /* 0.03332 */
            result = 1;
            if ((e->flags & 0x10000000u) != 0) {
                int32_t a = RandInt(6), b = RandInt(6), n, count;
                gaddr node;
                result = -2;
                n = RandInt(e->keep_owner >> 1);
                count = e->keep_owner - (e->keep_owner >> 2) + n;
                RandFloat(0.5f);
                node = MBNewNode(GVAR(gaddr, G_EFFECT_ROOT), F + 0x30, 1);
                {
                    gdl_guest_regs r = { { 0, node, gdl_fbits(e->param_a4), 0 } };
                    r.stack[0] = (uint32_t)count;
                    r.stack[1] = GPTR(uint32_t, T_PARTICLE_COLOURS)[a];
                    r.stack[2] = GPTR(uint32_t, T_PARTICLE_COLOURS)[b];
                    r.stack[3] = 0xFF000000u;
                    r.stack[4] = 0x3C23D70Au; /* 0.01 */
                    r.stack[5] = 0x3E19999Au; /* 0.15 */
                    r.stack_words = 6;
                    /* the seventh word, 0.07 at sp+0x28: the call runs at the frame */
                    gdl_guest_stack_restore(F);
                    GVAR(uint32_t, F + 0x28) = 0x3D8F5C29u;
                    gdl_guest_call(FN_PSYS_START, &r);
                }
            }
        }
        if (result == -1 && e->sound > 0 && !(e->param_a4 <= 0.0f))
            result = 1;
        if (0.0f < gdl_bits_float(e->word_5c) && !(gdl_bits_float(e->word_5c) <= fx_now()))
            result = 0; /* impacts are ignored until then */
        if (result < 0) {
            e->atree.anim.looping = 0;
            e->end_time = fx_now();
        } else if (result != 0) {
            int32_t next;
            /* ---- impact ---- */
            if (world_sound != 0)
                fx_call(FN_SOUND_WORLD_HIT, F + 0xB0, 0, 0, 0, 0, 0, 0, 0);
            else {
                int32_t snd = result == 1 ? e->user_bc : e->user_b8;
                if (snd != 0)
                    fx_call(FN_SOUND_AT, (uint32_t)snd, F + 0xB0, 0, 0, 0, 0, 0, 0);
            }
            next = e->sound;
            if (next <= 0 && result == 1) {
                next = GPTR(int32_t, T_EFFECT_SPARK)[e->mode & 0xFu];
                e->flags &= 0xFFFFFFF0u;
            }
            if ((uint32_t)(next - 1) < 0x91u) {
                EffectSetDef(id, next, e->param_a4 <= 0.0f ? 0 : 0x880);
                EffectReset(id);
                MBNodeWorldMatrix(e->node, M, NULL);
                if (e->param_9c != 1.0f) {
                    MBNodeSetFlags(e->node, 8, 0);
                    GPTR(MBNode, e->node)->scale[0] = e->param_9c;
                    GPTR(MBNode, e->node)->scale[1] = e->param_9c;
                    GPTR(MBNode, e->node)->scale[2] = e->param_9c;
                }
                if ((e->mode & 0x4000000u) != 0 && e->param_64 == 0.0f)
                    e->param_64 = 20.0f;
                if (0.0f < e->param_64) {
                    float now = fx_now(), t = now + e->param_64;
                    e->atree.anim.looping = 0;
                    e->flags = (e->flags & 0xFE7DF9F9u) | 0x100000u;
                    e->end_time = t;
                    e->duration = t - now;
                } else {
                    float t = fx_anim_end(e);
                    float d = t - fx_now();
                    e->atree.anim.looping = 0;
                    e->end_time = t;
                    e->duration = d;
                    if (0.0f < e->param_a4) {
                        /* the impact becomes an area that grows and ends */
                        uint32_t f = e->flags & 0xF67CF9FBu;
                        e->flags = f;
                        if ((e->mode & 0x200u) == 0)
                            e->flags = f & 0xFFFFFFFDu;
                        f = e->flags;
                        e->flags = f | 0x28u;
                        if (e->param_a8 == 0)
                            e->flags = f | 0x29u;
                        if (e->scale_node != 0) {
                            MBRemoveNode(e->scale_node, 1);
                            gdl_call_i4(FN_COLARC_RELEASE, (uint32_t)id, 0, 0, 0);
                        }
                    } else
                        e->flags &= 0xFFFFFFF0u;
                }
                if ((e->flags & 0x300000u) != 0) {
                    M[9] = P[0];
                    M[10] = P[1];
                    M[11] = P[2];
                    EffectSnapToFloor(id, F + 0x30);
                    P[0] = M[9];
                    P[1] = M[10];
                    P[2] = M[11];
                    moved = 1;
                }
                if ((e->flags & 0x4000000u) != 0) {
                    BossSpawnGuards(F + 0x30);
                    e->flags = (e->flags & 0xFBFFFFFFu) | 0x400u;
                }
            } else {
                e->atree.anim.looping = 0;
                e->end_time = fx_now();
            }
        }

        /* ---- end of the effect's time ---- */
        if (e->end_time - gdl_bits_float(0x3D087A8Du) <= fx_now()) { /* 0.03332 */
            int32_t chain = e->spin_a;
            if ((e->flags & EFFECT_SPIN) == 0 || !((uint32_t)(chain - 1) < 0x91u)) {
                if ((e->flags & 0x2000000u) != 0)
                    ItemAddByName(3, 0, STR_BOSSGEN_FX, F + 0x30);
                if ((e->flags & 0x4000000u) != 0)
                    BossSpawnGuards(F + 0x30);
                EffectFree((uint32_t)id);
                continue;
            }
            /* chained definition */
            EffectSetDef(id, chain, 0);
            if (0.0f < e->spin_rate)
                e->end_time = fx_now() + e->spin_rate;
            else
                e->end_time = fx_anim_end(e);
            e->duration = e->end_time - fx_now();
            if (e->spin_b > 0) {
                e->spin_a = e->spin_b;
                e->spin_b = 0;
                e->spin_rate = 0.0f;
            } else {
                e->param_a4 = 0.0f;
                e->flags &= ~EFFECT_SPIN;
            }
            e->atree.anim.looping = 1;
        }
        if (e->atree.root != 0)
            AtreeUpdate(gdl_guest(&e->atree), 0, 0);
        if (moved != 0) {
            MBNode *n;
            M[9] = P[0];
            M[10] = P[1];
            M[11] = P[2];
            MatCopy3x4(M, GPTR(MBNode, e->node)->matrix);
            n = GPTR(MBNode, e->node);
            MBMatrixToNodeSpace(n->matrix, n->parent);
        }
    }
    gdl_guest_frame_release();
}

/* 0x80074530
 * Start an effect from an atree set in a new slot: the node goes under the
 * effect root (or layer 0 for build flag 0x2000) at `pos`.  A positive
 * duration plays the animation looped for that time; otherwise one pass of
 * the first sequence (30 frames when it has none, looped).  Returns the slot
 * or -1 (the slot then stays taken with no node). */
int32_t EffectCreate(gaddr tree, gaddr pos, float duration, uint32_t flags, uint32_t build_flags)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    int32_t id;
    Effect *e;
    gaddr node;

    if (tree == 0)
        return -1;
    id = EffectAlloc();
    e = EffectAt(id);
    e->atree.root = atree_build(tree, e, build_flags);
    node = MBNewNode((build_flags & EFFECT_BUILD_IN_LAYER) ? GVAR(gaddr, G_MB_LAYER_0) : GVAR(gaddr, G_EFFECT_ROOT),
                     G_MAT3_IDENTITY, 1);
    e->node = node;
    if (node == 0)
        return -1;
    MBNodeReparent(root_mbnode(e), node);
    if (0.0f < duration) {
        e->end_time = GVAR(float, G_ANIM_TIME) + duration;
        e->atree.anim.looping = 1;
    } else {
        int32_t frames = GPTR(AnimSeq, e->atree.anim.seqs)->frames;
        if (frames == 0) {
            frames = 30;
            e->atree.anim.looping = 1;
        }
        e->end_time = (float)frames * (float)GPTR(AnimSeq, e->atree.anim.seqs)->fps * gdl_bits_float(0x3A91A2AAu) /* 1/900 */
                      + GVAR(float, G_ANIM_TIME);
    }
    if (flags & EFFECT_ONE_SHOT)
        e->atree.anim.looping = 0;
    e->flags = flags;
    e->duration = e->end_time - GVAR(float, G_ANIM_TIME);
    if (pos != 0) {
        const float *p = GPTR(const float, pos);
        GPTR(MBNode, e->node)->matrix[9] = p[0];
        GPTR(MBNode, e->node)->matrix[10] = p[1];
        GPTR(MBNode, e->node)->matrix[11] = p[2];
    }
    return id;
}

/* 0x800746F0
 * Start effect definition `type` (0..0x91) at `pos`.  Returns the slot or -1. */
int32_t EffectStart(uint32_t type, gaddr pos, float duration, uint32_t flags, uint32_t build_flags)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    const EffectDef *def;
    int32_t id;

    if (!(type < EFFECT_DEFS)) {
        debug_printf(STR_BAD_EFFECT_TYPE, type);
        return -1;
    }
    def = EffectDefAt((int32_t)type);
    if (def->tree == 0)
        return -1;
    id = EffectCreate(def->tree, pos, duration, flags, build_flags);
    if (id >= 0) {
        Effect *e = EffectAt(id);
        MBNodeSetDepthBias(e->node, (int16_t)def->depth_bias, 1);
        MBNodeSetTransparency(e->node, (int16_t)def->transparency, 1);
        e->type = (int32_t)type;
    }
    return id;
}

/* 0x800747D8
 * Scale the node of an effect (the id is not checked). */
void EffectSetScale(int32_t id, float sx, float sy, float sz)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    Effect *e = EffectAt(id);

    if (e->node == 0)
        return;
    MBNodeSetFlags(e->node, 8, 0);
    GPTR(MBNode, e->node)->scale[0] = sx;
    GPTR(MBNode, e->node)->scale[1] = sy;
    GPTR(MBNode, e->node)->scale[2] = sz;
}

/* 0x80074864
 * Start the hit (or, `dying`, the death) effect of weapon element `element`
 * on a target: trees (kinds 11 and 21) at half `scale`, kinds 26 and 5 and
 * every target when blood is off with the plain effects at scale 1, others
 * with the blood effects at half `scale`.  The depth bias is scaled too; the
 * original takes it from definition `element` instead of the started type
 * (kept). */
/* Registers the original holds at the scaled depth-bias instructions of EffectStartHit (0x800749AC CVT.S.W,
 * 0x800749BC MADD.S, 0x800749C0 TRUNC.W.S): published before an enabled cause traps there. */
static void effect_hit_publish(int32_t id, uint32_t idx, uint32_t f0)
{
    gdl_guest_gpr_out_set(1u, 0x3F000000u);                                              /* AT: LUI 0.5 */
    gdl_guest_gpr_out_set(2u, (uint64_t)(int64_t)(int32_t)(G_EFFECT_DEFS + idx * 0xCu)); /* V0 */
    gdl_guest_gpr_out_set(3u, (uint64_t)(int64_t)(int32_t)G_EFFECT_DEFS);                /* V1 */
    gdl_guest_gpr_out_set(4u, (uint64_t)(int64_t)(int32_t)EffectAt(id)->node);          /* A0: LW (s0) */
    gdl_guest_gpr_out_set(6u, 1u);                                                       /* A2 */
    gdl_guest_gpr_out_set(16u, (uint64_t)(int64_t)(int32_t)(G_EFFECTS + (uint32_t)id * 0xD8u));
    gdl_guest_gpr_out_set(17u, (uint64_t)(int64_t)id);
    gdl_guest_gpr_out_set(18u, idx);
    gdl_guest_fpr_out_set(0u, (gdl_guest_fpr_read64(0u) & UINT64_C(0xFFFFFFFF00000000)) | f0);
    if (gdl_guest_cp0_read32(12u) & 0x04000000u) /* f1 is its own lane only with FR=1 */
        gdl_guest_fpr_out_set(1u, (gdl_guest_fpr_read64(1u) & UINT64_C(0xFFFFFFFF00000000)) | 0x3F000000u);
}
static int effect_fp_enabled(uint32_t causes)
{
    const uint32_t e = gdl_guest_fcr31_read32();
    return (causes & ((((e >> 11) & 1u) ? GDL_FP_INVALID : 0u) | (((e >> 10) & 1u) ? GDL_FP_DIVZERO : 0u) |
                      (((e >> 9) & 1u) ? GDL_FP_OVERFLOW : 0u))) != 0u;
}
/* TRUNC.W.S: a NaN or a value outside int32 is Invalid (result 0x7FFFFFFF when not trapping) */
static int32_t effect_trunc_w(float x, int *invalid)
{
    *invalid = x != x || x >= 2147483648.0f || x < -2147483648.0f;
    return *invalid ? 0x7FFFFFFF : (int32_t)x;
}

int32_t EffectStartHit(gaddr pos, uint32_t element, int32_t dying, int32_t target_kind, float scale)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    uint32_t idx = element & 0xF;
    gaddr table;
    float s;
    int32_t id;

    if (target_kind == 11 || target_kind == 21) {
        table = dying != 0 ? T_EFFECT_TREE_DIE : T_EFFECT_TREE_HIT;
        s = scale * 0.5f;
    } else if (target_kind == 26 || target_kind == 5 || GVAR(int32_t, G_NO_BLOOD) != 0) {
        table = dying != 0 ? T_EFFECT_DIE : T_EFFECT_HIT;
        s = 1.0f;
    } else {
        table = dying != 0 ? T_EFFECT_BLOOD_DIE : T_EFFECT_BLOOD_HIT;
        s = scale * 0.5f;
    }
    id = EffectStart(GPTR(uint32_t, table)[idx], pos, 0.0f, 0, 0x880);
    if (id >= 0) {
        EffectSetScale(id, s, s, s);
        /* (float)depth_bias * s + 0.5, truncated: three FP instructions under the precise FP contract */
        const float bias = (float)EffectDefAt((int32_t)idx)->depth_bias;   /* CVT.S.W: exact or Inexact only */
        gdl_guest_fp_instruction(0u, 0x800749ACu);
        const unsigned csr = _mm_getcsr();
        _mm_setcsr(csr & ~0x3Fu);
        const float rounded = pfp_add_op(pfp_mul_op(bias, s), 0.5f);         /* MADD.S: product rounded first */
        const unsigned flags = _mm_getcsr() & 0x3Fu;
        _mm_setcsr(csr);
        uint32_t causes = pfp_causes_of(flags) | ((pfp_is_nan(bias) || pfp_is_nan(s)) ? GDL_FP_INVALID : 0u);
        if (effect_fp_enabled(causes))
            effect_hit_publish(id, idx, gdl_fbits(bias));
        gdl_guest_fp_instruction(causes, 0x800749BCu);
        int invalid;
        const int32_t truncated = effect_trunc_w(rounded, &invalid);
        causes = invalid ? GDL_FP_INVALID : 0u;
        if (effect_fp_enabled(causes))
            effect_hit_publish(id, idx, gdl_fbits(rounded));
        gdl_guest_fp_instruction(causes, 0x800749C0u);
        MBNodeSetDepthBias(EffectAt(id)->node, (int16_t)truncated, 1);
    }
    return id;
}

/* 0x800749EC
 * Start the plain hit (or death) effect of an element. */
int32_t EffectStartHitPlain(gaddr pos, uint32_t element, int32_t dying)
{
    gaddr table = dying != 0 ? T_EFFECT_DIE : T_EFFECT_HIT;

    return EffectStart(GPTR(uint32_t, table)[element & 0xF], pos, 0.0f, 0, 0x880);
}

/* 0x80074A4C
 * Start the hit (or death) effect of an element: blood unless blood is off. */
int32_t EffectStartHitBlood(gaddr pos, uint32_t element, int32_t dying)
{
    gaddr table;

    if (GVAR(int32_t, G_NO_BLOOD) != 0)
        table = dying != 0 ? T_EFFECT_DIE : T_EFFECT_HIT;
    else
        table = dying != 0 ? T_EFFECT_BLOOD_DIE : T_EFFECT_BLOOD_HIT;
    return EffectStart(GPTR(uint32_t, table)[element & 0xF], pos, 0.0f, 0, 0x880);
}

/* 0x80074AE4
 * Start the spark effect of an element and play sound 5 there. */
int32_t EffectStartSpark(gaddr pos, uint32_t element)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    int32_t id = EffectStart(GPTR(uint32_t, T_EFFECT_SPARK)[element & 0xF], pos, 0.0f, 0, 0x880);

    gdl_call_i4(FN_SOUND_AT, 5, pos, 0, 0);
    return id;
}

/* 0x80074B48
 * Move an effect node under `parent`; the atree root node gets flag 0x10. */
void EffectSetParent(int32_t id, gaddr parent)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    Effect *e;

    if (id < 0)
        return;
    e = EffectAt(id);
    MBNodeReparent(e->node, parent);
    if (e->atree.root != 0)
        MBNodeSetFlags(root_mbnode(e), 0x10, 0);
}

/* 0x80074BA8
 * Set the rotation (3x3) and/or the position of an effect node. */
void EffectSetTransform(int32_t id, gaddr rotation, gaddr pos)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    Effect *e;

    if (id < 0)
        return;
    e = EffectAt(id);
    if (rotation != 0)
        MatCopy3x3(GPTR(const float, rotation), GPTR(MBNode, e->node)->matrix);
    if (pos != 0) {
        const float *p = GPTR(const float, pos);
        GPTR(MBNode, e->node)->matrix[9] = p[0];
        GPTR(MBNode, e->node)->matrix[10] = p[1];
        GPTR(MBNode, e->node)->matrix[11] = p[2];
    }
}

/* 0x80074C38
 * Set the sound word and the two user words of an effect. */
void EffectSetSoundUser(int32_t id, int32_t sound, uint32_t user_b8, uint32_t user_bc)
{
    Effect *e;

    if (id < 0)
        return;
    e = EffectAt(id);
    e->sound = (int16_t)sound;
    e->user_b8 = user_b8;
    e->user_bc = user_bc;
}
