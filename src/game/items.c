/* Items: object files, item table, placement and the per-frame helpers of
 * module items (0x8003A6B0 .. 0x8003D6D4). */
#include "gdl_fp.h"
#include "game/world.h" /* world module called as C (harness owner round 5) */
#include "items.h"
#include "rt_movie.h" /* BossLocatorAdd */
#include "texmod.h" /* texmod module called as C (harness owner round 5) */
#include "collision.h"
#include "anim.h"
#include "engine/mb_core.h" /* MBSetObject, MBNewObjectNode */
#include "engine/mb_tree.h"
#include "math/gdl_math.h"
#include "gdl_guest_fp_ops.h" /* ItemSnapToFloor ADD.S reports at its raw PC */
#include "libc/gdl_libc.h"
#include "libm/gdl_libm.h"
#include "os/gdl_os.h"

static gaddr level_header_word(uint32_t off) { return GVAR(gaddr, G_LEVEL_HEADER + off); }
static Item *item_slot(int32_t index) { return ItemAt(GVAR(gaddr, G_ITEMS) + (uint32_t)index * ITEM_STRIDE); }

static void debug_printf3(gaddr fmt, uint32_t a1, uint32_t a2, uint32_t a3)
{
    gdl_call_i4(FN_DEBUG_PRINTF_I, fmt, a1, a2, a3);
}
/* DebugPrintf with a fifth argument word on the stack */
static void debug_printf4(gaddr fmt, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t s0)
{
    gdl_guest_regs r = { { fmt, a1, a2, a3 } };
    r.stack[0] = s0;
    gdl_guest_call(FN_DEBUG_PRINTF_I, &r);
}
static void sprintf2(gaddr buf, gaddr fmt, uint32_t a2, uint32_t a3)
{
    gdl_call_i4(FN_SPRINTF, buf, fmt, a2, a3);
}
/* world_Anim_e708: load an atree file, store it through tree_out, return its texture-animation set */
static int32_t atree_file_load(gaddr name, gaddr tree_out)
{
    return (int32_t)gdl_call_i4(FN_ATREE_FILE_LOAD, name, tree_out, 0, 0xFFFFFFFFu);
}

/* 0x8003A6B0
 * Load the item object files: the common set "items/<dir>" when no level is
 * running yet, and the level set "items/level<dir>" when the level has an
 * objects.rom. */
void ItemLoadFiles(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    if (GVAR(int32_t, G_LEVEL_STATE) < 0) {
        sprintf2(G_ITEM_PATH, STR_ITEMS_FMT, gdl_call_i4(FN_ITEM_DIR_COMMON, 0, 0, 0, 0), 0);
        GVAR(int32_t, G_ITEMS_TEXMOD_COMMON) = atree_file_load(G_ITEM_PATH, G_ITEMS_TREE_COMMON);
    }
    sprintf2(G_ITEM_PATH, STR_ITEMS_LEVEL_FMT, gdl_call_i4(FN_ITEM_DIR_LEVEL, 0, 0, 0, 0), 0);
    if (gdl_call_i4(FN_FILE_EXISTS, G_ITEM_PATH, STR_OBJECTS_ROM, 0, 0) != 0)
        GVAR(int32_t, G_ITEMS_TEXMOD_LEVEL) = atree_file_load(G_ITEM_PATH, G_ITEMS_TREE_LEVEL);
}

/* 0x8003A770
 * Register the texture scrolls of the two item files. */
void ItemFilesTexmodsAdd(void)
{
    if (GVAR(gaddr, G_ITEMS_TREE_COMMON) != 0)
        TexmodAddScroll(GVAR(gaddr, G_ITEMS_TREE_COMMON), GVAR(int32_t, G_ITEMS_TEXMOD_COMMON));
    if (GVAR(gaddr, G_ITEMS_TREE_LEVEL) != 0)
        TexmodAddScroll(GVAR(gaddr, G_ITEMS_TREE_LEVEL), GVAR(int32_t, G_ITEMS_TEXMOD_LEVEL));
}

/* 0x8003A7B8
 * Load the "weapons" file once. */
void ItemLoadWeapons(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    if (GVAR(int32_t, G_WEAPONS_TEXMOD) < 0)
        GVAR(int32_t, G_WEAPONS_TEXMOD) = atree_file_load(STR_WEAPONS, G_WEAPONS_TREE);
}

/* 0x8003A800
 * Load the power-up file once; a null name means "powerups". */
void ItemLoadPowerups(gaddr name)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    if (name == 0)
        name = STR_POWERUPS;
    if (GVAR(int32_t, G_POWERUPS_TEXMOD) < 0)
        GVAR(int32_t, G_POWERUPS_TEXMOD) = atree_file_load(name, G_POWERUPS_TREE);
}

/* 0x8003A84C
 * Register the texture scrolls of the weapon and power-up files, then let
 * each of the four players set up its weapon. */
void ItemWeaponTexmodsAdd(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    int32_t player;

    if (GVAR(gaddr, G_WEAPONS_TREE) != 0)
        TexmodAddScroll(GVAR(gaddr, G_WEAPONS_TREE), GVAR(int32_t, G_WEAPONS_TEXMOD));
    if (GVAR(gaddr, G_POWERUPS_TREE) != 0)
        TexmodAddScroll(GVAR(gaddr, G_POWERUPS_TREE), GVAR(int32_t, G_POWERUPS_TEXMOD));
    for (player = 0; player < 4; player++)
        gdl_call_i4(FN_PLAYER_WEAPON_INIT, (uint32_t)player, 0, 0, 0);
}

/* 0x8003A8B8
 * Item random number: (seed / 32 + salt) modulo range (0 for range 0); the
 * seed moves on by 439 when advance is set.  Unsigned arithmetic. */
uint32_t ItemRandom(uint32_t salt, uint32_t range, int32_t advance)
{
    uint32_t r = 0;

    if (range != 0)
        r = ((GVAR(uint32_t, G_ITEM_SEED) >> 5) + salt) % range;
    if (advance != 0)
        GVAR(uint32_t, G_ITEM_SEED) = GVAR(uint32_t, G_ITEM_SEED) + 0x1B7;
    return r;
}

/* 0x8003A904
 * Match every item definition of the level against the loaded files (common
 * items first, then power-ups, then the level file), remember the death-icon
 * definition and the chest and death-icon trees, and create the four player
 * nodes and their "SEETHRU" nodes. */
void ItemBindDefinitionTrees(void)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr defs = level_header_word(LH_ITEM_DEFS);
    int32_t count = GVAR(int32_t, G_LEVEL_HEADER + LH_DEF_COUNT);
    int32_t i;

    GVAR(gaddr, G_DEATH_ICON_DEF) = 0;
    GVAR(gaddr, G_CHEST_TREE) = 0;
    GVAR(gaddr, G_DEATH_ICON_TREE) = 0;
    if (GVAR(gaddr, G_ITEMS_TREE_COMMON) != 0 || GVAR(gaddr, G_ITEMS_TREE_LEVEL) != 0 || GVAR(gaddr, G_POWERUPS_TREE) != 0) {
        for (i = 0; i < count; i++) {
            gaddr d = defs + (uint32_t)i * ITEMDEF_STRIDE;
            ItemDef *def = ItemDefAt(d);
            gaddr name = d + 0x28;

            def->tree = 0;
            if (GVAR(gaddr, G_ITEMS_TREE_COMMON) != 0)
                def->tree = AtreeMatch(GVAR(gaddr, G_ITEMS_TREE_COMMON), name, 0);
            if (def->tree == 0) {
                if (GVAR(gaddr, G_POWERUPS_TREE) != 0) {
                    def->tree = AtreeMatch(GVAR(gaddr, G_POWERUPS_TREE), name, 0);
                    if (def->tree != 0)
                        goto matched;
                }
                if (GVAR(gaddr, G_ITEMS_TREE_LEVEL) != 0)
                    def->tree = AtreeMatch(GVAR(gaddr, G_ITEMS_TREE_LEVEL), name, 0);
            }
        matched:
            if (def->type == 2 && def->subtype == 0x2F)
                GVAR(gaddr, G_DEATH_ICON_DEF) = d;
        }
        if (GVAR(gaddr, G_ITEMS_TREE_COMMON) != 0) {
            GVAR(gaddr, G_CHEST_TREE) = AtreeMatch(GVAR(gaddr, G_ITEMS_TREE_COMMON), STR_CHESTSG, 0);
            GVAR(gaddr, G_DEATH_ICON_TREE) = AtreeMatch(GVAR(gaddr, G_POWERUPS_TREE), STR_DEATH_ICON, 0);
        }
    }
    for (i = 0; i < 4; i++) {
        gaddr node;

        GPTR(gaddr, G_PLAYER_HELD_FROM)[i] = MBNewNode(GVAR(gaddr, G_ITEM_ROOT_NODE), 0, 0xB);
        GPTR(int32_t, G_PLAYER_ITEM_A)[i] = 0;
        GVAR(int32_t, G_PLAYER_ITEM_B + (uint32_t)i * 0x48u) = 0;
        node = gdl_call_i4(FN_MB_NEW_GROUP_NODE_I, STR_SEETHRU, 0, GVAR(gaddr, G_ITEM_ROOT_NODE), 0x04200000u);
        GPTR(gaddr, G_PLAYER_SEETHRU)[i] = node;
        MBNodeSetFlags(node, 1, 0);
        GPTR(MBNode, GPTR(gaddr, G_PLAYER_SEETHRU)[i])->depth_bias = -800;
        GPTR(int32_t, G_PLAYER_ITEM_C)[i] = 0;
        GPTR(int32_t, G_PLAYER_ITEM_D)[i] = 0;
    }
}

