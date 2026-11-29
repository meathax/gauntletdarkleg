/* Module "enemy" (0x800255D8 .. 0x80033D14), round 2: the creature files of
 * the level (animation files of the creature kinds loaded for it).  See enemy.h. */
#include "gdl_guest_fp_ops.h" /* precise FP: every FP instruction that can trap reports at its original address */
#include "game/saved_width.h" /* registers saved by a child on some paths only (save width) */
#include "gdl_fp.h"
#include "game/enemy.h"
#include "game/anim.h" /* AnimFileTexAnimsTick */
#include "game/texmod.h" /* TexmodAddScroll */
#include "game/missiles.h" /* EnemyMissilesLoad */
#include "game/level_logic.h" /* EnemyTypeName */
#include "game/world.h" /* WorldAnimFileLoad, WorldAnimFileReserve, WorldNameById */
#include "game/collision.h" /* CollFloorHeight */
#include "engine/mb_tree.h" /* MBNodeSetFlags, MBNodeClearFlags, MBNewNode, MBRemoveNode, MBNodeReparent */
#include "engine/mb_assets.h" /* MBOX_FindObject, MBNewObjectNodeByName */
#include "game/effects.h" /* EffectsKillAttached */
#include "math/gdl_math.h" /* RandInt */

#define I32(a) GVAR(int32_t, a)
#define U32(a) GVAR(uint32_t, a)
#define U16(a) GVAR(uint16_t, a)
#define F32(a) GVAR(float, a)

/* 0x800279E0 GameStateUpdate_helper_79e0: unless the game is paused (either
 * pause word), steps the texture animations of the animation file of each
 * creature file slot in use by the level (slot list 0x8015B588, count
 * 0x8015B5A0, re-read every turn; files 0x80226590 by slot, 0 = none). */
void EnemyFilesTexAnimsTick(void)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    saved_width sw; /* s4 comes back sign-extended once AnimFileTexAnimsTick (it saves s4) ran */
    saved_width_begin(&sw, 0x00100000u);
    if ((U32(EN_PAUSED) | U32(EN_HELP_PAUSE)) == 0) {
        for (int32_t i = 0; i < I32(EN_FILE_SLOT_COUNT); i++) {
            gaddr file = U32(EN_LEVEL_FILES + 4u * (uint32_t)I32(EN_FILE_SLOTS + 4u * (uint32_t)i));
            if (file != 0) {
                AnimFileTexAnimsTick(file);
                saved_width_sext(&sw, 0x00100000u);
            }
        }
    }
    saved_width_end(&sw);
}

/* 0x80025914 LoadGauntWorld_helper_5914: the file kind of creature file slot
 * `slot` (0x80226B30) changes sign; the slot's missile trees are looked up
 * again (EnemyMissilesLoad). */
void EnemyFileKindFlip(int32_t slot)
{
    gaddr k = EN_FILE_KINDS + 4u * (uint32_t)slot;
    I32(k) = -I32(k);
    EnemyMissilesLoad(slot);
}

/* 0x80025948 enemy_80025948: registers the texture scrolls of the animation
 * file of each creature file slot in use (TexmodAddScroll with the slot's
 * creature type, 0x802264E0); the slot count is re-read every turn. */
void EnemyFilesAddScrolls(void)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    saved_width sw; /* s5..s7 / fp come back sign-extended once TexmodAddScroll (it saves them) ran */
    saved_width_begin(&sw, 0x40E00000u);
    for (int32_t i = 0; i < I32(EN_FILE_SLOT_COUNT); i++) {
        int32_t s = I32(EN_FILE_SLOTS + 4u * (uint32_t)i);
        gaddr file = U32(EN_LEVEL_FILES + 4u * (uint32_t)s);
        if (file != 0) {
            TexmodAddScroll(file, I32(EN_FILE_TYPES + 4u * (uint32_t)s));
            saved_width_sext(&sw, 0x40E00000u);
        }
    }
    saved_width_end(&sw);
}

