/* Module world (0x8004CE88 .. 0x800527F4): world objects, world files, realm and level tables, level fog,
 * and small per-frame helpers.  See world.h. */
#include "gdl_fp.h"
#include "game/world.h"
#include "engine/mb_tree.h"
#include "engine/mb_assets.h"
#include "math/gdl_math.h" /* also ResDirBind, ResDirGet */
#include "libc/gdl_libc.h"
#include "game/anim.h" /* AtreePose*, AnimDataRelocate, AnimFileTexAnimsTick */
#include "gdl_guest_fp_ops.h" /* precise FP: the attach-point ADD.S at their raw PCs */

void TexmodAddScroll(gaddr file, int32_t model);           /* 0x8006F17C (texmod.h) */

/* level_logic.c (its header redefines player.h macros; declared here) */
void HudHidePlayer(int32_t player);                        /* 0x80024170 */
/* collision.h */
void EffectSetParams(int32_t id, float p98, uint32_t mode, float pa4, float size_rate, int32_t pa8); /* 0x80074CB0 */

static inline float fbits(uint32_t u) { return gdl_bits_float(u); }
#define I32(a) GVAR(int32_t, a)
#define U32(a) GVAR(uint32_t, a)
#define F32(a) GVAR(float, a)
#define S16(a) GVAR(int16_t, a)
#define U16(a) GVAR(uint16_t, a)
#define S8(a) GVAR(int8_t, a)
#define U8(a) GVAR(uint8_t, a)

static inline gaddr at(gaddr base, int32_t i, uint32_t size) { return base + (uint32_t)i * size; }
static inline gaddr realm(int32_t i) { return at(G_REALMS, i, sizeof(GameRealm)); }
static inline gaddr world_obj(int32_t i) { return at(U32(G_WORLD_OBJS), i, sizeof(WorldObj)); }
/* copy n words (bit copies: the original moves floats with lwc1 / swc1) */
static inline void copy_words(gaddr dst, gaddr src, uint32_t n)
{
    for (uint32_t k = 0; k < n; k++) U32(dst + 4 * k) = U32(src + 4 * k);
}
/* bridged call with up to two stack argument words */
static uint32_t call6(gaddr fn, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t s0, uint32_t s1,
                      uint32_t words)
{
    gdl_guest_regs r = { { a0, a1, a2, a3 } };
    r.stack[0] = s0;
    r.stack[1] = s1;
    r.stack_words = words;
    gdl_guest_call(fn, &r);
    return r.v0;
}

/* ---------------------------------------------------------------- world objects ---- */

/* 0x8004D184: OR of the flags (+0x10) of a list of world objects linked through +0x18. */
uint32_t WorldObjListFlags(gaddr obj)
{
    uint32_t flags = 0;
    while (obj != 0) {
        flags |= U32(obj + 0x10);
        obj = U32(obj + 0x18);
    }
    return flags;
}

/* 0x8004D4E8: the world object named `name` in the tree below `obj` (obj, its children, then its siblings);
 * 0 when there is none.  The child and sibling links are indices into G_WORLD_OBJS. */
gaddr WorldObjFindFrom(gaddr obj, gaddr name)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    while (obj != 0) {
        const WorldObj *o;
        if (gdl_strcmp(GPTR(const char, name), GPTR(const char, obj)) == 0)
            return obj;
        o = GPTR(const WorldObj, obj);
        if (o->child >= 0) {
            gaddr found = WorldObjFindFrom(world_obj(o->child), name);
            if (found != 0)
                return found;
        }
        if (o->sibling < 0)
            return 0;
        obj = world_obj(o->sibling);
    }
    return 0;
}

/* 0x8004D590: the world object named `name` in the started world. */
gaddr WorldObjFind(gaddr name)
{
    return WorldObjFindFrom(U32(G_WORLD_OBJS), name);
}

/* 0x8004E438: mark a world object as hit: an effect at `pos`, its node hidden (flag 2) and flag 0x10000000
 * set. */
void WorldObjEffectSpawn(gaddr obj, gaddr pos)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gdl_guest_frame(0x18);
    WorldObjEffectAt(pos);
    MBNodeSetFlags(U32(obj + 0x28), 2, 0);
    U32(obj + 0x10) |= 0x10000000u;
    gdl_guest_frame_release();
}

/* 0x800517D8: the break effect of a world object at `pos`: kind 0x42 in level 9 when that kind is loaded,
 * else kind 0x12; then its sound.  Returns the effect. */
gaddr WorldObjEffectAt(gaddr pos)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    int32_t kind;
    uint32_t mode;
    gaddr fx;
    gdl_guest_frame(0x38);
    if (I32(G_REALM_ID) == 9) {
        kind = 0x42;
        mode = 0x800;
    } else {
        kind = -1;
        mode = 0;
    }
    if (kind < 0 || U32(at(G_FX_TABLE, kind, 12)) == 0) {
        kind = 0x12;
        mode = 0x21;
    }
    {
        gdl_guest_regs r = { { (uint32_t)kind, pos, 0, gdl_fbits(0.0f) } };
        r.stack[0] = 0x2B;
        r.stack[1] = 0;
        r.stack[2] = 4;
        r.stack[3] = 0;
        r.stack_words = 4;
        gdl_guest_call(FN_EFFECT_SPAWN, &r);
        fx = r.v0;
    }
    EffectSetParams((int32_t)fx, fbits(0x42480000u) /* 50 */, mode, fbits(0x40A00000u) /* 5 */, 0.0f, 0);
    call6(FN_SOUND_AT, pos, 0, 0, 0, 0, 0, 0);
    gdl_guest_frame_release();
    return fx;
}

/* ---------------------------------------------------------------- world files ---- */

/* 0x8004D5B8: load the world file "worlds.rom" of `dir`; the second world is cleared. */
void WorldFileLoad(gaddr dir)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gdl_guest_frame(0x18);
    U32(G_WORLD_FILE_B) = 0;
    U32(G_WORLD_FILE) = call6(FN_FILE_LOAD, dir, STR_WLD_WORLDS_ROM, 0, 0, 0, 0, 0);
    gdl_guest_frame_release();
}

/* 0x8004D7C4 (no list entry: a stream callback): advance the destination of a stream record by the chunk
 * size unless the stream has completed (state 2). */
void WorldStreamAdvance(gaddr stream)
{
    if (I32(stream + 0x14) != 2)
        U32(stream + 0x08) = U32(stream + 0x08) + U32(stream + 0x0C);
}

/* 0x80050FD8 (no list entry): the same callback, second copy (used by LoadGauntWorld). */
void WorldLoadStreamAdvance(gaddr stream)
{
    if (I32(stream + 0x14) != 2)
        U32(stream + 0x08) = U32(stream + 0x08) + U32(stream + 0x0C);
}

/* 0x8004D9C4: start the background load of the world model of `dir` into the world's model set. */
int32_t WorldModelLoadStart(gaddr dir)
{
    return MBOX_BGLoadModelStart(dir, I32(G_WORLD_MODEL_SET));
}

/* 0x8004D9E8: poll the background model load. */
int32_t WorldModelLoadDone(void)
{
    return MBOX_BGLoadModelDone();
}

/* 0x8004DA04: start streaming "anim.rom" of `dir` into the world animation file (at most 0x2000 bytes per
 * chunk).  0 when the level has no animation file. */
int32_t WorldAnimStreamStart(gaddr dir)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    int32_t size, chunk;
    gdl_guest_frame(0x28);
    if (U32(G_WORLD_ANIM_FILE) == 0) {
        gdl_guest_frame_release();
        return 0;
    }
    size = (int32_t)call6(FN_FILE_SIZE, dir, STR_WLD_ANIM_ROM, 0, 0, 0, 0, 0);
    chunk = size < 0x2001 ? size : 0x2000;
    U32(G_WORLD_ANIM_STREAM) = call6(FN_FILE_STREAM_START, dir, STR_WLD_ANIM_ROM, 0, (uint32_t)chunk,
                                     U32(G_WORLD_ANIM_FILE), FN_WORLD_STREAM_CB, 2);
    gdl_guest_frame_release();
    return 1;
}

