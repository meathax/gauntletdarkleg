/* Module "critter" (0x80092FA4 .. 0x8009C044), part 12 (wave 1): creating a
 * critter (CritterCreate) and its records, nodes, shadow, animation parts,
 * hit zones and health meter.  See critter.h.
 *
 * Verified (ledger): CritterRecordInit, CritterZonesInit.  The rest (CritterMeterAdd, CritterShadowAdd, CritterPartCopy,
 * CritterAnimsAdd, CritterNodesInit, CritterCreate) was compared only in a private build with call-logging models and is
 * not yet verified for the ledger (docs/symbols/evidence/dc_critter/README.md, wave 1). */
#include "gdl_fp.h"
#include "game/critter.h"
#include "game/anim.h"
#include "libm/gdl_libm.h"
#include "engine/mb_assets.h"
#include "math/gdl_math.h"
#include "os/gdl_os.h"

#define I16(a) GVAR(int16_t, a)
#define U32(a) GVAR(uint32_t, a)
#define I32(a) GVAR(int32_t, a)
#define F32(a) GVAR(float, a)

#define FN_HEALTH_METER_ADD   0x8009D48Cu /* HealthMeterAdd(name, segments, width, a, stack: b, flag, health) */
#define FN_FIND_OBJECT_CRT    0x800A67B8u /* MBOX_FindObject(name, model, model, 1) */
#define FN_NEW_OBJECT_NODE    0x800A26DCu /* MBNewObjectNode(object, matrix, 0, flags) */
#define FN_ATREE_BUILD_CRT    0x8006D7A0u /* AtreeBuild(set, inst, 0, 0x800) */
#define FN_NEW_NODE_CRT       0x800AB7B8u /* MBNewNode(parent, matrix, type) */
#define FN_NODE_REPARENT_CRT  0x800ABAF0u /* MBNodeReparent(node, parent) */
#define FN_ATREE_MOVE_NODE    0x8006E010u /* AtreeMoveNode(node, parent, list, move) */
#define FN_ATREE_FIND_MB_CRT  0x8006E964u /* AtreeFindMBNode(atree, name, size) */
#define FN_DEPTH_BIAS_CRT     0x800AC340u /* MBNodeSetDepthBias(node, bias, 1) */
#define FN_COLL_ZONE_OBJ      0x80076374u /* collision object of a zone (module collision, not decompiled) */
#define FN_COLL_PROBE_CRT     0x80077900u /* CollProbeVertical(pos, 0, 5.0, 4.0, stack: -1000.0, 0, 2) */
#define G_CRT_SHADOW_NAMES    0x80132BF0u /* gaddr[3] shadow object names */
#define G_CRT_PARENT_NODE     0x8021CD30u /* gaddr: node made by CreaturesReset (parent of the critter nodes) */
#define G_CRT_MOVE_USED_COUNT 0x8021D144u /* int32 [C] float words of G_CRT_MOVE_USED_POOL taken */
#define G_CRT_GROUP_USED_COUNT 0x8021D13Cu /* int32 [C] float words of G_CRT_GROUP_USED_POOL taken */
#define G_CRT_ZONE_COUNT_USED 0x8021D140u /* int32 [C] zone records of G_CRT_ZONE_POOL taken */
#define G_CRT_MOVE_USED_POOL  0x80236550u /* float[0x100] */
#define G_CRT_GROUP_USED_POOL 0x80237520u /* float[0x20] */
#define G_CRT_ZONE_POOL       0x802375B0u /* CZN_SIZE x 16 */
#define G_UNK_CCF0_CRT        0x8021CCF0u /* uint32 flags (bit 2: attach collision objects in the model viewer) */
#define STR_CRT_NO_TYPE       0x80132CD8u /* "...": no such type */
#define STR_CRT_ANIM_NO_ATREE 0x80132C40u /* message: an added animation names no atree */
#define STR_CRT_MOVES_FULL    0x80132C5Cu /* "Too many ... (max %d)" */
#define STR_CRT_GROUPS_FULL   0x80132C7Cu
#define STR_CRT_ZONES_FULL    0x80132C9Cu

