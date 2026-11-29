/* Render-state helpers of the MB renderer that sit directly on Glide, and the
 * creation of object nodes. */
#include "gdl_fp.h"
#include "mb_core.h"
#ifdef GDL_NATIVE_RENDERER
#include "native_renderer.h"
#include <stdlib.h>
#endif
#include "gdl_guest_fp_ops.h" /* every FP instruction is reported at its raw PC (precise FP traps) */

/* 0x800A10AC  Set the depth test of the current view and of Glide. */
void MBSetDepthFunc(uint32_t func)
{
    GPTR(MBView, GVAR(gaddr, G_MB_CUR_VIEW))->depth_func = func;
    gdl_call_i4(FN_GR_DEPTH_BUFFER_FUNCTION, func, 0, 0, 0);
}

/* 0x800A10D0
 * Set the texture LOD bias of the current view, limited to -6.75 .. 6.75, on
 * both texture units and in the assembly mesh path (a 6-bit field in quarter
 * steps at bits 12..17 of its tLOD word). */
void MBSetLodBias(float bias)
{
    MBView *view = GPTR(MBView, GVAR(gaddr, G_MB_CUR_VIEW));
    float b = 6.75f;
    gdl_guest_regs r0 = { { 0 } }, r1 = { { 1 } };

    if (gfp_le(bias, 6.75f, 0x800A10F4u))
        b = bias;
    if (!gfp_le(-6.75f, b, 0x800A10FCu))
        b = -6.75f;
    view->lod_bias = b;
    r0.a[1] = gdl_fbits(b);
    gdl_guest_call(FN_GR_TEX_LOD_BIAS_VALUE, &r0);
    r1.a[1] = gdl_fbits(b);
    gdl_guest_call(FN_GR_TEX_LOD_BIAS_VALUE, &r1);
    *(uint32_t *)(GPTR(uint8_t, GVAR(gaddr, G_MB_ASM_CTX)) + 0x144) = ((uint32_t)gfp_trunc_w(gfp_mul(b, 4.0f, 0x800A1130u), 0x800A1140u) << 12) & 0x3F000u;
}

/* 0x800A2BB4
 * Bind the 1x1 placeholder texture on both texture units with the default
 * combine (function 1, factor 8, no inversion) and forget the bound texture. */
void MBResetTextureState(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gdl_guest_regs r;
    uint32_t tmu;

    gdl_guest_frame(0x28);
    for (tmu = 0; tmu < 2; tmu++)
        gdl_call_i4(FN_GR_TEX_SOURCE, tmu, 0, 3, G_MB_NULL_TEX_INFO);
    for (tmu = 0; tmu < 2; tmu++) {
        r = (gdl_guest_regs){ { tmu, 1, 8, 1 } };
        r.stack_words = 3; /* the three stack arguments of grTexCombine are zero */
        gdl_guest_call(FN_GR_TEX_COMBINE, &r);
    }
    GVAR(gaddr, G_MB_CUR_TEXTURE) = 0xFFFFFFFFu;
    GVAR(uint32_t, G_MB_TEX_STATE_71DC) = 2;
    gdl_guest_frame_release();
}

/* 0x800A2CBC
 * Make a texture record the current texture of the C drawing path: reset the
 * texture state, compute the base address of the record if that has not been
 * done yet and bind it.  G_MB_CUR_TEXTURE is written before the state reset,
 * which sets it to -1 again. */
void MBSetTexture(gaddr tex)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    MBTexture *t = GPTR(MBTexture, tex);

#ifdef GDL_NATIVE_RENDERER
    if (gdl_native_renderer_enabled()) {
        const uint32_t id = t->data_offset ^ (uint32_t)t->tex_base_addr;
        const int32_t texture_bytes = MBTextureBytes(t);
        const uint32_t mip_count = t->small_lod >= t->large_lod
            ? (uint32_t)t->small_lod - t->large_lod + 1u : 0u;
        const size_t bytes = texture_bytes > 0 ? (size_t)texture_bytes : 0u;
        if (bytes == 0 || !t->data ||
            !gdl_native_renderer_upload_texture(id, t->width, t->height,
                                                t->format, mip_count,
                                                GPTR(const void, t->data), bytes) ||
            !gdl_native_renderer_bind_texture((t->tmem_addr & 1u) != 0u, id))
            abort();
        GVAR(gaddr, G_MB_CUR_TEXTURE) = tex;
        return;
    }
