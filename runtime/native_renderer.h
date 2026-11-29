// SPDX-License-Identifier: BSD-3-Clause
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum gdl_renderer_mode {
    GDL_RENDERER_MODE_ARCADE_EXACT = 0,
    GDL_RENDERER_MODE_NATIVE = 1
};

enum gdl_native_topology {
    GDL_NATIVE_TRIANGLES = 0,
    GDL_NATIVE_TRIANGLE_STRIP = 1,
    GDL_NATIVE_TRIANGLE_FAN = 2
};

typedef struct gdl_native_vertex {
    float x, y, z, w;
    float r, g, b, a;
    float u, v, u1, v1;
} gdl_native_vertex;

typedef struct gdl_native_draw {
    const gdl_native_vertex *vertices;
    size_t vertex_count;
    enum gdl_native_topology topology;
    uint32_t texture_id;
    uint32_t lightmap_id;
} gdl_native_draw;

typedef struct gdl_native_state {
    uint32_t constant_color;
    uint32_t fog_color;
    uint32_t blend_source, blend_destination;
    uint32_t alpha_blend_source, alpha_blend_destination;
    uint32_t depth_function;
    uint32_t cull_mode;
    uint32_t texture0_mode, texture1_mode;
    uint32_t texture0_lod, texture1_lod;
    int32_t texture0_bias, texture1_bias;
    uint16_t clip[4]; /* left, top, right, bottom */
    uint8_t depth_test, depth_write, rgb_write, alpha_write;
    uint8_t fog_mode, alpha_test;
    uint8_t dither_mode;
    uint8_t reserved;
} gdl_native_state;

enum gdl_renderer_mode gdl_renderer_mode_read(void);
int gdl_native_renderer_enabled(void);
int gdl_native_renderer_set_state(const gdl_native_state *state);
int gdl_native_renderer_upload_texture(uint32_t id, uint32_t width, uint32_t height,
                                       uint32_t format, uint32_t mip_count,
                                       const void *pixels, size_t bytes);
int gdl_native_renderer_load_data_pack(const char *manifest_or_directory);
void gdl_native_renderer_clear_data_pack(void);
int gdl_data_pack_read(const char *key, void *destination, size_t destination_bytes,
                       size_t *required_bytes);
int gdl_native_renderer_bind_texture(unsigned tmu, uint32_t id);
int gdl_native_renderer_draw(const gdl_native_draw *draw);
int gdl_native_renderer_swap(uint32_t interval, uint64_t frame_sequence);
void gdl_native_renderer_reset(void);
const char *gdl_native_renderer_error(void);

#ifdef __cplusplus
}
#endif

#ifdef __cplusplus
#include <memory>

namespace gdl::render {

class RendererBackend {
public:
    virtual ~RendererBackend() = default;
    virtual int set_state(const gdl_native_state&) = 0;
    // The caller may release pixels immediately after this returns. A backend
    // must copy the bytes or upload them synchronously.
    virtual int upload_texture(uint32_t id, uint32_t width, uint32_t height,
                               uint32_t format, uint32_t mip_count,
                               const void* pixels, size_t bytes) = 0;
    virtual int bind_texture(unsigned tmu, uint32_t id) = 0;
    virtual int draw(const gdl_native_draw&) = 0;
    virtual int swap(uint32_t interval, uint64_t frame_sequence) = 0;
    virtual void reset() = 0;
};

class NativeRendererAdapter {
public:
    explicit NativeRendererAdapter(std::unique_ptr<RendererBackend> backend);
    ~NativeRendererAdapter();

    NativeRendererAdapter(const NativeRendererAdapter&) = delete;
    NativeRendererAdapter& operator=(const NativeRendererAdapter&) = delete;

    RendererBackend& backend();

    static void install(std::unique_ptr<RendererBackend> backend);
    static void uninstall();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace gdl::render
#endif
