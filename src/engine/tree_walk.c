/* MB renderer: the scene walk.  MBDrawView walks the node tree once per
 * view; MBTraverseNodes concatenates each node's matrix with its parent's and
 * hands the node to the routine for its type. */
#include "gdl_fp.h"
#include "mb_tree.h"
#include "math/gdl_math.h"

#define NODE(a) GPTR(MBNode, a)

/* ---- frame locals ----
 * The original keeps the concatenated matrix of each recursion level at
 * sp+0x18 and a 3-float temporary at sp+0x48 of its 0x88-byte frame, and
 * passes their addresses to the draw routines, some of which leave them in
 * the assembly mesh context (0x80208770).  The C version therefore takes the
 * original's frame with gdl_guest_frame, so that these addresses, and the
 * stack pointer of every bridged call, are the original's. */
#define MB_WALK_FRAME   0x88u
#define MB_WALK_MATRIX  0x18u /* float[12] */
#define MB_WALK_TMP     0x48u /* float[3] */
#define MB_DRAW_VIEW_FRAME 0x18u

/* Billboard modes, MBNode.flags bits 24..27: how the rotation part of the
 * concatenated matrix is replaced before the node is drawn. */
#define MB_NODE_BILLBOARD_MASK 0x0F000000u
#define MB_BILLBOARD_YAW          0x01000000u /* MBBillboardYaw, angle parameter 0 */
#define MB_BILLBOARD_15C8         0x02000000u /* mb_core_800a15c8 */
#define MB_BILLBOARD_YAW_NEG1     0x03000000u /* MBBillboardYaw, parameter -1 */
#define MB_BILLBOARD_FIXED        0x04000000u /* the fixed rotation at G_MB_BILLBOARD_ROTATION, keeping the node's scale */
#define MB_BILLBOARD_YAW_15DEG    0x05000000u /* MBBillboardYaw, parameter pi/12 */
#define MB_BILLBOARD_YAW_30DEG    0x06000000u /* MBBillboardYaw, parameter pi/6 */
#define MB_BILLBOARD_YAW_45DEG    0x07000000u /* MBBillboardYaw, parameter pi/4 */
#define MB_BILLBOARD_1770         0x08000000u /* mb_core_800a1770 */

#define MB_WALK_DRAW   1u /* flags argument bit 0: passed on to the object and particle draw routines; cleared below a type-11 node */
#define MB_WALK_SCALED 2u /* flags argument bit 1: a scaled node is above or at this level */

#define G_MB_BILLBOARD_ROTATION 0x801572A4u /* float[9]: rotation used by MB_BILLBOARD_FIXED */
#define G_MB_8021D230           0x8021D230u /* int: set to -1 at the start of every view walk */

#define FN_MB_BILLBOARD_YAW     0x800A1670u /* MBBillboardYaw(matrix, float angle) */
#define FN_MB_CORE_800A15C8     0x800A15C8u /* (matrix) */
#define FN_MB_CORE_800A1770     0x800A1770u /* (matrix) */
#define FN_MATH_800C6C1C        0x800C6C1Cu /* (matrix, float out[3]): the scale of the matrix's rotation part */
#define FN_MB_DRAW_OBJECT_NODE  0x800A18DCu /* MBDrawObjectNode(node, matrix, float 0, float 0, int draw) */
#define FN_MB_NODE_PSYS         0x800BF428u /* MBNodePsys(node, matrix, float 0, float 0, int draw) */
#define FN_MB_NODE_FLUSH_ALPHA_SORT 0x800A1540u /* MBNodeFlushAlphaSort() */
#define FN_MB_NODE_FLUSH_ALPHA_DIST 0x800A1584u /* MBNodeFlushAlphaDist() */
#define FN_MB_NODE_POLY_LIST    0x800A4FA8u /* MBNodePolyList(node) */
#define FN_MB_NODE_ALPHA_TREE   0x800A1E14u /* MBNodeAlphaTree(node, matrix, flags) */
#define FN_MB_NODE_BLIT_LIST    0x800AD598u /* MBNodeBlitList(node): reads CP0 Count, not decompiled */
#define FN_MB_RESET_TEXTURE_STATE 0x800A2BB4u /* MBResetTextureState() */
#define FN_MB_DRAW_VIEW_HELPER_1194 0x800A1194u /* MBDrawView_helper_1194() */

static int32_t draw_with_matrix(gaddr fn, gaddr node, gaddr matrix, uint32_t draw)
{
    gdl_guest_regs r = { { node, matrix, gdl_fbits(0.0f), gdl_fbits(0.0f) } };

    r.stack[0] = draw;
    r.stack_words = 1;
    gdl_guest_call(fn, &r);
    return (int32_t)r.v0;
}