#endif
    gdl_guest_frame(0x30);
    GVAR(gaddr, G_MB_CUR_TEXTURE) = tex;
    MBResetTextureState();
    if (!(t->flags & 0x08))
        MBTexComputeBaseAddr(t);
    gdl_call_i4(FN_MB_BIND_TEXTURE_C, tex, 0, 0, 0);
    gdl_guest_frame_release();
}

/* 0x800A2898
 * Forget the bound texture and, once a model is loaded, bind texture 0 of
 * model 0. */
void MBBindDefaultTexture(void)
{
    GVAR(gaddr, G_MB_CUR_TEXTURE) = 0xFFFFFFFFu;
    if (GVAR(uint32_t, G_MB_MODEL_COUNT) != 0)
        MBSetTexture(MBTextureRecord(0));
}

/* 0x800A263C
 * Point a node at an object (id = model << 16 | index): the node becomes an
 * object node, its payload the object record (0x8C bytes each, after a
 * 0x68-byte header of the model block), and its no-draw flag is cleared.  A
 * negative id reports "Bad MBSetObject" and leaves the node without payload. */
void MBSetObject(MBNode *node, int32_t object_id)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    uint32_t flags;
    gaddr model;

    if (object_id < 0) {
        gdl_call_i4(FN_FATAL_ERROR, 0x80133290u /* "Bad MBSetObject" */, 0, 0, 0);
        MB_NODE_OBJECT_ID(node) = object_id;
        node->payload = 0;
        return;
    }
    model = GPTR(const gaddr, G_MB_MODEL_BASE)[object_id >> 16];
    node->type = MB_NODE_OBJECT;
    flags = node->flags;
    MB_NODE_OBJECT_ID(node) = object_id;
    node->payload = model + ((uint32_t)object_id & 0xFFFF) * 0x8C + 0x68;
    node->flags = flags & ~MB_NODE_NO_DRAW;
}

/* 0x800A26DC
 * Create a node for an object under a parent (0: the world layer, or layer 0
 * when flags has 0x2000) and OR flags into the node flags.  An id of -1
 * creates an empty group node instead (flags are then ignored). */
gaddr MBNewObjectNode(int32_t object_id, gaddr matrix, gaddr parent, uint32_t flags)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr node;

    if (parent == 0)
        parent = (flags & 0x2000) ? GVAR(gaddr, G_MB_LAYER_0) : GVAR(gaddr, G_MB_LAYER_WORLD);
    if (object_id == -1)
        return gdl_call_i4(FN_MB_NEW_NODE, parent, matrix, MB_NODE_GROUP, 0);
    node = gdl_call_i4(FN_MB_NEW_NODE, parent, matrix, MB_NODE_OBJECT, 0);
    if (node != 0) {
        MBNode *n = GPTR(MBNode, node);

        MBSetObject(n, object_id);
        n->flags |= flags;
    }
    return node;
}

/* 0x800A6298
 * Put Glide into the default state of the renderer: no fog, W buffering with
 * depth writes, mip-mapping mode 2 on both units, cleared buffers, alpha
 * blending source-alpha / one-minus-source-alpha, alpha test "greater" than
 * 0, the depth function and LOD bias of the current view, bilinear filtering
 * and combine function 1 on both units. */