/* 0x8003AB5C
 * Build the matrix of a transmitter record (angles at src+0x10, position at
 * src+4): kind 0 stands on the floor (0.5 above it).  With `turn` the
 * angles, turned half round about y, are also stored at `angles` and the
 * matrix is rebuilt from them.  node_mode 1 or 2 creates the marker node
 * of the kind (2: flag 2 set).  Returns the node or 0. */
gaddr TransmitterSetup(int32_t kind, int32_t node_mode, int32_t turn, gaddr src, gaddr angles, gaddr matrix)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    const float *s = GPTR(const float, src);
    float *m = GPTR(float, matrix);
    gaddr node = 0;

    MatFromAngles(m, GPTR(float, src + 0x10));
    m[9] = s[1];
    m[10] = s[2];
    m[11] = s[3];
    if (kind == 0) {
        m[10] = CollFloorHeight(matrix + 0x24, m[10], 0.2f, 0) + 0.5f;
    }
    if (turn != 0) {
        float *a = GPTR(float, angles);
        float y;

        a[0] = s[4];
        a[1] = s[5];
        y = s[5] + 3.14159274f;
        a[2] = s[6];
        a[1] = y;
        a[1] = AngleWrap(y);
        MatFromAngles(m, a);
    }
    if (node_mode != 0) {
        node = gdl_call_i4(FN_MB_NEW_GROUP_NODE_I, GVAR(gaddr, G_LOCATOR_MARKERS + (uint32_t)kind * 4u), matrix, 0, 0);
        GPTR(MBNode, node)->transparency = 100;
        if (node_mode == 2)
            GPTR(MBNode, node)->flags |= 2;
    }
    return node;
}

/* Copy a locator (transmitter-table record) to a 1-based transmitter entry. */
static gaddr transmitter_new(void)
{
    gaddr e;

    GVAR(int32_t, G_TRANSMITTER_COUNT) = GVAR(int32_t, G_TRANSMITTER_COUNT) + 1;
    if (!(GVAR(int32_t, G_TRANSMITTER_COUNT) < TRANSMITTER_MAX + 1))
        gdl_call_i4(FN_FATAL_ERROR_I, STR_TOO_MANY_TRANSMITTERS, TRANSMITTER_MAX, 0, 0);
    e = G_TRANSMITTERS + (uint32_t)GVAR(int32_t, G_TRANSMITTER_COUNT) * 0x1Cu;
    return e;
}

/* 0x8003ACB0
 * Read the locators of the level (level header +0x6C, 0x1C bytes each:
 * u16 type, s16 parameter, position, angles) into the tables: types 1-4
 * transmitters (1 and 3 are also remembered as the special ones), 5
 * milestones, 6 a boss locator (skipped in game state 0x400A), 7 a fixed
 * point, 8 lookouts.  Markers are shown when the debug switches ask for
 * them; an unknown type is reported and gets a marker of kind 3. */
void TransmitterAdd(void)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr loc = level_header_word(0x6C);
    int32_t count = GVAR(int32_t, G_LEVEL_HEADER + 0x78);
    gaddr mark = gdl_guest_stack_save();
    gaddr angles = gdl_guest_alloca(12);
    gaddr matrix = gdl_guest_alloca(0x30);
    int32_t i, k;

    GVAR(int32_t, G_MILESTONE_COUNT) = 0;
    GVAR(int32_t, G_TRANSMITTER_COUNT) = 0;
    GVAR(gaddr, G_TRANSMITTER_A) = 0;
    GVAR(gaddr, G_TRANSMITTER_B) = 0;
    GVAR(int32_t, G_TRANSMITTER_ALL) = 0;
    GVAR(int32_t, G_LOOKOUT_COUNT) = 0;
    for (k = LOOKOUT_MAX - 1; k >= 0; k--)
        GPTR(Lookout, G_LOOKOUTS)[k].param = -1;

    for (i = 0; i < count; i++, loc += 0x1C) {
        const float *l = GPTR(const float, loc);
        uint16_t type = GVAR(uint16_t, loc);
        int32_t marker = 0, special = 0;

        switch ((int16_t)(type - 1)) {
        case 0: /* type 1 */
            special = 1;
            /* fall through */
        case 1: { /* type 2 */
            Transmitter *t;
            float y;

            if (GVAR(int32_t, G_LOCATOR_DEBUG) == 0 && GVAR(int32_t, G_SHOW_TRANSMITTERS) != 0)
                marker = 1;
            t = GPTR(Transmitter, transmitter_new());
            t->pos[0] = l[1];
            t->pos[1] = l[2];
            t->pos[2] = l[3];
            t->angles[0] = l[4];
            t->angles[1] = l[5];
            y = l[5] + 3.14159274f;
            t->angles[2] = l[6];
            t->angles[1] = y;
            t->angles[1] = AngleWrap(y);
            GVAR(int32_t, G_TRANSMITTER_ALL) = GVAR(int32_t, G_TRANSMITTER_ALL) + 1;
            t->kind = 0;
            if (special)
                GVAR(gaddr, G_TRANSMITTER_A) = gdl_guest(t);
            t->active = 1;
            TransmitterSetup(1, marker, 1, loc, angles, matrix);
            break;
        }
        case 2: /* type 3 */
            special = 1;
            /* fall through */
        case 3: { /* type 4 */
            Transmitter *t;

            if (GVAR(int32_t, G_LOCATOR_DEBUG) == 1 && GVAR(int32_t, G_SHOW_TRANSMITTERS) != 0)
                marker = 1;
            t = GPTR(Transmitter, transmitter_new());
            t->pos[0] = l[1];
            t->pos[1] = l[2];
            t->pos[2] = l[3];
            t->angles[0] = l[4];
            t->angles[1] = l[5];
            {
                float x = t->angles[0], z = l[6];

                t->kind = 1;
                t->angles[0] = -x;
                t->angles[2] = z;
            }
            if (special)
                GVAR(gaddr, G_TRANSMITTER_B) = gdl_guest(t);
            t->active = 1;
            TransmitterSetup(1, marker, 1, loc, angles, matrix);
            break;
        }
        case 4: { /* type 5: milestone */
            Milestone *m;
            gaddr node;

            marker = GVAR(int32_t, G_MARKERS_SHOW) != 0 ? 1 : 2;
            GVAR(int32_t, G_MILESTONE_COUNT) = GVAR(int32_t, G_MILESTONE_COUNT) + 1;
            if (!(GVAR(int32_t, G_MILESTONE_COUNT) < MILESTONE_MAX + 1))
                gdl_call_i4(FN_FATAL_ERROR_I, STR_TOO_MANY_MILESTONES, MILESTONE_MAX, 0, 0);
            node = TransmitterSetup(0, marker, 1, loc, angles, matrix);
            m = GPTR(Milestone, G_MILESTONES + (uint32_t)(GVAR(int32_t, G_MILESTONE_COUNT) - 1) * 0x50u);
            m->node = node;
            MatCopy3x4(GPTR(const float, matrix), m->matrix);
            m = GPTR(Milestone, G_MILESTONES + (uint32_t)(GVAR(int32_t, G_MILESTONE_COUNT) - 1) * 0x50u);
            {
                float x = m->matrix[9], y = m->matrix[10], z = m->matrix[11];

                m->active = 1;
                m->pos_copy[0][0] = x;
                m->pos_copy[0][1] = y;
                m->pos_copy[0][2] = z;
                m->pos_copy[1][0] = x;
                m->pos_copy[1][1] = y;
                m->pos_copy[1][2] = z;
            }
            break;
        }
        case 5: { /* type 6: boss locator */
            float *mat;

            if (GVAR(int32_t, G_GAME_STATE) == 0x400A)
                break;
            mat = GPTR(float, matrix);
            MatFromAngles(mat, l + 4);
            mat[9] = l[1];
            mat[10] = l[2];
            mat[11] = l[3];
            BossLocatorAdd(matrix);
            break;
        }
        case 6: /* type 7 */
            GPTR(float, G_LOCATOR7_POS_A)[0] = l[1];
            GPTR(float, G_LOCATOR7_POS_A)[1] = l[2];
            GPTR(float, G_LOCATOR7_POS_A)[2] = l[3];
            GPTR(float, G_LOCATOR7_POS_B)[0] = l[1];
            GPTR(float, G_LOCATOR7_POS_B)[1] = l[2];
            GPTR(float, G_LOCATOR7_POS_B)[2] = l[3];
            GVAR(float, G_LOCATOR7_ANGLE) = l[5];
            break;
        case 7: { /* type 8: lookout */
            Lookout *o;
            gaddr node;
            int32_t n;

            if (GVAR(int32_t, G_MARKERS_SHOW) != 0)
                marker = 1;
            n = GVAR(int32_t, G_LOOKOUT_COUNT);
            if (!(n < LOOKOUT_MAX)) {
                debug_printf3(STR_TOO_MANY_LOOKOUTS, LOOKOUT_MAX, 0, 0);
                break;
            }
            GVAR(int32_t, G_LOOKOUT_COUNT) = n + 1;
            node = TransmitterSetup(2, marker, 1, loc, angles, matrix);
            o = GPTR(Lookout, G_LOOKOUTS + (uint32_t)(GVAR(int32_t, G_LOOKOUT_COUNT) - 1) * 0x54u);
            o->node = node;
            MatCopy3x4(GPTR(const float, matrix), o->matrix);
            o = GPTR(Lookout, G_LOOKOUTS + (uint32_t)(GVAR(int32_t, G_LOOKOUT_COUNT) - 1) * 0x54u);
            {
                float x = o->matrix[9], y = o->matrix[10], z = o->matrix[11];

                o->active = 1;
                o->pos_copy[0][0] = x;
                o->pos_copy[0][1] = y;
                o->pos_copy[0][2] = z;
                o->pos_copy[1][0] = x;
                o->pos_copy[1][1] = y;
                o->pos_copy[1][2] = z;
                o->param = GVAR(int16_t, loc + 2);
            }
            break;
        }
        default:
            debug_printf3(STR_BAD_LOCATOR, (uint32_t)(int32_t)(int16_t)type, 0, 0);
            TransmitterSetup(3, 1, 0, loc, angles, matrix);
            break;
        }
    }
    gdl_guest_stack_restore(mark);
}