/* 0x800949DC  Add the health meter of a critter whose type has flag 4
 * (name at type +4, three values from +0xE4.., +0xEA, flag 8 and the
 * critter's health); the meter index goes to +0x220 (-1 without one). */
void CritterMeterAdd(gaddr crit)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr type;
    int32_t meter = -1;
    gdl_guest_regs r = { { 0 } };

    gdl_guest_frame(0x28);
    type = U32(crit);
    if ((U32(type + CTY_FLAGS) & 4u) != 0) {
        r.a[0] = type + 4u;
        r.a[1] = (uint32_t)(int32_t)I16(type + 0xE4u);
        r.a[2] = (uint32_t)(int32_t)I16(type + 0xE6u);
        r.a[3] = (uint32_t)(int32_t)I16(type + 0xE8u);
        r.stack[0] = (uint32_t)(int32_t)I16(type + 0xEAu);
        r.stack[1] = (U32(type + CTY_FLAGS) >> 3) & 1u;
        r.stack[2] = U32(crit + CRT_HEALTH);
        r.stack_words = 3;
        gdl_guest_call(FN_HEALTH_METER_ADD, &r);
        meter = (int32_t)r.v0;
    }
    I16(crit + CRT_METER) = (int16_t)meter;
    gdl_guest_frame_release();
}

/* 0x80094928  Give a critter its shadow object (name by `kind`, 1 for kinds
 * above 2): a node at the critter's position, scale 3 (+0x24), +0xC -0x20,
 * kept at +0xA8. */
void CritterShadowAdd(gaddr crit, int32_t kind)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    int32_t k = kind > 2 ? 1 : kind;
    uint32_t model = (uint32_t)(int32_t)I16(U32(U32(crit) + CTY_FILE) + 0x1Au);
    gaddr obj = gdl_call_i4(FN_FIND_OBJECT_CRT, U32(G_CRT_SHADOW_NAMES + (uint32_t)k * 4u), model, model, 1);
    gaddr node = gdl_call_i4(FN_NEW_OBJECT_NODE, obj, G_MAT_IDENTITY_CRT, 0, 0x800);

    U32(crit + CRT_SHADOW) = node;
    F32(U32(crit + CRT_SHADOW) + 0x60u) = F32(crit + CRT_POS);
    F32(U32(crit + CRT_SHADOW) + 0x64u) = F32(crit + CRT_POS + 4u);
    F32(U32(crit + CRT_SHADOW) + 0x68u) = F32(crit + CRT_POS + 8u);
    F32(U32(crit + CRT_SHADOW) + 0x24u) = 3.0f;
    I16(U32(crit + CRT_SHADOW) + 0xCu) = -0x20;
}

/* 0x80094D34  Make part record `crit` use the animation tree copy of its
 * main record `main`: the tree words (+0x58..+0x9F) are copied, the tree
 * node of the part's name (type +0xC) becomes +0x58 (moved to the root:
 * AtreeMoveNode), the model +0xA4 is its first word, and the three node
 * references +0xAC, +0xB0, +0xC0 come from the part-node table. */