/* ---- round 4 (agent dc_enemy_w1): the loaders of the creature files ---- */
#define FN_SPRINTF_EF 0x8011BA20u /* sprintf(buf, fmt, ...) (guest libc) */
#define FN_ATREE_FILE_LOAD_EF 0x8004E708u /* WorldAnimFileLoad(dir, gaddr *file_out, texmod, model set) */

/* 0x800255D8 enemy_800255d8: the type of the creature file to use for creature type `type` and file
 * subtype `subtype` (the files of the level, EN_FILE_PICK words 0x8022C130..): type 3 is replaced by the
 * word at 0x8022C134; types 4 and 5 look at 0x8022C140 (subtype 4 and up), then 0x8022C138, then 0x8022C13C
 * and keep the type when those are negative.  -1 is reported (DebugPrintf) and returned. */
int32_t EnemyTypeLookup(int32_t type, int32_t subtype)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    int32_t r = type;
    if (type == 3)
        r = I32(EN_FILE_PICK + 4u);
    if ((uint32_t)(type - 4) < 2u) {
        if (subtype >= 4 && I32(EN_FILE_PICK + 0x10u) >= 0) {
            r = I32(EN_FILE_PICK + 0x10u);
        } else {
            int32_t v = I32(EN_FILE_PICK + 8u);
            if (v >= 0) {
                r = v;
            } else {
                v = I32(EN_FILE_PICK + 0xCu);
                if (v >= 0)
                    r = v;
            }
        }
    }
    if (r == -1) {
        gdl_guest_regs g = { 0 };
        g.a[0] = STR_EN_NO_ENEMY;
        g.a[1] = EnemyTypeName(type);
        g.a[2] = (uint32_t)type;
        g.a[3] = (uint32_t)subtype;
        gdl_guest_call(FN_EN_DEBUG_PRINTF, &g);
    }
    return r;
}

/* 0x800256A4 enemy_800256a4: the directory name of a creature file: "monsters/<type>/<world name>" for
 * type 0x1A, "monsters/<type>aux" for subtype 4, "monsters/<type><subtype - 10>" from subtype 11 on,
 * otherwise "monsters/<type>". */
void EnemyFileDir(gaddr out, int32_t type, int32_t subtype)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gdl_guest_regs g = { 0 };
    g.a[0] = out;
    if (type == 0x1A) {
        g.a[1] = STR_EN_FMT_TYPE_WORLD;
        g.a[2] = EnemyTypeName(0x1A);
        g.a[3] = WorldNameById(0x1A);
    } else if (subtype == 4) {
        g.a[1] = STR_EN_FMT_AUX;
        g.a[2] = EnemyTypeName(type);
    } else if (subtype >= 11) {
        g.a[1] = STR_EN_FMT_SUBTYPE;
        g.a[2] = EnemyTypeName(type);
        g.a[3] = (uint32_t)(subtype - 10);
    } else {
        g.a[1] = STR_EN_FMT_TYPE;
        g.a[2] = EnemyTypeName(type);
    }
    gdl_guest_call(FN_SPRINTF_EF, &g);
}

/* the slot of creature type `type` joins the slots of the level (at most 6) */
static void en_slot_add(int32_t type)
{
    int32_t n = I32(EN_FILE_SLOT_COUNT) + 1;
    I32(EN_FILE_SLOT_COUNT) = n;
    if (n >= 7) {
        gdl_guest_regs g = { 0 };
        g.a[0] = STR_EN_MAX_ETYPES;
        g.a[1] = (uint32_t)n;
        g.a[2] = 6;
        gdl_guest_call(FN_EN_FATAL_ERROR, &g);
    }
    I32(EN_FILE_SLOTS + 4u * (uint32_t)(I32(EN_FILE_SLOT_COUNT) - 1)) = type;
}

/* 0x80025780 enemy_80025780: adds creature type `type` (file subtype `subtype`) to the level's creature files
 * and loads its animation file; the file kind is the subtype; the missile trees are looked up. */
