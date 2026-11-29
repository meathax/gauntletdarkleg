/* MB renderer: the scene-node tree.
 *
 * Nodes are MBNode records linked by parent / child / sibling guest pointers.
 * Top-level nodes have parent 0 and hang off G_MB_ROOT_NODE.  Freed nodes are
 * chained through their sibling field on G_MB_NODE_FREE_LIST. */
#include "gdl_fp.h"
#include "mb_tree.h"
#include "math/gdl_math.h"
#include "math/gdl_fpx.h"

#define NODE(a) GPTR(MBNode, a)

/* 0x800AB5C4
 * The sibling that precedes node in its parent's child list (or in the
 * top-level list).  Returns 0 when node is the first child; a broken list is
 * reported through DebugPrintf and also gives 0. */
gaddr MBNodePrevNode(gaddr node)
{
    gaddr parent = MB_NODE_PARENT(NODE(node));
    gaddr cur = parent ? NODE(parent)->child : GVAR(gaddr, G_MB_ROOT_NODE);
    gaddr format;

    if (cur == 0) {
        format = 0x801338D0u; /* "node->parent->child = 0 in MBNodePrevNode (node=%08x)" */
    } else {
        if (cur == node)
            return 0;
        do {
            gaddr next = NODE(cur)->sibling;
            if (next == node)
                break;
            cur = next;
        } while (cur != 0);
        if (cur != 0)
            return cur;
        format = 0x80133908u; /* "node shold have sibling but doesnt in MBNodePrevNode (node=%08x)" */
    }
    gdl_call_i4(FN_DEBUG_PRINTF, format, node, 0, 0);
    return 0;
}

/* 0x800AB64C
 * Last node of a sibling list.  The walk also stops when the list loops back
 * to its first node. */
gaddr MBNodeLastSibling(gaddr first)
{
    gaddr cur = first;
    gaddr next = NODE(cur)->sibling;

    while (next != 0 && next != first) {
        cur = next;
        next = NODE(cur)->sibling;
    }
    return cur;
}

/* 0x800AB67C
 * Append node to the children of parent (parent 0: to the top-level list).
 * The node's own sibling field is not touched. */
void MBNodeLink(gaddr node, gaddr parent)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr first;

    MB_NODE_PARENT(NODE(node)) = parent;
    if (parent == 0) {
        first = GVAR(gaddr, G_MB_ROOT_NODE);
        if (first == 0) {
            GVAR(gaddr, G_MB_ROOT_NODE) = node;
            return;
        }
    } else {
        first = NODE(parent)->child;
        if (first == 0) {
            NODE(parent)->child = node;
            return;
        }
    }
    NODE(MBNodeLastSibling(first))->sibling = node;
}

/* 0x800AB6DC
 * Take a node from the free list, or 0x6C bytes from the heap when the list
 * is empty.  (0x6C: the last four bytes of the 0x70 record are never used.) */
gaddr MBNodeAlloc(void)
{
    gaddr node = GVAR(gaddr, G_MB_NODE_FREE_LIST);

    if (node != 0) {
        GVAR(gaddr, G_MB_NODE_FREE_LIST) = NODE(node)->sibling;
    } else {
        node = gdl_call_i4(FN_MALLOC, 0x6C, 0, 0, 0);
        GVAR(int32_t, G_MB_NODE_ALLOC_COUNT) += 1;
    }
    return node;
}

/* 0x800AB72C
 * Reset a node: given type, identity matrix, unit scale, no links, no flags,
 * no texture override. */
void MBNodeInit(gaddr node_addr, uint8_t type)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    MBNode *node = NODE(node_addr);
    const float *unit = GPTR(const float, G_MB_UNIT_SCALE);
    float z;

    node->type = type;
    MatCopy3x4(GPTR(const float, G_MB_IDENTITY_MATRIX), node->matrix);
    node->scale[0] = unit[0];
    node->scale[1] = unit[1];
    z = unit[2];
    node->flags = 0;
    node->frame_result = 0;
    node->colour = 0;
    node->transparency = 0;
    node->depth_bias = 0;
    MB_NODE_OBJECT_ID(node) = 0;
    MB_NODE_PARENT(node) = 0;
    node->child = 0;
    node->sibling = 0;
    MB_NODE_SORT_BIAS(node) = 0;
    node->brightness = 0;
    node->tex_override_sel = -1;
    node->tex_override = 0;
    node->scale[2] = z;
}