void CritterPartCopy(gaddr crit, gaddr main)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr type = U32(crit);
    gaddr set = U32(U32(main) + CTY_ANIM_SET);
    gaddr node;
    gaddr n;
    uint32_t k;
    int32_t idx;

    for (k = 0; k < 0x48u; k += 4u)
        U32(crit + 0x58u + k) = U32(main + 0x58u + k);
    idx = AtreeFindNodeIdx(U32(set + 0x0Cu), (int32_t)U32(set + 0x10u), U32(crit) + 0xCu, 0x10);
    node = U32(main + CRT_PART_NODES) + (uint32_t)idx * 0xC4u;
    U32(crit + 0x58u) = node;
    gdl_call_i4(FN_ATREE_MOVE_NODE, node, 0, 0, 0);
    U32(crit + 0xA4u) = U32(U32(crit + 0x58u));
    n = CritterPartNode(crit, I16(type + 0x4Cu), 0);
    U32(crit + 0xACu) = n;
    if ((U32(type + CTY_FLAGS) & 0x10u) != 0 && n != 0 && U32(n + 0x18u) != 0)
        U32(crit + 0xACu) = U32(n + 0x18u);
    U32(crit + 0xB0u) = CritterPartNode(crit, I16(type + 0x4Eu), 0);
    U32(crit + 0xC0u) = CritterPartNode(crit, I16(type + 0x50u), 0);
}

/* 0x80093E6C  Create the added animation parts of a critter (the ADDA list
 * of its type, +0x110): each takes an animation instance (CritterAnimInstAlloc,
 * appended to the chain at +0xA0 through +0x50), gets a node under the
 * critter's model (or the part named at +0xC when flag 1 is set, else the
 * default parent) at the entry's offset (+0x14) and its animation tree. */
void CritterAnimsAdd(gaddr crit, gaddr matrix)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gaddr e;

    for (e = U32(U32(crit) + CTY_ADDA_HEAD); e != 0; e = U32(e + 0x24u)) {
        gaddr inst = CritterAnimInstAlloc();

        if (inst == 0)
            continue;
        if (U32(crit + 0xA0u) == 0) {
            U32(crit + 0xA0u) = inst;
        } else {
            gaddr t = U32(crit + 0xA0u);

            if (U32(t + 0x50u) == 0) {
                U32(t + 0x50u) = inst;
            } else {
                do {
                    t = U32(t + 0x50u);
                } while (U32(t + 0x50u) != 0);
                U32(t + 0x50u) = inst;
            }
        }
        if (U32(e + 0x20u) == 0) {
            gdl_call_i4(FN_DEBUG_PRINTF_CRT, STR_CRT_ANIM_NO_ATREE, e + 4u, 0, 0);
        } else {
            gaddr parent = U32(G_CRT_PARENT_NODE);
            gaddr node;
            gaddr tree;

            if ((GVAR(uint16_t, e + 2u) & 1u) != 0) {
                if (GVAR(int8_t, e + 0xCu) == 0) {
                    parent = U32(crit + CRT_MODEL);
                } else {
                    parent = gdl_call_i4(FN_ATREE_FIND_MB_CRT, crit + 0x58u, e + 0xCu, 8, 0);
                    if (parent == 0)
                        parent = U32(crit + CRT_MODEL);
                }
            }
            node = gdl_call_i4(FN_NEW_NODE_CRT, parent, matrix, 1, 0);
            U32(inst + 0x48u) = node;
            F32(node + 0x60u) = F32(e + 0x14u);
            F32(U32(inst + 0x48u) + 0x64u) = F32(e + 0x18u);
            F32(U32(inst + 0x48u) + 0x68u) = F32(e + 0x1Cu);
            tree = gdl_call_i4(FN_ATREE_BUILD_CRT, U32(e + 0x20u), inst, 0, 0x800);
            U32(inst) = tree;
            gdl_call_i4(FN_NODE_REPARENT_CRT, U32(tree), U32(inst + 0x48u), 0, 0);
        }
    }
}

/* 0x80093FBC  Set up the hit zones of a critter (type +0xF4 of them, from the
 * NODE definitions at header +0x3C): the zone follows the part node named by
 * the definition (+0x10), or a node reached from it ("-n": n parents up
 * through +0x18, "+n": n children down through +0x1C, any other name: the
 * part of that node name); depth bias, the flash and health words, the DAMG
 * binding and, in the model viewer with flag 2 of 0x8021CCF0, a collision
 * object. */