void MBDefaultRenderState(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    const MBView *view;
    uint32_t tmu;

    gdl_call_i4(FN_GR_FOG_MODE, 0, 0, 0, 0);
    gdl_call_i4(FN_GR_DEPTH_BUFFER_MODE, 2, 0, 0, 0);
    gdl_call_i4(FN_GR_DEPTH_MASK, 1, 0, 0, 0);
    gdl_call_i4(FN_GR_TEX_MIPMAP_MODE, 0, 2, 0, 0);
    gdl_call_i4(FN_GR_TEX_MIPMAP_MODE, 1, 2, 0, 0);
    gdl_call_i4(FN_GR_BUFFER_CLEAR, 0, 0, 0xFFFF, 0);
    gdl_call_i4(FN_GR_ALPHA_BLEND_FUNCTION, 1, 5, 4, 0);
    gdl_call_i4(FN_GR_ALPHA_TEST_FUNCTION, 4, 0, 0, 0);
    gdl_call_i4(FN_GR_ALPHA_TEST_REFERENCE_VALUE, 0, 0, 0, 0);
    view = GPTR(const MBView, GVAR(gaddr, G_MB_CUR_VIEW));
    gdl_call_i4(FN_GR_DEPTH_BUFFER_FUNCTION, view->depth_func, 0, 0, 0);
    for (tmu = 0; tmu < 2; tmu++) {
        gdl_call_i4(FN_GR_TEX_FILTER_MODE, tmu, 1, 1, 0);
        gdl_call_i4(FN_GU_TEX_COMBINE_FUNCTION, tmu, 1, 0, 0);
        view = GPTR(const MBView, GVAR(gaddr, G_MB_CUR_VIEW));
        gdl_call_i4(FN_GR_TEX_LOD_BIAS_VALUE, tmu, gdl_fbits(view->lod_bias), 0, 0);
    }
}

/* 0x800A2780
 * Create the fixed top-level nodes of the scene, in draw order: layer 0, the
 * world layer and a third group, then the "flush alpha sort" node and the
 * "flush alpha dist" node.  All but the third group get node flag 0x4.
 * create == 0 only clears the five pointers. */
void MBInitLayers(int32_t create)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr node;

    if (create == 0) {
        GVAR(gaddr, G_MB_LAYER_0) = 0;
        GVAR(gaddr, G_MB_LAYER_WORLD) = 0;
        GVAR(gaddr, G_MB_LAYER_2) = 0;
        GVAR(gaddr, G_MB_FLUSH_SORT_NODE) = 0;
        GVAR(gaddr, G_MB_FLUSH_DIST_NODE) = 0;
        return;
    }
    GVAR(gaddr, G_MB_LAYER_0) = gdl_call_i4(FN_MB_NEW_NODE, 0, G_MB_IDENTITY_MATRIX, MB_NODE_GROUP, 0);
    GVAR(gaddr, G_MB_LAYER_WORLD) = gdl_call_i4(FN_MB_NEW_NODE, 0, G_MB_IDENTITY_MATRIX, MB_NODE_GROUP, 0);
    GVAR(gaddr, G_MB_LAYER_2) = gdl_call_i4(FN_MB_NEW_NODE, 0, G_MB_IDENTITY_MATRIX, MB_NODE_GROUP, 0);
    GVAR(gaddr, G_MB_FLUSH_SORT_NODE) = gdl_call_i4(FN_MB_NEW_NODE, 0, G_MB_IDENTITY_MATRIX, MB_NODE_FLUSH_ALPHA_SORT, 0);
    node = gdl_call_i4(FN_MB_NEW_NODE, 0, G_MB_IDENTITY_MATRIX, MB_NODE_FLUSH_ALPHA_DIST, 0);
    {
        MBNode *world = GPTR(MBNode, GVAR(gaddr, G_MB_LAYER_WORLD));
        uint32_t flags = world->flags;
        MBNode *layer0 = GPTR(MBNode, GVAR(gaddr, G_MB_LAYER_0));
        MBNode *flush_sort, *flush_dist = GPTR(MBNode, node);

        world->flags = flags | 0x4;
        flags = layer0->flags;
        flush_sort = GPTR(MBNode, GVAR(gaddr, G_MB_FLUSH_SORT_NODE));
        layer0->flags = flags | 0x4;
        flush_sort->flags |= 0x4;
        flags = flush_dist->flags;
        GVAR(gaddr, G_MB_FLUSH_DIST_NODE) = node;
        flush_dist->flags = flags | 0x4;
    }
}
