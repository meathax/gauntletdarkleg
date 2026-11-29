/* Walk of the scene tree for the deferred ("alpha") lists: object nodes are
 * culled, a LOD is chosen, and each is either deferred to a sorted list or
 * drawn at once; billboard modes turn each node's matrix first. */
#include "gdl_fp.h"
#include "mb_core.h"
#include "mb_draw.h"
#include "math/gdl_math.h"

#define MB_NODE_FLAG_HIDDEN 0x2u            /* node and its siblings' subtree are skipped */
#define MB_NODE_FLAG_GROUP 0x1u             /* no object of its own */
#define MB_NODE_FLAG_HAS_SCALE 0x8u         /* matrix is concatenated with the scale at +0x30 */
#define MB_NODE_BILLBOARD_MASK 0x0F000000u  /* billboard mode, 0 = none */
#define MB_NODE_DEFER_ALPHA_DIST 0x100400u  /* node flags: deferred to the "alpha dist" list when near enough */
#define MB_NODE_DEFER_ALPHA_SORT 0x800u     /* node flags: deferred to the "alpha sort" list */
#define MB_NODE_TYPE_GROUP 1
#define MB_NODE_TYPE_OBJECT 2
#define G_MB_BILLBOARD_BASIS 0x801571ACu    /* float[9]: rotation used by billboard mode 4 */
#define S_MB_BAD_NODE_TYPE 0x80133248u      /* FatalError message: a node of an unexpected type in the walk */

/* 0x800A18DC
 * Draw or defer one object node (type 2).  Counts it, culls its object
 * against the view, picks the LOD whose distance threshold is not below the
 * squared distance (the last LOD when none is) and records it in the node.
 * Far enough transparent objects (flags 0x100400, depth under about 24) go
 * to the "alpha dist" list, objects flagged 0x800 that are translucent to
 * the "alpha sort" list (when sort_ok), both with dist_sq + bias.  Others
 * are drawn now: by the mesh walker for mesh-path LODs, else by the C path,
 * which is timed.  dist_sq == 0 asks for the distance to be computed from
 * the matrix translation.  Returns 1 on an abort from the C path, else 0. */
int32_t MBDrawObjectNode(gaddr node_addr, const float *matrix, float dist_sq, float bias, uint32_t sort_ok)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    MBNode *node = GPTR(MBNode, node_addr);
    gaddr obj_addr;
    const MBObjectDef *obj;
    gaddr lod_addr;
    const MBLod *lod;
    int32_t n, i;

    GVAR(uint32_t, MBC_STAT_OBJECTS_SEEN) = GVAR(uint32_t, MBC_STAT_OBJECTS_SEEN) + 1;
    obj_addr = node->payload;
    obj = GPTR(const MBObjectDef, obj_addr);
    if (MBObjectCull(obj, matrix) != 0)
        return 0;
    node->frame_result = (uint8_t)(node->frame_result | MB_NODE_RESULT_VISIBLE);
    GVAR(uint32_t, MBC_STAT_OBJECTS_IN_VIEW) = GVAR(uint32_t, MBC_STAT_OBJECTS_IN_VIEW) + 1;
    if (GVAR(uint32_t, G_MB_CLIP_FLAGS) == 0)
        GVAR(uint32_t, MBC_STAT_OBJECTS_UNCLIPPED) = GVAR(uint32_t, MBC_STAT_OBJECTS_UNCLIPPED) + 1;
    if (dist_sq == 0.0f) {
        float d = matrix[10] * matrix[10];

        d = d + matrix[9] * matrix[9];
        dist_sq = d + matrix[11] * matrix[11];
    }
    n = (int32_t)obj->lod_count - 1;
    i = 0;
    if (n > 0) {
        gaddr rec = obj_addr;

        for (;;) {
            if (dist_sq <= GVAR(float, rec + 0xC))
                break;
            i++;
            rec += sizeof(MBLod);
            if (!(i < n))
                break;
        }
    }
    node->frame_result = (uint8_t)(node->frame_result | i);
    lod_addr = obj_addr + offsetof(MBObjectDef, lod) + (uint32_t)i * sizeof(MBLod);
    lod = GPTR(const MBLod, lod_addr);
    if (node->flags & MB_NODE_DEFER_ALPHA_DIST) {
        float depth = (matrix[11] - 8.0f) * 16.0f;

        if (depth < 255.0f) {
            if (MBAlphaDistAdd(matrix, lod_addr, node_addr, dist_sq + bias) != 0)
                return 0;
        }
    }
    if (sort_ok != 0 && (node->flags & MB_NODE_DEFER_ALPHA_SORT)) {
        int defer = 0;

        if (lod->flags & 1) {
            dist_sq = dist_sq + bias;
            defer = 1;
        } else if (node->transparency != 0) {
            dist_sq = dist_sq + bias;
            defer = 1;
        } else if (node->flags & 0x40800000u) {
            dist_sq = dist_sq + bias;
            defer = 1;
        }
        if (defer) {
            if (MBAlphaSortAdd(matrix, lod_addr, node_addr, dist_sq) != 0)
                return 0;
        }
    }
    if (lod->flags & MB_LOD_MESH_PATH)
        return MBDrawMeshObject(matrix, lod_addr, node_addr);
    {
        uint32_t t0 = gdl_call_i4(FN_READ_CP0_COUNT, 0, 0, 0, 0);
        uint32_t t1;

        if (MBDrawObject(matrix, lod_addr, node_addr) != 0)
            return 1;
        t1 = gdl_call_i4(FN_READ_CP0_COUNT, 0, 0, 0, 0);
        GVAR(uint32_t, MBC_STAT_C_DRAW_TICKS) = GVAR(uint32_t, MBC_STAT_C_DRAW_TICKS) + (t1 - t0);
    }
    return 0;
}