/* 0x8003B28C
 * Keep the history of the last five milestones a player came near (within
 * 3.5 vertically and 4.5 across): the newest goes first unless it already is.
 * When G_MARKERS_SHOW is set, the milestones of player 0's history are shown,
 * those whose bit is set in G_FRAME_COUNT hidden. */
void ItemNearbyMilestones(gaddr player)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    int32_t *history = GPTR(int32_t, player + 0x910);
    gaddr mark = gdl_guest_stack_save();
    gaddr pos_g = gdl_guest_alloca(12);
    const float *pos;
    int32_t i, k;

    gdl_call_i4(FN_PLAYER_GET_POS, GVAR(uint32_t, player), pos_g, 0, 0);
    pos = GPTR(const float, pos_g);
    for (i = 0; i < GVAR(int32_t, G_MILESTONE_COUNT); i++) {
        const Milestone *ob = GPTR(const Milestone, G_MILESTONES + (uint32_t)i * 0x50u);
        float dx = pos[0] - ob->matrix[9];
        float dy = pos[1] - ob->matrix[10];
        float dz = pos[2] - ob->matrix[11];

        if (!(__builtin_fabsf(dy) < 3.5f))
            continue;
        if (!(ApproxLength2D(dx, dz) < 4.5f))
            continue;
        if (history[0] >= 0 && history[0] == i)
            continue;
        if (GVAR(int32_t, G_MARKERS_SHOW) != 0 && GVAR(int32_t, player) == 0) {
            for (k = 0; k < 5; k++) {
                int32_t idx = history[k];
                gaddr node;

                if (idx < 0)
                    continue;
                node = GVAR(gaddr, G_MILESTONES + (uint32_t)idx * 0x50u);
                if (node != 0)
                    MBNodeClearFlags(node, 2, 0);
            }
        }
        for (k = 4; k > 0; k--)
            history[k] = history[k - 1];
        history[0] = i;
    }
    if (GVAR(int32_t, G_MARKERS_SHOW) != 0 && GVAR(int32_t, player) == 0) {
        for (k = 0; k < 5; k++) {
            int32_t idx = history[k];
            gaddr node;

            if (idx < 0)
                continue;
            node = GVAR(gaddr, G_MILESTONES + (uint32_t)idx * 0x50u);
            if (node == 0)
                continue;
            if ((GVAR(int32_t, G_FRAME_COUNT) >> k) & 1)
                MBNodeClearFlags(node, 2, 0);
            else
                MBNodeSetFlags(node, 2, 0);
        }
    }
    gdl_guest_stack_restore(mark);
}

/* 0x8003B4BC
 * Position of milestone `index`. */
void MilestoneGetPos(int32_t index, float *out)
{
    const Milestone *ob = GPTR(const Milestone, G_MILESTONES + (uint32_t)index * 0x50u);

    out[0] = ob->matrix[9];
    out[1] = ob->matrix[10];
    out[2] = ob->matrix[11];
}

static int32_t find_object(gaddr name)
{
    return (int32_t)gdl_call_i4(FN_MBOX_FIND_OBJECT_I, name, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu);
}

/* 0x8003B4F0
 * Model index of an item object: the name itself, else the name with "L1"
 * appended, else with "L1ROOT".  The suffixes are appended to the caller's
 * buffer.  Negative when none exists. */
int32_t ItemFindModel(gaddr name)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    int32_t r = find_object(name);

    if (r >= 0)
        return r;
    gdl_strcat(GPTR(char, name), GPTR(const char, STR_SUFFIX_L1));
    r = find_object(name);
    if (r >= 0)
        return r;
    gdl_strcat(GPTR(char, name), GPTR(const char, STR_SUFFIX_ROOT));
    return find_object(name);
}

/* 0x8003B570
 * A count from a level parameter: 0 gives the fallback, a positive value
 * itself, a negative value -v a random value in [-v/2, -v/2 + -v). */
int32_t ItemSpread(int32_t value, int32_t fallback)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    int32_t n;

    if (value == 0)
        return fallback;
    if (value >= 0)
        return value;
    n = -value;
    return (n >> 1) + RandInt(n);
}

/* 0x8003B5B4
 * Generator model name: "GEN_SPECIAL<id>" for special kinds (below -1),
 * "GEN_<kind name><id>" otherwise; a buffer that says "BOSSGEN" is kept. */
void ItemGeneratorName(gaddr buf, gaddr item)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    const Item *it = ItemAt(item);

    if (gdl_strcasecmp(GPTR(const char, buf), GPTR(const char, STR_BOSSGEN)) == 0)
        return;
    if (it->u.gen.kind < -1) {
        sprintf2(buf, STR_GEN_SPECIAL, (uint32_t)(int32_t)it->u.trig.id, 0);
    } else {
        gaddr kind_name = gdl_call_i4(FN_GEN_KIND_NAME, (uint32_t)(int32_t)it->u.gen.kind, 0, 0, 0);
        sprintf2(buf, STR_GEN_KIND, kind_name, (uint32_t)(int32_t)ItemAt(item)->u.trig.id);
    }
}

/* 0x8003B63C
 * Bind a world object (wobj) to items.  A known wobj keeps its parameters
 * where they are set and only fills the ones still zero (a, b tenths and c);
 * its trigger type must agree (types 0x1B..0x1D count as one, 0x1B).  A new
 * wobj is appended (at most 150).  Returns the new index, or -1 for a known
 * wobj or one without a node. */
int32_t ItemWobjBind(gaddr wobj, uint32_t trigger, int32_t a, int32_t b, int32_t c)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    float fa = (float)a * 0.1f;
    float fb = (float)b * 0.1f;
    uint32_t type = trigger & 0xFF;
    gaddr *wobjs = GPTR(gaddr, G_WOBJS);
    float *wa = GPTR(float, G_WOBJ_A), *wb = GPTR(float, G_WOBJ_B), *wc = GPTR(float, G_WOBJ_C), *wd = GPTR(float, G_WOBJ_D);
    int32_t i;

    if (GVAR(gaddr, wobj + 0x28) == 0) {
        debug_printf3(STR_WOBJ_NO_NODE, wobj, 0, 0);
        return -1;
    }
    for (i = 0; i < GVAR(int32_t, G_WOBJ_COUNT); i++) {
        uint16_t old;
        uint32_t old_type;

        if (wobjs[i] != wobj)
            continue;
        old = GVAR(uint16_t, wobj + 0x14);
        old_type = old & 0xFF;
        if (old_type != type) {
            if (old_type - 0x1B < 3 && type - 0x1B < 3)
                GVAR(uint16_t, wobj + 0x14) = (uint16_t)((old & 0xFF00) | 0x1B);
            else
                debug_printf3(STR_WOBJ_TYPES_DIFFER, wobj, old_type, type);
        }
        if (wa[i] == 0.0f) {
            wa[i] = fa;
            wb[i] = fa;
        }
        if (wc[i] == 0.0f)
            wc[i] = fb;
        if (wd[i] == 0.0f)
            wd[i] = (float)c;
        return -1;
    }
    GVAR(int32_t, G_WOBJ_COUNT) = GVAR(int32_t, G_WOBJ_COUNT) + 1;
    if (!(GVAR(int32_t, G_WOBJ_COUNT) < 150))
        gdl_call_i4(FN_FATAL_ERROR_I, STR_TOO_MANY_WOBJS, 0, 0, 0);
    wobjs[i] = wobj;
    {
        /* SWXC1 $f20/$f20/$f22/$f0/$f1 at 0x8003B824..0x8003B854 (MIPS IV: fs in bits 15:11).  Until
         * 2026-11-26 the port, like MAME 0.289's mips3 interpreter, stored $f0 ((float)c) in all five
         * tables, so a lever lift's closed (A) and open (C) heights were equal and it never moved. */
        float node_y = GVAR(float, GVAR(gaddr, wobj + 0x28) + 0x64);

        wb[i] = fa;
        wa[i] = fa;
        wc[i] = fb;
        wd[i] = (float)c;
        GPTR(float, G_WOBJ_E)[i] = node_y;
    }
    GVAR(uint16_t, wobj + 0x14) = (uint16_t)trigger;
    return i;
}

