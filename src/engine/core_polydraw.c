/* Triangle submission of the MB C drawing path: object triangle lists and
 * the polygon-list nodes, with the clip test that decides between the direct
 * FIFO emit and the clipper. */
#include "gdl_fp.h"
#include "mb_core.h"
#include "mb_psys.h"
#include "guest_fp_ops.h"   /* FP instructions reported at their raw PCs (precise FP traps) */

/* the integer base of the depth bias: the low half of the word at MBView +0xC8 (declared float in MBView) */
static inline uint32_t view_depth_bias(void)
{
    return GVAR(uint16_t, GVAR(gaddr, G_MB_CUR_VIEW) + 0xC8);
}

/* 0x800A3CDC
 * Draw one triangle (three vertex indices) of the transformed vertex array.
 * A triangle with a vertex behind the near plane or outside the clip
 * rectangle goes to the clipper with the current clip flags; any other is
 * emitted at once, and the ticks spent are added to the statistics.  The
 * second argument is passed on to the clipper. */
void MBDrawTriClipCheck(const uint16_t *tri, uint32_t extra)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr verts = GVAR(gaddr, G_MB_XFORM_VERTS);
    const MBXformVert *v0 = GPTR(const MBXformVert, verts + (uint32_t)tri[0] * sizeof(MBXformVert));
    const MBXformVert *v1 = GPTR(const MBXformVert, verts + (uint32_t)tri[1] * sizeof(MBXformVert));
    const MBXformVert *v2 = GPTR(const MBXformVert, verts + (uint32_t)tri[2] * sizeof(MBXformVert));
    const MBView *view = GPTR(const MBView, GVAR(gaddr, G_MB_CUR_VIEW));
    float lim;
    int clip = 0;

    lim = view->near_z;
    if (v0->z < lim) clip = 1;
    else if (v1->z < lim) clip = 1;
    else if (v2->z < lim) clip = 1;
    else {
        lim = view->clip_xmin;
        if (v0->sx < lim) clip = 1;
        else if (v1->sx < lim) clip = 1;
        else if (v2->sx < lim) clip = 1;
        else {
            lim = view->clip_xmax;
            if (lim < v0->sx) clip = 1;
            else if (lim < v1->sx) clip = 1;
            else if (lim < v2->sx) clip = 1;
            else {
                lim = view->clip_ymin;
                if (v0->sy < lim) clip = 1;
                else if (v1->sy < lim) clip = 1;
                else if (v2->sy < lim) clip = 1;
                else {
                    lim = view->clip_ymax;
                    if (lim < v0->sy) clip = 1;
                    else if (lim < v1->sy) clip = 1;
                    else if (!(v2->sy <= lim)) clip = 1;
                }
            }
        }
    }
    if (clip) {
        MBClipTriangle(GVAR(uint32_t, G_MB_CLIP_FLAGS) & 0x1F, tri[0], tri[1], tri[2], extra);
    } else {
        uint32_t t0 = gdl_call_i4(FN_READ_CP0_COUNT, 0, 0, 0, 0);
        uint32_t t1;

        MBEmitTriangle(gdl_guest(v2), gdl_guest(v1), gdl_guest(v0));
        t1 = gdl_call_i4(FN_READ_CP0_COUNT, 0, 0, 0, 0);
        GVAR(uint32_t, MBC_STAT_TRI_EMIT_TICKS) = GVAR(uint32_t, MBC_STAT_TRI_EMIT_TICKS) + (t1 - t0);
        GVAR(uint32_t, MBC_STAT_TRIS_EMITTED) = GVAR(uint32_t, MBC_STAT_TRIS_EMITTED) + 1;
    }
}

/* 0x800A49B0
 * Draw the triangle list of an object's LOD record: 8-byte records of three
 * vertex indices and a texture index.  The texture of a triangle is the one
 * of its index in the model's texture array, or, when the triangle's index
 * equals tex_sel or tex_sel is below -1, the node's override (model in the
 * high half, index in the low half of override).  With no clip flags set
 * (or tex_sel == -3) the triangles go straight to the FIFO; otherwise each
 * goes through MBDrawTriClipCheck, and every 128th triangle waits for FIFO
 * room first.  Returns 1 when that wait aborts, else 0. */