/* 0x800AB7B8
 * Create a node of the given type under parent with a copy of matrix
 * (0 = identity).  Returns 0 when no node could be allocated. */
gaddr MBNewNode(gaddr parent, gaddr matrix, uint8_t type)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gaddr node;

    if (matrix == 0)
        matrix = G_MB_IDENTITY_MATRIX;
    node = MBNodeAlloc();
    if (node != 0) {
        MBNodeInit(node, type);
        MatCopy3x4(GPTR(const float, matrix), NODE(node)->matrix);
        MBNodeLink(node, parent);
    }
    return node;
}

/* 0x800AB83C
 * Free node, its following siblings and everything below them.  A particle
 * system that still has its payload is not freed: it is moved to the parent
 * of the node being removed (G_MB_REMOVED_PARENT) and told to wind down. */
void MBFreeSubtree(gaddr node)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    while (node != 0) {
        MBNode *n = NODE(node);
        gaddr next;

        if (n->child != 0)
            MBFreeSubtree(n->child);
        if (n->flags & MB_NODE_UV_SCALE_ADD)
            MBNodeReleaseUvSlot(node, MB_APPLY_SUBTREE);
        next = n->sibling;
        if ((int8_t)n->type == MB_NODE_PSYS && n->payload != 0) {
            gaddr new_parent = GVAR(gaddr, G_MB_REMOVED_PARENT);
            n->child = 0;
            n->sibling = 0;
            MB_NODE_PARENT(n) = 0;
            MBNodeLink(node, new_parent);
            gdl_call_i4(FN_PSYS_800BBCA4, node, 0, 0, 0);
        } else {
            gaddr free_list;
            n->type = 0;
            free_list = GVAR(gaddr, G_MB_NODE_FREE_LIST);
            n->child = 0;
            MB_NODE_PARENT(n) = 0;
            GVAR(gaddr, G_MB_NODE_FREE_LIST) = node;
            n->sibling = free_list;
        }
        node = next;
    }
}

/* Give every node of a sibling list, except the last, the parent `parent`;
 * returns the last node (whose parent the caller sets or leaves). */
static gaddr reparent_all_but_last(gaddr first, gaddr parent)
{
    gaddr cur = first;

    while (NODE(cur)->sibling != 0) {
        MB_NODE_PARENT(NODE(cur)) = parent;
        cur = NODE(cur)->sibling;
    }
    return cur;
}

/* 0x800AB924
 * Remove a node from the tree and put it on the free list.  With
 * free_children the subtree below it is freed too; otherwise its children
 * take its place in the parent's child list.  A live particle-system node is
 * only told to wind down (it frees itself later). */
void MBRemoveNode(gaddr node, int32_t free_children)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    MBNode *n = NODE(node);
    gaddr parent, tail, free_list;

    if (node == 0 || (int8_t)n->type == 0)
        return;
    if (n->flags & MB_NODE_UV_SCALE_ADD)
        MBNodeReleaseUvSlot(node, MB_APPLY_NODE);
    parent = MB_NODE_PARENT(n);
    GVAR(gaddr, G_MB_REMOVED_PARENT) = parent;
    if (free_children) {
        MBFreeSubtree(n->child);
        n->child = 0;
    }
    if ((int8_t)n->type == MB_NODE_PSYS && n->payload != 0) {
        gdl_call_i4(FN_PSYS_800BBCA4, node, 0, 0, 0);
        return;
    }

    if (parent != 0 && NODE(parent)->child == node) {
        /* first child of its parent */
        if (n->child == 0) {
            NODE(parent)->child = n->sibling;
            goto release;
        }
        NODE(parent)->child = n->child;
        tail = reparent_all_but_last(n->child, parent);
        MB_NODE_PARENT(NODE(tail)) = parent;
    } else if (node == GVAR(gaddr, G_MB_ROOT_NODE)) {
        /* first top-level node */
        gaddr child = n->child;
        if (child == 0) {
            GVAR(gaddr, G_MB_ROOT_NODE) = n->sibling;
            goto release;
        }
        tail = n->child;
        GVAR(gaddr, G_MB_ROOT_NODE) = child;
        tail = reparent_all_but_last(tail, 0);
        MB_NODE_PARENT(NODE(tail)) = 0;
    } else {
        gaddr prev = MBNodePrevNode(node);
        if (prev == 0) {
            gdl_call_i4(FN_DEBUG_PRINTF, 0x8013394Cu, node, 0, 0); /* "MBRemoveNode: exepcted sibling(1), (node=%08x)" */
            goto release;
        }
        tail = prev;
        if (n->child != 0) {
            /* the children get the parent of the previous sibling, which is the node's own parent */
            gaddr new_parent = MB_NODE_PARENT(NODE(prev));
            NODE(prev)->sibling = n->child;
            tail = reparent_all_but_last(n->child, new_parent);
            MB_NODE_PARENT(NODE(tail)) = new_parent;
        }
    }
    NODE(tail)->sibling = n->sibling;