/* raw word of a float matrix element, as the original passes it to DebugPrintf */
static uint32_t mword(gaddr matrix, uint32_t off) { return GVAR(uint32_t, matrix + off); }

/* 0x8003B898
 * Initialise item slot `item` from definition `def` (a random choice for
 * definitions of type -1, drawn with ItemRandom salted by the slot number)
 * and placement `placement` (0 for items made during play) at `matrix`:
 * class-specific fields, the animation tree or model and the node.  A
 * class-1 subtype-12 definition (an obelisk) is not created: the slot is
 * marked free. */
void ItemInit(gaddr item, gaddr placement, gaddr def, gaddr matrix)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    Item *it = ItemAt(item);
    const ItemPlacement *pl = GPTR(const ItemPlacement, placement);
    const float *m = GPTR(const float, matrix);
    gaddr mark = gdl_guest_stack_save();
    gaddr buf = gdl_guest_alloca(0x20);
    gaddr tree;
    int32_t type, subtype, use_tree = 1, players;

    while (ItemDefAt(def)->type == -1) {
        int32_t slot = (int32_t)((item - GVAR(gaddr, G_ITEMS)) * 0x684BDA13u) >> 3;
        uint32_t r = ItemRandom((uint32_t)slot, (uint32_t)ItemDefAt(def)->subtype, 1);
        int16_t choice = GVAR(int16_t, def + 8 + r * 2);

        def = level_header_word(LH_ITEM_DEFS) + (uint32_t)(int32_t)choice * ITEMDEF_STRIDE;
    }
    type = ItemDefAt(def)->type;
    subtype = ItemDefAt(def)->subtype;
    if (type == 1 && subtype == 12) {
        debug_printf3(STR_OBELISK_AT, mword(matrix, 0x24), mword(matrix, 0x28), mword(matrix, 0x2C));
        it->flags = ITEM_FREE;
        gdl_guest_stack_restore(mark);
        return;
    }
    if (type == 1 && subtype == 14)
        debug_printf3(STR_SCROLL_AT, mword(matrix, 0x24), mword(matrix, 0x28), mword(matrix, 0x2C));
    it->def = def;
    {
        const ItemDef *d = ItemDefAt(def);
        float r, sum;

        it->offset[0] = d->offset[0];
        it->offset[1] = d->offset[1];
        it->offset[2] = d->offset[2];
        it->offset[1] = d->offset[1] + 1.0f;
        if (d->size_z < d->size_x)
            r = d->size_x + d->size_x;
        else
            r = d->size_z + d->size_z;
        sum = __builtin_fabsf(it->offset[0]) + __builtin_fabsf(it->offset[2]);
        it->radius = r;
        it->value_38 = 0;
        if (sum < 0.01f)
            it->value_38 = 2;
    }
    it->value_a8 = placement != 0 ? (int16_t)pl->value_04 : -1;
    it->value_aa = placement != 0 ? (int16_t)pl->value_06 : 0;
    it->timer = 0;
    it->value_b0[0] = 0;
    it->value_b0[1] = 0;
    it->value_b0[2] = 0;
    it->flags = ItemDefAt(def)->item_flags;
    it->min_players = placement != 0 ? (int8_t)pl->value_02 : 0;
    if (placement != 0 && (pl->place_flags & 1) != 0)
        it->flags |= 0x40;
    it->value_b6 = 0;
    it->value_b3 = -1;

    /* number of players the item is meant for */
    if ((uint32_t)(type - 3) < 2 || type == 8) {
        int32_t n = GVAR(int32_t, G_ACTIVE_PLAYERS);

        if (n <= 0)
            players = 1;
        else
            players = (4 < n) ? 4 : n;
    } else {
        players = GVAR(int32_t, G_PLAYER_COUNT);
    }
    {
        int32_t forced = GVAR(int32_t, G_FORCED_PLAYERS);

        if (forced == 0)
            it->value_b5 = players < it->min_players;
        else
            it->value_b5 = (it->min_players ^ (forced + 1)) != 0;
    }

    tree = ItemDefAt(def)->tree;
    if (placement != 0 && pl->name[0] != 0)
        gdl_strncpy(GPTR(char, buf), pl->name, 0x10);
    else
        gdl_strcpy(GPTR(char, buf), ItemDefAt(def)->name);
    it->dead_flag = ItemDefAt(def)->stage_default;
    it->strength = ItemDefAt(def)->strength;

    switch (type) {
    case 4: { /* creature placed as an item */
        int16_t kind;

        it->u.raw[2] = placement != 0 ? GVAR(uint8_t, placement + 0x30) : 1;        /* +C6 */
        it->u.raw[3] = placement != 0 ? GVAR(uint8_t, placement + 0x32) : 0xFF;     /* +C7 */
        it->u.gen.kind = (int16_t)gdl_call_i4(FN_KIND_FROM_NAME, def + 0x28, 0, 0, 0);
        GVAR(float, item + 0xC8) = gdl_atan2f(m[6], m[8]);
        GVAR(uint32_t, item + 0xCC) = 0;
        if (placement != 0)
            GVAR(float, item + 0xD0) = GVAR(float, placement + 0x34);
        else
            GVAR(uint32_t, item + 0xD0) = 0;
        if (GVAR(int32_t, G_RANDOM_LEVELS) != 0 || (int8_t)it->u.raw[3] < 0)
            it->u.raw[3] = GVAR(uint8_t, G_KIND_LEVEL_TABLE + (uint32_t)(int32_t)it->u.gen.kind * 4u);
        use_tree = 0;
        kind = (int16_t)gdl_call_i4(FN_ENEMY_TYPE_LOOKUP, (uint32_t)(int32_t)it->u.gen.kind, (uint32_t)(int32_t)(int8_t)it->u.raw[2], 0, 0);
        it->u.gen.kind = kind;
        if (kind == 26 && GVAR(gaddr, G_STATUE_FILES + 0x68) != 0) {
            use_tree = 1;
            it->flags &= 0xFFFE;
            tree = AtreeMatch(GVAR(gaddr, G_STATUE_FILES + 0x68), STR_GOL_STATUE, 1);
            it->u.raw[2] = 1;
        } else if (it->u.gen.kind == 27 && GVAR(gaddr, G_STATUE_FILES + 0x6C) != 0) {
            use_tree = 1;
            it->flags &= 0xFFFE;
            tree = AtreeMatch(GVAR(gaddr, G_STATUE_FILES + 0x6C), STR_DEATH_STATUE, 1);
        }
        break;
    }
    case 2:
        it->u.gen.kind = placement != 0 ? (int16_t)GVAR(uint16_t, placement + 0x30) : -1;
        it->u.gen.stage = 0;
        GVAR(uint32_t, item + 0xCC) = 0;
        GVAR(uint32_t, item + 0xD0) = 0;
        GVAR(float, item + 0xC8) = gdl_atan2f(m[6], m[8]);
        GVAR(uint16_t, item + 0xD4) = placement != 0 ? GVAR(uint16_t, placement + 0x34) : 0;
        break;
    case 5: { /* trigger */
        gaddr wobj = 0;
        int32_t sel;
        uint32_t trigger = (uint32_t)subtype;
        int16_t widx;

        if (placement == 0) {
            it->u.trig.owner = 0;
            it->u.trig.flags = 0;
            GVAR(uint32_t, item + 0xD0) = 0;
            it->u.trig.id = 0;
            it->u.trig.next_id = 0;
            it->u.trig.next = 0;
            GVAR(uint32_t, item + 0xD4) = 0;
            break;
        }
        switch (subtype - 0x14) {
        case 0: sel = 0x10; break;
        case 1: sel = 0x08; break;
        case 2: sel = 0x12; break;
        case 3: case 9: sel = 0x0A; break;
        case 5: sel = 0x804; break;
        case 6: sel = 0x02; break;
        case 7: sel = 0x80C; break;
        case 8: sel = 0x09; break;
        default: sel = GVAR(int16_t, placement + 0x32) | 8; break;
        }
        trigger |= ((uint32_t)sel << 8) & 0xFF00u;
        widx = GVAR(int16_t, placement + 0x30);
        if (widx >= 0) {
            int32_t wcount = GVAR(int32_t, G_LEVEL_HEADER + 0x5C);

            if (!(widx < wcount)) {
                debug_printf3(STR_WOBJ_INDEX, (uint32_t)wcount, 0, 0); /* original bug: prints the count, not the index */
            } else {
                wobj = GVAR(gaddr, G_LEVEL_HEADER) + (uint32_t)(int32_t)widx * 0x3Cu;
                if (GVAR(gaddr, wobj + 0x28) == 0) {
                    debug_printf3(STR_WOBJ_NOT_FOUND, wobj, 0, 0);
                    wobj = 0;
                }
            }
        }
        it->u.trig.owner = wobj;
        if (wobj != 0) {
            ItemWobjBind(wobj, (uint32_t)(int32_t)(int16_t)trigger, GVAR(int16_t, placement + 0x38), GVAR(int16_t, placement + 0x3A), GVAR(int8_t, placement + 0x35));
            GVAR(uint8_t, wobj + 0x17) = 0;
            GVAR(uint8_t, wobj + 0x16) = 0;
            GVAR(uint32_t, wobj + 0x10) |= 0x100000;
        }
        it->u.trig.flags = (uint16_t)(sel | (int16_t)(GVAR(uint16_t, placement + 0x32) & 0xFF00));
        if (GVAR(uint8_t, placement + 0x34) == 0xFF)
            GVAR(float, item + 0xD0) = 0.01f;
        else
            GVAR(float, item + 0xD0) = (float)(int32_t)GVAR(uint8_t, placement + 0x34) * 0.5f;
        it->u.trig.id = GVAR(int8_t, placement + 0x36);
        it->u.trig.next = 0;
        GVAR(uint32_t, item + 0xD4) = 0;
        it->u.trig.next_id = GVAR(int8_t, placement + 0x37);
        break;
    }
    case 12:
        if (placement != 0 && GVAR(int32_t, placement + 0x30) >= 0) {
            it->u.trig.owner = GVAR(gaddr, G_LEVEL_HEADER) + (uint32_t)GVAR(int32_t, placement + 0x30) * 0x3Cu;
            GVAR(float, item + 0xC8) = GVAR(float, placement + 0x34);
        } else {
            GVAR(uint32_t, item + 0xC4) = 0;
            GVAR(uint32_t, item + 0xC8) = 0;
        }
        if (placement != 0)
            GVAR(float, item + 0xCC) = GVAR(float, placement + 0x38);
        else
            GVAR(uint32_t, item + 0xCC) = 0;
        GVAR(uint32_t, item + 0xD0) = 0;
        if (ItemDefAt(it->def)->subtype != 2)
            use_tree = 0;
        break;
    case 3: { /* generator */
        int16_t kind;
        int32_t k;
        uint32_t table_index;
        int32_t state;

        it->u.raw[2] = 0;                                                            /* +C6 */
        it->u.raw[3] = placement != 0 ? GVAR(uint8_t, placement + 0x34) : 0xFF;     /* +C7 */
        it->u.raw[4] = 0;                                                            /* +C8 */
        it->u.raw[7] = placement != 0 ? GVAR(uint8_t, placement + 0x32) : 0;        /* +CB */
        kind = (int16_t)gdl_call_i4(FN_KIND_FROM_NAME, def + 0x28, 0, 0, 0);
        it->u.gen.kind = kind;
        if (GVAR(int32_t, G_RANDOM_LEVELS) != 0 || (int8_t)it->u.raw[7] < 0)
            it->u.raw[7] = GVAR(uint8_t, G_KIND_LEVEL_TABLE + (uint32_t)(int32_t)kind * 4u);
        it->u.raw[6] = placement != 0 ? GVAR(uint8_t, placement + 0x30) : 1;        /* +CA strength */
        if ((int8_t)it->u.raw[6] <= 0) {
            gdl_guest_regs r = { { STR_GENERATOR_STRENGTH, mword(matrix, 0x24), mword(matrix, 0x28), mword(matrix, 0x2C) } };
            r.stack[0] = (uint32_t)(int32_t)(int8_t)it->u.raw[6];
            gdl_guest_call(FN_DEBUG_PRINTF_I, &r);
            it->u.raw[6] = 1;
        }
        it->u.raw[5] = 0xFF;                                                         /* +C9 */
        GVAR(uint32_t, item + 0xD0) = 0;
        GVAR(int16_t, item + 0xCC) = 0;
        GVAR(int16_t, item + 0xCE) = 0;
        {
            float heading = gdl_atan2f(m[6], m[8]);

            it->timer = 40;
            GVAR(float, item + 0xD4) = heading;
        }
        k = (int8_t)it->u.raw[6] - 1;
        if (k < 0)
            table_index = 0;
        else if (k < 3)
            table_index = (uint32_t)k * 4u;
        else
            table_index = 8;
        it->u.raw[3] = GVAR(uint8_t, G_GENERATOR_RATES + table_index);              /* 10, 5, 2 */
        state = GVAR(int32_t, G_LEVEL_MODE);
        if (state == 5) {
            GVAR(uint32_t, it->def + 0x28) = GVAR(uint32_t, STR_CAT);                /* the name becomes "CAT" */
            it->u.gen.kind = -2;
            it->u.raw[6] = 2;
        } else if (state == 6) {
            GVAR(uint32_t, it->def + 0x28) = GVAR(uint32_t, STR_HEL);                /* the name becomes "HEL" */
            it->u.gen.kind = -3;
            it->u.raw[6] = 3;
        }
        kind = (int16_t)gdl_call_i4(FN_ENEMY_TYPE_LOOKUP, (uint32_t)(int32_t)it->u.gen.kind, (uint32_t)(int32_t)(int8_t)it->u.raw[2], 0, 0);
        {
            int32_t product = (int32_t)(uint32_t)(uint16_t)it->strength * (int32_t)(int8_t)it->u.raw[6];

            it->u.gen.kind = kind;
            it->strength = (int16_t)product;
        }
        ItemGeneratorName(buf, item);
        break;
    }
    case 8:
        it->timer = (int16_t)ItemSpread(ItemDefAt(def)->spread * 2, 0);
        break;
    case 9: {
        int16_t v = -1;

        if (GVAR(int32_t, placement + 0x30) == 0)
            v = (int16_t)gdl_call_i4(FN_ITEM_CLASS9_LOOKUP, placement + 0x34, 0, 0, 0);
        it->u.gen.kind = v;
        GVAR(uint32_t, item + 0xC8) = 0;
        it->flags = (uint16_t)((it->flags & 0xFFFE) | 0x40);
        break;
    }
    case 11:
        it->u.transporter.id = placement != 0 ? GVAR(int32_t, placement + 0x30) : 0;
        it->u.transporter.dest = placement != 0 ? GVAR(int32_t, placement + 0x34) : 0;
        it->u.transporter.link = 0;
        break;
    case 13: { /* sound source */
        GVAR(uint32_t, item + 0xC4) = placement != 0 ? GVAR(uint32_t, placement + 0x30) : 0;
        GVAR(uint16_t, item + 0xD0) = placement != 0 ? GVAR(uint16_t, placement + 0x34) : 0;
        if (placement != 0 && GVAR(int16_t, item + 0xD0) == 0) {
            uint32_t i;
            char *name = GPTR(char, placement + 8);

            for (i = 0; i < gdl_strlen(name); i++) {
                uint8_t ch = (uint8_t)name[i];

                if (GVAR(uint8_t, G_CTYPE + (uint32_t)(int32_t)(int8_t)ch) & 2)    /* lower case */
                    ch = (uint8_t)(ch - 0x20);
                name[i] = (char)ch;
            }
            GVAR(int32_t, item + 0xC8) = (int32_t)gdl_call_i4(FN_AUDIO_FIND_SOUND, placement + 8, 0x10, 1, 0);
        } else {
            GVAR(int32_t, item + 0xC8) = -1;
        }
        GVAR(int16_t, item + 0xD2) = 0;
        GVAR(uint16_t, item + 0xD4) = placement != 0 ? GVAR(uint16_t, placement + 0x38) : 0;
        GVAR(uint16_t, item + 0xD6) = placement != 0 ? GVAR(uint16_t, placement + 0x3A) : 0;
        gdl_strncpy(GPTR(char, it->def + 0x28), GPTR(const char, placement + 8), 0x10);
        use_tree = 0;
        GVAR(uint32_t, item + 0xCC) = gdl_call_i4(FN_SOUND_EMITTER_NEW, matrix + 0x24, gdl_fbits(10.0f), 0, 0);
        break;
    }
    case 10: /* breakable */
        it->u.gen.kind = placement != 0 ? (int16_t)GVAR(uint16_t, placement + 0x30) : 0;
        it->u.gen.stage = placement != 0 ? (int16_t)GVAR(uint16_t, placement + 0x32) : 1;
        if (it->u.gen.kind <= 0)
            it->u.gen.kind = (int16_t)GVAR(uint16_t, it->def + 4);
        if (it->u.gen.kind == 41) {
            int32_t product = (int32_t)((uint32_t)(uint16_t)it->strength * (uint32_t)(uint16_t)it->u.gen.stage);

            it->strength = (int16_t)product;
            sprintf2(buf, STR_NAME_STAGE, it->def + 0x28, (uint32_t)(int32_t)it->u.gen.stage);
        }
        GVAR(uint32_t, item + 0xC8) = 0;
        GVAR(uint32_t, item + 0xCC) = 0;
        GVAR(uint32_t, item + 0xD0) = 0;
        break;
    case 1: {
        gaddr d = it->def;

        GVAR(uint32_t, item + 0xC4) = ItemDefAt(d)->value_3c;
        GVAR(int32_t, item + 0xC8) = ItemDefAt(d)->value_40;
        GVAR(uint32_t, item + 0xD0) = 0;
        GVAR(float, item + 0xCC) = (float)(int32_t)ItemDefAt(d)->value_4a;
        if (ItemDefAt(d)->subtype == 10) {
            GPTR(float, G_EXIT_POS)[0] = m[9];
            GPTR(float, G_EXIT_POS)[1] = m[10];
            GVAR(gaddr, G_EXIT_ITEM) = item;
            GPTR(float, G_EXIT_POS)[2] = m[11];
        } else if (ItemDefAt(d)->subtype == 14 && placement != 0) {
            GVAR(int32_t, item + 0xC8) = GVAR(int16_t, placement + 0x30);
        }
        break;
    }
    case 7:
        GVAR(int32_t, G_CLASS7_COUNT) = GVAR(int32_t, G_CLASS7_COUNT) + 1;
        break;
    default:
        break;
    }

    if (it->atree.root != 0) {
        AtreeFreeTree(&it->atree.root);
        it->atree.root = 0;
    }
    if (use_tree != 0 && !(placement != 0 && (pl->place_flags & 2) != 0)) {
        uint8_t node_type = type != 2 ? 10 : 1;
        uint32_t flags = ItemDefAt(def)->build_flags | 0x800;

        if (placement != 0 && (pl->place_flags & 4) != 0)
            flags |= 0x80000;
        if (tree != 0) {
            it->value_b0[0] = 0;
            it->atree.root = gdl_call_i4(FN_ATREE_BUILD_I, tree, item + 0x54, buf, flags);
            it->atree.anim.looping = 1;
            if (it->node == 0)
                it->node = MBNewNode(GVAR(gaddr, G_ITEM_ROOT_NODE), G_IDENTITY_MATRIX, node_type);
            else
                GPTR(MBNode, it->node)->type = 1;
            MBNodeReparent(GVAR(gaddr, it->atree.root), it->node);
            if (it->flags & 1)
                it->value_b0[2] = (uint8_t)(((it->flags >> 2) ^ 1) & 1);
            AtreeUpdate(item + 0x54, (int8_t)it->value_b0[2], 2);
        } else {
            int32_t model = ItemFindModel(buf);

            if (model < 0) {
                debug_printf3(STR_SETITEM_FAILED, buf, 0, 0);
                if (it->node == 0)
                    it->node = MBNewNode(GVAR(gaddr, G_ITEM_ROOT_NODE), G_IDENTITY_MATRIX, 1);
                else
                    GPTR(MBNode, it->node)->type = 1;
            } else {
                if (it->node == 0) {
                    it->node = MBNewObjectNode(model, G_IDENTITY_MATRIX, 0, 0);
                } else {
                    MBSetObject(GPTR(MBNode, it->node), model);
                    GPTR(MBNode, it->node)->type = 2;
                }
                MBNodeSetFlags(it->node, flags, 0);
            }
            it->atree.root = 0;
        }
        if (ItemDefAt(def)->type == 1 && ItemDefAt(it->def)->subtype == 6 && it->node != 0 && GPTR(MBNode, it->node)->child != 0) {
            gaddr child = GPTR(MBNode, it->node)->child;
            uint32_t bits = GVAR(uint32_t, item + 0xC4);
            uint32_t tex;

            if (bits & 0x100000) {
                child = GPTR(MBNode, child)->child;
                tex = GVAR(uint32_t, G_KEY_TEX_A);
            } else if (bits & 0x10000) {
                child = GPTR(MBNode, child)->child;
                tex = GVAR(uint32_t, G_KEY_TEX_B);
            } else {
                goto placed;
            }
            MBNodeSetTexOverride(GPTR(MBNode, child)->child, -3, tex, 1);
        }
    } else {
        if (it->node == 0)
            it->node = MBNewNode(GVAR(gaddr, G_ITEM_ROOT_NODE), G_IDENTITY_MATRIX, 1);
        else
            GPTR(MBNode, it->node)->type = 1;
    }