int32_t MBDrawObjectTris(int32_t model, gaddr lod_addr, int32_t tex_sel, int32_t override)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    const MBLod *lod = GPTR(const MBLod, lod_addr);
    gaddr tris = GVAR(gaddr, G_MB_MODEL_BASE + 4 * (uint32_t)model) + lod->tri_offset;
    gaddr tex_base = GVAR(gaddr, G_MB_MODEL_TEXTURES + 4 * (uint32_t)model);
    uint32_t vert_count = lod->vert_count;
    uint32_t start;
    int32_t i = 0;
    int slow = !(GVAR(uint32_t, G_MB_CLIP_FLAGS) == 0 || tex_sel == -3);

    start = gdl_call_i4(FN_READ_CP0_COUNT, 0, 0, 0, 0);
    if (!slow) {
        gaddr rec = tris;

        while (i < (int32_t)lod->tri_count) {
            uint16_t sel = GVAR(uint16_t, rec + 6);
            gaddr tex;

            if ((int64_t)sel == (int64_t)tex_sel || tex_sel < -1)
                tex = GVAR(gaddr, G_MB_MODEL_TEXTURES + 4 * (uint32_t)(override >> 16)) + (uint32_t)(override & 0xFFFF) * sizeof(MBTexture);
            else
                tex = tex_base + (uint32_t)sel * sizeof(MBTexture);
            i++;
            if (tex != GVAR(gaddr, G_MB_CUR_TEXTURE))
                MBSetTexture(tex);
            {
                const MBXformVert *base = GPTR(const MBXformVert, GVAR(gaddr, G_MB_XFORM_VERTS));
                uint16_t a = GVAR(uint16_t, rec + 4), b = GVAR(uint16_t, rec + 2), c = GVAR(uint16_t, rec);

                MBEmitTriangle(gdl_guest(base + a), gdl_guest(base + b), gdl_guest(base + c));
            }
            rec += 8;
        }
        {
            uint32_t end = gdl_call_i4(FN_READ_CP0_COUNT, 0, 0, 0, 0);

            GVAR(uint32_t, MBC_STAT_TRIS_DIRECT_TICKS) = GVAR(uint32_t, MBC_STAT_TRIS_DIRECT_TICKS) + (end - start);
            GVAR(uint32_t, MBC_STAT_TRIS_DIRECT) = GVAR(uint32_t, MBC_STAT_TRIS_DIRECT) + lod->tri_count;
        }
    } else {
        gaddr rec = tris;

        while (i < (int32_t)lod->tri_count) {
            uint16_t sel;
            gaddr tex;

            if ((i & 0x7F) == 0 && MBFifoThrottleWait() != 0)
                return 1;
            sel = GVAR(uint16_t, rec + 6);
            if ((int64_t)sel == (int64_t)tex_sel || tex_sel < -1)
                tex = GVAR(gaddr, G_MB_MODEL_TEXTURES + 4 * (uint32_t)(override >> 16)) + (uint32_t)(override & 0xFFFF) * sizeof(MBTexture);
            else
                tex = tex_base + (uint32_t)sel * sizeof(MBTexture);
            if (tex != GVAR(gaddr, G_MB_CUR_TEXTURE))
                MBSetTexture(tex);
            MBDrawTriClipCheck(GPTR(const uint16_t, rec), vert_count);
            i++;
            rec += 8;
        }
        {
            uint32_t end = gdl_call_i4(FN_READ_CP0_COUNT, 0, 0, 0, 0);

            GVAR(uint32_t, MBC_STAT_TRIS_CLIPPED_TICKS) = GVAR(uint32_t, MBC_STAT_TRIS_CLIPPED_TICKS) + (end - start);
        }
    }
    return 0;
}

/* 0x800A4C58
 * Transform the vertex block of a polygon list to the screen: hand the block
 * (vertex pointer and count) and the lighting offsets to the prelit vertex
 * transform with the view matrix. */
void MBPolyListXform(uint32_t vert_count, gaddr verts, gaddr matrix)
{
    gaddr frame = gdl_guest_frame(0x38);
    float a, b;

    GVAR(uint32_t, frame + 0x14) = vert_count;
    a = gfp_add(GVAR(float, G_SHADE_LIT_OFFSET), GVAR(float, G_SHADE_PRELIT_SCALE), 0x800A4C88u);   /* FP at the raw PCs */
    b = gfp_mul(GVAR(float, G_SHADE_LIT_SCALE), gdl_bits_float(0xBB808081u), 0x800A4C8Cu); /* -1/255 */
    GVAR(uint32_t, frame + 0x10) = verts;
    GVAR(float, frame + 0x20) = a;
    GVAR(float, frame + 0x24) = b;
    gdl_call_i4(FN_MB_XFORM_VERTS_PRELIT, frame + 0x10, matrix, 0, 0);
    gdl_guest_frame_release();
}