/* 0x8004DA9C: when the animation stream has a state, mark it consumed (-1) and build the world's animation
 * trees; 1 then, 0 while the state is 0. */
int32_t WorldAnimStreamDone(void)
{
    gaddr stream = U32(G_WORLD_ANIM_STREAM);
    gdl_guest_frame(0x18);
    if (I32(stream + 0x14) == 0) {
        gdl_guest_frame_release();
        return 0;
    }
    I32(stream + 0x14) = -1;
    call6(FN_ATREE_ALLOC, U32(G_WORLD_ANIM_FILE), U32(G_WORLD_MODEL_SET), 0xFFFFFFFFu, 0, 0, 0, 0);
    gdl_guest_frame_release();
    return 1;
}

/* 0x8004DAEC: debug display toggle of the two worlds: 1 -> 2 -> 3 -> 1 (always 1 without a second world);
 * marker node A is shown in modes with bit 0, node B in modes with bit 1. */
void WorldShowToggle(void)
{
    int32_t mode;
    gaddr n;
    if (U32(G_WORLD_FILE_B) == 0) {
        mode = 1;
    } else {
        mode = I32(G_WORLD_SHOW);
        if (mode == 1)
            mode = 2;
        else if (mode == 2)
            mode = 3;
        else
            mode = 1;
    }
    I32(G_WORLD_SHOW) = mode;
    n = U32(G_WORLD_NODE_A);
    if (n != 0) {
        if (I32(G_WORLD_SHOW) & 1)
            MBNodeClearFlags(n, 2, 0);
        else
            MBNodeSetFlags(n, 2, 0);
    }
    n = U32(G_WORLD_NODE_B);
    if (n != 0) {
        if (I32(G_WORLD_SHOW) & 2)
            MBNodeClearFlags(n, 2, 0);
        else
            MBNodeSetFlags(n, 2, 0);
    }
}

/* 0x8004DD6C: create the two marker nodes under `parent` (default: the world layer). */
void WorldMarkersCreate(gaddr parent)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    if (parent == 0)
        parent = U32(G_MB_LAYER_WORLD);
    U32(G_WORLD_NODE_A) = MBNewNode(parent, G_IDENTITY_3X4, 1);
    U32(G_WORLD_NODE_B) = MBNewNode(parent, G_IDENTITY_3X4, 1);
}

/* 0x8004DDD8: forget the world: no marker nodes, no world files, no model set. */
void WorldReset(void)
{
    U32(G_WORLD_NODE_A) = 0;
    U32(G_WORLD_NODE_B) = 0;
    U32(G_WORLD_FILE) = 0;
    U32(G_WORLD_FILE_B) = 0;
    I32(G_WORLD_MODEL_SET) = -1;
}

/* 0x80050B14: load the animation file `name` of `dir` (model set chosen by the loader when `model_set` < 0)
 * and the world file; returns the model set. */
int32_t WorldLoadNamed(gaddr dir, gaddr name, int32_t model_set)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gdl_guest_frame(0x20);
    if (model_set < 0) {
        I32(G_WORLD_MODEL_SET) = (int32_t)call6(FN_ATREE_FILE_LOAD, dir, G_WORLD_ANIM_FILE, name,
                                                (uint32_t)model_set, 0, 0, 0);
        WorldFileLoad(dir);
    } else {
        I32(G_WORLD_MODEL_SET) = model_set;
    }
    gdl_guest_frame_release();
    return I32(G_WORLD_MODEL_SET);
}

/* ---------------------------------------------------------------- attach points ---- */
/* An attach context: +0 MBNode (or 0), +4 a 3x4 matrix (rotation, then the position at +0x28), +0x34 flags
 * (1: offsets ignored, 2: offsets not rotated), +0x38 point B, +0x44 point A. */

/* the matrix position plus `offset` (rotated by the matrix unless flag 2), or the position alone.  Precise FP: `pc`
 * is the first ADD.S of the flag-2 path (the others at +0x10, +0x24); the rotated path adds at +0x38, +0x48, +0x58. */
static void attach_point(gaddr ctx, gaddr offset, gaddr out, uint32_t pc)
{
    if (offset == 0 || (U32(ctx + 0x34) & 1)) {
        copy_words(out, ctx + 0x28, 3);
    } else if (U32(ctx + 0x34) & 2) {
        F32(out + 0) = gfp_add(F32(ctx + 0x28), F32(offset + 0), pc);
        F32(out + 4) = gfp_add(F32(ctx + 0x2C), F32(offset + 4), pc + 0x10u);
        F32(out + 8) = gfp_add(F32(ctx + 0x30), F32(offset + 8), pc + 0x24u);
    } else {
        float v[3];
        MatRotateVec(GPTR(const float, offset), v, GPTR(const float, ctx + 4));
        F32(out + 0) = gfp_add(F32(ctx + 0x28), v[0], pc + 0x38u);
        F32(out + 4) = gfp_add(F32(ctx + 0x2C), v[1], pc + 0x48u);
        F32(out + 8) = gfp_add(F32(ctx + 0x30), v[2], pc + 0x58u);
    }
}

/* 0x8004E480: point A (+0x44) of an attach context. */
void WorldAttachPointA(gaddr ctx, gaddr offset)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    attach_point(ctx, offset, ctx + 0x44, 0x8004E4D4u);
}

/* 0x8004E544: point B (+0x38) of an attach context. */
void WorldAttachPointB(gaddr ctx, gaddr offset)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    attach_point(ctx, offset, ctx + 0x38, 0x8004E598u);
}

/* 0x8004E608: both points. */
void WorldAttachPoints(gaddr ctx, gaddr a, gaddr b)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    WorldAttachPointA(ctx, a);
    WorldAttachPointB(ctx, b);
}

/* 0x8004E644: copy the context matrix to its node (+0x3C), in the node's parent space. */
void WorldAttachToNode(gaddr ctx)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr node;
    if (ctx == 0 || U32(ctx) == 0)
        return;
    MatCopy3x4(GPTR(const float, ctx + 4), GPTR(float, U32(ctx) + 0x3C));
    node = U32(ctx);
    MBMatrixToNodeSpace(GPTR(float, node + 0x3C), U32(node + 0x18));
}

/* 0x8004E690: take the context matrix from its node (world matrix) and update both points; without a node
 * the matrix becomes the identity. */
void WorldAttachFromNode(gaddr ctx, gaddr a, gaddr b)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    if (ctx == 0)
        return;
    if (U32(ctx) != 0) {
        MBNodeWorldMatrix(U32(ctx), GPTR(float, ctx + 4), 0);
        WorldAttachPoints(ctx, a, b);
    } else {
        MatCopy3x4(GPTR(const float, G_IDENTITY_3X4), GPTR(float, ctx + 4));
    }
}

/* ---------------------------------------------------------------- realms and levels ---- */

/* 0x8004E850 (no list entry): word i of the table at 0x801542F8. */
uint32_t WorldTable42f8(int32_t i)
{
    return U32(at(G_REALM_TABLE_4, i, 4));
}

/* 0x8004E9B8: G_REALM_BONUS = G_REALM_BONUS_BASE + the current realm's bonus. */
void WorldRealmBonusSet(void)
{
    I32(G_REALM_BONUS) = I32(G_REALM_BONUS_BASE) + GPTR(const GameRealm, realm(I32(G_REALM)))->bonus;
}

static inline int32_t level_count(gaddr data) { return S16(data + 0x18); }
static inline uint32_t level_flags(gaddr data, int32_t i) { return U32(U32(data + 0x1C) + ((uint32_t)i << 7) + 4); }

/* 0x8004EFB0 (no list entry): G_LEVEL_NEXT = the first level after the current one whose flags (+4) have a
 * bit of `mask` (with mask 0: the next level); unchanged when there is none. */
void WorldLevelNextSet(uint32_t mask)
{
    gaddr data = U32(G_WORLD_DATA);
    int32_t i = S16(data + 0x16) + 1;
    if (mask != 0) {
        for (;; i++) {
            if (!(i < level_count(data)))
                return;
            if (level_flags(data, i) & mask)
                break;
        }
    }
    data = U32(G_WORLD_DATA);
    if (i < level_count(data))
        U32(G_LEVEL_NEXT) = U32(data + 0x1C) + ((uint32_t)i << 7);
}