/* 0x800A1B3C
 * Walk a list of sibling nodes (and, below each, its children): concatenate
 * each node's matrix with its parent's (with the node's scale when
 * MB_NODE_HAS_SCALE), turn the result to face the camera when the node has a
 * billboard mode, and draw or defer the object nodes (type 2).  Group nodes
 * (type 1) and nodes flagged 1 only carry their matrix to their children,
 * and a node's frame_result inherits the visible bit of its child then.
 * Hidden nodes (flag 2) are skipped.  Any other node type is fatal.  flags
 * bit 0 says the sort lists may be used, bit 1 that the matrix carries a
 * scale.  *bias (a float in guest memory) is lowered by 1 after every
 * drawn object so that later objects sort in front.  Returns 1 on an abort. */
int32_t MBTraverseAlphaTree(gaddr node_addr, const float *parent, float dist_sq, gaddr bias_addr, uint32_t flags)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x88);
    float *local = GPTR(float, frame + 0x18);
    float *scale = GPTR(float, frame + 0x48);

    while (node_addr != 0) {
        MBNode *node = GPTR(MBNode, node_addr);

        if (!(node->flags & MB_NODE_FLAG_HIDDEN)) {
            uint32_t sub_flags = flags;
            uint32_t mode;

            if (node->flags & MB_NODE_FLAG_HAS_SCALE) {
                MatConcat3x4Scaled(parent, node->matrix, local, node->scale);
                sub_flags |= 2;
            } else {
                MatConcat3x4(parent, node->matrix, local);
            }
            node->frame_result = 0;
            mode = node->flags & MB_NODE_BILLBOARD_MASK;
            switch (mode) {
            case 0x01000000u: MBBillboardYaw(local, 0.0f); break;
            case 0x02000000u: MBRotateByHeading(local); break;
            case 0x03000000u: MBBillboardYaw(local, gdl_bits_float(0xBF800000u)); break;
            case 0x04000000u:
                if (sub_flags & 2) {
                    MatColumnLengths(local, scale);
                    Mat3ScaleColumns(GPTR(const float, G_MB_BILLBOARD_BASIS), local, scale);
                } else {
                    MatCopy3x3(GPTR(const float, G_MB_BILLBOARD_BASIS), local);
                }
                break;
            case 0x05000000u: MBBillboardYaw(local, gdl_bits_float(0x3E860A92u)); break;
            case 0x06000000u: MBBillboardYaw(local, gdl_bits_float(0x3F060A92u)); break;
            case 0x07000000u: MBBillboardYaw(local, gdl_bits_float(0x3F490FDBu)); break;
            case 0x08000000u: MBBillboardUpright(local); break;
            default: break;
            }
            if (!(node->flags & MB_NODE_FLAG_GROUP) && (int8_t)node->type != MB_NODE_TYPE_GROUP) {
                if ((int8_t)node->type != MB_NODE_TYPE_OBJECT) {
                    gdl_call_i4(FN_FATAL_ERROR, S_MB_BAD_NODE_TYPE, 0, 0, 0);
                    gdl_guest_frame_release();
                    return 1;
                }
                if (MBDrawObjectNode(node_addr, local, dist_sq, GVAR(float, bias_addr), sub_flags & 1) != 0) {
                    gdl_guest_frame_release();
                    return 1;
                }
                GVAR(float, bias_addr) = GVAR(float, bias_addr) - 1.0f;
            }
            if (node->child != 0) {
                MBTraverseAlphaTree(node->child, local, dist_sq, bias_addr, sub_flags);
                if ((node->flags & MB_NODE_FLAG_GROUP) || (int8_t)node->type == MB_NODE_TYPE_GROUP)
                    node->frame_result = (uint8_t)(node->frame_result | (GPTR(MBNode, node->child)->frame_result & MB_NODE_RESULT_VISIBLE));
            }
        }
        node_addr = node->sibling;
    }
    gdl_guest_frame_release();
    return 0;
}

/* 0x800A1E14
 * Scene node: draw the subtree below a node with the matrix of the node
 * (the world matrix of the view), sort bias starting at 0. */
int32_t MBNodeAlphaTree(gaddr node_addr, const float *matrix, uint32_t flags)
{
    gaddr frame = gdl_guest_frame(0x28);
    const MBNode *node = GPTR(const MBNode, node_addr);
    float d = matrix[10] * matrix[10];
    int32_t result = 0;

    GVAR(uint32_t, frame + 0x18) = 0;
    d = d + matrix[9] * matrix[9];
    d = d + matrix[11] * matrix[11];
    if (node->child != 0)
        result = MBTraverseAlphaTree(node->child, matrix, d, frame + 0x18, flags);
    gdl_guest_frame_release();
    return result;
}