/* 0x800A4CB0
 * Draw a polygon as a triangle fan over its vertices (first, i, i + 1 and
 * the reversed triangle i + 1, i, first for the back side). */
void MBPolyListDrawFan(const MBPoly *poly)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    int32_t i;
    uint32_t first = (uint32_t)poly->first_vert;

    for (i = 1; i < poly->vert_count - 1; i++) {
        uint16_t tri[3];
        uint32_t a = first + (uint32_t)i;
        uint32_t b = a + 1;

        tri[0] = (uint16_t)first;
        tri[1] = (uint16_t)a;
        tri[2] = (uint16_t)b;
        MBDrawTriClipCheck(tri, GVAR(uint32_t, G_MB_POLY_FAN_VERTS));
        tri[0] = (uint16_t)b;
        tri[1] = (uint16_t)a;
        tri[2] = (uint16_t)first;
        MBDrawTriClipCheck(tri, GVAR(uint32_t, G_MB_POLY_FAN_VERTS));
    }
}

/* 0x800A4D64
 * Draw one polygon of a list.  Visible polygons (flag_01 clear) with at
 * least one vertex get the polygon's colour with alpha 255 - flag_02, its
 * texture and a depth bias; pass 0 draws all of them, in kind 7 (glow) with
 * a faded alpha-tested pass over the depth buffer that is not written, and
 * pass 1 (kind 7 only) adds an alpha-tested additive-looking pass. */
void MBPolyListDraw(MBPoly *poly, int32_t kind, int32_t pass)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    uint32_t colour, alpha;
    gaddr tex;
    const MBView *view;
    int32_t bias;

    if (poly->flag_01 != 0 || poly->vert_count <= 0)
        return;
    colour = poly->colour;
    alpha = 0xFFu - poly->flag_02;
    gdl_guest_regs r = { { 3, 1, 1, 1 } };
    r.stack[0] = 0;
    r.stack_words = 1;
    gdl_guest_call(FN_MB_ALPHA_COMBINE, &r);
    gdl_call_i4(FN_GDBG_SET_5, 5, 0, 0, 0);
    gdl_call_i4(FN_GR_CONSTANT_COLOR_VALUE, colour | (alpha << 24), 0, 0, 0);
    tex = MBTextureRecord(poly->texture);
    if (tex != GVAR(gaddr, G_MB_CUR_TEXTURE))
        MBSetTexture(tex);
    if (pass == 0) {
        if (kind != 7) {
            view = GPTR(const MBView, GVAR(gaddr, G_MB_CUR_VIEW));
            bias = (int16_t)(view_depth_bias() + poly->word_0c);
            gdl_call_i4(FN_GR_DEPTH_BIAS_LEVEL, (uint32_t)bias, 0, 0, 0);
            MBPolyListDrawFan(poly);
            return;
        } else {
            float fade = (float)(int32_t)alpha;
            int32_t ref;

            view = GPTR(const MBView, GVAR(gaddr, G_MB_CUR_VIEW));
            bias = (int16_t)(view_depth_bias() + (int32_t)(int16_t)poly->word_0c + (int32_t)GVAR(int16_t, G_MB_POLY_BIAS16));
            ref = (int32_t)(fade * gdl_bits_float(0x3F5C28F6u)); /* 0.86 */
            gdl_call_i4(FN_GR_DEPTH_BIAS_LEVEL, (uint32_t)bias, 0, 0, 0);
            GVAR(uint16_t, G_MB_POLY_BIAS16) = (uint16_t)(GVAR(uint16_t, G_MB_POLY_BIAS16) + poly->word_0e);
            gdl_call_i4(FN_GR_DEPTH_BUFFER_FUNCTION, 1, 0, 0, 0);
            gdl_call_i4(FN_GR_ALPHA_TEST_REFERENCE_VALUE, (uint32_t)ref & 0xFFu, 0, 0, 0);
            MBPolyListDrawFan(poly);
            view = GPTR(const MBView, GVAR(gaddr, G_MB_CUR_VIEW));
            gdl_call_i4(FN_GR_DEPTH_BUFFER_FUNCTION, view->depth_func, 0, 0, 0);
        }
    } else {
        float fade;
        int32_t ref;

        if (kind != 7)
            return;
        fade = (float)(int32_t)alpha;
        view = GPTR(const MBView, GVAR(gaddr, G_MB_CUR_VIEW));
        bias = (int16_t)(view_depth_bias() + (int32_t)(int16_t)poly->word_0c);
        ref = (int32_t)(fade * gdl_bits_float(0x3F5C28F6u)); /* 0.86 */
        gdl_call_i4(FN_GR_DEPTH_BIAS_LEVEL, (uint32_t)bias, 0, 0, 0);
        gdl_call_i4(FN_GR_DEPTH_BUFFER_FUNCTION, 1, 0, 0, 0);
        gdl_call_i4(FN_GR_DEPTH_MASK, 0, 0, 0, 0);
        gdl_call_i4(FN_GR_ALPHA_TEST_FUNCTION, 3, 0, 0, 0);
        gdl_call_i4(FN_GR_ALPHA_TEST_REFERENCE_VALUE, (uint32_t)ref & 0xFFu, 0, 0, 0);
        MBPolyListDrawFan(poly);
        view = GPTR(const MBView, GVAR(gaddr, G_MB_CUR_VIEW));
        gdl_call_i4(FN_GR_DEPTH_BUFFER_FUNCTION, view->depth_func, 0, 0, 0);
        gdl_call_i4(FN_GR_DEPTH_MASK, 1, 0, 0, 0);
        gdl_call_i4(FN_GR_ALPHA_TEST_FUNCTION, 4, 0, 0, 0);
    }
    gdl_call_i4(FN_GR_ALPHA_TEST_REFERENCE_VALUE, 0, 0, 0, 0);
}