static inline int32_t level_code(int32_t r, int32_t level)
{
    return (int32_t)(((uint32_t)GPTR(const GameRealm, realm(r))->id << 8) | ((uint32_t)level & 0xFF));
}

/* 0x8004F198: code (realm id << 8 | level) of the next level whose flags have a bit of `mask` (mask 0: the
 * next level); after the last level of the realm, level 0 of the next open realm (wrapping through the 13
 * realms back to the current one).  Without world data: G_LEVEL_CODE_DEFAULT. */
int32_t WorldLevelNext(uint32_t mask)
{
    gaddr data = U32(G_WORLD_DATA);
    int32_t r = I32(G_REALM), i, cur;
    if (data == 0)
        return I32(G_LEVEL_CODE_DEFAULT);
    i = S16(data + 0x16) + 1;
    if (mask != 0) {
        for (;; i++) {
            if (!(i < level_count(data)))
                goto next_realm;
            if (level_flags(data, i) & mask)
                break;
        }
    }
    if (i < level_count(U32(G_WORLD_DATA)))
        return level_code(r, i);
next_realm:
    cur = I32(G_REALM);
    do {
        r++;
        if (!((uint32_t)r < REALM_COUNT))
            r = 0;
        if (GPTR(const GameRealm, realm(r))->open != 0)
            break;
    } while (r != cur);
    return level_code(r, 0);
}

/* 0x8004F2B8: code of the previous level whose flags have a bit of `mask` (mask 0: the previous level);
 * before the first level, the last level of the previous open realm (wrapping back to the current one;
 * level 0 when that realm has no last level).  Without world data: G_LEVEL_CODE_DEFAULT. */
int32_t WorldLevelPrev(uint32_t mask)
{
    gaddr data = U32(G_WORLD_DATA);
    int32_t r = I32(G_REALM), i, cur;
    const GameRealm *g;
    if (data == 0)
        return I32(G_LEVEL_CODE_DEFAULT);
    i = S16(data + 0x16) - 1;
    if (mask != 0) {
        while (i >= 0 && (level_flags(data, i) & mask) == 0)
            i--;
    }
    if (i >= 0)
        return level_code(r, i);
    i = 0;
    cur = I32(G_REALM);
    for (;;) {
        r--;
        if (!(-1 < r))
            r = 12;
        g = GPTR(const GameRealm, realm(r));
        if (g->open != 0 || r == cur)
            break;
    }
    if (g->last_level >= 0)
        i = g->last_level - 1;
    return level_code(r, i);
}

/* 0x8004F540: code of a level name "<realm letter><level digit>" ("A1" = realm A, level 0; the letter in
 * either case); -1 when no realm has the letter. */
int32_t WorldLevelCode(gaddr name)
{
    int8_t c = S8(name);
    int32_t id = -1;
    if (U8(G_CTYPE_BASE + 1 + c) & 2)
        c = (int8_t)(U8(name) - 0x20);
    else
        c = (int8_t)U8(name);
    for (uint32_t i = 0; i < REALM_COUNT; i++) {
        if (GPTR(const GameRealm, realm((int32_t)i))->letter == c) {
            id = GPTR(const GameRealm, realm((int32_t)i))->id;
            break;
        }
    }
    if (id < 0)
        return -1;
    return (int32_t)(((uint32_t)id << 8) | ((uint32_t)(S8(name + 1) - 0x31) & 0xFF));
}

/* 0x8004F5CC: name of the world with id `id` in the named-world table (record +0x10), when it has one; else
 * the name of the world data. */
gaddr WorldNameById(int32_t id)
{
    for (int32_t i = 0; i < 6; i++) {
        gaddr rec;
        if (I32(G_WORLD_NAME_IDS + 4 * (uint32_t)i) != id)
            continue;
        rec = U32(G_WORLD_NAME_RECS + 4 * (uint32_t)i);
        if (rec != 0 && S8(rec + 0x10) != 0)
            return rec + 0x10;
    }
    return U32(G_WORLD_DATA) + 4;
}

/* 0x8004F62C: name of the world data (+4). */
gaddr WorldDataName(void)
{
    return U32(G_WORLD_DATA) + 4;
}

/* 0x8004F63C: name of the current level (+8). */
gaddr WorldLevelName(void)
{
    return U32(G_LEVEL_INFO) + 8;
}

/* 0x8004F64C: "levels/level<name>" of the current level into `buf`. */
int32_t WorldLevelPath(gaddr buf)
{
    int32_t n;
    gdl_guest_frame(0x18);
    n = (int32_t)call6(FN_SPRINTF, buf, STR_LEVELS_LEVEL, U32(G_LEVEL_INFO) + 8, 0, 0, 0, 0);
    gdl_guest_frame_release();
    return n;
}

/* 0x8004F678: letter of the current realm ('A' without one); 'T' reads as 'G' unless `keep_t`. */
int32_t WorldRealmLetter(int32_t keep_t)
{
    int32_t r = I32(G_REALM);
    int8_t c;
    if (r < 0)
        c = 0x41;
    else
        c = GPTR(const GameRealm, realm(r))->letter;
    if (c == 0x54 && keep_t == 0)
        c = 0x47;
    return c;
}

/* 0x8004F6D8: 1 when `pattern` matches the current level name: the first character always, the next three
 * where the level name has one (a NUL in the level name matches anything). */
int32_t WorldLevelNameMatch(gaddr pattern)
{
    gaddr name = U32(G_LEVEL_INFO) + 8;
    if (S8(name) != S8(pattern))
        return 0;
    for (uint32_t k = 1; k < 4; k++) {
        if (S8(name + k) != 0 && S8(name + k) != S8(pattern + k))
            return 0;
    }
    return 1;
}

/* 0x8004F748 (with its case code 0x8004F770 .. 0x8004F794, list fragment code_8004f778): class of an enemy
 * subtype 0..40 (1, 3 or 4 in a repeating pattern, 9 from 26 on); 0 for subtype 25 and any other value. */
int32_t WorldEnemySubtypeClass(uint32_t subtype)
{
    static const uint8_t cls[41] = {
        1, 3, 4, 1, 3, 4, 1, 3, 4, 1, 3, 4, 1, 3, 4, 1, 4, 4, 1, 3, 4, 1, 1, 3, 4, 0,
        9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9,
    };
    if (!(subtype < 41))
        return 0;
    return cls[subtype];
}

/* ---------------------------------------------------------------- fog ---- */

/* 0x8004FC10: level fog from the current level record: +0x60 mode, colour +0x61..+0x63 (only when the far
 * value +0x70 is above 0), densities +0x6C / +0x70, start +0x74 / 10, end +0x78 / 10, +0x68 / 100. */
void WorldSetFog(void)
{
    gaddr fog = U32(G_LEVEL_INFO) + 0x60;
    uint32_t colour = 0;
    float start, end, k;
    if (0.0f < F32(fog + 0x10))
        colour = ((uint32_t)U8(fog + 1) << 16) | ((uint32_t)U8(fog + 2) << 8) | U8(fog + 3);
    start = F32(fog + 0x14) * fbits(0x3DCCCCCDu); /* 0.1 */
    end = F32(fog + 0x18) * fbits(0x3DCCCCCDu);
    k = F32(fog + 0x08) * fbits(0x3C23D70Au);     /* 0.01 */
    MBSetFog(colour, U8(fog), F32(fog + 0x0C), F32(fog + 0x10), start, end, k);
    I32(G_WORLD_FOG_SET) = 1;
}

/* 0x8004FCB8: uniform fade towards `colour`: both densities (1 - f) * 255, start 32. */
void WorldFogFade(float f, uint32_t colour)
{
    float d = (1.0f - f) * 255.0f;
    MBSetFog(colour, 0, d, d, 32.0f, 0.0f, 0.0f);
}