void EnemyFileLoad(int32_t type, int32_t subtype)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x120);
    gaddr name = frame + 0x10; /* char[0x100] */
    en_slot_add(type);
    EnemyFileDir(name, type, subtype);
    /* WorldAnimFileLoad 0x8004E708 through the bridge: the harness models it (shared model of the loaders) */
    I32(EN_FILE_TYPES + 4u * (uint32_t)type) =
        (int32_t)gdl_call_i4(FN_ATREE_FILE_LOAD_EF, name, EN_LEVEL_FILES + 4u * (uint32_t)type, 0, 0xFFFFFFFFu);
    I32(EN_FILE_KINDS + 4u * (uint32_t)type) = subtype;
    EnemyMissilesLoad(type);
    gdl_guest_frame_release();
}

/* 0x80025850 enemy_80025850: like EnemyFileLoad but only reserves the file (WorldAnimFileReserve) and
 * stores the negated subtype as the file kind (a negative kind: not loaded yet). */
void EnemyFileReserve(int32_t type, int32_t subtype)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x120);
    gaddr name = frame + 0x10;
    en_slot_add(type);
    EnemyFileDir(name, type, subtype);
    I32(EN_FILE_TYPES + 4u * (uint32_t)type) = WorldAnimFileReserve(name, EN_LEVEL_FILES + 4u * (uint32_t)type);
    I32(EN_FILE_KINDS + 4u * (uint32_t)type) = -subtype;
    gdl_guest_frame_release();
}

/* ---- creature missile attack (0x80027BF4) ---- */
#define FN_EN_MISSILE_LAUNCH 0x8008C8F0u /* MissileLaunchEnemy(creature, target, from, type) */
#define FN_EN_SOUND_ARROW 0x8004A6E0u    /* GameSound8004A6E0(pos): arrow launched */
#define FN_EN_SOUND_BOMB 0x8004A708u     /* GameSound8004A708(pos): bomb thrown */
#define FN_EN_SOUND_BOMB2 0x8004A7CCu    /* GameSound8004A7CC(pos): bomb thrown by kind 2 */

/* 0x80027BF4 enemy_80027bf4: the creature throws or shoots by its AI word: missile type 0 for AI 0x10 and
 * 0x17 (arrow: sound 0x8004A6E0), type 1 for AI 0x11 and 0x1A, type 2 otherwise (bomb: sound 0x8004A7CC for
 * a creature of kind 2, 0x8004A708 for the others).  The sound plays only when the missile was launched.
 * MissileLaunchEnemy and the sounds go through the bridge (models of the harness). */
void EnemyFireMissile(gaddr cr, gaddr target, gaddr pos)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    int32_t ai = (int16_t)GVAR(uint16_t, cr + EN_CR_AI);
    uint32_t type = 2;
    if (ai == 0x10 || ai == 0x17)
        type = 0;
    else if (ai == 0x11 || ai == 0x1A)
        type = 1;
    if (gdl_call_i4(FN_EN_MISSILE_LAUNCH, cr, target, pos, type) != 0) {
        if (type == 0)
            gdl_call_i4(FN_EN_SOUND_ARROW, pos, 0, 0, 0);
        if (type == 2)
            gdl_call_i4(I32(cr + EN_CR_KIND) == 2 ? FN_EN_SOUND_BOMB2 : FN_EN_SOUND_BOMB, pos, 0, 0, 0);
    }
}

