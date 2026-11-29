/* Native renderer adaptation at the readable Glide boundary. */
#ifdef GDL_NATIVE_RENDERER
#include "glide_api.h"
#include "native_renderer.h"
#include <stdlib.h>
#include <string.h>

static void native_require(int ok)
{
    if (!ok) {
        const char *error = gdl_native_renderer_error();
        if (error == 0 || *error == 0) error = "native renderer rejected a command";
        abort(); /* native mode must never fall through to the Voodoo FIFO */
    }
}

void gr_native_publish_state(gaddr gc)
{
    gdl_native_state state = {0};
    const uint32_t fbz = GC(gc, GC_FBZMODE);
    const uint32_t alpha = GC(gc, GC_ALPHAMODE);
    state.constant_color = GC(gc, GC_COLOR0);
    state.fog_color = GC(gc, GC_FOGCOLOR);
    state.blend_source = alpha & 0x0Fu;
    state.blend_destination = (alpha >> 4) & 0x0Fu;
    state.alpha_blend_source = (alpha >> 8) & 0x0Fu;
    state.alpha_blend_destination = (alpha >> 12) & 0x0Fu;
    state.depth_function = (fbz >> 5) & 7u;
    state.cull_mode = (uint32_t)GCI(gc, GC_CULL_MODE);
    state.depth_test = (fbz & 0x10000u) != 0;
    state.depth_write = (fbz & 0x400u) != 0;
    state.rgb_write = (fbz & 0x200u) != 0;
    state.alpha_write = (fbz & 0x40000u) != 0;
    state.fog_mode = (uint8_t)GC(gc, GC_FOGMODE);
    state.clip[0] = (uint16_t)(GC(gc, GC_CLIP_LR) >> 16);
    state.clip[1] = (uint16_t)(GC(gc, GC_CLIP_BT) >> 16);
    state.clip[2] = (uint16_t)GC(gc, GC_CLIP_LR);
    state.clip[3] = (uint16_t)GC(gc, GC_CLIP_BT);
    state.texture0_mode = GC(gc + 0u * 0x30u, 0x298);
    state.texture1_mode = GC(gc + 1u * 0x30u, 0x298);
    state.texture0_lod = GC(gc + 0u * 0x30u, 0x29C);
    state.texture1_lod = GC(gc + 1u * 0x30u, 0x29C);
    state.texture0_bias = (int16_t)((state.texture0_lod >> 12) & 0xFFFFu);
    state.texture1_bias = (int16_t)((state.texture1_lod >> 12) & 0xFFFFu);
    state.dither_mode = (fbz & 0x100u) ? ((fbz & 0x800u) ? 1u : 2u) : 0u;
    native_require(gdl_native_renderer_set_state(&state));
}

int gr_native_state_write(gaddr gc)
{
    if (!gdl_native_renderer_enabled()) return 0;
    gr_native_publish_state(gc);
    return 1;
}

gaddr gr_native_fifo_refused(void)
{
    abort();
    return 0;
}

void gr_native_submit_xform_triangle(const float *a, const float *b, const float *c,
                                     const uint32_t *texture_ids)
{
    const float *source[3] = { a, b, c };
    gdl_native_vertex vertices[3] = {{0}};
    for (int i = 0; i < 3; ++i) {
        /* MBXformVert: screen x/y, shade, perspective s/t/w, then view x/y/z. */
        vertices[i].x = source[i][0];
        vertices[i].y = source[i][1];
        vertices[i].z = source[i][6 + 2];
        vertices[i].w = source[i][5];
        vertices[i].a = source[i][2];
        vertices[i].u = source[i][3];
        vertices[i].v = source[i][4];
        vertices[i].r = vertices[i].g = vertices[i].b = 1.0f;
    }
    gdl_native_draw draw = { vertices, 3, GDL_NATIVE_TRIANGLES,
                             texture_ids ? texture_ids[0] : 0u, 0u };
    native_require(gdl_native_renderer_draw(&draw));
}

void gr_native_submit_packed_triangle(const void *a, const void *b, const void *c,
                                      uint32_t colour_mode)
{
    const float *source[3] = {
        (const float *)a, (const float *)b, (const float *)c
    };
    gdl_native_vertex vertices[3] = {{0}};
    for (int i = 0; i < 3; ++i) {
        vertices[i].x = source[i][0];
        vertices[i].y = source[i][1];
        vertices[i].w = source[i][5];
        vertices[i].u = source[i][3];
        vertices[i].v = source[i][4];
        vertices[i].a = colour_mode == 0u ? source[i][2] : 255.0f;
        if (colour_mode == 2u) {
            uint32_t bits;
            memcpy(&bits, source[i] + 2, sizeof(bits));
            vertices[i].r = (float)(bits & 0xFFu);
            vertices[i].g = (float)((bits >> 8) & 0xFFu);
            vertices[i].b = (float)((bits >> 16) & 0xFFu);
            vertices[i].a = (float)(bits >> 24);
        } else {
            vertices[i].r = vertices[i].g = vertices[i].b = source[i][2];
        }
    }
    gdl_native_draw draw = { vertices, 3, GDL_NATIVE_TRIANGLES, 0u, 0u };
    native_require(gdl_native_renderer_draw(&draw));
}
#endif
