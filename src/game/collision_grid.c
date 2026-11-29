/* Broad-phase grid: 64 x 64 cells over the XZ plane of the level, each with
 * a list of creatures and a list of objects.  Queries walk the cells that a
 * circle (plus a margin) overlaps and return the indices one at a time. */
#include "gdl_fp.h"
#include "math/gdl_fpx.h"
#include "collision.h"

#define GRID_CELL(x, z) GPTR(CollGridCell, G_COLL_GRID + (uint32_t)(x) * 4u + (uint32_t)(z) * 0x100u)

/* 0x800796E4
 * Fix the grid over the level: the origin is the minimum corner of the level
 * bounds and the cell size is the larger of the two extents divided by 64.
 * The two margins are stored for the query routines. */
void CollGridSetup(float creature_margin, float object_margin)
{
    const float *bounds = GPTR(float, G_WORLD_BOUNDS);
    FX_DECL(fx);
    float min_x = bounds[5];
    float extent_x = FX_SUB(fx, 0x800796F4u, bounds[8], min_x);
    float min_z = bounds[7];
    float extent = FX_SUB(fx, 0x80079700u, bounds[10], min_z);
    float inv;

    if (!FX_LE(fx, 0x8007970Cu, extent_x, extent))
        extent = extent_x;
    extent = FX_MUL(fx, 0x80079714u, extent, 0.015625f);
    inv = FX_DIV(fx, 0x80079720u, 1.0f, extent);
    FX_SYNC(fx);
    GVAR(float, G_COLL_CREATURE_MARGIN) = creature_margin;
    GVAR(float, G_COLL_OBJECT_MARGIN) = object_margin;
    GVAR(float, G_COLL_ORIGIN_X) = min_x;
    GVAR(float, G_COLL_ORIGIN_Z) = min_z;
    GVAR(float, G_COLL_CELL_SIZE) = extent;
    GVAR(float, G_COLL_INV_CELL_SIZE) = inv;
}

/* 0x80079758
 * Column of a world x coordinate, clamped to 0..63. */
int32_t CollGridCellX(float x)
{
    FX_DECL(fx);
    const float d = FX_SUB(fx, 0x80079760u, x, GVAR(float, G_COLL_ORIGIN_X));
    int32_t cell = FX_TRUNC_W(fx, 0x80079774u, FX_MUL(fx, 0x8007976Cu, d, GVAR(float, G_COLL_INV_CELL_SIZE)));
    FX_SYNC(fx);

    if (!(-1 < cell))
        cell = 0;
    if (!(cell < 64))
        cell = 63;
    return cell;
}

/* 0x80079794
 * Row of a world z coordinate, clamped to 0..63. */
int32_t CollGridCellZ(float z)
{
    FX_DECL(fx);
    const float d = FX_SUB(fx, 0x8007979Cu, z, GVAR(float, G_COLL_ORIGIN_Z));
    int32_t cell = FX_TRUNC_W(fx, 0x800797B0u, FX_MUL(fx, 0x800797A8u, d, GVAR(float, G_COLL_INV_CELL_SIZE)));
    FX_SYNC(fx);

    if (!(-1 < cell))
        cell = 0;
    if (!(cell < 64))
        cell = 63;
    return cell;
}

/* 0x800797D0
 * Put object `index` at the head of the object list of the cell under it. */
void CollGridInsertObject(int32_t index)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    uint32_t offset = (uint32_t)index * OBJECT_STRIDE;
    int32_t x = CollGridCellX(GVAR(float, GVAR(gaddr, G_ITEMS) + offset + 0x2C));
    int32_t z = CollGridCellZ(GVAR(float, GVAR(gaddr, G_ITEMS) + offset + 0x34));
    CollGridCell *cell = GRID_CELL(x, z);
    int16_t old_head = cell->object_head;
    gaddr objects = GVAR(gaddr, G_ITEMS);

    cell->object_head = (int16_t)index;
    GVAR(int16_t, objects + offset + 0xBA) = old_head;
}