/* ---- creature spawn (0x80026154, 0x800268F8) ---- */
#define FN_EN_EFFECT_DEFINED 0x80075C40u /* EffectStartDefined(pos, mode) */
#define EN_KIND_TABLE_208 0x80153534u    /* float[] (data) [C]: copied to +0x208 */
#define EN_KIND_TABLE_214 0x801535ACu    /* float[] (data) [C]: copied to +0x214 (attachment height) */
#define EN_SPAWN_RANDOM_KINDS 0x80153F2Cu /* int32[4] x 4 (data) [C]: kinds / AI words picked for kinds -2 and -3 (0x80153F2C/3C and 4C/5C) */
#define EN_SPAWN_FX_FLAG 0x80226680u     /* int32[] [C]: non-zero: a big creature of this kind plays the defined effect at its spawn */
#define EN_SPAWN_HEADINGS 0x801282F0u    /* the jump table of EnemySpawn by kind (code) */
#define EN_BLOCKED_SPAWN 0x8021CC6Cu     /* int32 [C]: non-zero: no generated spawns */
#define EN_FLOOR_FALLBACK 0x8021CE60u    /* float [C]: floor height used when no floor is found below a spawn */
gaddr MBNewObjectNode(int32_t object_id, gaddr matrix, gaddr parent, uint32_t flags); /* 0x800A26DC (mb_core.h is not included: macro clashes) */
static inline float en_bits_f(uint32_t u) { float f; __builtin_memcpy(&f, &u, 4); return f; }

/* 0x800259E8 enemy_800259e8: (re)builds the model of creature record `cr` for creature `kind` and spawn mode `mode`
 * (called by the record set-up and when a sleeping kind-0x1B creature gets up).  What the record held is given
 * up first (kind 0x18: the effects attached to its node; the animation tree; the node, with a FatalError when it
 * still has children; +0x200, the extra height, is cleared).  Kind 0x1C builds the tree of the common item file
 * (0x8021CD7C, set "0x80127ED4") and lifts the record by 3; any other kind with a file in the level's file table
 * (0x80226590) builds the tree of its file by EnemyFileName(kind, mode, 0).  A tree gets a new node below the
 * creature root (0x8021CD30) that the tree's root node moves under, and the sequence table +0xBC is built from it
 * (an empty table without a tree).  Without a tree the node is the object named by EnemyFileName(kind, mode, 1).
 * The extra node +0x1BC (object 0x8012817C[min(mode, 3) - 1] of the type file, for the kinds that are not 0, 0x15,
 * 0x1B and 0x1C; lifted by 3, +0xC set to -0x20) replaces the old one and +0x1C0 is given up. */