/* 0x8004FD0C: fog off. */
void WorldFogOff(void)
{
    MBSetFog(0, 0, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
}

/* ---------------------------------------------------------------- runestone screen helpers ---- */

/* 0x800518BC (no list entry): clear the four blits of the runestone screen (last first). */
void RuneBlitsClear(void)
{
    for (int32_t i = 3; i >= 0; i--)
        U32(G_RUNE_BLITS + 4 * (uint32_t)i) = 0;
}

/* 0x80051F0C (no list entry): number of line feeds in the runestone text (up to the first byte that is 0 or
 * has bit 7 set). */
int32_t RuneTextLines(void)
{
    int32_t n = 0;
    for (gaddr p = G_RUNE_TEXT; S8(p) > 0; p++) {
        if (S8(p) == 10)
            n++;
    }
    return n;
}

/* 0x80052378: free the blits of the runestone screen and hide the four player HUDs. */
void RuneScreenFree(void)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    I32(G_RUNE_SCREEN_ON) = 1;
    for (uint32_t i = 0; i < 4; i++) {
        gaddr *b = GPTR(gaddr, G_RUNE_BLITS + 4 * i);
        if (*b != 0)
            MBFreeBlit(*b);
        *b = 0;
    }
    if (U32(G_RUNE_BLIT_4) != 0)
        MBFreeBlit(U32(G_RUNE_BLIT_4));
    U32(G_RUNE_BLIT_4) = 0;
    for (uint32_t i = 0; i < 8; i++) {
        gaddr *b = GPTR(gaddr, G_RUNE_BLITS_8 + 4 * i);
        if (*b != 0)
            MBFreeBlit(*b);
        *b = 0;
    }
    for (int32_t i = 0; i < 4; i++)
        HudHidePlayer(i);
}

/* 0x80052570: centre of the base point and the playing players (state 1 or 10).  The first player's height is
 * counted twice instead of being added to the base height (original behaviour). */
void RunePlayersCentre(gaddr out)
{
    float n = 1.0f;
    copy_words(out, G_RUNE_BASE, 3);
    for (uint32_t i = 0; i < 4; i++) {
        gaddr p = G_PLAYERS + i * PLAYER_SIZE;
        int32_t st = I32(p + 0xC8);
        if (st != 1 && st != 10)
            continue;
        F32(out + 0) = F32(p + 0x34) + F32(out + 0);
        F32(out + 4) = F32(p + 0x38) + F32(out + 4);
        F32(out + 8) = F32(p + 0x3C) + F32(out + 8);
        if (n == 1.0f)
            F32(out + 4) = F32(p + 0x38) + F32(p + 0x38);
        n = n + 1.0f;
    }
    for (uint32_t k = 0; k < 3; k++)
        F32(out + 4 * k) = F32(out + 4 * k) / n;
}

/* ---------------------------------------------------------------- world start ---- */
float gdl_sqrtf(float x);                                  /* 0x801170E4 */

static inline gaddr rel(gaddr file, uint32_t off) { return file + U32(file + off); }

/* 0x8004D1A4: bind a world file to a world header: the file offsets become addresses (objects +0, ...), the
 * bounds (min, max, extent, centre), the inverse of the scale +0x3C, a cleared byte array from the level
 * heap, and (file version >= 1: tag 0xF00BAB00 in +0x60) the animation entries with their poses (each
 * animated object gets flag 0x02000000) and (version >= 2) the particle-system definitions.  Returns the
 * object base. */
gaddr WorldFileBind(gaddr hdr, gaddr file)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    int32_t version = 0;
    uint32_t maxx;
    gdl_guest_frame(0x38);
    U32(hdr + 0x00) = rel(file, 0x04);
    U32(hdr + 0x04) = rel(file, 0x0C);
    U32(hdr + 0x08) = rel(file, 0x20);
    U32(hdr + 0x0C) = rel(file, 0x14);
    U32(hdr + 0x10) = rel(file, 0x1C);
    U32(hdr + 0x64) = rel(file, 0x4C);
    U32(hdr + 0x68) = rel(file, 0x54);
    U32(hdr + 0x6C) = rel(file, 0x5C);
    U32(hdr + 0x5C) = U32(file + 0x00);
    U32(hdr + 0x60) = U32(file + 0x08);
    U32(hdr + 0x70) = U32(file + 0x48);
    U32(hdr + 0x74) = U32(file + 0x50);
    U32(hdr + 0x78) = U32(file + 0x58);
    copy_words(hdr + 0x14, file + 0x24, 3); /* min */
    maxx = U32(file + 0x30);
    U32(hdr + 0x20) = maxx;                 /* max */
    U32(hdr + 0x24) = U32(file + 0x34);
    U32(hdr + 0x28) = U32(file + 0x38);
    F32(hdr + 0x2C) = gdl_bits_float(maxx) - F32(hdr + 0x14);
    F32(hdr + 0x30) = F32(hdr + 0x24) - F32(hdr + 0x18);
    F32(hdr + 0x34) = F32(hdr + 0x28) - F32(hdr + 0x1C);
    for (uint32_t k = 0; k < 3; k++) /* centre */
        F32(hdr + 0x38 + 4 * k) = F32(hdr + 0x2C + 4 * k) * 0.5f + F32(hdr + 0x14 + 4 * k);
    U32(hdr + 0x44) = U32(file + 0x3C);
    if (F32(file + 0x3C) == 0.0f)
        F32(hdr + 0x48) = 0.0f;
    else
        F32(hdr + 0x48) = 1.0f / F32(file + 0x3C);
    U32(hdr + 0x4C) = U32(file + 0x40);
    I32(hdr + 0x54) = 1;
    U32(hdr + 0x50) = U32(file + 0x44);
    U32(hdr + 0x58) = call6(FN_HEAP_ALLOC, U32(file + 0x08), 0, 0, 0, 0, 0, 0);
    for (int32_t i = 0; i < I32(file + 0x08); i++)
        U8(U32(hdr + 0x58) + (uint32_t)i) = 0;
    if ((U32(file + 0x60) & 0xF00BAB00u) == 0xF00BAB00u)
        version = (int32_t)(U32(file + 0x60) & 0xFF);
    if (version > 0 && U32(file + 0x64) != 0) {
        gaddr anims = file + U32(file + 0x64);
        AnimDataRelocate(anims, 0);
        U32(hdr + 0x90) = anims; /* AnimDataRelocate returns the header it relocated in place */
        U32(hdr + 0x88) = rel(file, 0x6C);
        I32(hdr + 0x8C) = I32(file + 0x68);
        U32(hdr + 0x94) = call6(FN_HEAP_ALLOC, (uint32_t)I32(file + 0x68) * 0xA0u, 0, 0, 0, 0, 0, 0);
        for (int32_t i = 0; i < I32(hdr + 0x8C); i++) {
            gaddr e = U32(hdr + 0x88) + ((uint32_t)i << 4);
            gaddr obj;
            U32(e + 0x0C) = file + U32(e + 0x0C);
            AtreePoseInit(GPTR(AtreePose, U32(hdr + 0x94) + (uint32_t)i * 0xA0u),
                          U32(U32(hdr + 0x88) + ((uint32_t)i << 4) + 0x0C));
            U16(U32(hdr + 0x88) + ((uint32_t)i << 4) + 6) = 0x101;
            e = U32(hdr + 0x88) + ((uint32_t)i << 4);
            obj = U32(hdr + 0x00) + (uint32_t)(int32_t)S16(e) * 0x3Cu;
            U32(obj + 0x10) |= 0x02000000u;
        }
    } else {
        U32(hdr + 0x90) = 0;
        U32(hdr + 0x88) = 0;
        I32(hdr + 0x8C) = 0;
        U32(hdr + 0x94) = 0;
    }
    if (version < 2 || !(I32(file + 0x74) > 0)) {
        U32(hdr + 0x98) = 0;
        U32(hdr + 0x9C) = 0;
    } else {
        U32(hdr + 0x98) = file + U32(file + 0x74);
        U32(hdr + 0x9C) = U32(file + 0x70);
    }
    gdl_guest_frame_release();
    return U32(hdr + 0x00);
}

