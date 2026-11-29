/* Deferred (transparent) object lists of the MB renderer: objects that are
 * drawn after the opaque scene, in sorted order. */
#include "gdl_fp.h"
#include "mb_core.h"
#include "math/gdl_math.h"
#include "mb_draw.h"
#include "guest_fp_ops.h"   /* FP instructions reported at their raw PCs (precise FP traps) */

#define MB_ALPHA_LIST_MAX 255
#define MB_ALPHA_KEY_MAX 536870912.0f /* 2^29 */

/* 0x800A1194  Empty both deferred lists (start of a view). */
void MBAlphaListsReset(void)
{
    GVAR(int32_t, G_MB_ALPHA_SORT_COUNT) = 0;
    GVAR(int32_t, G_MB_ALPHA_DIST_COUNT) = 0;
}

/* Append one object to a deferred list.  The sort key is the squared distance
 * (limited to 2^29) plus the sort bias of the node; nodes flagged
 * MB_NODE_SORT_SCALE_FAR or MB_NODE_SORT_SCALE_NEAR have the key scaled down
 * so that they sort in front of everything else.  Returns 0 when the list is
 * full (the object is then not drawn).  fn is the address of the original
 * routine (the two are the same code 0x10C bytes apart): the FP instructions are
 * reported at fn + their offset. */
static inline int32_t alpha_list_add(gaddr fn, gaddr list, gaddr count_addr, gaddr full_message, const float *matrix, gaddr lod, gaddr node, float dist_sq)
{
    int32_t count = GVAR(int32_t, count_addr);
    MBAlphaEntry *entry;
    const MBNode *n = GPTR(const MBNode, node);
    float key;
    uint32_t flags;

    if (count >= MB_ALPHA_LIST_MAX) {
        gdl_call_i4(FN_DEBUG_PRINTF, full_message, (uint32_t)count, 0, 0);
        return 0;
    }
    entry = GPTR(MBAlphaEntry, list) + count;
    GVAR(int32_t, count_addr) = count + 1;
    if (!gfp_le(dist_sq, MB_ALPHA_KEY_MAX, fn + 0x70u))   /* c.le.s; a NaN distance takes the limit too */
        dist_sq = MB_ALPHA_KEY_MAX;
    MatCopy3x4(matrix, entry->matrix);
    key = gfp_add(dist_sq, MB_NODE_SORT_BIAS(n), fn + 0x80u);
    entry->lod = lod;
    entry->node = node;
    entry->sort_key = key;
    entry->clip_flags = GVAR(uint32_t, G_MB_CLIP_FLAGS);
    flags = n->flags;
    if (flags & MB_NODE_SORT_SCALE_FAR)
        entry->sort_key = gfp_mul(key, gdl_bits_float(0x3727C5ACu), fn + 0xC4u); /* 0.00001 */
    else if (flags & MB_NODE_SORT_SCALE_NEAR)
        entry->sort_key = gfp_mul(entry->sort_key, gdl_bits_float(0x3A83126Fu), fn + 0xE4u); /* 0.001 */
    return 1;
}

/* 0x800A11A8  Defer an object to the list that is sorted and drawn at a "flush alpha sort" node. */
int32_t MBAlphaSortAdd(const float *matrix, gaddr lod, gaddr node, float dist_sq)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    return alpha_list_add(0x800A11A8u, G_MB_ALPHA_SORT_LIST, G_MB_ALPHA_SORT_COUNT, 0x80133208u /* "TOO MANY ALPHA SORT OBJECTS: %d" */, matrix, lod, node, dist_sq);
}

/* 0x800A12B4  Defer an object to the list that is drawn at a "flush alpha dist" node. */
int32_t MBAlphaDistAdd(const float *matrix, gaddr lod, gaddr node, float dist_sq)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    return alpha_list_add(0x800A12B4u, G_MB_ALPHA_DIST_LIST, G_MB_ALPHA_DIST_COUNT, 0x80133228u /* "TOO MANY ALPHA DIST OBJECTS: %d" */, matrix, lod, node, dist_sq);
}

/* 0x800A1540
 * Scene node type 4: sort and draw the "alpha sort" list.  The list is not
 * emptied here (MBAlphaListsReset does that).  Returns the abort code of the
 * flush. */
int32_t MBNodeFlushAlphaSort(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    int32_t r;

    GVAR(uint32_t, G_MB_ALPHA_FLUSH_ACTIVE) = 1;
    r = MBAlphaListFlush(G_MB_ALPHA_SORT_LIST, GVAR(int32_t, G_MB_ALPHA_SORT_COUNT));
    GVAR(uint32_t, G_MB_ALPHA_FLUSH_ACTIVE) = 0;
    return r;
}

/* 0x800A1584  Scene node type 5: the same for the "alpha dist" list. */
int32_t MBNodeFlushAlphaDist(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    int32_t r;

    GVAR(uint32_t, G_MB_ALPHA_FLUSH_ACTIVE) = 1;
    r = MBAlphaListFlush(G_MB_ALPHA_DIST_LIST, GVAR(int32_t, G_MB_ALPHA_DIST_COUNT));
    GVAR(uint32_t, G_MB_ALPHA_FLUSH_ACTIVE) = 0;
    return r;
}

/* 0x800A13C0
 * Sort a deferred list by its sort keys (guest qsort with the comparator at
 * 0x800A1164) and draw its entries in order: billboard blits (node type 8) and
 * particle systems (type 12) through their own routines, objects through the
 * mesh walker (LOD flag 8) or the C drawing path, which is timed.  Returns 1
 * as soon as a drawing routine reports an abort, else 0. */
int32_t MBAlphaListFlush(gaddr list, int32_t count)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr entry = list;
    int32_t i;

    gdl_call_i4(FN_QSORT_B80C, list, (uint32_t)count, sizeof(MBAlphaEntry), FN_MB_ALPHA_COMPARE);
    for (i = 0; i < count; i++, entry += sizeof(MBAlphaEntry)) {
        MBAlphaEntry *e = GPTR(MBAlphaEntry, entry);

        if (GPTR(MBNode, e->node)->type == MB_NODE_BILLBOARD_BLIT)
            gdl_call_i4(FN_MB_DRAW_BILLBOARD_BLIT, e->node, entry, 0, 0);
        if (GPTR(MBNode, e->node)->type == MB_NODE_PSYS) {
            if (gdl_call_i4(FN_MB_DRAW_PSYS, e->node, entry, 0, 0) != 0)
                return 1;
        }
        if (e->lod != 0) {
            GVAR(uint32_t, G_MB_CLIP_FLAGS) = e->clip_flags;
            if (GPTR(MBLod, e->lod)->flags & MB_LOD_MESH_PATH) {
                if (MBDrawMeshObject(e->matrix, e->lod, e->node) != 0)
                    return 1;
            } else {
                uint32_t t0 = gdl_call_i4(FN_READ_CP0_COUNT, 0, 0, 0, 0);
                uint32_t t1;

                if (MBDrawObject(e->matrix, e->lod, e->node) != 0)
                    return 1;
                t1 = gdl_call_i4(FN_READ_CP0_COUNT, 0, 0, 0, 0);
                GVAR(uint32_t, MBC_STAT_C_DRAW_TICKS) = GVAR(uint32_t, MBC_STAT_C_DRAW_TICKS) + (t1 - t0);
            }
            GVAR(uint32_t, MBC_STAT_OBJECTS_DRAWN) = GVAR(uint32_t, MBC_STAT_OBJECTS_DRAWN) + 1;
        }
    }
    return 0;
}