void EnemyModelBuild(gaddr cr, int32_t kind, int32_t mode)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gaddr treeptr;
    if (I32(cr) == EN_CR_DEATH_KIND)
        EffectsKillAttached(U32(cr + EN_CR_NODE), 0, -1);
    if (U32(cr + EN_CR_ATREE) != 0)
        AtreeFreeTree(GPTR(gaddr, cr + EN_CR_ATREE));
    if (U32(cr + EN_CR_NODE) != 0) {
        if (U32(U32(cr + EN_CR_NODE) + 0x1C) != 0) {
            gdl_guest_regs r = { 0 };
            r.a[0] = STR_EN_MODEL_KIDS;
            gdl_guest_call(FN_EN_FATAL_ERROR, &r);
        }
        MBRemoveNode(U32(cr + EN_CR_NODE), 0);
    }
    U32(cr + EN_CR_ATREE) = 0;
    U32(cr + EN_CR_NODE) = 0;
    U32(cr + 0x200) = 0;
    if (kind == 0x1C) {
        U32(cr + EN_CR_ATREE) = AtreeBuildFromFile(U32(EN_COMMON_FILE), STR_EN_COMMON_SET, cr + EN_CR_ATREE, STR_EN_COMMON_SET, 0x800u);
        U32(cr + 0x200) = 0x40400000u;
    } else if (U32(EN_LEVEL_FILES + 4u * (uint32_t)kind) != 0) {
        gaddr name = EnemyFileName(kind, mode, 0);
        U32(cr + EN_CR_ATREE) = AtreeBuildFromFile(U32(EN_LEVEL_FILES + 4u * (uint32_t)kind), name, cr + EN_CR_ATREE, name, 0x800u);
    }
    if (U32(cr + EN_CR_ATREE) == 0) {
        treeptr = 0;
    } else {
        gaddr node = MBNewNode(U32(EN_ROOT_NODE), G_MB_IDENTITY_MATRIX, 1);
        U32(cr + EN_CR_NODE) = node;
        MBNodeReparent(U32(U32(cr + EN_CR_ATREE)), node);
        treeptr = cr + EN_CR_ATREE;
    }
    AnimSeqTableBuild(treeptr, cr + 0xBC, STR_EN_SEQ_NAMES);
    if (U32(cr + EN_CR_NODE) == 0) {
        gaddr node = MBNewObjectNodeByName(EnemyFileName(kind, mode, 1), G_MB_IDENTITY_MATRIX, U32(EN_ROOT_NODE), 0);
        U32(cr + EN_CR_NODE) = node;
        MBNodeSetFlags(node, 0x800, 0);
    }
    if (U32(cr + EN_CR_NODE_1BC) != 0) {
        MBRemoveNode(U32(cr + EN_CR_NODE_1BC), 0);
        U32(cr + EN_CR_NODE_1BC) = 0;
    }
    int32_t k = I32(cr);
    if (k != 0x1B && k != 0 && k != 0x1C && k != 0x15) {
        int32_t pick;
        if (mode <= 0)
            pick = 0;
        else
            pick = mode < 4 ? mode - 1 : 2;
        int32_t type = I32(EN_FILE_TYPES + 4u * (uint32_t)kind);
        int32_t obj = MBOX_FindObject(U32(EN_EXTRA_OBJECT_NAMES + 4u * (uint32_t)pick), (uint32_t)type, (uint32_t)type, 1);
        gaddr node = MBNewObjectNode(obj, G_MB_IDENTITY_MATRIX, 0, 0x880u);
        U32(cr + EN_CR_NODE_1BC) = node;
        F32(node + 0x24) = en_bits_f(0x40400000u);
        U16(U32(cr + EN_CR_NODE_1BC) + 0xC) = 0xFFE0u;
    }
    if (U32(cr + EN_CR_NODE_1C0) != 0) {
        MBRemoveNode(U32(cr + EN_CR_NODE_1C0), 0);
        U32(cr + EN_CR_NODE_1C0) = 0;
    }
}

/* 0x80026154 enemy_80026154: sets up creature record `index` for a new creature of `kind` (`mode` the spawn mode,
 * `ai` its AI word) at `pos`: the kind and its tables (+0x208, +0x214), life state 1, the model (original code
 * 0x800259E8), the level value (EnemyTypeLevelValue: the mode, 2 from mode 4 on, 1 for AI 0x12) into +0x1E4 with
 * the record fields reset (EnemyRecordInit), the position (the floor height found at `pos`, plus +0x200),
 * the model node attached and the extra node (+0x1BC) moved with it. */