/* The walk proper; m and tmp are the frame locals (guest addresses). */
static int32_t traverse(gaddr node_addr, const float *parent_matrix, uint32_t flags_in, gaddr m, gaddr tmp)
{
    for (; node_addr != 0; node_addr = NODE(node_addr)->sibling) {
        MBNode *node = NODE(node_addr);
        uint32_t flags = flags_in;
        uint32_t mode;
        int walk_children = 1;
        int32_t stop = 0;

        if (node->flags & MB_NODE_HIDDEN)
            continue;
        if (node->flags & MB_NODE_HAS_SCALE) {
            MatConcat3x4Scaled(parent_matrix, node->matrix, GPTR(float, m), node->scale);
            flags |= MB_WALK_SCALED;
        } else {
            MatConcat3x4(parent_matrix, node->matrix, GPTR(float, m));
        }

        mode = node->flags & MB_NODE_BILLBOARD_MASK;
        node->frame_result = 0;
        switch (mode) {
        case MB_BILLBOARD_YAW:       gdl_call_i4(FN_MB_BILLBOARD_YAW, m, gdl_fbits(0.0f), 0, 0); break;
        case MB_BILLBOARD_15C8:      gdl_call_i4(FN_MB_CORE_800A15C8, m, 0, 0, 0); break;
        case MB_BILLBOARD_YAW_NEG1:  gdl_call_i4(FN_MB_BILLBOARD_YAW, m, gdl_fbits(-1.0f), 0, 0); break;
        case MB_BILLBOARD_FIXED:
            if (flags & MB_WALK_SCALED) {
                gdl_call_i4(FN_MATH_800C6C1C, m, tmp, 0, 0);
                Mat3ScaleColumns(GPTR(const float, G_MB_BILLBOARD_ROTATION), GPTR(float, m), GPTR(const float, tmp));
            } else {
                MatCopy3x3(GPTR(const float, G_MB_BILLBOARD_ROTATION), GPTR(float, m));
            }
            break;
        case MB_BILLBOARD_YAW_15DEG: gdl_call_i4(FN_MB_BILLBOARD_YAW, m, 0x3E860A92u, 0, 0); break;
        case MB_BILLBOARD_YAW_30DEG: gdl_call_i4(FN_MB_BILLBOARD_YAW, m, 0x3F060A92u, 0, 0); break;
        case MB_BILLBOARD_YAW_45DEG: gdl_call_i4(FN_MB_BILLBOARD_YAW, m, 0x3F490FDBu, 0, 0); break;
        case MB_BILLBOARD_1770:      gdl_call_i4(FN_MB_CORE_800A1770, m, 0, 0, 0); break;
        default: break;
        }

        if (!(node->flags & MB_NODE_NO_DRAW)) {
            switch (node->type) {
            case MB_NODE_OBJECT:
                stop = draw_with_matrix(FN_MB_DRAW_OBJECT_NODE, node_addr, m, flags & MB_WALK_DRAW);
                break;
            case MB_NODE_FLUSH_ALPHA_SORT:
                stop = (int32_t)gdl_call_i4(FN_MB_NODE_FLUSH_ALPHA_SORT, 0, 0, 0, 0);
                break;
            case MB_NODE_FLUSH_ALPHA_DIST:
                stop = (int32_t)gdl_call_i4(FN_MB_NODE_FLUSH_ALPHA_DIST, 0, 0, 0, 0);
                break;
            case MB_NODE_POLY_LIST:
                stop = (int32_t)gdl_call_i4(FN_MB_NODE_POLY_LIST, node_addr, 0, 0, 0);
                break;
            case MB_NODE_BILLBOARD:
                stop = MBNodeBillboard(node_addr, m);
                break;
            case MB_NODE_BLIT_LIST:
                stop = (int32_t)gdl_call_i4(FN_MB_NODE_BLIT_LIST, node_addr, 0, 0, 0);
                break;
            case MB_NODE_ALPHA_TREE:
                /* the routine walks the subtree itself */
                stop = (int32_t)gdl_call_i4(FN_MB_NODE_ALPHA_TREE, node_addr, m, flags, 0);
                walk_children = 0;
                break;
            case 11:
                flags &= ~MB_WALK_DRAW;
                break;
            case MB_NODE_PSYS:
                stop = draw_with_matrix(FN_MB_NODE_PSYS, node_addr, m, flags & MB_WALK_DRAW);
                break;
            default: /* groups (1, 3, 7) and unknown types: children only */
                break;
            }
            if (stop != 0)
                return 1;
        }

        if (walk_children && node->child != 0) {
            /* the result of the walk below is not looked at: an abandoned
             * frame only stops the list it was found in */
            MBTraverseNodes(node->child, m, flags);
            if ((node->flags & MB_NODE_NO_DRAW) || (int8_t)node->type == MB_NODE_GROUP)
                node->frame_result |= NODE(node->child)->frame_result & MB_NODE_RESULT_VISIBLE;
        }
    }
    return 0;
}

/* 0x800ABB78
 * Walk a sibling list and everything below it.  parent_matrix is the
 * concatenated 3x4 of the level above (the view matrix at the top).  Hidden
 * nodes are skipped with their subtrees; MB_NODE_NO_DRAW nodes are not drawn
 * but their children are walked, and such a node (like a plain group, type 1)
 * takes over the "visible" result bit of its first child.  Returns 1 when a
 * draw routine asked for the frame to be abandoned, else 0. */
int32_t MBTraverseNodes(gaddr node, gaddr parent_matrix, uint32_t flags)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(MB_WALK_FRAME);
    int32_t result = 0;

    if (node != 0)
        result = traverse(node, GPTR(const float, parent_matrix), flags, frame + MB_WALK_MATRIX, frame + MB_WALK_TMP);
    gdl_guest_frame_release();
    return result;
}

/* 0x800AC0FC
 * Draw the scene for the current view.  Returns 1 when the frame was
 * abandoned part way. */
int32_t MBDrawView(void)
{
    int32_t result = 0;

    gdl_guest_frame(MB_DRAW_VIEW_FRAME);
    MBFogResetIfRequested();
    gdl_call_i4(FN_MB_RESET_TEXTURE_STATE, 0, 0, 0, 0);
    GVAR(int32_t, G_MB_8021D230) = -1;
    gdl_call_i4(FN_MB_DRAW_VIEW_HELPER_1194, 0, 0, 0, 0);
    if (MBTraverseNodes(GVAR(gaddr, G_MB_ROOT_NODE), GVAR(gaddr, G_MB_CUR_VIEW) + 0x94, MB_WALK_DRAW) != 0) {
        result = 1;
    } else {
        gdl_call_i4(FN_MB_RESET_TEXTURE_STATE, 0, 0, 0, 0);
    }
    gdl_guest_frame_release();
    return result;
}