void CritterZonesInit(gaddr crit)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    gaddr type = U32(crit);
    gaddr def;
    int32_t i;
    gaddr frame = gdl_guest_frame(0x40);

    (void)frame;
    if (I16(type + CTY_ZONE_COUNT) > 0) {
        def = U32(U32(type + 0x10Cu) + CHD_NODE_PTR) + (uint32_t)(int32_t)I16(type + 0xF6u) * 0x48u;
        I16(crit + CRT_ZONE_HIT) = -1;
        for (i = 0; i < I16(U32(crit) + CTY_ZONE_COUNT); i++, def += 0x48u) {
            gaddr z = U32(crit + CRT_ZONES) + (uint32_t)i * CZN_SIZE;
            int8_t c;

            U32(z) = def;
            U32(z + 4u) = CritterPartNode(crit, I16(def + 0x10u), U32(crit + CRT_MODEL + 0u));
            U32(z + 8u) = U32(z + 4u);
            c = GVAR(int8_t, def + 0x2Cu);
            if (c != 0) {
                if (c == '-') {
                    int32_t n = GVAR(int8_t, def + 0x2Du) - 0x30, k;

                    for (k = 0; k < n; k++)
                        U32(z + 8u) = U32(U32(z + 8u) + 0x18u);
                } else if (c == '+') {
                    int32_t n = GVAR(int8_t, def + 0x2Du) - 0x30, k;

                    for (k = 0; k < n; k++)
                        U32(z + 8u) = U32(U32(z + 8u) + 0x1Cu);
                } else {
                    int32_t nidx = CritterNodeIndex(U32(crit), def + 0x2Cu, 0x10);

                    U32(z + 8u) = CritterPartNode(crit, nidx, U32(crit + CRT_MODEL));
                }
            }
            gdl_call_i4(FN_DEPTH_BIAS_CRT, U32(z + 4u), (uint32_t)(int32_t)I16(U32(z) + 0x12u), 1, 0);
            I32(z + CZN_FLASH) = -1;
            U32(z + CZN_DAMAGE) = 0;
            F32(z + CZN_HEALTH) = F32(U32(z) + 0x40u) * F32(crit + CRT_HEALTH);
            CritterDamgBind(U32(U32(crit) + 0x10Cu), I16(U32(z) + 0x46u), U32(U32(U32(crit) + CTY_FILE) + 0x20u));
            if (I32(G_GAME_MODE_CRT) >= 2 && (U32(G_UNK_CCF0_CRT) & 2u) != 0) {
                gdl_guest_regs r = { { 0 } };

                r.f12 = U32(U32(z) + 0x20u);
                r.f14 = 0;
                r.a[0] = 0;
                r.a[1] = 0;
                r.a[2] = 0;
                r.a[3] = U32(z + 4u);
                r.stack[0] = U32(z) + 0x14u;
                r.stack[1] = 0x7Fu;
                r.stack_words = 2;
                gdl_guest_call(FN_COLL_ZONE_OBJ, &r);
                U32(z + 0x3Cu) = r.v0;
            }
        }
    }
    gdl_guest_frame_release();
}

/* 0x80094740  Initialise a critter record for type `type`: cleared, all
 * indexes -1, health = type +0xCC, and the per-record float tables (move use
 * times, group use times, hit zones) taken from their pools (fatal when a
 * pool overflows). */