release:
    n->type = 0;
    free_list = GVAR(gaddr, G_MB_NODE_FREE_LIST);
    n->child = 0;
    MB_NODE_PARENT(n) = 0;
    GVAR(gaddr, G_MB_NODE_FREE_LIST) = node;
    n->sibling = free_list;
}

/* 0x800ABAF0
 * Move a node (with its subtree) to the end of another parent's child list.
 * Nothing happens when it already has that parent, except for parent 0:
 * a top-level node is always moved to the end of the top-level list. */
void MBNodeReparent(gaddr node, gaddr parent)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    MBNode *n = NODE(node);
    gaddr old_parent = MB_NODE_PARENT(n);

    if (old_parent != 0 && old_parent == parent)
        return;
    if (old_parent != 0 && NODE(old_parent)->child == node) {
        NODE(old_parent)->child = n->sibling;
        n->sibling = 0;
    } else {
        gaddr prev = MBNodePrevNode(node);
        if (prev != 0)
            NODE(prev)->sibling = n->sibling;
        n->sibling = 0;
    }
    MBNodeLink(node, parent);
}

/* 0x800AC160
 * Move node so that it directly follows `after` in their common parent's
 * child list.  (When node is a first child with parent 0 the store goes
 * through a null parent, as in the original.) */
void MBOrderNodes(gaddr after, gaddr node)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr prev;

    if (MB_NODE_PARENT(NODE(after)) != MB_NODE_PARENT(NODE(node))) {
        gdl_call_i4(FN_DEBUG_PRINTF, 0x801339ACu, 0, 0, 0); /* "Attempt to order nodes with different parents" */
        return;
    }
    prev = MBNodePrevNode(node);
    if (prev != 0)
        NODE(prev)->sibling = NODE(node)->sibling;
    else
        NODE(MB_NODE_PARENT(NODE(node)))->child = NODE(node)->sibling;
    NODE(node)->sibling = NODE(after)->sibling;
    NODE(after)->sibling = node;
}

/* ---- attribute setters ----
 * All of them share one walk.  recurse = MB_APPLY_NODE changes the node only;
 * MB_APPLY_SUBTREE also its descendants; MB_APPLY_SIBLINGS also its following
 * siblings (this is what the recursion passes for a child list).  A child
 * list whose first node is MB_NODE_LOCKED is not entered, and locked siblings
 * are stepped over. */

/* Whether the walk goes down into node's children. */
static int enters_children(const MBNode *node, int32_t recurse)
{
    return recurse != MB_APPLY_NODE && node->child != 0 && !(NODE(node->child)->flags & MB_NODE_LOCKED);
}

/* Next node of the walk after `node`, or 0 at its end. */
static gaddr next_in_walk(const MBNode *node, int32_t recurse)
{
    gaddr next;

    if (recurse != MB_APPLY_SIBLINGS)
        return 0;
    do {
        next = node->sibling;
        node = NODE(next);
    } while (next != 0 && (node->flags & MB_NODE_LOCKED));
    return next;
}

/* 0x800AC340: set the depth bias. */
void MBNodeSetDepthBias(gaddr node, int16_t depth_bias, int32_t recurse)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    while (node != 0) {
        MBNode *n = NODE(node);
        n->depth_bias = depth_bias;
        if (enters_children(n, recurse))
            MBNodeSetDepthBias(n->child, depth_bias, MB_APPLY_SIBLINGS);
        node = next_in_walk(n, recurse);
    }
}