placed:
    MatCopy3x4(m, GPTR(MBNode, it->node)->matrix);
    MatCopy3x4(m, it->matrix);
    if (it->value_b5 != 0)
        MBNodeSetFlags(it->node, 2, 0);
    WorldAttachToNode(item + 4);
    MBNodeSetSortBias(it->node, 20.0f, 1);
    if (type == 2 && it->atree.root != 0) {
        gaddr name2 = gdl_guest_alloca(0x40);
        int32_t object;

        sprintf2(name2, STR_NAME_NULL1, buf, 0);
        object = (int32_t)gdl_call_i4(FN_MBOX_FIND_OBJECT_I, name2, GVAR(uint32_t, G_ITEMS_TEXMOD_COMMON), GVAR(uint32_t, G_ITEMS_TEXMOD_COMMON), 0xFFFFFFFFu);
        if (object >= 0) {
            gaddr an = AtreeNodeFindByObject(it->atree.root, (uint32_t)object);

            if (an != 0) {
                GVAR(gaddr, item + 0xCC) = GVAR(gaddr, an);
                MBNodeSetFlags(GVAR(gaddr, an), 1, 0);
            }
        }
    }
    gdl_guest_stack_restore(mark);
}

/* 0x8003C6E0
 * Connect every transporter (class 11) to the transporter whose id is its
 * destination id; report those without a destination. */