void CritterRecordInit(gaddr crit, gaddr type)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    int32_t k;

    OsMemset(GPTR(void, crit), 0, CRITTER_SIZE);
    I16(crit + CRT_MOVE) = -1;
    I16(crit + CRT_GROUP) = -1;
    I16(crit + 0x106u) = -1;
    I16(crit + CRT_GROUP_STEP) = -1;
    I16(crit + 0x10Cu) = -1;
    I16(crit + 0x10Eu) = -1;
    I16(crit + 0x110u) = -1;
    I16(crit + 0x276u) = -1;
    I16(crit + CRT_WHITE) = -1;
    U32(crit + CRT_TYPE) = type;
    U32(crit + CRT_STATE) = 0;
    I16(crit + CRT_NEXT_MOVE) = 0;
    I16(crit + CRT_FADE) = 0;
    I32(crit + CRT_TINT_TEX) = -1;
    I16(crit + CRT_TINT) = 0;
    I16(crit + 0x282u) = 0;
    U32(crit + 0x284u) = 0;
    U32(crit + 0x238u) = 0;
    U32(crit + CRT_HEALTH) = U32(type + CTY_DAMAGE_BASE);
    for (k = 3; k >= 0; k--)
        I16(crit + CRT_HIT_ID + 2u * (uint32_t)k) = -1;
    if (I16(type + CTY_MOVE_COUNT) > 0) {
        U32(crit + CRT_MOVE_USED) = G_CRT_MOVE_USED_POOL + (uint32_t)I32(G_CRT_MOVE_USED_COUNT) * 4u;
        OsMemset(GPTR(void, U32(crit + CRT_MOVE_USED)), 0, (int32_t)((uint32_t)(int32_t)I16(type + CTY_MOVE_COUNT) << 2));
        I32(G_CRT_MOVE_USED_COUNT) = I32(G_CRT_MOVE_USED_COUNT) + I16(type + CTY_MOVE_COUNT);
        if (I32(G_CRT_MOVE_USED_COUNT) > 0x100)
            gdl_call_i4(FN_FATAL_ERROR_CRT, STR_CRT_MOVES_FULL, 0x100, 0, 0);
    }
    if (I16(type + CTY_GROUP_COUNT) > 0) {
        U32(crit + CRT_GROUP_USED) = G_CRT_GROUP_USED_POOL + (uint32_t)I32(G_CRT_GROUP_USED_COUNT) * 4u;
        OsMemset(GPTR(void, U32(crit + CRT_GROUP_USED)), 0, (int32_t)((uint32_t)(int32_t)I16(type + CTY_GROUP_COUNT) << 2));
        I32(G_CRT_GROUP_USED_COUNT) = I32(G_CRT_GROUP_USED_COUNT) + I16(type + CTY_GROUP_COUNT);
        if (I32(G_CRT_GROUP_USED_COUNT) > 0x20)
            gdl_call_i4(FN_FATAL_ERROR_CRT, STR_CRT_GROUPS_FULL, 0x20, 0, 0);
    }
    if (I16(type + CTY_ZONE_COUNT) > 0) {
        U32(crit + CRT_ZONES) = G_CRT_ZONE_POOL + (uint32_t)I32(G_CRT_ZONE_COUNT_USED) * CZN_SIZE;
        OsMemset(GPTR(void, U32(crit + CRT_ZONES)), 0, (int32_t)((uint32_t)(int32_t)I16(type + CTY_ZONE_COUNT) * CZN_SIZE));
        I32(G_CRT_ZONE_COUNT_USED) = I32(G_CRT_ZONE_COUNT_USED) + I16(type + CTY_ZONE_COUNT);
        if (I32(G_CRT_ZONE_COUNT_USED) > 0x10)
            gdl_call_i4(FN_FATAL_ERROR_CRT, STR_CRT_ZONES_FULL, 0x10, 0, 0);
    }
}

/* 0x80094A48  Build the scene nodes of a new critter at the position record
 * `src` (+0x18/+0x20: facing vector, +0x24..: position): the critter node,
 * yaw and matrix, the animation tree (model node +0xA4), the shadow (type
 * flag 1), the three part nodes, the floor height (CollProbeVertical: the
 * critter and its shadow are set on the floor), the node-space matrices, the
 * base and centre points and the hit centre (type +0x94.., or the position
 * when the type's y is not below 999). */