/* 0x800AC3E8: set the transparency (0 opaque .. 255). */
void MBNodeSetTransparency(gaddr node, int16_t transparency, int32_t recurse)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    while (node != 0) {
        MBNode *n = NODE(node);
        n->transparency = transparency;
        if (enters_children(n, recurse))
            MBNodeSetTransparency(n->child, transparency, MB_APPLY_SIBLINGS);
        node = next_in_walk(n, recurse);
    }
}

/* 0x800AC490: set the sort bias. */
void MBNodeSetSortBias(gaddr node, float value, int32_t recurse)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    while (node != 0) {
        MBNode *n = NODE(node);
        n->sort_bias = value; /* the float itself (bits unchanged) */
        if (enters_children(n, recurse))
            MBNodeSetSortBias(n->child, value, MB_APPLY_SIBLINGS);
        node = next_in_walk(n, recurse);
    }
}

/* 0x800AC53C: set the texture override (selector and texture id). */
void MBNodeSetTexOverride(gaddr node, int16_t sel, uint32_t tex_override, int32_t recurse)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    while (node != 0) {
        MBNode *n = NODE(node);
        n->tex_override_sel = sel;
        n->tex_override = tex_override;
        if (enters_children(n, recurse))
            MBNodeSetTexOverride(n->child, sel, tex_override, MB_APPLY_SIBLINGS);
        node = next_in_walk(n, recurse);
    }
}

/* 0x800AC5F8: set the brightness. */
void MBNodeSetBrightness(gaddr node, int16_t brightness, int32_t recurse)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    while (node != 0) {
        MBNode *n = NODE(node);
        n->brightness = brightness;
        if (enters_children(n, recurse))
            MBNodeSetBrightness(n->child, brightness, MB_APPLY_SIBLINGS);
        node = next_in_walk(n, recurse);
    }
}

/* 0x800AC6A0: set the constant colour. */
void MBNodeSetColour(gaddr node, uint32_t colour, int32_t recurse)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    while (node != 0) {
        MBNode *n = NODE(node);
        n->colour = colour;
        if (enters_children(n, recurse))
            MBNodeSetColour(n->child, colour, MB_APPLY_SIBLINGS);
        node = next_in_walk(n, recurse);
    }
}

/* 0x800AC748: set flag bits.  (Setting MB_NODE_LOCKED on a child list stops
 * the walk from stepping onto the siblings it has just locked.) */
void MBNodeSetFlags(gaddr node, uint32_t mask, int32_t recurse)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    while (node != 0) {
        MBNode *n = NODE(node);
        n->flags |= mask;
        if (enters_children(n, recurse))
            MBNodeSetFlags(n->child, mask, MB_APPLY_SIBLINGS);
        node = next_in_walk(n, recurse);
    }
}

/* 0x800AC7F8: clear flag bits. */
void MBNodeClearFlags(gaddr node, uint32_t mask, int32_t recurse)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    while (node != 0) {
        MBNode *n = NODE(node);
        n->flags &= ~mask;
        if (enters_children(n, recurse))
            MBNodeClearFlags(n->child, mask, MB_APPLY_SIBLINGS);
        node = next_in_walk(n, recurse);
    }
}

/* 0x800AC9F4: attach UV scale/add slot `slot` to the nodes, or detach it
 * (slot -1). */
void MBNodeSetUvSlot(gaddr node, int32_t slot, int32_t recurse)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    while (node != 0) {
        MBNode *n = NODE(node);
        if (slot == -1) {
            n->flags &= ~MB_NODE_UV_SCALE_ADD;
        } else {
            uint32_t flags = n->flags;
            MB_NODE_UV_SLOT(n) = (uint8_t)slot;
            n->flags = flags | MB_NODE_UV_SCALE_ADD;
        }
        if (enters_children(n, recurse))
            MBNodeSetUvSlot(n->child, slot, MB_APPLY_SIBLINGS);
        node = next_in_walk(n, recurse);
    }
}

/* 0x800ACAE4: release the node's UV scale/add slot and detach it from the
 * node (and, by recurse, from the nodes that share it). */