void TransporterLink(void)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    gaddr base = GVAR(gaddr, G_ITEMS);
    int32_t i, j;

    for (i = 0; i < GVAR(int32_t, G_ITEM_COUNT); i++) {
        Item *it = ItemAt(base + (uint32_t)i * ITEM_STRIDE);
        gaddr others;
        int32_t count;

        if ((int16_t)it->flags == -1)
            continue;
        if (ItemDefAt(it->def)->type != 11)
            continue;
        others = GVAR(gaddr, G_ITEMS);
        j = 0;
        if (GVAR(int32_t, G_ITEM_COUNT) > 0) {
            count = GVAR(int32_t, G_ITEM_COUNT);
            for (; j < count; j++) {
                gaddr o = others + (uint32_t)j * ITEM_STRIDE;
                Item *other = ItemAt(o);

                if (j == i)
                    continue;
                if ((int16_t)other->flags == -1)
                    continue;
                if (ItemDefAt(other->def)->type != 11)
                    continue;
                if (it->u.transporter.dest != other->u.transporter.id)
                    continue;
                it->u.transporter.link = o;
                break;
            }
            if (j < GVAR(int32_t, G_ITEM_COUNT))
                continue;
        }
        debug_printf3(STR_TRANSPORTER_NO_DEST, (uint32_t)it->u.transporter.id, (uint32_t)it->u.transporter.dest, 0);
    }
}

/* 0x8003C824
 * Chain the triggers (class 5): first every id used by more than one
 * trigger is cleared on all but the first (and reported); then each trigger
 * with a next id points to the trigger that has that id, unless that would
 * close a loop.  The successor is marked 0x200. */
void TriggerLink(void)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr base = GVAR(gaddr, G_ITEMS);
    int32_t i, j;

    for (i = 0; i < GVAR(int32_t, G_ITEM_COUNT); i++) {
        Item *it = ItemAt(base + (uint32_t)i * ITEM_STRIDE);
        gaddr others;
        int32_t dups = 0;

        if ((int16_t)it->flags == -1)
            continue;
        if (ItemDefAt(it->def)->type != 5)
            continue;
        others = GVAR(gaddr, G_ITEMS);
        if (GVAR(int32_t, G_ITEM_COUNT) > 0) {
            for (j = 0; j < GVAR(int32_t, G_ITEM_COUNT); j++) {
                Item *other = ItemAt(others + (uint32_t)j * ITEM_STRIDE);

                if (j == i)
                    continue;
                if ((int16_t)other->flags == -1)
                    continue;
                if (ItemDefAt(other->def)->type != 5)
                    continue;
                if (it->u.trig.id <= 0)
                    continue;
                if (other->u.trig.id != it->u.trig.id)
                    continue;
                dups++;
                other->u.trig.id = 0;
            }
        }
        if (dups > 0)
            debug_printf3(STR_TRIGGERS_SAME_ID, (uint32_t)(dups + 1), (uint32_t)(int32_t)it->u.trig.id, 0);
    }

    base = GVAR(gaddr, G_ITEMS);
    for (i = 0; i < GVAR(int32_t, G_ITEM_COUNT); i++) {
        gaddr self = base + (uint32_t)i * ITEM_STRIDE;
        Item *it = ItemAt(self);
        gaddr others;

        if ((int16_t)it->flags == -1)
            continue;
        if (ItemDefAt(it->def)->type != 5)
            continue;
        if (it->u.trig.next_id == 0)
            continue;
        others = GVAR(gaddr, G_ITEMS);
        j = 0;
        if (GVAR(int32_t, G_ITEM_COUNT) > 0) {
            for (; j < GVAR(int32_t, G_ITEM_COUNT); j++) {
                gaddr o = others + (uint32_t)j * ITEM_STRIDE;
                Item *other = ItemAt(o);
                int loop = 0;

                if (j == i)
                    continue;
                if ((int16_t)other->flags == -1)
                    continue;
                if (ItemDefAt(other->def)->type != 5)
                    continue;
                if (it->u.trig.next_id != other->u.trig.id)
                    continue;
                if (o != 0) {
                    gaddr walk = o;
                    do {
                        walk = ItemAt(walk)->u.trig.next;
                        if (walk == self) {
                            debug_printf3(STR_TRIGGERS_LOOP, (uint32_t)(int32_t)it->u.trig.next_id, (uint32_t)(int32_t)other->u.trig.next_id, 0);
                            loop = 1;
                            break;
                        }
                    } while (walk != 0);
                }
                if (!loop) {
                    it->u.trig.next = o;
                    other->u.trig.flags |= 0x200;
                }
                break;
            }
            if (j < GVAR(int32_t, G_ITEM_COUNT))
                continue;
        }
        debug_printf3(STR_TRIGGER_NO_NEXT, (uint32_t)(int32_t)it->u.trig.id, (uint32_t)(int32_t)it->u.trig.next_id, 0);
    }
}