void CritterNodesInit(gaddr crit, gaddr src, int32_t shadow_kind)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    gaddr type;
    gaddr tree;
    gaddr n;
    float yaw;
    gdl_guest_regs r = { { 0 } };
    float x, y, z;

    gdl_guest_frame(0x38);
    type = U32(crit);
    U32(crit + CRT_NODE) = gdl_call_i4(FN_NEW_NODE_CRT, U32(G_CRT_PARENT_NODE), G_MAT_IDENTITY_CRT, 1, 0);
    yaw = gdl_atan2f(F32(src + 0x18u), F32(src + 0x20u));
    F32(crit + CRT_YAW_WANT) = yaw;
    F32(crit + CRT_YAW) = yaw;
    MatCopy3x3(GPTR(const float, G_MAT_IDENTITY_CRT), GPTR(float, crit + CRT_MATRIX));
    U32(crit + CRT_POS) = U32(src + 0x24u);
    U32(crit + CRT_POS + 4u) = U32(src + 0x28u);
    U32(crit + CRT_POS + 8u) = U32(src + 0x2Cu);
    MatRotateY(F32(crit + CRT_YAW), GPTR(float, crit + CRT_MATRIX));
    tree = gdl_call_i4(FN_ATREE_BUILD_CRT, U32(type + CTY_ANIM_SET), crit + CRT_ATREE, 0, 0x800);
    U32(crit + CRT_ATREE) = tree;
    U32(crit + CRT_MODEL) = U32(tree);
    gdl_call_i4(FN_NODE_REPARENT_CRT, U32(U32(crit + CRT_ATREE)), U32(crit + CRT_NODE), 0, 0);
    if ((U32(type + CTY_FLAGS) & 1u) != 0)
        CritterShadowAdd(crit, shadow_kind);
    n = CritterPartNode(crit, I16(type + 0x4Cu), 0);
    U32(crit + 0xACu) = n;
    if ((U32(type + CTY_FLAGS) & 0x10u) != 0 && n != 0 && U32(n + 0x18u) != 0)
        U32(crit + 0xACu) = U32(n + 0x18u);
    U32(crit + 0xB0u) = CritterPartNode(crit, I16(type + 0x4Eu), 0);
    U32(crit + CRT_FLASH_NODE) = CritterPartNode(crit, I16(type + 0x50u), 0);
    r.a[0] = crit + CRT_POS;
    r.a[1] = 0;
    r.a[2] = 0x40A00000u;
    r.a[3] = 0x40800000u;
    r.stack[0] = 0xC47A0000u;
    r.stack[1] = 0;
    r.stack[2] = 2;
    r.stack_words = 3;
    gdl_guest_call(FN_COLL_PROBE_CRT, &r);
    if (r.v0 != 0) {
        F32(crit + CRT_POS + 4u) = F32(G_COLL_PROBE_CRT + 0x28u) + F32(type + CTY_FLOOR_DY);
        if (U32(crit + CRT_SHADOW) != 0) {
            gaddr s = U32(crit + CRT_SHADOW);

            MatCopy3x3(GPTR(const float, G_COLL_PROBE_CRT), GPTR(float, s + 0x3Cu));
            F32(U32(crit + CRT_SHADOW) + 0x60u) = F32(crit + CRT_POS);
            F32(U32(crit + CRT_SHADOW) + 0x64u) = F32(crit + CRT_POS + 4u);
            F32(U32(crit + CRT_SHADOW) + 0x68u) = F32(crit + CRT_POS + 8u);
            F32(U32(crit + CRT_SHADOW) + 0x64u) = F32(G_COLL_PROBE_CRT + 0x28u);
        }
    } else {
        F32(crit + CRT_POS + 4u) = F32(crit + CRT_POS + 4u) + F32(type + CTY_FLOOR_DY);
    }
    MatCopy3x4(GPTR(const float, crit + CRT_MATRIX), GPTR(float, U32(crit + CRT_NODE) + 0x3Cu));
    MBMatrixToNodeSpace(GPTR(float, U32(crit + CRT_NODE) + 0x3Cu), U32(U32(crit + CRT_NODE) + 0x18u));
    MatCopy3x3(GPTR(const float, crit + CRT_MATRIX), GPTR(float, crit + 0x1E4u));
    x = F32(crit + CRT_POS);
    y = F32(crit + CRT_POS + 4u);
    z = F32(crit + CRT_POS + 8u);
    F32(crit + 0x208u) = x;
    F32(crit + 0x20Cu) = y;
    F32(crit + 0x210u) = z;
    F32(crit + CRT_BASE) = x;
    F32(crit + CRT_BASE + 8u) = z;
    F32(crit + CRT_CENTRE) = x;
    F32(crit + CRT_BASE + 4u) = y + F32(type + CTY_BASE_DY);
    {
        float y2 = F32(crit + CRT_POS + 4u) + F32(type + CTY_CENTRE_DY);

        U32(crit + 0xB4u) = U32(crit + CRT_MODEL);
        F32(crit + CRT_CENTRE + 8u) = F32(crit + CRT_POS + 8u);
        F32(crit + CRT_CENTRE + 4u) = y2;
    }
    MBNodeWorldMatrix(U32(crit + 0xB4u), GPTR(float, crit + 0x1B4u), 0);
    type = U32(crit);
    if (F32(type + 0x98u) < 999.0f) {
        U32(crit + 0x22Cu) = U32(type + 0x94u);
        U32(crit + 0x230u) = U32(type + 0x98u);
        U32(crit + 0x234u) = U32(type + 0x9Cu);
    } else {
        U32(crit + 0x22Cu) = U32(crit + 0x208u);
        U32(crit + 0x230u) = U32(crit + 0x20Cu);
        U32(crit + 0x234u) = U32(crit + 0x210u);
    }
    gdl_guest_frame_release();
}