void EnemyRecordSetup(int32_t index, gaddr pos, int32_t kind, int32_t mode, int32_t ai)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    gaddr cr = EN_CREATURE(index);
    I32(cr) = kind;
    U32(cr + 0x204) = 0;
    F32(cr + 0x208) = F32(EN_KIND_TABLE_208 + 4u * (uint32_t)kind);
    U32(cr + 0x20C) = 0;
    U32(cr + 0x210) = 0;
    U32(cr + 0x218) = 0;
    U32(cr + 0x224) = 0;
    U32(cr + 0x228) = 0;
    U32(cr + 0x22C) = 0;
    I32(cr + EN_CR_STATE) = 1;
    U16(cr + 0x2B0) = 0;
    F32(cr + 0x214) = F32(EN_KIND_TABLE_214 + 4u * (uint32_t)kind);
    EnemyModelBuild(cr, kind, mode);
    if (mode >= 4)
        mode = 2;
    float level = EnemyTypeLevelValue((uint32_t)kind, ai == 0x12 ? 1 : mode);
    WorldAttachFromNode(cr + EN_CR_NODE, cr + 0x210, cr + 0x204);
    if (U32(cr + EN_CR_NODE) != 0) {
        F32(cr + EN_CR_POS) = F32(pos);
        F32(cr + EN_CR_POS + 4) = F32(pos + 4);
        F32(cr + EN_CR_POS + 8) = F32(pos + 8);
        F32(cr + EN_CR_POS + 4) = CollFloorHeight(pos, F32(EN_FLOOR_FALLBACK), en_bits_f(0x3DCCCCCDu), 2);
        MBNodeClearFlags(U32(cr + EN_CR_NODE), 2, 0);
        F32(cr + EN_CR_W1E4) = level;
        EnemyRecordInit(index, level, ai);
        F32(cr + EN_CR_POS + 4) = F32(cr + EN_CR_POS + 4) + F32(cr + 0x200);
    }
    WorldAttachToNode(cr + EN_CR_NODE);
    F32(cr + 0x270) = F32(cr + EN_CR_POS + 4);
    if (U32(cr + EN_CR_NODE_1BC) != 0) {
        U32(U32(cr + EN_CR_NODE_1BC) + 0x60) = U32(U32(cr + EN_CR_NODE) + 0x60);
        U32(U32(cr + EN_CR_NODE_1BC) + 0x64) = U32(U32(cr + EN_CR_NODE) + 0x64);
        U32(U32(cr + EN_CR_NODE_1BC) + 0x68) = U32(U32(cr + EN_CR_NODE) + 0x68);
    }
    if (U32(cr + EN_CR_ATREE) != 0)
        AtreeUpdate(cr + EN_CR_ATREE, 0, 2);
}

/* 0x800268F8 enemy_800268f8: creates a creature of `kind` (-2 / -3: one of four at random, with its AI word, mode
 * 2 / 3) at `pos` in spawn mode `mode` with facing direction `dir` and spawn distance `scale`, AI word `ai`
 * (EnemyAiForKind), for generator item `generator` (0 for none) and `force` (take a slot from another creature).
 * Results: the creature slot, or -1 (the game is in state 0x8007), -4 (spawning blocked: 0x8021CC6C with a
 * generator, or in a level while the boss camera holds), -5 (the kind has no loaded file / needs mode 4 and
 * up), -2 (no slot), -3 (every heading was blocked: the creature is taken away again).  A creature without
 * generator or of kind 0x1B is placed at once; otherwise the headings (8, or 2 for kind 0x12, 1 for AI 0xC)
 * are tried from a random one (VecTurnDir8 of `dir` times the radius + `scale`, EnemySpawnCheck from the
 * position raised by +0x214); the heading tried last goes into +0x23C.  Placing attaches the node, sets
 * action 1, starts the animation +0xC4 and plays the defined effect for a big creature (+0x220 above 2,
 * mode below 4, flag in 0x80226680). */