/* 0x80079870
 * Put creature `index` at the head of the creature list of the cell under it. */
void CollGridInsertCreature(int32_t index)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr creature = G_CREATURES + (uint32_t)index * CREATURE_STRIDE;
    int32_t x = CollGridCellX(GVAR(float, creature + 0x2C));
    int32_t z = CollGridCellZ(GVAR(float, creature + 0x34));
    CollGridCell *cell = GRID_CELL(x, z);
    int16_t old_head = cell->creature_head;

    cell->creature_head = (int16_t)index;
    GVAR(int16_t, creature + 0x1DC) = old_head;
}

/* 0x80079900
 * Empty every cell, then insert every live object and every creature in use. */
void CollGridRebuild(void)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    int32_t z, x, i;

    for (z = 0; z < 64; z++) {
        for (x = 0; x < 64; x++) {
            CollGridCell *cell = GRID_CELL(x, z);
            cell->creature_head = -1;
            cell->object_head = -1;
        }
    }
    for (i = 0; i < GVAR(int32_t, G_OBJECT_COUNT); i++) {
        gaddr object = GVAR(gaddr, G_ITEMS) + (uint32_t)i * OBJECT_STRIDE;
        if (GVAR(int16_t, object + 0xAC) != -1 && GVAR(int32_t, GVAR(gaddr, object)) != -1)
            CollGridInsertObject(i);
    }
    for (i = 0; i < GVAR(int32_t, G_CREATURE_COUNT); i++) {
        if (GVAR(int32_t, G_CREATURES + (uint32_t)i * CREATURE_STRIDE + 0x9C) != 0)
            CollGridInsertCreature(i);
    }
}

/* 0x80079A24
 * Start a walk over the creatures near pos: the cells overlapped by a square
 * of half-size radius + creature margin around (pos[0], pos[2]). */
void CollGridCreatureQueryBegin(const float *pos, float radius)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    float reach = GVAR(float, G_COLL_CREATURE_MARGIN) + radius;
    int32_t cell;
    float edge;

    cell = CollGridCellX(pos[0] - reach);
    edge = pos[2] - reach;
    GVAR(int32_t, G_CQ_X0) = cell;
    cell = CollGridCellZ(edge);
    GVAR(int32_t, G_CQ_Z0) = cell;
    edge = pos[0] + reach;
    cell = CollGridCellX(edge);
    edge = pos[2] + reach;
    GVAR(int32_t, G_CQ_X1) = cell;
    cell = CollGridCellZ(edge);
    GVAR(int32_t, G_CQ_Z1) = cell;
    {
        int32_t x = GVAR(int32_t, G_CQ_X0), z = GVAR(int32_t, G_CQ_Z0);
        GVAR(int32_t, G_CQ_X) = x;
        GVAR(int32_t, G_CQ_Z) = z;
        GVAR(int32_t, G_CQ_NEXT) = GRID_CELL(x, z)->creature_head;
    }
}

/* 0x80079AF8
 * Next creature index of the walk started by CollGridCreatureQueryBegin,
 * or -1 when every cell has been visited. */
int32_t CollGridCreatureQueryNext(void)
{
    int32_t next = GVAR(int32_t, G_CQ_NEXT);
    int32_t x0, x1, z1;

    if (!(next < 0)) {
        GVAR(int32_t, G_CQ_NEXT) = GVAR(int16_t, G_CREATURES + (uint32_t)next * CREATURE_STRIDE + 0x1DC);
        return next;
    }
    x1 = GVAR(int32_t, G_CQ_X1);
    z1 = GVAR(int32_t, G_CQ_Z1);
    x0 = GVAR(int32_t, G_CQ_X0);
    do {
        int32_t x = GVAR(int32_t, G_CQ_X) + 1;
        GVAR(int32_t, G_CQ_X) = x;
        if (x1 < x) {
            int32_t z = GVAR(int32_t, G_CQ_Z) + 1;
            GVAR(int32_t, G_CQ_Z) = z;
            if (z1 < z)
                return -1;
            GVAR(int32_t, G_CQ_X) = x0;
        }
        next = GRID_CELL(GVAR(int32_t, G_CQ_X), GVAR(int32_t, G_CQ_Z))->creature_head;
        GVAR(int32_t, G_CQ_NEXT) = next;
    } while (next < 0);
    return GVAR(int32_t, G_CQ_NEXT);
}