/* 0x8004CE88: the node of a world object, under its parent object's node (no parent: G_WORLD_NODE_PARENT):
 * position from the object (a static object below a parent gets the parent's position added; a dynamic
 * parent of a static object is a fatal error), node flags from the object's word +0x18 (which then becomes
 * the parent link), flag 0x02000000 inherited, node flags for object flags 0x1 (without 0x1000), 0x8000
 * and 0x400 (depth bias -2). */
gaddr WorldObjAttach(gaddr obj, gaddr parent)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr node;
    uint32_t mask;
    gdl_guest_frame(0x20);
    node = MBNewNode(parent != 0 ? U32(parent + 0x28) : U32(G_WORLD_NODE_PARENT), 0, 1);
    copy_words(node + 0x60, obj + 0x1C, 3);
    if (parent != 0 && (U32(obj + 0x10) & 0x01001000u) == 0) {
        if (U32(parent + 0x10) & 0x01001000u)
            call6(FN_FATAL_ERROR, STR_DYNAMIC_PARENT, 0, 0, 0, 0, 0, 0);
        F32(obj + 0x1C) = F32(parent + 0x1C) + F32(obj + 0x1C);
        F32(obj + 0x20) = F32(parent + 0x20) + F32(obj + 0x20);
        F32(obj + 0x24) = F32(parent + 0x24) + F32(obj + 0x24);
    }
    mask = U32(obj + 0x18);
    U32(obj + 0x18) = parent;
    MBNodeSetFlags(node, mask, 0);
    if (parent != 0 && (U32(parent + 0x10) & 0x02000000u))
        U32(obj + 0x10) |= 0x02000000u;
    if ((U32(obj + 0x10) & 0x1001u) == 1)
        MBNodeSetFlags(node, 4, 0);
    if (U32(obj + 0x10) & 0x8000u)
        MBNodeSetFlags(node, 1, 0);
    if (U32(obj + 0x10) & 0x400u)
        MBNodeSetDepthBias(node, -2, 1);
    gdl_guest_frame_release();
    return node;
}

/* 0x8004CFF4: nodes for `obj`, its children and its following siblings, under `parent`: a particle-system
 * object (flag 0x800, name "...PSYS<letter>") gets a node and psys definition <letter> - 'A' of the level
 * header; an object that already had a node gets a new one showing its own model; any other a group node.
 * The children of an object with a bad psys name go under `parent`. */
void WorldPsysCreate(gaddr base, gaddr obj, gaddr parent)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    /* No guest frame: the routine recurses once per tree level, and real world trees are deeper than the
     * harness's scratch stack allows for 0x30-byte frames; nothing of the original's frame is visible (its
     * bridged callees take no frame addresses). */
    for (;;) {
        gaddr sub;
        if (U32(obj + 0x10) & 0x800u) {
            char *hit = gdl_strstr(GPTR(const char, obj), GPTR(const char, STR_PSYS));
            if (hit == 0) {
                call6(FN_DEBUG_PRINTF, STR_PSYS_BAD_NAME, obj, 0, 0, 0, 0, 0);
                sub = parent;
            } else {
                int32_t idx;
                gaddr p = gdl_guest(hit);
                U32(obj + 0x28) = WorldObjAttach(obj, parent);
                idx = S8(p + 4) - 0x41;
                sub = obj;
                if (idx < 0 || !(idx < I32(G_LEVEL_HEADER + 0x9C)))
                    call6(FN_DEBUG_PRINTF, STR_PSYS_MAX, (uint32_t)idx, (uint32_t)(I32(G_LEVEL_HEADER + 0x9C) - 1), 0, 0,
                          0, 0);
                else
                    call6(FN_MB_NEW_WORLD_PSYS, 0, U32(obj + 0x28), U32(G_LEVEL_HEADER + 0x98) + (uint32_t)idx * 0x138u,
                          U32(obj + 0x10) & 0x1000u, obj, 0, 1);
            }
        } else if (U32(obj + 0x28) != 0) {
            gaddr mark = gdl_guest_stack_save(); /* MBOX_FindObject takes scratch per call; a world has hundreds */
            U32(obj + 0x28) = WorldObjAttach(obj, parent);
            MBSetObjectByName(U32(obj + 0x28), obj);
            gdl_guest_stack_restore(mark);
            sub = obj;
        } else {
            U32(obj + 0x28) = WorldObjAttach(obj, parent);
            sub = obj;
        }
        if (S16(obj + 0x2E) >= 0)
            WorldPsysCreate(base, at(base, S16(obj + 0x2E), 0x3C), sub);
        if (S16(obj + 0x2C) < 0)
            break;
        obj = at(base, S16(obj + 0x2C), 0x3C);
    }
}

/* 0x8004DBE8: start the loaded worlds: bind each world file to its header, create the object nodes below the
 * marker nodes, apply the debug texture override / node flag of the main world (detail level 2 and up) and
 * the texture override of the second world, then step the display toggle from the number of worlds. */
void WorldStart(void)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gdl_guest_frame(0x28);
    I32(G_WORLD_SHOW) = 0;
    if (U32(G_WORLD_FILE) != 0) {
        gaddr base = WorldFileBind(G_LEVEL_HEADER, U32(G_WORLD_FILE));
        U32(G_WORLD_OBJS) = base;
        U32(G_WORLD_NODE_PARENT) = U32(G_WORLD_NODE_A);
        WorldPsysCreate(base, base, 0);
        if (!(I32(G_GAME_OPTIONS + 0x44) < 2)) {
            if (U32(G_DEBUG_FLAGS) & 0x100u)
                MBNodeSetTexOverride(U32(G_WORLD_NODE_A), -2, U32(G_LEVEL_HEADER + 0x84), 1);
            if (!(I32(G_GAME_OPTIONS + 0x44) < 2) && (U32(G_DEBUG_FLAGS) & 0x800u))
                MBNodeSetFlags(U32(G_WORLD_NODE_A), 0x200000u, 1);
        }
        I32(G_WORLD_SHOW) = 1;
    } else {
        U32(G_WORLD_OBJS) = 0;
    }
    if (U32(G_WORLD_FILE_B) != 0) {
        gaddr base = WorldFileBind(G_WORLD_HEADER_B, U32(G_WORLD_FILE_B));
        U32(G_WORLD_OBJS_B) = base;
        U32(G_WORLD_NODE_PARENT) = U32(G_WORLD_NODE_B);
        WorldPsysCreate(base, base, 0);
        MBNodeSetTexOverride(U32(G_WORLD_NODE_B), -2, U32(G_LEVEL_HEADER + 0x84), 1);
        I32(G_WORLD_SHOW) = 2;
    } else {
        U32(G_WORLD_OBJS_B) = 0;
    }
    I32(G_WORLD_SHOW) = I32(G_WORLD_SHOW) - 1;
    WorldShowToggle();
    gdl_guest_frame_release();
}

/* ---------------------------------------------------------------- world animations ---- */
/* An animation entry (16 bytes, level header +0x88): +0 object index, +2 frames, +6 flags (1 playing,
 * 2 backwards, 0x100 loop, 0x200 ping-pong), +8 time in frames, +0xC key track.  Its pose (AtreePose, level
 * header +0x94) drives the object's node. */

/* end of a run of a looping entry: an object that breaks (flags 0x50000, none of the other 0x100F0000 bits)
 * spawns its effect at the node position (matrix in the frame at +0x18, position at +0x3C) */
static void anim_break(gaddr obj, gaddr frame)
{
    if ((U32(obj + 0x10) & 0x100F0000u) == 0x50000u) {
        MBNodeWorldMatrix(U32(obj + 0x28), GPTR(float, frame + 0x18), 0);
        WorldObjEffectSpawn(obj, frame + 0x3C);
    }
}

/* 0x8004DE08: one step of a world animation entry: the playing mode from the object flags (0x300000 stopped,
 * 0x100000 ping-pong, 0x200000 once, else loop), the pose decoded at the entry time and applied to the node
 * (rotation, position relative to the object, scale), then the time advanced by 30 frames per second of
 * G_ANIM_DT with the end-of-run handling.  Returns the key-track flags (0 when not playing). */
