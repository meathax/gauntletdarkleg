/* The C drawing path for one object (a LOD record of an object node): vertex
 * transform and lighting through the routine that matches the LOD, the Glide
 * state of the node (blending, colour, fog, depth, texture LOD), the
 * triangles, and the state restored afterwards. */
#include "gdl_fp.h"
#include "mb_core.h"
#include "mb_draw.h"
#include "mb_tree.h"

#define FN_MB_XFORM_PRELIT_2 0x800A9F7Cu   /* MBXformVertsPrelit2(block, matrix): prelit vertices, LOD flag 4 */
#define FN_MB_XFORM_CHROME 0x800AA2A4u     /* MBXformVertsChrome(block, matrix): LOD flag 0x10 */
#define FN_MB_XFORM_LIT_ENV 0x800A9878u    /* MBXformVertsLitEnv(block, matrix): lit, node texture override -3 */
#define FN_MB_XFORM_LIT 0x800A9504u        /* MBXformVertsLit(block, matrix): lit */
#define FN_MB_DEBUG_DRAW 0x800B0BBCu       /* mb_debug_800b0bbc(matrix, node): renderer debug page */
#define FN_MB_DEBUG_SKIP 0x800B1084u       /* int mb_debug_800b1084(): debug page asks to skip the triangles */
#define G_MB_VERTEX_CAPACITY 0x8021D1ACu   /* s32: size of the transformed vertex array */
#define G_MB_FOG_STATE_C 0x8015729Cu       /* s32: fog mode set by MBSetFog */
#define G_MB_DRAW_FLAG_7E88 0x80157E88u    /* u32: 0 while a node with node flag 0x200000 is drawn, 6 afterwards (cleared to 6 by MBDrawObject) */
#define S_MB_TOO_MANY_VERTS 0x80133274u    /* DebugPrintf message: object has too many vertices */
#define MB_STAT_XFORM_VERTS 0x8024B458u    /* u32: vertices handed to the transform routines */
#define MB_STAT_PRELIT_OBJECTS 0x8024B470u /* u32: objects drawn with the prelit or chrome transform */
#define MB_STAT_LIT_OBJECTS 0x8024B474u    /* u32: objects drawn with the lit transform */
#define MB_STAT_XFORM_TICKS 0x8024B4A4u    /* u32: Count ticks of the vertex transform */
#define MB_STAT_TRIS_TICKS 0x8024B488u     /* u32: Count ticks of the triangle list */

static void gr_call5(gaddr fn, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t stack0)
{
    gdl_guest_regs r = { { a0, a1, a2, a3 } };

    r.stack[0] = stack0;
    r.stack_words = 1;
    gdl_guest_call(fn, &r);
}

/* 0x800A1E6C
 * Draw one LOD of an object node.  The vertices are transformed (and lit)
 * by the routine that fits the LOD's flags; the node's flags then set
 * the Glide state: constant colour with the node's transparency (or a
 * depth-faded alpha when flags 0x100000 or 0x400 ask for it), colour and
 * alpha combine, blending, fog, alpha test, depth function and mask, texture
 * LOD bias.  The triangles follow (MBDrawObjectTris); the state that the
 * node changed is put back.  Returns 1 when the triangle list aborts, else
 * 0 (also when the object has too many vertices: it is then not drawn). */