/* 0x80079BD8
 * Start a walk over the objects near pos (see CollGridCreatureQueryBegin). */
void CollGridObjectQueryBegin(const float *pos, float radius)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    float reach = GVAR(float, G_COLL_OBJECT_MARGIN) + radius;
    int32_t cell;
    float edge;

    cell = CollGridCellX(pos[0] - reach);
    edge = pos[2] - reach;
    GVAR(int32_t, G_OQ_X0) = cell;
    cell = CollGridCellZ(edge);
    GVAR(int32_t, G_OQ_Z0) = cell;
    edge = pos[0] + reach;
    cell = CollGridCellX(edge);
    edge = pos[2] + reach;
    GVAR(int32_t, G_OQ_X1) = cell;
    cell = CollGridCellZ(edge);
    GVAR(int32_t, G_OQ_Z1) = cell;
    {
        int32_t x = GVAR(int32_t, G_OQ_X0), z = GVAR(int32_t, G_OQ_Z0);
        GVAR(int32_t, G_OQ_X) = x;
        GVAR(int32_t, G_OQ_Z) = z;
        GVAR(int32_t, G_OQ_NEXT) = GRID_CELL(x, z)->object_head;
    }
}

/* 0x80079CAC
 * Next object index of the walk started by CollGridObjectQueryBegin, or -1. */
int32_t CollGridObjectQueryNext(void)
{
    int32_t next = GVAR(int32_t, G_OQ_NEXT);
    int32_t x0, x1, z1;

    if (!(next < 0)) {
        GVAR(int32_t, G_OQ_NEXT) = GVAR(int16_t, GVAR(gaddr, G_ITEMS) + (uint32_t)next * OBJECT_STRIDE + 0xBA);
        return next;
    }
    x1 = GVAR(int32_t, G_OQ_X1);
    z1 = GVAR(int32_t, G_OQ_Z1);
    x0 = GVAR(int32_t, G_OQ_X0);
    do {
        int32_t x = GVAR(int32_t, G_OQ_X) + 1;
        GVAR(int32_t, G_OQ_X) = x;
        if (x1 < x) {
            int32_t z = GVAR(int32_t, G_OQ_Z) + 1;
            GVAR(int32_t, G_OQ_Z) = z;
            if (z1 < z)
                return -1;
            GVAR(int32_t, G_OQ_X) = x0;
        }
        next = GRID_CELL(GVAR(int32_t, G_OQ_X), GVAR(int32_t, G_OQ_Z))->object_head;
        GVAR(int32_t, G_OQ_NEXT) = next;
    } while (next < 0);
    return GVAR(int32_t, G_OQ_NEXT);
}

/* 0x80079EA0
 * Debug tuning: step a float down or up while a button is down, or reset it
 * when both are.  `pressed` selects the edge-triggered button word. */
void DebugTweakFloat(uint32_t dec_mask, uint32_t inc_mask, float *value, float step, float reset, int32_t pressed)
{
    uint32_t buttons = pressed != 0 ? GVAR(uint32_t, G_PAD_PRESSED) : GVAR(uint32_t, G_PAD_HELD);
    uint32_t action = 0;

    if (buttons & inc_mask)
        action |= 1;
    if (buttons & dec_mask)
        action |= 2;
    if (action == 2)
        *value = *value - step;
    else if (action == 1)
        *value = *value + step;
    else if (action == 3)
        *value = reset;
}
