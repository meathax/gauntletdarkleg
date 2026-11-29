/* Collision shape nodes: the COLCIR / COLCYL object nodes that mark hit volumes in the
 * node tree, and the routine that scales and turns them.  Part of module "collision"
 * (0x8007606C .. 0x800763EC). */
#include "gdl_fp.h"
#include "collision.h"
#include "effects.h"
#include "engine/mb_tree.h"
#include "engine/mb_assets.h"
#include "math/gdl_math.h"

#define STR_COLCIR 0x8012E3D8u /* "COLCIR" */
#define STR_COLCYL 0x8012E3E0u /* "COLCYL" */

/* 0x8007606C
 * Scale a shape node: x * 0.01 on x and y, z * 0.01 on z.  With `orient` zero the node
 * just gets flag 1.  Otherwise its matrix becomes the identity turned by rot_y about Y
 * then rot_x about X (both after the existing rotation), the scale is divided by the
 * product of the scales of the ancestors that have one (a zero factor leaves that axis
 * alone) and flag 1 is cleared.  A null node does nothing. */
void ShapeNodeSetScale(gaddr node, float x, float z, float rot_x, float rot_y, int32_t orient)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    MBNode *n;

    if (node == 0)
        return;
    n = GPTR(MBNode, node);
    n->scale[0] = x * gdl_bits_float(0x3C23D70Au); /* 0.01 */
    n->scale[1] = x * gdl_bits_float(0x3C23D70Au);
    n->scale[2] = z * gdl_bits_float(0x3C23D70Au);
    if (orient == 0) {
        MBNodeSetFlags(node, 1, 0);
        return;
    }
    {
        float acc[3];
        gaddr parent;

        MatCopy3x3(GPTR(float, G_MAT3_IDENTITY), n->matrix);
        MatRotateYPost(rot_y, n->matrix);
        MatRotateXPost(rot_x, n->matrix);
        acc[0] = 1.0f;
        acc[1] = 1.0f;
        acc[2] = 1.0f;
        for (parent = n->parent; parent != 0; parent = GPTR(MBNode, parent)->parent) {
            const MBNode *p = GPTR(MBNode, parent);

            if ((p->flags & 8) != 0) {
                acc[0] = acc[0] * p->scale[0];
                acc[1] = acc[1] * p->scale[1];
                acc[2] = acc[2] * p->scale[2];
            }
        }
        if (acc[0] != 0.0f)
            n->scale[0] = n->scale[0] / acc[0];
        if (acc[1] != 0.0f)
            n->scale[1] = n->scale[1] / acc[1];
        if (acc[2] != 0.0f)
            n->scale[2] = n->scale[2] / acc[2];
        MBNodeClearFlags(node, 1, 0);
    }
}

/* 0x800761E8
 * ShapeNodeSetScale with the same scale on x, y and z and no rotation. */
void ShapeNodeSetScaleUniform(gaddr node, float s, int32_t orient)
{
    ShapeNodeSetScale(node, s, s, 0.0f, 0.0f, orient);
}

/* 0x80076218
 * Pass-through of all its arguments to ShapeNodeSetScale. */
void ShapeNodeSetScale2(gaddr node, float x, float z, float rot_x, float rot_y, int32_t orient)
{
    ShapeNodeSetScale(node, x, z, rot_x, rot_y, orient);
}

/* 0x80076240
 * Create a COLCIR (or, `cylinder`, COLCYL) object node under `parent`, store the three
 * floats at `axes` in its +0x60..0x68, scale it with ShapeNodeSetScale (x == 0 means
 * 0.01 for both and flag 1 is set on the node), and set `order` (> 0) as its
 * transparency field with flag 0x200.  Returns the node. */
gaddr ShapeNodeNew(float x, float z, float rot_x, float rot_y, gaddr parent, gaddr axes, int32_t order, int32_t cylinder)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    uint32_t flags = 0x401808u;
    gaddr node;
    MBNode *m;

    if (x == 0.0f) {
        z = gdl_bits_float(0x3C23D70Au); /* 0.01 */
        flags = 0x401809u;
        x = z;
    }
    node = MBNewObjectNodeByName(cylinder != 0 ? STR_COLCYL : STR_COLCIR, 0, parent, flags);
    GVAR(uint32_t, node + 0x60) = GVAR(uint32_t, axes);
    GVAR(uint32_t, node + 0x64) = GVAR(uint32_t, axes + 4);
    GVAR(uint32_t, node + 0x68) = GVAR(uint32_t, axes + 8);
    ShapeNodeSetScale(node, x, z, rot_x, rot_y, 1);
    if ((flags & 1) != 0)
        MBNodeSetFlags(node, 1, 0);
    if (0 < order) {
        MBNodeSetFlags(node, 0x200, 0);
        m = GPTR(MBNode, node);
        m->transparency = (int16_t)order;
    }
    return node;
}

/* 0x80076374
 * ShapeNodeNew for a circle with the same scale on both axes. */
gaddr ShapeCircleNew(float x, float rot_x, float rot_y, gaddr parent, gaddr axes, int32_t order)
{
    return ShapeNodeNew(x, x, rot_x, rot_y, parent, axes, order, 0);
}

/* 0x800763B4
 * ShapeNodeNew for a cylinder. */
gaddr ShapeCylinderNew(float x, float z, float rot_x, float rot_y, gaddr parent, gaddr axes, int32_t order)
{
    return ShapeNodeNew(x, z, rot_x, rot_y, parent, axes, order, 1);
}