/* 0x8003CABC
 * Take the first free item slot from G_ITEM_SEARCH on (or the next new
 * one), clear it and return it.  The collision-grid link survives. */
gaddr ItemAlloc(void)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    int32_t i = GVAR(int32_t, G_ITEM_SEARCH);
    gaddr slot;
    int16_t link;

    if (i < GVAR(int32_t, G_ITEM_COUNT)) {
        int32_t count = GVAR(int32_t, G_ITEM_COUNT);
        for (; i < count; i++)
            if ((int16_t)item_slot(i)->flags == -1)
                break;
    }
    if (!(i < GVAR(int32_t, G_ITEM_CAPACITY)))
        gdl_call_i4(FN_FATAL_ERROR_I, STR_TOO_MANY_ITEMS, GVAR(uint32_t, G_ITEM_CAPACITY), 0, 0);
    if (i == GVAR(int32_t, G_ITEM_COUNT))
        GVAR(int32_t, G_ITEM_COUNT) = i + 1;
    GVAR(int32_t, G_ITEM_SEARCH) = i + 1;
    slot = GVAR(gaddr, G_ITEMS) + (uint32_t)i * ITEM_STRIDE;
    link = ItemAt(slot)->grid_link;
    OsMemset(ItemAt(slot), 0, ITEM_STRIDE);
    ItemAt(slot)->value_a8 = -1;
    ItemAt(slot)->grid_link = link;
    return slot;
}

/* 0x8003CBC0
 * Create the item of a level placement at `pos` with rotation `angles`. */
gaddr NewItem(gaddr placement, gaddr pos, gaddr angles)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gaddr item = ItemAlloc();
    gaddr mark = gdl_guest_stack_save();
    gaddr matrix;
    float *m;
    const float *p = GPTR(const float, pos);
    int16_t index;

    if (GPTR(ItemPlacement, placement)->def_index < 0)
        gdl_call_i4(FN_FATAL_ERROR_I, STR_NEWITEM_BAD_INDEX, (uint32_t)(int32_t)GPTR(ItemPlacement, placement)->def_index, 0, 0);
    matrix = gdl_guest_alloca(0x30);
    m = GPTR(float, matrix);
    MatFromAngles2(m, GPTR(const float, angles));
    m[9] = p[0];
    m[10] = p[1];
    m[11] = p[2];
    index = GPTR(ItemPlacement, placement)->def_index;
    ItemInit(item, placement, level_header_word(LH_ITEM_DEFS) + (uint32_t)(int32_t)index * ITEMDEF_STRIDE, matrix);
    gdl_guest_stack_restore(mark);
    return item;
}

/* 0x8003CC70
 * Put an item on the floor below it (0.1 above the surface), attach it to
 * the moving floor object if there is one, and mark a class-5 trigger that
 * is attached to that floor object. */
void ItemSnapToFloor(gaddr item)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    Item *it = ItemAt(item);
    gaddr mark, pg;
    float *p;
    float y;

    if (item == 0 || it->node == 0 || (ItemDefAt(it->def)->def_flags & 1) != 0)
        return;
    mark = gdl_guest_stack_save();
    pg = gdl_guest_alloca(12);
    p = GPTR(float, pg);
    p[0] = it->matrix[9];
    p[1] = it->matrix[10];
    p[2] = it->matrix[11];
    y = gfp_add(CollFloorHeight(pg, p[1], 1.0f, 0), 0.1f, 0x8003CCDCu); /* ADD.S (precise FP) */
    it->matrix[10] = y;
    if (GVAR(gaddr, G_FLOOR_HIT) == 0) {
        if (GVAR(int32_t, G_MARKERS_SHOW) != 0)
            debug_printf4(STR_BAD_FLOOR_POS, it->def + 0x28, GPTR(uint32_t, pg)[0], GPTR(uint32_t, pg)[1], GPTR(uint32_t, pg)[2]);
        if (GVAR(gaddr, G_FLOOR_HIT) == 0)
            goto attached;
    }
    {
        gaddr hit = GVAR(gaddr, G_FLOOR_HIT);
        gaddr parent = GVAR(gaddr, hit + 0x28);

        if (parent != 0 && (GVAR(uint32_t, hit + 0x10) & 0x1000) != 0)
            MBNodeReparent(it->node, parent);
    }
attached:
    WorldAttachToNode(item + 4);
    if (ItemDefAt(it->def)->type == 5 && (it->u.trig.flags & 0x400) != 0 && it->u.trig.owner != 0) {
        gaddr hit = GVAR(gaddr, G_FLOOR_HIT);

        if (hit != 0 && (it->u.trig.owner == hit || it->u.trig.owner == GVAR(gaddr, hit + 0x18)))
            it->u.trig.flags |= 0x100;
    }
    gdl_guest_stack_restore(mark);
}

/* 0x8003CDCC
 * Create every item placed in the level: seed the item random numbers from
 * the CPU counter, allocate the table (placements + 100), create the items
 * (reporting placements the level check rejects, which are created anyway),
 * count the treasures for the current number of players, then put all items
 * on the floor and link transporters and triggers. */
void ItemCheck(void)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    gaddr placements = level_header_word(LH_PLACEMENTS);
    int32_t count = GVAR(int32_t, G_LEVEL_HEADER + LH_PLACEMENT_COUNT);
    int32_t i;

    GVAR(int32_t, G_TREASURE_COUNT) = 0;
    GVAR(uint32_t, G_ITEM_SEED) = gdl_call_i4(0x80010FBCu, 0, 0, 0, 0);
    gdl_call_i4(FN_GAME_MISC_PER_FRAME, 0, 0, 0, 0);
    GVAR(int32_t, G_ITEM_CAPACITY) = count + 100;
    GVAR(gaddr, G_ITEMS) = gdl_call_i4(FN_ALLOC, (uint32_t)(count + 100) * ITEM_STRIDE, 0, 0, 0);
    for (i = 0; i < count; i++) {
        gaddr pl = placements + (uint32_t)i * PLACEMENT_STRIDE;
        gaddr item;

        if (gdl_call_i4(FN_ITEM_PLACEMENT_CHECK, pl, 0, 0, 0) == 0) {
            /* original bug: the index and name printed are those of the FIRST placement */
            int32_t index = GPTR(ItemPlacement, placements)->def_index;
            gaddr name = index < 0 ? STR_EMPTY_NAME : level_header_word(LH_ITEM_DEFS) + (uint32_t)index * ITEMDEF_STRIDE + 0x28;
            gdl_guest_regs r = { { STR_CHECK_ITEM, (uint32_t)i, (uint32_t)index, name } };

            r.stack[0] = GVAR(uint32_t, pl + 0x18);
            r.stack[1] = GVAR(uint32_t, pl + 0x1C);
            r.stack[2] = GVAR(uint32_t, pl + 0x20);
            gdl_guest_call(FN_DEBUG_PRINTF_I, &r);
        }
        item = NewItem(pl, pl + 0x18, pl + 0x24);
        if (item != 0) {
            gaddr d = ItemAt(item)->def;

            if (d != 0 && ItemDefAt(d)->type == 1 && ItemDefAt(d)->subtype == 1 && !(GVAR(int32_t, G_PLAYER_COUNT) < ItemAt(item)->min_players))
                GVAR(int32_t, G_TREASURE_COUNT) = GVAR(int32_t, G_TREASURE_COUNT) + 1;
        }
    }
    gdl_call_i4(FN_ENEMY_LEVEL_INIT, 0, 0, 0, 0);
    for (i = 0; i < GVAR(int32_t, G_ITEM_COUNT); i++)
        ItemSnapToFloor(GVAR(gaddr, G_ITEMS) + (uint32_t)i * ITEM_STRIDE);
    TransporterLink();
    TriggerLink();
}

