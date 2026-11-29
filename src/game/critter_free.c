/* Module "critter" (0x80092FA4 .. 0x8009C044), part 9: removing a critter
 * (after its death animation) with its parts, nodes, effects and animation
 * trees.  See critter.h. */
#include "gdl_fp.h"
#include "game/critter.h"
#include "game/anim.h"
#include "game/boss_hud.h"
#include "game/camera.h"
#include "game/effects.h"
#include "engine/mb_tree.h"

#define I16(a) GVAR(int16_t, a)
#define U32(a) GVAR(uint32_t, a)

/* 0x80093E20  Free an extra animation tree of a critter (chained from
 * +0xA0): its node tree (+0x00) and its model node (+0x48). */
void CritterExtraTreeFree(gaddr tree)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    if (U32(tree) != 0)
        AtreeFreeTree(GPTR(gaddr, tree));
    if (U32(tree + 0x48u) != 0)
        MBRemoveNode(U32(tree + 0x48u), 1);
    U32(tree + 0x48u) = 0;
}

/* 0x80094630  Remove critter `crit` and its parts: a boss (behaviour kind
 * 4) leaves the camera's tracking list, and the main record ends the boss
 * fight (BossDefeated); the parts are freed first (+0x224), then the
 * collision node (+0xB8), the shadow (+0xA8), the effects attached to the
 * model (+0xA4), the collision node again in mode 2 when +0xBC is set (as
 * the original does), the animation tree (+0x58), the scene node (+0x08)
 * and the extra trees (+0xA0).  The record becomes free (type 0). */
void CritterFree(gaddr crit)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    if (I16(U32(U32(crit + CRT_TYPE) + CTY_FILE) + 0x18u) == 4) {
        CameraTrackRemove(crit + CRT_NODE);
        if (U32(crit + CRT_PARENT) == 0)
            BossDefeated();
    }
    if (U32(crit + CRT_PART_NEXT) != 0) {
        CritterFree(U32(crit + CRT_PART_NEXT));
        U32(crit + CRT_PART_NEXT) = 0;
    }
    if (U32(crit + 0xB8u) != 0)
        MBRemoveNode(U32(crit + 0xB8u), 1);
    if (U32(crit + CRT_SHADOW) != 0)
        MBRemoveNode(U32(crit + CRT_SHADOW), 0);
    EffectsKillAttached(U32(crit + CRT_MODEL), 1, -1);
    if (U32(crit + 0xBCu) != 0)
        MBRemoveNode(U32(crit + 0xB8u), 2);
    if (U32(crit + CRT_ATREE) != 0)
        AtreeFreeTree(GPTR(gaddr, crit + CRT_ATREE));
    if (U32(crit + CRT_NODE) != 0)
        MBRemoveNode(U32(crit + CRT_NODE), 0);
    U32(crit + CRT_MODEL) = 0;
    while (U32(crit + 0xA0u) != 0) {
        CritterExtraTreeFree(U32(crit + 0xA0u));
        U32(crit + 0xA0u) = U32(U32(crit + 0xA0u) + 0x50u);
    }
    U32(crit + CRT_TYPE) = 0;
}

/* 0x80094274  Remove scene node `node` of critter `crit` (and with mode 2
 * its following siblings), children first: every reference to a removed
 * node goes, the animation part that held it (+0x98, +0x94 parts of 0xC4
 * bytes: node and +0x04 cleared), the moves that attack from that part
 * (+0x56 becomes -1) and the hit zones that followed it (+0x04). */
void CritterNodesRemove(gaddr crit, gaddr node, int32_t mode)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    while (node != 0) {
        gaddr next;
        int32_t a, k;

        if (U32(node + 0x1Cu) != 0)
            CritterNodesRemove(crit, U32(node + 0x1Cu), 2);
        next = U32(node + 0x20u);
        MBRemoveNode(node, 0);
        for (a = 0; a < GVAR(int32_t, crit + 0x94u); a++) {
            gaddr part = U32(crit + CRT_PART_NODES) + (uint32_t)a * 0xC4u;

            if (U32(part) != node)
                continue;
            U32(part + 4u) = 0;
            U32(U32(crit + CRT_PART_NODES) + (uint32_t)a * 0xC4u) = 0;
            for (k = 0; k < I16(U32(crit + CRT_TYPE) + CTY_MOVE_COUNT); k++) {
                gaddr m = U32(U32(crit + CRT_TYPE) + CTY_MOVES) + (uint32_t)k * 0x80u;

                if (I16(m + 0x56u) == a)
                    I16(m + 0x56u) = -1;
            }
        }
        for (k = 0; k < I16(U32(crit + CRT_TYPE) + CTY_ZONE_COUNT); k++) {
            gaddr z = U32(crit + CRT_ZONES) + (uint32_t)k * CZN_SIZE;

            if (U32(z + CZN_ACTIVE) == node)
                U32(z + CZN_ACTIVE) = 0;
        }
        if (mode != 2)
            return;
        node = next;
    }
}

/* 0x800943C4  Remove the scene nodes below the hit zone `zone`'s node (its
 * +0x04, the node's first child +0x1C) from critter `crit` (a destroyed
 * part of a boss). */
void CritterZoneNodesRemove(gaddr crit, gaddr zone)
{
    if (U32(zone + CZN_ACTIVE) != 0)
        CritterNodesRemove(crit, U32(U32(zone + CZN_ACTIVE) + 0x1Cu), 2);
}
