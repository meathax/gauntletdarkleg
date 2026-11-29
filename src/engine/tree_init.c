/* MB renderer: scene tree initialisation. */
#include "gdl_fp.h"
#include "mb_tree.h"

/* The fixed top-level nodes created by MBInitLayers, MBPolyInit and
 * MBInitBlits (names as in src/engine/mb_core.h). */
#define G_MB_LAYER_0          0x8021D198u /* gaddr */
#define G_MB_LAYER_WORLD      0x8021D194u /* gaddr */
#define G_MB_LAYER_2          0x8021D180u /* gaddr */
#define G_MB_FLUSH_SORT_NODE  0x8021D184u /* gaddr */
#define G_MB_POLY_NODE        0x8021D1C0u /* gaddr */
#define G_MB_FLUSH_DIST_NODE  0x8021D1A0u /* gaddr */
#define G_MB_LAYER_COUNT      0x80157294u /* int: > 0 = create the fixed layer nodes */
#define G_MB_VERTEX_CAPACITY  0x8021D1ACu /* int: entries of G_MB_VERTEX_BUFFER */

/* 0x800AC1E4
 * Empty the scene tree and the node free list, then create the fixed layer
 * nodes (when layers, or the remembered setting for layers < 0, is
 * positive) and put them in drawing order: layer 0, world, layer 2, flush
 * alpha sort, polygon list, flush alpha distance, blit list.  vertices >= 0
 * sets the size of the transformed-vertex buffer (0: none; an old buffer is
 * not freed).  All UV scale/add slots are marked free. */
void MBInitTree(int32_t layers, int32_t vertices)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    int32_t i;

    GVAR(int32_t, G_MB_NODE_ALLOC_COUNT) = 0;
    GVAR(gaddr, G_MB_ROOT_NODE) = 0;
    GVAR(gaddr, G_MB_NODE_FREE_LIST) = 0;
    if (layers >= 0)
        GVAR(int32_t, G_MB_LAYER_COUNT) = layers;
    if (GVAR(int32_t, G_MB_LAYER_COUNT) > 0) {
        gdl_call_i4(FN_MB_INIT_LAYERS, 1, 0, 0, 0);
        MBInitBlits(1);
        gdl_call_i4(FN_MB_POLY_INIT, 1, 0, 0, 0);
        MBOrderNodes(GVAR(gaddr, G_MB_LAYER_0), GVAR(gaddr, G_MB_LAYER_WORLD));
        MBOrderNodes(GVAR(gaddr, G_MB_LAYER_WORLD), GVAR(gaddr, G_MB_LAYER_2));
        MBOrderNodes(GVAR(gaddr, G_MB_LAYER_2), GVAR(gaddr, G_MB_FLUSH_SORT_NODE));
        MBOrderNodes(GVAR(gaddr, G_MB_FLUSH_SORT_NODE), GVAR(gaddr, G_MB_POLY_NODE));
        MBOrderNodes(GVAR(gaddr, G_MB_POLY_NODE), GVAR(gaddr, G_MB_FLUSH_DIST_NODE));
        MBOrderNodes(GVAR(gaddr, G_MB_FLUSH_DIST_NODE), GVAR(gaddr, G_MB_BLIT_NODE));
    } else {
        gdl_call_i4(FN_MB_INIT_LAYERS, 0, 0, 0, 0);
        MBInitBlits(0);
        gdl_call_i4(FN_MB_POLY_INIT, 0, 0, 0, 0);
    }
    if (vertices >= 0) {
        GVAR(int32_t, G_MB_VERTEX_CAPACITY) = vertices;
        if (vertices == 0)
            GVAR(gaddr, G_MB_VERTEX_BUFFER) = 0;
        else
            GVAR(gaddr, G_MB_VERTEX_BUFFER) = gdl_call_i4(FN_MALLOC, (uint32_t)vertices * 0x28u, 0, 0, 0);
    }
    for (i = MB_UV_SLOT_COUNT - 1; i >= 0; i--)
        GVAR(uint32_t, G_MB_UV_SCALE_ADD + (uint32_t)i * 16u) = MB_UV_SLOT_FREE_BITS;
}