/* 0x8003CFB0
 * Indices of the special generators (class 10, kind 41), at most `max`;
 * with `hide` each is hidden and its damage stage set to none.  Returns the
 * number found. */
int32_t ItemFindGenerators(int32_t *out, int32_t max, int32_t hide)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    int32_t found = 0, i;

    for (i = 0; i < GVAR(int32_t, G_ITEM_COUNT); i++) {
        Item *it = item_slot(i);

        if (ItemDefAt(it->def)->type != 10 || it->u.gen.kind != 41)
            continue;
        *out = i;
        if (hide != 0) {
            MBNodeSetFlags(it->node, 1, 1);
            it->u.gen.stage = -1;
        }
        found++;
        if (!(found < max))
            break;
        out++;
    }
    return found;
}

/* 0x8003D0B4
 * Show the damage model that matches the strength of a breakable item:
 * stage 0 destroyed, 1 up to full strength, 2 above it, 3 above twice it.
 * The model is "<name><stage>"; without one the item is hidden.  Destroying
 * it clears its solid flag and starts effect 23 at its position. */
void ItemUpdateDamage(gaddr item)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    Item *it = ItemAt(item);
    int16_t strength = it->strength;
    int16_t full = ItemDefAt(it->def)->strength;
    int32_t stage;

    if (strength == 0)
        stage = 0;
    else if (!(full < strength))
        stage = 1;
    else
        stage = (full * 2 < strength) ? 3 : 2;
    if (stage == it->u.gen.stage)
        return;
    {
        gaddr mark = gdl_guest_stack_save();
        gaddr buf = gdl_guest_alloca(0x30);
        int32_t model;

        it->u.gen.stage = (int16_t)stage;
        sprintf2(buf, STR_NAME_STAGE, it->def + 0x28, (uint32_t)stage);
        model = ItemFindModel(buf);
        if (model < 0) {
            MBNodeSetFlags(it->node, 1, 1);
            it->u.gen.stage = -1;
        } else {
            MBSetObject(GPTR(MBNode, it->node), model);
            if (stage != 0) {
                gdl_guest_stack_restore(mark);
                return;
            }
            it->dead_flag = 0xFF;
            it->flags &= 0xFFFE;
        }
        gdl_guest_stack_restore(mark);
    }
    if (stage == 0)
        gdl_call_i4(FN_EFFECT_AT, 0x17, item + 0x2C, 0, 0);
}

/* 0x8003D198
 * Bring a breakable item back: shown again, three times its full strength. */
void ItemRestore(int32_t index)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr item = GVAR(gaddr, G_ITEMS) + (uint32_t)index * ITEM_STRIDE;
    Item *it = ItemAt(item);

    MBNodeClearFlags(it->node, 1, 1);
    it->u.gen.stage = 0;
    it->strength = (int16_t)(ItemDefAt(it->def)->strength * 3);
    it->dead_flag = ItemDefAt(it->def)->stage_default;
    ItemUpdateDamage(item);
}

/* 0x8003D210
 * 1 when item `index` has strength left and shows a damage stage above 0. */
int32_t ItemIsAlive(int32_t index)
{
    const Item *it = item_slot(index);

    if (it->strength <= 0)
        return 0;
    return it->u.gen.stage > 0 ? 1 : 0;
}

/* 0x8003D254
 * Level-specific item event: level 38 counts, levels 37 and 40 set flag 1
 * on the node of a named world object. */
void ItemLevelEvent(void)
{
    gaddr name;
    gaddr obj;

    switch (GVAR(int32_t, G_LEVEL_STATE)) {
    case 38:
        GVAR(int32_t, G_LEVEL_EVENT_COUNT) = GVAR(int32_t, G_LEVEL_EVENT_COUNT) + 1;
        return;
    case 37:
        name = STR_LEVEL37_OBJECT;
        break;
    case 40:
        name = STR_LEVEL40_OBJECT;
        break;
    default:
        return;
    }
    obj = gdl_call_i4(FN_FIND_WORLD_OBJECT, name, 0, 0, 0);
    if (obj != 0 && GVAR(gaddr, obj + 0x28) != 0) {
        gaddr node = GVAR(gaddr, obj + 0x28);
        GPTR(MBNode, node)->flags |= 1;
    }
}

/* 0x8003D2F0
 * Node of item `index`. */
gaddr ItemNode(int32_t index)
{
    return item_slot(index)->node;
}

/* 0x8003D318
 * Free an item: its animation tree and node go, the slot is marked free and
 * becomes the search start if it is lower. */
void ItemFree(gaddr item)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    Item *it = ItemAt(item);
    int32_t index;

    if (it->atree.root != 0)
        AtreeFreeTree(&it->atree.root);
    if (it->node != 0) {
        MBRemoveNode(it->node, 0);
        it->node = 0;
    }
    /* (item - table) / 0xD8 as the original computes it: times the inverse of 27, then / 8 */
    index = (int32_t)((item - GVAR(gaddr, G_ITEMS)) * 0x684BDA13u) >> 3;
    it->flags = ITEM_FREE;
    if (index < GVAR(int32_t, G_ITEM_SEARCH))
        GVAR(int32_t, G_ITEM_SEARCH) = index;
}

/* 0x8003D3A0
 * Start the timer of an item (16 ticks for a negative value). */
void ItemSetTimer(gaddr item, int32_t ticks)
{
    ItemAt(item)->timer = (int16_t)(ticks >= 0 ? ticks : 16);
    ItemAt(item)->flags |= 0x100;
}

/* 0x8003D3C0
 * Index of the item definition with this name and type (and subtype unless
 * 0), or -1. */
int32_t ItemDefFind(int32_t type, int32_t subtype, gaddr name)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    gaddr d = level_header_word(LH_ITEM_DEFS);
    int32_t i;

    for (i = 0; i < GVAR(int32_t, G_LEVEL_HEADER + LH_DEF_COUNT); i++, d += ITEMDEF_STRIDE) {
        if (gdl_strcmp(GPTR(const char, name), GPTR(const char, d + 0x28)) != 0)
            continue;
        if (type != ItemDefAt(d)->type)
            continue;
        if (subtype == 0 || subtype == ItemDefAt(d)->subtype)
            return i;
    }
    return -1;
}

/* 0x8003D48C
 * Create an item of definition `def` with a matrix (put on the floor), or
 * without one (identity matrix, left where it is). */
gaddr ItemSpawn(gaddr def, gaddr matrix)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr item = ItemAlloc();

    if (matrix != 0) {
        ItemInit(item, 0, def, matrix);
        ItemSnapToFloor(item);
    } else {
        ItemInit(item, 0, def, G_IDENTITY_MATRIX);
    }
    return item;
}

/* 0x8003D50C
 * Create an item by definition name; 0 (and a message) when there is no
 * such definition. */
gaddr ItemAddByName(int32_t type, int32_t subtype, gaddr name, gaddr matrix)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    int32_t index = ItemDefFind(type, subtype, name);

    if (index >= 0)
        return ItemSpawn(level_header_word(LH_ITEM_DEFS) + (uint32_t)index * ITEMDEF_STRIDE, matrix);
    debug_printf3(STR_UNABLE_TO_ADD, name, 0, 0);
    return 0;
}

/* 0x8003D580
 * Copy the three floats at +0x48 of an object. */
void CopyVec48(const float *obj, float *out)
{
    out[0] = obj[0x48 / 4];
    out[1] = obj[0x4C / 4];
    out[2] = obj[0x50 / 4];
}

/* 0x8003D59C
 * Copy the three floats at +0x20 of an object. */
void CopyVec20(const float *obj, float *out)
{
    out[0] = obj[0x20 / 4];
    out[1] = obj[0x24 / 4];
    out[2] = obj[0x28 / 4];
}

/* 0x8003D5B8
 * 2 when a player targets the item (players in states 1, 10 or 11, or that
 * the player check accepts), 1 when an active creature does (only with
 * with_creatures), else 0. */
int32_t ItemIsTargeted(gaddr item, int32_t with_creatures)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    int32_t i, count;

    for (i = 0; i < 4; i++) {
        gaddr p = G_PLAYERS + (uint32_t)i * 0x964u;
        int32_t state = GVAR(int32_t, p + 0xC8);

        if (state != 1 && state != 10 && state != 11) {
            if (gdl_call_i4(FN_PLAYER_ACTIVE, (uint32_t)i, 0, 0, 0) == 0)
                continue;
        }
        if (GVAR(gaddr, p + 0x850) == item)
            return 2;
    }
    if (with_creatures == 0)
        return 0;
    count = GVAR(int32_t, G_ITEMS_CREATURE_COUNT);
    for (i = 0; i < count; i++) {
        gaddr c = G_CREATURES + (uint32_t)i * 0x368u;

        if (GVAR(int32_t, c + 0x9C) != 1)
            continue;
        if (GVAR(gaddr, c + 0x274) == item)
            return 1;
    }
    return 0;
}