uint32_t WorldAnimStep(gaddr anim, gaddr pose, gaddr keys)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    gaddr obj, node, track, frame = gdl_guest_frame(0x60);
    uint32_t oflags, kflags;
    obj = U32(G_LEVEL_HEADER) + (uint32_t)(int32_t)S16(anim) * 0x3Cu;
    track = U32(pose);
    if (track == 0 || (node = U32(obj + 0x28)) == 0) {
        gdl_guest_frame_release();
        return 0;
    }
    oflags = U32(obj + 0x10);
    if ((oflags & 0x300000u) == 0x300000u)
        U16(anim + 6) = (uint16_t)(U16(anim + 6) & 0xFFFE);
    else if (oflags & 0x100000u)
        U16(anim + 6) = (uint16_t)((U16(anim + 6) & 0xFCFF) | 3);
    else if (oflags & 0x200000u)
        U16(anim + 6) = (uint16_t)((U16(anim + 6) | 1) & 0xFCFD);
    else
        U16(anim + 6) = (uint16_t)((U16(anim + 6) & 0xFFFD) | 0x101);
    if (!(U16(anim + 6) & 1)) {
        U32(obj + 0x10) &= 0xF7FFFFFFu;
        gdl_guest_frame_release();
        return 0;
    }
    kflags = U16(track);
    if ((kflags & 0xFFF) == 0) {
        MatCopy3x4(GPTR(const float, G_IDENTITY_3X4), GPTR(float, node + 0x3C));
        AtreePoseReset(GPTR(AtreePose, pose));
    } else {
        AtreePoseDecode_d1dc(pose, keys + U32(track + 4), kflags, U16(track + 2), U32(anim + 8),
                             (uint32_t)(int32_t)S16(anim + 2));
        if (kflags & 7) {
            if (kflags & 0x8000)
                MatFromAngles2(GPTR(float, node + 0x3C), GPTR(const float, pose + 0x10));
            else
                MatFromAngles3(GPTR(float, node + 0x3C), GPTR(const float, pose + 0x10));
        }
        if (kflags & 0x70) {
            F32(node + 0x60) = F32(obj + 0x1C) + F32(pose + 0x40);
            F32(node + 0x64) = F32(obj + 0x20) + F32(pose + 0x44);
            F32(node + 0x68) = F32(obj + 0x24) + F32(pose + 0x48);
        }
        if (kflags & 0x700) {
            U32(node + 4) |= 8;
            copy_words(node + 0x30, pose + 0x70, 3);
        }
    }
    U32(obj + 0x10) = (U32(obj + 0x10) & 0xFF3FFFFFu) | 0x08000000u;
    if (U16(anim + 6) & 2) { /* backwards */
        float t = -(F32(G_ANIM_DT) * 30.0f - F32(anim + 8));
        F32(anim + 8) = t;
        if (t < 0.0f) {
            uint16_t f = U16(anim + 6);
            if (f & 0x200) {
                F32(anim + 8) = 0.0f;
                U16(anim + 6) = (uint16_t)(f ^ 2);
            } else if (f & 0x100) {
                F32(anim + 8) = (float)(S16(anim + 2) - 1);
                anim_break(obj, frame);
            } else {
                F32(anim + 8) = 0.0f;
                U32(obj + 0x10) &= 0xF7FFFFFFu;
            }
            U32(obj + 0x10) |= 0x400000u;
            gdl_guest_frame_release();
            return kflags;
        }
        if ((int16_t)(int32_t)t < S16(anim + 2) - 2) {
            gdl_guest_frame_release();
            return kflags;
        }
    } else {
        float t = F32(G_ANIM_DT) * 30.0f + F32(anim + 8);
        int16_t now = (int16_t)(int32_t)t;
        int32_t last = S16(anim + 2) - 1;
        F32(anim + 8) = t;
        if (!(now < last)) {
            uint16_t f = U16(anim + 6);
            if (f & 0x200) {
                F32(anim + 8) = (float)last;
                U16(anim + 6) = (uint16_t)(f ^ 2);
            } else if (f & 0x100) {
                U32(anim + 8) = 0;
                anim_break(obj, frame);
            } else {
                F32(anim + 8) = (float)last;
                U32(obj + 0x10) &= 0xF7FFFFFFu;
            }
            U32(obj + 0x10) |= 0x800000u;
            gdl_guest_frame_release();
            return kflags;
        }
        if (!(now < 2)) {
            gdl_guest_frame_release();
            return kflags;
        }
    }
    /* near the start of a run (or the end, backwards): show a node that a break effect hid */
    if (U32(obj + 0x10) & 0x10000000u) {
        gaddr n = U32(obj + 0x28);
        U32(obj + 0x10) &= 0xEFFFFFFFu;
        MBNodeClearFlags(n, 2, 0);
    }
    gdl_guest_frame_release();
    return kflags;
}

/* 0x8004E220: per-frame update of the world animations: the texture animations of the world animation file,
 * then (while players play, or in attract) every animation entry, after publishing the key header's three
 * words. */
void WorldAnimsUpdate(void)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gaddr keys;
    gdl_guest_frame(0x28); /* the frame of the original: WorldAnimStep's frame (and the break effect position in it) sits below it */
    if (U32(G_LEVEL_HEADER + 0x7C) != 0)
        AnimFileTexAnimsTick(U32(G_LEVEL_HEADER + 0x7C));
    if ((!(I32(G_PLAYERS_ACTIVE) > 0) && !(I32(G_GAME_STATE) & 0x8000)) || I32(G_LEVEL_HEADER + 0x8C) == 0 ||
        U32(G_LEVEL_HEADER + 0x90) == 0) {
        gdl_guest_frame_release();
        return;
    }
    keys = U32(G_LEVEL_HEADER + 0x90);
    U32(G_WORLD_ANIM_KEYS_A) = U32(keys + 0);
    U32(G_WORLD_ANIM_KEYS_B) = U32(keys + 4);
    U32(G_WORLD_ANIM_KEYS_C) = U32(keys + 8);
    keys = U32(keys + 0x0C);
    for (int32_t i = 0; i < I32(G_LEVEL_HEADER + 0x8C); i++)
        WorldAnimStep(U32(G_LEVEL_HEADER + 0x88) + ((uint32_t)i << 4), U32(G_LEVEL_HEADER + 0x94) + (uint32_t)i * 0xA0u,
                      keys);
    gdl_guest_frame_release();
}

/* sqrt.s, falling back to the library sqrtf when the instruction gives a NaN (a sum of squares never does) */
static float sqrt_sum(float sum)
{
    float d = __builtin_sqrtf(sum);
    if (d != d)
        d = gdl_sqrtf(sum);
    return d;
}

/* 0x8004E30C: node of the animated world object nearest to `pos` and closer than `limit`; 0 when none is. */
gaddr WorldAnimNearestNode(gaddr pos, float limit)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    gaddr best = 0;
    for (int32_t i = 0; i < I32(G_LEVEL_HEADER + 0x8C); i++) {
        gaddr obj = U32(G_LEVEL_HEADER) + (uint32_t)(int32_t)S16(U32(G_LEVEL_HEADER + 0x88) + ((uint32_t)i << 4)) * 0x3Cu;
        float m[12], dx, dy, dz, d;
        MBNodeWorldMatrix(U32(obj + 0x28), m, 0);
        dx = m[9] - F32(pos + 0);
        dy = m[10] - F32(pos + 4);
        dz = m[11] - F32(pos + 8);
        d = sqrt_sum(dz * dz + (dx * dx + dy * dy));
        if (d < limit) {
            best = obj;
            limit = d;
        }
    }
    return best != 0 ? U32(best + 0x28) : 0;
}

/* ---------------------------------------------------------------- world data (realm files) ---- */


/* 0x8004E868: find the realm world-data files "worlddata/<realm name>.wad": each one present opens its realm
 * (the first gives the default level code), missing ones are reported; a heap buffer as large as the largest
 * file is allocated for WorldDataLoad; no realm and no world data are current. */