int32_t EnemySpawn(gaddr pos, int32_t kind, int32_t mode, gaddr dir, float scale, int32_t ai, gaddr generator, int32_t force)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x78);
    gaddr start = frame + 0x18, out = frame + 0x28, dirvec = frame + 0x38;
    uint32_t tried = 0;
    int32_t orig_kind = kind, slot, heads;
    gaddr cr;
    if (I32(EN_GAME_STATE) == 0x8007) {
        gdl_guest_frame_release();
        return -1;
    }
    if (I32(EN_BLOCKED_SPAWN) != 0 && generator != 0) {
        gdl_guest_frame_release();
        return -4;
    }
    if (I32(EN_KIND_D16C) >= 0 && I32(EN_BCAM_HOLD) != 0) {
        gdl_guest_frame_release();
        return -4;
    }
    ai = EnemyAiForKind((uint32_t)kind, mode, ai);
    if (kind == -2) {
        int32_t r = RandInt(4);
        mode = 2;
        kind = I32(EN_SPAWN_RANDOM_KINDS + 4u * (uint32_t)r);
        ai = I32(EN_SPAWN_RANDOM_KINDS + 0x10u + 4u * (uint32_t)r);
    } else if (kind == -3) {
        int32_t r = RandInt(4);
        mode = 3;
        kind = I32(EN_SPAWN_RANDOM_KINDS + 0x20u + 4u * (uint32_t)r);
        ai = I32(EN_SPAWN_RANDOM_KINDS + 0x30u + 4u * (uint32_t)r);
    }
    if ((uint32_t)(kind - 0x1B) >= 2u) {
        if (I32(EN_FILE_TYPES + 4u * (uint32_t)kind) < 0) {
            gdl_guest_frame_release();
            return -5;
        }
        if (I32(EN_FILE_KINDS + 4u * (uint32_t)kind) == 4 && mode < 4) {
            gdl_guest_frame_release();
            return -5;
        }
    }
    slot = EnemySlotFind((uint32_t)kind, force);
    if (slot < 0) {
        gdl_guest_frame_release();
        return -2;
    }
    EnemyRecordSetup(slot, pos, kind, mode, ai);
    cr = EN_CREATURE(slot);
    U32(cr + EN_CR_GENERATOR) = generator;
    if (generator == 0 || kind == 0x1B) {
        U32(cr + 0x23C) = 0;
    } else {
        float amount;
        int32_t first;
        heads = 8;
        if ((uint32_t)orig_kind < 0x18u) {
            switch (orig_kind) {
            case 1: case 4: case 5: case 7: case 8: case 10: case 11: case 14: case 15: case 19:
                tried = 0xFFCEu;
                break;
            case 0x12:
                heads = 2;
                break;
            default:
                break;
            }
        }
        F32(start) = F32(pos);
        F32(start + 4) = F32(pos + 4);
        F32(start + 8) = F32(pos + 8);
        F32(start + 4) = gfp_add(F32(pos + 4), F32(cr + 0x214), 0x80026B40u);
        if (ai == 0xC)
            heads = 1;
        if (kind == 0x11)
            amount = 0.0f;
        else
            amount = gfp_add(scale, F32(cr + EN_CR_RADIUS), 0x80026B68u);
        F32(dirvec) = gfp_mul(F32(dir), amount, 0x80026B70u);
        U32(dirvec + 4) = 0;
        F32(dirvec + 8) = gfp_mul(F32(dir + 8), amount, 0x80026B80u);
        first = RandInt(heads);
        int32_t h = first;
        do {
            if (((int32_t)(tried & 0xFFFFu) >> (h & 31) & 1) == 0) {
                F32(cr + 0x23C) = VecTurnDir8(GPTR(const float, dirvec), GPTR(float, out), (uint32_t)h);
                int32_t r = EnemySpawnCheck(start, out, slot);
                if (r > 0)
                    goto placed;
                if (r < 0)
                    tried |= 1u << (h & 31);
            }
            h = (h + 1) % heads;
        } while (h != first);
        MBNodeSetFlags(U32(cr + EN_CR_NODE), 2, 0);
        if (U32(cr + EN_CR_NODE_1BC) != 0)
            MBNodeSetFlags(U32(cr + EN_CR_NODE_1BC), 2, 0);
        I32(cr + EN_CR_STATE) = 0;
        gdl_guest_frame_release();
        return -3;
    }
placed:
    WorldAttachToNode(cr + EN_CR_NODE);
    I32(cr + EN_CR_ACTION) = 1;
    if (I32(cr + 0xC4) >= 0)
        AnimInit(GPTR(AnimState, cr + 0x58), I32(cr + 0xC4), 0, 0.0f, 1);
    if (gfp_lt(2.0f, F32(cr + EN_CR_HEIGHT), 0x80026C8Cu) && mode < 4) {
        if (I32(EN_SPAWN_FX_FLAG + 4u * (uint32_t)kind) != 0)
            gdl_call_i4(FN_EN_EFFECT_DEFINED, pos, (uint32_t)mode, 0, 0);
    }
    gdl_guest_frame_release();
    return slot;
}