int32_t MBDrawObject(const float *matrix, gaddr lod_addr, gaddr node_addr)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    const MBLod *lod = GPTR(const MBLod, lod_addr);
    MBNode *node = GPTR(MBNode, node_addr);
    gaddr frame = gdl_guest_frame(0x60);
    uint32_t vcount;
    uint32_t model;
    gaddr model_base;
    uint32_t t0, colour;
    gaddr fn;
    int32_t bias_i;
    gaddr view_addr;
    uint32_t nflags, lflags;

    if (GVAR(int32_t, G_MB_DEBUG_PAGE) > 0)
        gdl_call_i4(FN_MB_DEBUG_DRAW, gdl_guest(matrix), node_addr, 0, 0);
    GVAR(uint32_t, G_MB_TEX_STATE_71DC) = 2;
    {
        gaddr first_texture = GVAR(gaddr, G_MB_MODEL_TEXTURES);

        GVAR(uint32_t, G_MB_CUR_TEXTURE) = 0xFFFFFFFFu;
        MBSetTexture(first_texture);
    }
    vcount = lod->vert_count;
    if (!((int32_t)vcount < GVAR(int32_t, G_MB_VERTEX_CAPACITY) - 10)) {
        gdl_call_i4(FN_DEBUG_PRINTF, S_MB_TOO_MANY_VERTS, vcount, (uint32_t)(GVAR(int32_t, G_MB_VERTEX_CAPACITY) - 10), 0); /* "%d > max %d" */
        gdl_guest_frame_release();
        return 0;
    }
    model = node->model;
    model_base = GVAR(gaddr, G_MB_MODEL_BASE + 4 * model);
    GVAR(uint32_t, frame + 0x1C) = vcount;
    GVAR(uint32_t, frame + 0x18) = model_base + lod->vert_offset;
    t0 = gdl_call_i4(FN_READ_CP0_COUNT, 0, 0, 0, 0);

    if (lod->flags & 4) {
        fn = FN_MB_XFORM_PRELIT_2;
        goto prelit;
    } else if (lod->flags & 0x10) {
        float b = (float)(int32_t)node->brightness;

        fn = FN_MB_XFORM_CHROME;
        GVAR(uint32_t, frame + 0x30) = fn;
        GVAR(float, frame + 0x2C) = GVAR(float, G_TYPE7_COLOR1);
        GVAR(float, frame + 0x28) = GVAR(float, G_TYPE7_COLOR0) + b;
        GVAR(uint32_t, MB_STAT_PRELIT_OBJECTS) = GVAR(uint32_t, MB_STAT_PRELIT_OBJECTS) + 1;
        GVAR(uint32_t, MB_STAT_XFORM_VERTS) = GVAR(uint32_t, MB_STAT_XFORM_VERTS) + vcount;
    } else if (!(lod->flags & 2)) {
        fn = FN_MB_XFORM_VERTS_PRELIT;
prelit: {
            float b = (float)(int32_t)node->brightness;
            float scale = GVAR(float, G_SHADE_PRELIT_SCALE);
            float x = GVAR(float, G_SHADE_PRELIT_OFFSET);
            float k = gdl_bits_float(0xBB808081u); /* -1/255 */
            float s28, s2c;

            GVAR(uint32_t, frame + 0x30) = fn;
            x = x + b;
            s2c = scale * k;
            x = x + scale;
            s28 = x;
            GVAR(uint32_t, MB_STAT_PRELIT_OBJECTS) = GVAR(uint32_t, MB_STAT_PRELIT_OBJECTS) + 1;
            GVAR(uint32_t, MB_STAT_XFORM_VERTS) = GVAR(uint32_t, MB_STAT_XFORM_VERTS) + vcount;
            GVAR(float, frame + 0x2C) = s2c;
            GVAR(float, frame + 0x28) = s28;
        }
    } else {
        float b = (float)(int32_t)node->brightness;
        float s28 = GVAR(float, G_SHADE_LIT_OFFSET) + b;

        GVAR(float, frame + 0x2C) = GVAR(float, G_SHADE_LIT_SCALE);
        GVAR(float, frame + 0x28) = s28;
        GVAR(uint32_t, frame + 0x20) = model_base + lod->normal_offset_or_mesh_type;
        GVAR(uint32_t, frame + 0x24) = MBLightSelect(&matrix[9]);
        fn = (node->tex_override_sel == -3) ? FN_MB_XFORM_LIT_ENV : FN_MB_XFORM_LIT;
        GVAR(uint32_t, frame + 0x30) = fn;
        GVAR(uint32_t, MB_STAT_LIT_OBJECTS) = GVAR(uint32_t, MB_STAT_LIT_OBJECTS) + 1;
        GVAR(uint32_t, MB_STAT_XFORM_VERTS) = GVAR(uint32_t, MB_STAT_XFORM_VERTS) + vcount;
    }
    nflags = node->flags;
    if (nflags & 0x1000) {
        float b = (float)(int32_t)node->brightness;

        GVAR(float, frame + 0x28) = GVAR(float, G_SHADE_FLAT) + b;
        GVAR(uint32_t, frame + 0x2C) = 0;
    }
    gdl_call_i4(GVAR(gaddr, frame + 0x30), frame + 0x18, gdl_guest(matrix), 0, 0);
    if (node->flags & MB_NODE_UV_SCALE_ADD)
        MBUvScaleAddApply(node, (int32_t)vcount);
    GVAR(uint32_t, MB_STAT_XFORM_TICKS) = GVAR(uint32_t, MB_STAT_XFORM_TICKS) + (gdl_call_i4(FN_READ_CP0_COUNT, 0, 0, 0, 0) - t0);

    view_addr = GVAR(gaddr, G_MB_CUR_VIEW);
    bias_i = (int32_t)node->depth_bias;
    {
        float f = (float)bias_i;

        if (!(f == 0.0f) && !(matrix[11] == 0.0f))
            bias_i = (int32_t)((f * GVAR(float, view_addr + 0xCC)) / matrix[11]);
    }
    view_addr = GVAR(gaddr, G_MB_CUR_VIEW);
    gdl_call_i4(FN_GR_DEPTH_BIAS_LEVEL, (uint32_t)(int32_t)(int16_t)(GVAR(uint16_t, view_addr + 0xC8) + (uint32_t)bias_i), 0, 0, 0);

    nflags = node->flags;
    if (nflags & 0x8000) {
        gr_call5(FN_MB_ALPHA_COMBINE, 1, 0, 1, 2, 0);
        gr_call5(FN_MB_COLOR_COMBINE, 1, 0, 1, 2, 0);
        colour = 0xFFFFFFFFu;
    } else {
        uint32_t alpha;

        if (nflags & 0x100) {
            colour = node->colour;
            gr_call5(FN_MB_ALPHA_COMBINE, 3, 4, 0, 2, 0);
            gr_call5(FN_MB_COLOR_COMBINE, 3, 5, 1, 2, 0);
        } else {
            colour = 0x00FFFFFFu;
            gr_call5(FN_MB_ALPHA_COMBINE, 3, 4, 0, 2, 0);
            gr_call5(FN_MB_COLOR_COMBINE, 3, 3, 1, 1, 0);
        }
        nflags = node->flags;
        if ((nflags & 0x100000) || (nflags & 0x400)) {
            float depth_alpha, floor_v, ceil_v = gdl_bits_float(0x437F0000u); /* 255.0 */

            if (nflags & 0x100000) {
                depth_alpha = (matrix[11] - 8.0f) * 16.0f;
                floor_v = 0.0f;
            } else {
                depth_alpha = matrix[11] * 16.0f;
                floor_v = gdl_bits_float(0x42000000u); /* 32.0 */
            }
            if (!(floor_v <= depth_alpha))
                depth_alpha = floor_v;
            if (!(depth_alpha <= ceil_v))
                depth_alpha = ceil_v;
            alpha = (uint32_t)(int32_t)depth_alpha << 24;
        } else {
            alpha = (uint32_t)(0xFF - (int32_t)node->transparency) << 24;
        }
        colour |= alpha;
    }
    gdl_call_i4(FN_GR_CONSTANT_COLOR_VALUE, colour, 0, 0, 0);

    nflags = node->flags;
    if (nflags & 0x800000) {
        gdl_call_i4(FN_GR_ALPHA_BLEND_FUNCTION, 4, 1, 4, 0);
        gdl_call_i4(FN_GR_FOG_MODE, 0, 0, 0, 0);
    }
    nflags = node->flags;
    if (nflags & 0x40000000) {
        gdl_call_i4(FN_GR_ALPHA_BLEND_FUNCTION, 2, 0, 4, 0);
        gdl_call_i4(FN_GR_FOG_MODE, 0, 0, 0, 0);
    }
    nflags = node->flags;
    if (nflags & 0x20000000) {
        gdl_call_i4(FN_GR_ALPHA_TEST_FUNCTION, 4, 0, 0, 0);
        gdl_call_i4(FN_GR_ALPHA_TEST_REFERENCE_VALUE, 0x80, 0, 0, 0);
    }
    lflags = lod->flags;
    if (lflags & 0x100) {
        const float one = 1.0f;
        float v;

        v = GVAR(float, GVAR(gaddr, G_MB_CUR_VIEW) + 0xD8) - one;
        gdl_call_i4(FN_GR_TEX_LOD_BIAS_VALUE, 0, gdl_fbits(v), 0, 0);
        v = GVAR(float, GVAR(gaddr, G_MB_CUR_VIEW) + 0xD8) - one;
        gdl_call_i4(FN_GR_TEX_LOD_BIAS_VALUE, 1, gdl_fbits(v), 0, 0);
    } else if (lflags & 0x200) {
        const float one = 1.0f;
        float v;

        v = GVAR(float, GVAR(gaddr, G_MB_CUR_VIEW) + 0xD8) + one;
        gdl_call_i4(FN_GR_TEX_LOD_BIAS_VALUE, 0, gdl_fbits(v), 0, 0);
        v = GVAR(float, GVAR(gaddr, G_MB_CUR_VIEW) + 0xD8) + one;
        gdl_call_i4(FN_GR_TEX_LOD_BIAS_VALUE, 1, gdl_fbits(v), 0, 0);
    }
    if (node->flags & 0x40)
        gdl_call_i4(FN_GR_DEPTH_BUFFER_FUNCTION, 7, 0, 0, 0);
    nflags = node->flags;
    if ((nflags & 0x80) || ((nflags & 0x10000) && (lod->flags & 1)))
        gdl_call_i4(FN_GR_DEPTH_MASK, 0, 0, 0, 0);
    if (node->flags & 0x200000)
        GVAR(uint32_t, G_MB_DRAW_FLAG_7E88) = 0;

    if (!(GVAR(int32_t, G_MB_DEBUG_PAGE) > 0 && gdl_call_i4(FN_MB_DEBUG_SKIP, 0, 0, 0, 0) != 0)) {
        uint32_t t1 = gdl_call_i4(FN_READ_CP0_COUNT, 0, 0, 0, 0);
        int32_t r = MBDrawObjectTris((int32_t)model, lod_addr, (int32_t)node->tex_override_sel, (int32_t)node->tex_override);

        GVAR(uint32_t, MB_STAT_TRIS_TICKS) = GVAR(uint32_t, MB_STAT_TRIS_TICKS) + (gdl_call_i4(FN_READ_CP0_COUNT, 0, 0, 0, 0) - t1);
        if (r != 0) {
            gdl_guest_frame_release();
            return 1;
        }
    }

    if (node->flags & 0x40800000) {
        gdl_call_i4(FN_GR_ALPHA_BLEND_FUNCTION, 1, 5, 4, 0);
        gdl_call_i4(FN_GR_FOG_MODE, GVAR(uint32_t, G_MB_FOG_STATE_C), 0, 0, 0);
    }
    if (node->flags & 0x20000000) {
        gdl_call_i4(FN_GR_ALPHA_TEST_FUNCTION, 7, 0, 0, 0);
        gdl_call_i4(FN_GR_ALPHA_BLEND_FUNCTION, 1, 5, 4, 0);
    }
    if (lod->flags & 0x300) {
        gdl_call_i4(FN_GR_TEX_LOD_BIAS_VALUE, 0, GVAR(uint32_t, GVAR(gaddr, G_MB_CUR_VIEW) + 0xD8), 0, 0);
        gdl_call_i4(FN_GR_TEX_LOD_BIAS_VALUE, 1, GVAR(uint32_t, GVAR(gaddr, G_MB_CUR_VIEW) + 0xD8), 0, 0);
    }
    if (node->flags & 0x40)
        gdl_call_i4(FN_GR_DEPTH_BUFFER_FUNCTION, GVAR(uint32_t, GVAR(gaddr, G_MB_CUR_VIEW) + 0xD0), 0, 0, 0);
    nflags = node->flags;
    if ((nflags & 0x80) || ((nflags & 0x10000) && (lod->flags & 1)))
        gdl_call_i4(FN_GR_DEPTH_MASK, 1, 0, 0, 0);
    if (node->flags & 0x200000)
        GVAR(uint32_t, G_MB_DRAW_FLAG_7E88) = 6;
    gdl_guest_frame_release();
    return 0;
}