void WorldDataOpen(void)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    int32_t largest = 0;
    gdl_guest_frame(0x38);
    for (uint32_t i = 0; i < REALM_COUNT; i++) {
        gaddr r = realm((int32_t)i);
        call6(FN_SPRINTF, G_WORLD_DATA_PATH, STR_PCT_S_WAD, r + 4, 0, 0, 0, 0);
        if (call6(FN_FILE_EXISTS, STR_WORLDDATA, G_WORLD_DATA_PATH, 0, 0, 0, 0, 0) != 0) {
            int32_t size = (int32_t)call6(FN_FILE_SIZE, STR_WORLDDATA, G_WORLD_DATA_PATH, 0, 0, 0, 0, 0);
            if (largest < size)
                largest = size;
            I32(r + 0x10) = 1;
            if (I32(G_LEVEL_CODE_FIRST) < 0)
                I32(G_LEVEL_CODE_FIRST) = (int32_t)((uint32_t)I32(r) << 8);
        } else {
            call6(FN_DEBUG_PRINTF, STR_NO_WORLD_DATA_FILE, G_WORLD_DATA_PATH, 0, 0, 0, 0, 0);
        }
    }
    U32(G_WORLD_DATA_BUF) = call6(FN_HEAP_ALLOC, (uint32_t)largest, 0, 0, 0, 0, 0, 0);
    I32(G_WORLD_DATA_BUF_SIZE) = largest;
    I32(G_WORLD_DATA_ID) = -1;
    I32(G_REALM) = -1;
    I32(G_REALM_ID) = -1;
    I32(G_LEVEL_INDEX) = -1;
    I32(G_FIRST_NAMED_LEVEL) = -1;
    U32(G_WORLD_DATA) = 0;
    U32(G_LEVEL_INFO) = 0;
    gdl_guest_frame_release();
}

/* 0x8004E9FC: after a realm's world data is loaded: check that it has cameras and audio (fatal otherwise; the
 * message prints an uninitialised buffer, as the original), bind each level to its camera (+0x48 -> +0x50),
 * boss camera (+0x7C -> +0x5C), audio (+0x4A -> +0x54) and map (+0x4C -> +0x58) records, look up the name
 * sound "S_<level>NAME" of each named level (not in realm 12) and the realm sound list. */
void WorldDataParse(void)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x38), buf = frame + 0x10;
    if (U32(U32(G_WORLD_DATA) + 0x24) == 0)
        call6(FN_FATAL_ERROR, STR_NO_CAMERAS, buf, 0, 0, 0, 0, 0);
    if (U32(U32(G_WORLD_DATA) + 0x28) == 0)
        call6(FN_FATAL_ERROR, STR_NO_AUDIO, buf, 0, 0, 0, 0, 0);
    I32(G_FIRST_NAMED_LEVEL) = -1;
    for (int32_t i = 0; i < level_count(U32(G_WORLD_DATA)); i++) {
        gaddr lv = U32(U32(G_WORLD_DATA) + 0x1C) + ((uint32_t)i << 7), w;
        if (S16(lv + 0x48) < 0)
            S16(lv + 0x48) = 0;
        w = U32(G_WORLD_DATA);
        U32(lv + 0x50) = U32(w + 0x24) + (uint32_t)(int32_t)S16(lv + 0x48) * 0x6Cu;
        if (S16(lv + 0x7C) < 0)
            U32(lv + 0x5C) = 0;
        else
            U32(lv + 0x5C) = U32(w + 0x34) + (uint32_t)(int32_t)S16(lv + 0x7C) * 0x54u;
        if (S16(lv + 0x4A) < 0)
            S16(lv + 0x4A) = 0;
        w = U32(G_WORLD_DATA);
        U32(lv + 0x54) = U32(w + 0x28) + (uint32_t)(int32_t)S16(lv + 0x4A) * 0x3Cu;
        if (S16(lv + 0x4C) < 0)
            U32(lv + 0x58) = 0;
        else
            U32(lv + 0x58) = U32(w + 0x30) + (uint32_t)(int32_t)S16(lv + 0x4C) * 0x48u;
        if (U32(lv + 4) != 0) {
            if (I32(G_FIRST_NAMED_LEVEL) < 0)
                I32(G_FIRST_NAMED_LEVEL) = i;
            if (U32(lv + 4) != 0 && I32(G_REALM_ID) != 12) {
                call6(FN_SPRINTF, buf, STR_S_NAME, lv + 8, 0, 0, 0, 0);
                U32(U32(lv + 0x54) + 0x14) = call6(FN_AUDIO_FIND_SOUND, buf, 0, 1, 0, 0, 0, 0);
                continue;
            }
        }
        I32(U32(lv + 0x54) + 0x14) = -1;
    }
    for (int32_t i = 0; i < S16(U32(G_WORLD_DATA) + 0x1A); i++) {
        gaddr s = U32(U32(G_WORLD_DATA) + 0x2C) + (uint32_t)i * 0x18u;
        U32(s + 0x10) = call6(FN_AUDIO_FIND_SOUND, s, 0, 1, 0, 0, 0, 0);
    }
    gdl_guest_frame_release();
}

/* 0x8004EC34: make level `code` (realm id << 8 | level) current: a different realm loads its world data file
 * ("worlddata/<name>.wad": chunks WRLD, LEVL, ENMY, CAMS, AUDS, SNDS, MAPS, BCAM) and parses it; then the
 * level index (0 when out of range), the realm id, the current level record and the next level with flag 1.
 * A negative code does nothing.  The code is also kept in the caller's argument slot (as the original). */
void WorldDataLoad(int32_t code)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x38), world;
    int32_t id, level, i;
    U32(frame + 0x38) = (uint32_t)code;
    if (code < 0) {
        gdl_guest_frame_release();
        return;
    }
    id = code >> 8;
    level = code & 0xFF;
    if (I32(G_WORLD_DATA_ID) != id) {
        static const uint32_t tags[7] = { 0x4C45564Cu, 0x454E4D59u, 0x43414D53u, 0x41554453u, 0x534E4453u,
                                          0x4D415053u, 0x4243414Du }; /* LEVL ENMY CAMS AUDS SNDS MAPS BCAM */
        for (i = 0; i < REALM_COUNT; i++) {
            gaddr r = realm(i);
            if (I32(r) != id)
                continue;
            if (I32(r + 0x10) == 0) {
                call6(FN_FATAL_ERROR, STR_NO_WORLD_DATA, r + 4, 0, 0, 0, 0, 0);
                continue;
            }
            call6(FN_SPRINTF, G_WORLD_DATA_PATH, STR_PCT_S_WAD, r + 4, 0, 0, 0, 0);
            call6(FN_FILE_LOAD_INTO, STR_WORLDDATA, G_WORLD_DATA_PATH, U32(G_WORLD_DATA_BUF_SIZE), U32(G_WORLD_DATA_BUF),
                  0, 0, 0);
            ResDirBind(G_WORLD_DATA_DIR, U32(G_WORLD_DATA_BUF));
            U32(G_WORLD_DATA) = ResDirGet(G_WORLD_DATA_DIR, 0x57524C44u /* WRLD */, G_WORLD_COUNT);
            if (U32(G_WORLD_COUNT) == 0)
                call6(FN_FATAL_ERROR, STR_NO_WORLDS, G_WORLD_DATA_PATH, 0, 0, 0, 0, 0);
            for (int32_t k = 0; k < 7; k++) {
                gaddr v = ResDirGet(G_WORLD_DATA_DIR, tags[k], 0);
                U32(U32(G_WORLD_DATA) + 0x1C + 4 * (uint32_t)k) = v;
            }
            I32(G_WORLD_DATA_ID) = id;
            I32(G_REALM) = i;
            if (I32(r + 0x14) < 0)
                I32(r + 0x14) = S16(U32(G_WORLD_DATA) + 0x18);
            WorldDataParse();
            U32(G_REALM_POWERUPS) = r + 0x1C;
            break;
        }
        if (i == REALM_COUNT)
            call6(FN_FATAL_ERROR, STR_NO_WORLD_DATA_TYPE, (uint32_t)id, 0, 0, 0, 0, 0);
    }
    if (level < 0 || !(level < level_count(U32(G_WORLD_DATA))))
        level = 0;
    I32(G_REALM_ID) = id;
    I32(G_REALM_IS_12) = id == 12;
    I32(G_LEVEL_INDEX) = level;
    world = U32(G_WORLD_DATA);
    U32(G_LEVEL_CODE) = U32(frame + 0x38);
    S16(world + 0x16) = (int16_t)level;
    U32(G_LEVEL_INFO) = U32(world + 0x1C) + ((uint32_t)level << 7);
    for (i = level + 1; i < level_count(world); i++) {
        if (level_flags(world, i) & 1) {
            if (i < level_count(U32(G_WORLD_DATA)))
                U32(G_LEVEL_NEXT) = U32(U32(G_WORLD_DATA) + 0x1C) + ((uint32_t)i << 7);
            break;
        }
    }
    I32(G_LEVEL_COUNTDOWN_A) = 9;
    I32(G_LEVEL_COUNTDOWN_B) = 9;
    gdl_guest_frame_release();
}