/* 0x80094F14  Create the critter of type `type`, subtype `subtype` at the
 * position record `src`: the main record (nodes, added animations, hit zones,
 * meter) and the chain of its parts (child type index +0xF8 of each type;
 * each part copies the main record's animation tree).  Returns the main
 * record, 0 for an unknown type ("no such type" message), a type without an
 * animation set or when no record is free. */
gaddr CritterCreate(int32_t type, int32_t subtype, gaddr src)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    gaddr t = U32(G_CRITTER_TYPES + (uint32_t)subtype * 4u + (uint32_t)type * 0x18u);
    gaddr main;
    gaddr last;
    int16_t child;

    if (t == 0) {
        gdl_call_i4(FN_DEBUG_PRINTF_CRT, STR_CRT_NO_TYPE, (uint32_t)type, (uint32_t)subtype, 0);
        return 0;
    }
    if (U32(t + CTY_ANIM_SET) == 0)
        return 0;
    main = CritterInstAlloc();
    if (main == 0)
        return 0;
    CritterRecordInit(main, t);
    CritterNodesInit(main, src, subtype);
    CritterAnimsAdd(main, main + CRT_MATRIX);
    CritterZonesInit(main);
    CritterMeterAdd(main);
    child = I16(t + 0xF8u);
    GVAR(uint8_t, main + 0x222u) = 0;
    last = main;
    while (child >= 0) {
        gaddr ct = U32(U32(t + 0x10Cu) + CHD_TYPE_PTR) + (uint32_t)(int32_t)child * CTY_SIZE;
        gaddr part = CritterInstAlloc();

        CritterRecordInit(part, ct);
        CritterPartCopy(part, main);
        CritterZonesInit(part);
        CritterMeterAdd(part);
        U32(last + CRT_PART_NEXT) = part;
        U32(part + CRT_PARENT) = main;
        child = I16(ct + 0xF8u);
        GVAR(uint8_t, main + 0x222u) = (uint8_t)(GVAR(uint8_t, main + 0x222u) + 1u);
        last = part;
    }
    return main;
}