/* 0x800A4FA8
 * Scene node type 6 or 7: draw the polygon list of the node.  The vertex
 * block is transformed first; every polygon is then drawn (type 7 draws the
 * list a second time for its second pass), waiting for FIFO room at every
 * 128th polygon.  Returns 1 when that wait aborts, else 0. */
int32_t MBNodePolyList(const MBNode *node)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    const MBPolyHeader *hdr = GPTR(const MBPolyHeader, node->payload);
    uint32_t start = gdl_call_i4(FN_READ_CP0_COUNT, 0, 0, 0, 0);
    uint32_t i = 0;
    gaddr poly;

    GVAR(uint32_t, G_MB_CLIP_FLAGS) = 0x1F;
    GVAR(uint32_t, G_MB_POLY_FAN_VERTS) = (uint32_t)hdr->verts_used;
    MBPolyListXform((uint32_t)hdr->verts_used, hdr->verts, GVAR(gaddr, G_MB_CUR_VIEW) + 0x94);
    GVAR(uint16_t, G_MB_POLY_BIAS16) = (uint16_t)node->depth_bias;
    for (poly = hdr->first; poly != 0; poly = GPTR(MBPoly, poly)->next, i++) {
        if ((i & 0x7F) == 0 && MBFifoThrottleWait() != 0)
            return 1;
        GVAR(uint32_t, MBC_STAT_POLYS_DRAWN) = GVAR(uint32_t, MBC_STAT_POLYS_DRAWN) + 1;
        MBPolyListDraw(GPTR(MBPoly, poly), (int8_t)node->type, 0);
    }
    if ((int8_t)node->type == 7) {
        for (poly = hdr->first; poly != 0; poly = GPTR(MBPoly, poly)->next, i++) {
            if ((i & 0x7F) == 0 && MBFifoThrottleWait() != 0)
                return 1;
            GVAR(uint32_t, MBC_STAT_POLYS_DRAWN) = GVAR(uint32_t, MBC_STAT_POLYS_DRAWN) + 1;
            MBPolyListDraw(GPTR(MBPoly, poly), (int8_t)node->type, 1);
        }
    }
    GVAR(uint32_t, MBC_STAT_POLYLIST_TICKS) = gdl_call_i4(FN_READ_CP0_COUNT, 0, 0, 0, 0) - start;
    return 0;
}