/* 0x8004F050: load level `code`, or a valid one: an unknown or closed realm is replaced by the first open
 * realm (fatal "No valid worlds" when none is), a level out of range of the current realm by level 0; with a
 * `mask`, levels whose flags (+4) have none of its bits are skipped (WorldLevelNext).  Returns the code
 * loaded. */
int32_t WorldLevelLoadValid(int32_t code, uint32_t mask)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    int32_t id, level;
    gdl_guest_frame(0x28);
    for (;;) {
        id = code >> 8;
        level = code & 0xFF;
        if (I32(G_WORLD_DATA_ID) == id) {
            gaddr d = U32(G_WORLD_DATA);
            if (d == 0 || !(level < level_count(d)))
                level = 0;
        } else {
            uint32_t i;
            for (i = 0; i < REALM_COUNT; i++) {
                const GameRealm *g = GPTR(const GameRealm, realm((int32_t)i));
                if (g->id == id && g->open != 0)
                    break;
            }
            if (i == REALM_COUNT) {
                for (i = 0; i < REALM_COUNT; i++) {
                    const GameRealm *g = GPTR(const GameRealm, realm((int32_t)i));
                    if (g->open != 0) {
                        id = g->id;
                        break;
                    }
                }
                if (i == REALM_COUNT)
                    call6(FN_FATAL_ERROR, STR_NO_VALID_WORLDS, 0, 0, 0, 0, 0, 0);
            }
        }
        WorldDataLoad((int32_t)(((uint32_t)id << 8) | ((uint32_t)level & 0xFF)));
        if (mask == 0 || (U32(U32(G_LEVEL_INFO) + 4) & mask))
            break;
        code = WorldLevelNext(mask);
    }
    gdl_guest_frame_release();
    return (int32_t)(((uint32_t)id << 8) | ((uint32_t)level & 0xFF));
}

/* 0x8004F3A4: the next level of the attract rotation after `code`: in the next open realm (wrapping), the
 * first level from that realm's rotation position (+0x28) whose flags have bit 2; realms without such a
 * level are passed over.  The realm's rotation position moves on; returns the code loaded. */
int32_t WorldAttractNextLevel(int32_t code)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    int32_t id = code >> 8, r = 0, start, level, result;
    gaddr g;
    gdl_guest_frame(0x30);
    while (r < REALM_COUNT && I32(realm(r)) != id)
        r++;
    if (r == REALM_COUNT)
        r = 0;
    start = r;
    for (;;) {
        gaddr levels;
        for (;;) {
            r++;
            if (!((uint32_t)r < REALM_COUNT))
                r = 0;
            g = realm(r);
            if (I32(g + 0x10) != 0 || r == start)
                break;
        }
        level = I32(g + 0x28);
        if (!(level < I32(g + 0x14)))
            level = 0;
        id = I32(g);
        WorldDataLoad((int32_t)(((uint32_t)id << 8) | ((uint32_t)level & 0xFF)));
        levels = U32(U32(G_WORLD_DATA) + 0x1C);
        if (U32(levels + ((uint32_t)level << 7) + 4) & 2)
            break;
        {
            int32_t first = level, last = I32(g + 0x14);
            for (;;) {
                level++;
                if (!(level < last))
                    level = 0;
                if (level == first)
                    break;
                if (U32(levels + ((uint32_t)level << 7) + 4) & 2)
                    break;
            }
        }
        if (U32(U32(U32(G_WORLD_DATA) + 0x1C) + ((uint32_t)level << 7) + 4) & 2)
            break;
        start = r;
    }
    result = (int32_t)(((uint32_t)id << 8) | ((uint32_t)level & 0xFF));
    WorldDataLoad(result);
    level++;
    if (!(level < I32(realm(r) + 0x14)))
        level = 0;
    I32(realm(r) + 0x28) = level;
    gdl_guest_frame_release();
    return result;
}

/* 0x8004E708: load the world model of `dir` into a new model set when `model_set` < 0 and, when `file_out`
 * is given, its animation file "anim.rom" (0 when there is none) with its trees and (with `texmod`) its
 * texture scrolls.  Returns the model set. */
int32_t WorldAnimFileLoad(gaddr dir, gaddr file_out, int32_t texmod, int32_t model_set)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    int32_t m = model_set;
    gdl_guest_frame(0x28);
    if (m < 0)
        m = MBOX_LoadModelNew(dir);
    if (file_out != 0) {
        if (call6(FN_FILE_EXISTS, dir, STR_ANIM_ROM_2, 0, 0, 0, 0, 0) != 0) {
            U32(file_out) = call6(FN_FILE_LOAD, dir, STR_ANIM_ROM_2, 0, 0, 0, 0, 0);
            call6(FN_ATREE_ALLOC, U32(file_out), (uint32_t)m, 0xFFFFFFFFu, 0, 0, 0, 0);
        } else {
            U32(file_out) = 0;
        }
        if (U32(file_out) != 0 && texmod != 0)
            TexmodAddScroll(U32(file_out), m);
    }
    gdl_guest_frame_release();
    return m;
}

/* 0x8004E7CC: reserve a model set for the world model of `dir` and, when `buf_out` is given, a heap block as
 * large as its "anim.rom" (0 when there is none).  Returns the model set. */
int32_t WorldAnimFileReserve(gaddr dir, gaddr buf_out)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    int32_t m;
    gdl_guest_frame(0x28);
    m = MBOX_AllocModel(dir);
    if (buf_out != 0) {
        if (call6(FN_FILE_EXISTS, dir, STR_ANIM_ROM_2, 0, 0, 0, 0, 0) != 0)
            U32(buf_out) = call6(FN_HEAP_ALLOC, call6(FN_FILE_SIZE, dir, STR_ANIM_ROM_2, 0, 0, 0, 0, 0), 0, 0, 0, 0, 0, 0);
        else
            U32(buf_out) = 0;
    }
    gdl_guest_frame_release();
    return m;
}

/* 0x80050B80: load level `code` and, when `model_set` < 0, its world (WorldLoadStart, then LoadGauntWorld
 * until it reports done); returns the memory size of the worlds (word +0, 3 x +0x50 (2 x for the second
 * world), +0x58 of each world file). */
int32_t WorldLevelLoad(int32_t code, int32_t model_set)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    int32_t total = 0;
    gaddr f;
    gdl_guest_frame(0x40);
    WorldDataLoad(code);
    if (model_set < 0) {
        call6(FN_WORLD_LOAD_START, (uint32_t)code, 0, 0, 0, 0, 0, 0);
        while (call6(FN_LOAD_GAUNT_WORLD, 0, 0, 0, 0, 0, 0, 0) == 0)
            ;
    }
    f = U32(G_WORLD_FILE);
    if (f != 0)
        total = total + I32(f) + I32(f + 0x50) * 3 + I32(f + 0x58);
    f = U32(G_WORLD_FILE_B);
    if (f != 0)
        total = total + I32(f) + I32(f + 0x50) * 2 + I32(f + 0x58);
    gdl_guest_frame_release();
    return total;
}