void MBNodeReleaseUvSlot(gaddr node, int32_t recurse)
{
    const MBNode *n = NODE(node);

    if (n->flags & MB_NODE_UV_SCALE_ADD) {
        GVAR(uint32_t, G_MB_UV_SCALE_ADD + MB_NODE_UV_SLOT(n) * 16u) = MB_UV_SLOT_FREE_BITS;
        MBNodeSetUvSlot(node, -1, recurse);
    }
}

/* 0x800AC8B4
 * Give a node (and, by recurse, the nodes below it) a UV scale and offset
 * that MBDrawObject applies to every vertex.  The identity (1, 0, 1, 0)
 * releases the node's slot instead.  Otherwise the node's old slot is marked
 * free and the highest free slot of the 64 takes the values; when none is
 * free a message is printed and the node keeps pointing at its old slot.
 * Every compare is a C.EQ.S of the original (Invalid for a NaN operand: a NaN
 * scale or offset, or a NaN in a slot's first word, traps there). */
void MBUvScaleAddNode(gaddr node, float u_scale, float u_add, float v_scale, float v_add, int32_t recurse)
{
    const MBNode *n = NODE(node);
    const float free_mark = gdl_bits_float(MB_UV_SLOT_FREE_BITS);
    int32_t slot;
    FX_DECL(fx);

    if (FX_EQ(fx, 0x800AC8D4u, u_scale, 1.0f) && FX_EQ(fx, 0x800AC8E4u, u_add, 0.0f) &&
        FX_EQ(fx, 0x800AC8F0u, v_scale, 1.0f) && FX_EQ(fx, 0x800AC8FCu, v_add, 0.0f)) {
        FX_SYNC(fx);
        if (n->flags & MB_NODE_UV_SCALE_ADD)
            MBNodeReleaseUvSlot(node, recurse);
        return;
    }
    if (n->flags & MB_NODE_UV_SCALE_ADD)
        GVAR(uint32_t, G_MB_UV_SCALE_ADD + MB_NODE_UV_SLOT(n) * 16u) = MB_UV_SLOT_FREE_BITS;
    for (slot = MB_UV_SLOT_COUNT - 1; slot >= 0; slot--) {
        float *entry = GPTR(float, G_MB_UV_SCALE_ADD + (uint32_t)slot * 16u);
        if (FX_EQ(fx, 0x800AC994u, entry[0], free_mark)) {
            entry[0] = u_scale;
            entry[1] = u_add;
            entry[2] = v_scale;
            entry[3] = v_add;
            if (FX_EQ(fx, 0x800AC9B4u, entry[0], free_mark))
                entry[0] = gdl_bits_float(0x7B4097CEu); /* a scale of 1e37 would read as "free": store 1e36 */
            FX_SYNC(fx);
            MBNodeSetUvSlot(node, slot, recurse);
            return;
        }
    }
    FX_SYNC(fx);
    gdl_call_i4(FN_DEBUG_PRINTF, 0x801339DCu, 0, 0, 0); /* "Too many UV Scale Add nodes active" */
}

/* 0x800ACB34
 * Apply the node's UV scale/add slot to the first `count` vertices of the
 * transformed-vertex buffer: u = u * u_scale + q * u_add, the same for v. */
void MBUvScaleAddApply(const MBNode *node, int32_t count)
{
    const float *slot = GPTR(const float, G_MB_UV_SCALE_ADD + MB_NODE_UV_SLOT(node) * 16u);
    float u_scale = slot[0], u_add = slot[1], v_scale = slot[2], v_add = slot[3];
    float *vertex = GPTR(float, GVAR(gaddr, G_MB_VERTEX_BUFFER));
    FX_DECL(fx);

    for (; count > 0; count--) {
        float qu = FX_MUL(fx, 0x800ACB6Cu, vertex[5], u_add);
        float qv = FX_MUL(fx, 0x800ACB78u, vertex[5], v_add);
        float u = FX_MADD(fx, 0x800ACB84u, vertex[3], u_scale, qu);
        float v = FX_MADD(fx, 0x800ACB88u, vertex[4], v_scale, qv);
        vertex[3] = u;
        vertex[4] = v;
        vertex += 10;
    }
    FX_SYNC(fx);
}
