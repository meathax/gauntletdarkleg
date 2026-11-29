#pragma once
// Per-draw Voodoo state derived from node flags, LOD flags and mesh type: a C++ port of
// object_state(), blit_state() and the particle / polygon-list state in
// tools/scene_export/preview.py, which replays the Glide calls of MBDrawObject 0x800A1E6C,
// MBDrawMeshObject 0x800B4E74, MBDrawBlit 0x800ACBFC, MBNodePolyList 0x800A4FA8 and
// MBDrawPsys 0x800C02CC (docs/render_pipeline_3.md, docs/render_pipeline_4.md).

#include "scene_capture.h"
#include "scene_geometry.h"

#include <cstdint>

namespace gdl::scene_render {

struct DrawState {
    uint32_t fbz = 0;                 // fbzColorPath
    uint8_t blend_src = 1, blend_dst = 5;   // Glide factors; engine default grAlphaBlendFunction(1, 5)
    uint8_t atest_ref = 0;            // alpha test GREATER than this
    bool fog = true, depth_test = true, zwrite = true;
    float c0[4] = {1, 1, 1, 1}, c1[4] = {1, 1, 1, 1};   // rgba
    float it_rgb[3] = {1, 1, 1};
};

uint32_t gr_color_combine(uint32_t fbz, unsigned func, unsigned factor, unsigned local, unsigned other, bool invert = false);
uint32_t gr_alpha_combine(uint32_t fbz, unsigned func, unsigned factor, unsigned local, unsigned other, bool invert = false);
void argb_to_rgba(uint32_t v, float out[4]);

// z = view-space depth of the node origin (model-view translation z).
DrawState object_state(const gdl::scene::SceneObject& o, const gdl::scene::Mesh& g, float z, const float shade_globals[8]);

// Arcade scenery contains single-sided shells. Expanded/near-camera PC views
// expose their backs; only fully opaque lightmapped draws may close that view.
inline bool opaque_world_two_sided(const gdl::scene::Mesh& mesh, const DrawState& state,
                                  bool lightmapped, bool opaque_texture) {
    return mesh.path == gdl::scene::kPathMesh && mesh.mesh_type == 7 &&
           lightmapped && opaque_texture && state.depth_test && state.zwrite &&
           state.blend_src == 1 && state.blend_dst == 5 && state.c1[3] == 1.0f;
}
DrawState blit_state(uint16_t flags, uint32_t colour, uint8_t alpha);
DrawState poly_state(uint32_t colour, uint8_t alpha);
DrawState particle_state(uint16_t psys_flags, uint32_t node_flags);

// Shade mode of the vertex shader for a mesh (object_shades in preview.py):
// 0 constant 1, 1 C path lit, 2 C path pre-lit, 3 mesh lit (types 2, 3), 4 mesh pre-lit (5, 0xB, 0xC).
unsigned shade_mode(const gdl::scene::Mesh& g);

} // namespace gdl::scene_render
