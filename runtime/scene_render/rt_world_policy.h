#pragma once
// Which objects of the level take part in the ray-traced scene (docs/raytracing.md section 11 and 15).
//
// The acceleration structure must hold every opaque object that can change what a visible pixel receives: the key-light
// shadow (casters toward the light, up to the shadow reach), the ambient occlusion (about 1.2 scene scales) and the
// bounce light (8 scene scales). The first version of this decision was a sphere around the camera. A sphere around an
// eye that looks down on a wide play field misses the casters of the side strips of a widescreen picture: they lie
// beyond the radius although they are on screen or next to it. This policy is the union of
//   * the sphere around the camera (the old rule, kept: it also covers what is behind and beside the camera), and
//   * the displayed view volume (with the widescreen side strips) grown by a margin, up to a depth limit, and swept toward the
//     key light by the shadow reach: a tall caster beside or behind the camera shadows the floor in view although it is far
//     from the picture (measured: 140-170 units to the side of the eye on the Sky deck, outside any margin that is cheap).
// An object that is already part of the structure is judged against a larger "relaxed" region (hysteresis), so a
// camera that jitters or crawls along the boundary does not add and drop the same object every frame.
//
// Pure functions of the view and the object's bounding sphere: no renderer state, so the rule is unit tested without a
// GPU (rt_world_policy_tests.cpp) and shared by the capture-side collection and the renderer's prepass.

#include "scene_capture.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>

namespace gdl::scene_render::rtw {

// reach beyond the view volume and depth limit of the volume part, in radii of the sphere (140 -> 21 / 224 world units); the
// expert variables GDL_SCENE_RT_WORLD_MARGIN / GDL_SCENE_RT_WORLD_FAR (ratios) override them for measurements
inline float env_ratio(const char* name, float fallback) {
    const char* v = std::getenv(name);
    const float r = v && *v ? std::strtof(v, nullptr) : 0.0f;
    return r > 0.0f && r < 20.0f ? r : fallback;
}
inline float margin_ratio() { static const float r = env_ratio("GDL_SCENE_RT_WORLD_MARGIN", 0.15f); return r; }
inline float reach_k() { static const float r = env_ratio("GDL_SCENE_RT_WORLD_REACH", 1.0f); return r; }
inline float sweep_k() { static const float r = env_ratio("GDL_SCENE_RT_WORLD_SWEEPK", 6.0f); return r; }
inline float far_ratio() { static const float r = env_ratio("GDL_SCENE_RT_WORLD_FAR", 1.6f); return r; }
constexpr float kRelaxed = 1.2f;        // an object already in the structure stays while it is inside the region grown by this
constexpr float kRadiusSlack = 1.25f;   // the capture side collects up to this multiple of the radius (candidates for the relaxed test)

// The region in the view space of one displayed frame (x right, y up, z forward).
struct Region {
    float radius = 140.0f;               // sphere around the camera
    float margin = 0.0f;                 // distance an object may lie outside the view volume
    float far_z = 0.0f;                  // depth limit of the volume part
    float reach = 1.0f;                  // extra reach per unit of the object's radius (a caster's shadow grows with its size)
    float tl = 0.0f, tr = 0.0f, tb = 0.0f, tt = 0.0f;   // tangents of the half angles (left, right, bottom, top)
    float cl = 1.0f, cr = 1.0f, cb = 1.0f, ct = 1.0f;   // 1 / sqrt(1 + t^2)
    float light[3] = {0.0f, 0.0f, 0.0f};                // unit vector toward the key light in view space (0 = none: no sweep)
    float sweep = 0.0f;                                 // longest sweep toward the light (the shadow reach)
    float sweep_min = 0.0f, sweep_k = 6.0f;             // a caster shadows ground within about sweep_min + sweep_k * its radius (small props: short)
};

// The direction toward the key light exactly as RtLighting::fill_constants derives it (the world light rotated into the view, turned to come
// from above, at least 35 degrees above the horizon). view_matrix: world -> view (Mat34: 3x3 rows then translation).
inline void key_light_view(const float light_vec[3], const gdl::scene::Mat34& view_matrix, const float cam_y_world[3], float out[3]) {
    const auto norm = [](float* v) { const float l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); if (l > 1e-12f) { v[0] /= l; v[1] /= l; v[2] /= l; } };
    int ax = 0;
    for (int k = 1; k < 3; ++k) if (std::fabs(cam_y_world[k]) > std::fabs(cam_y_world[ax])) ax = k;
    const float sgn = cam_y_world[ax] >= 0 ? 1.0f : -1.0f;
    float up[3] = {view_matrix[ax * 3 + 0] * sgn, view_matrix[ax * 3 + 1] * sgn, view_matrix[ax * 3 + 2] * sgn};
    norm(up);
    float ld[3];   // world direction of the game's directional light, rotated into the view (world-fixed shadows)
    for (int r = 0; r < 3; ++r) ld[r] = view_matrix[0 * 3 + r] * light_vec[0] + view_matrix[1 * 3 + r] * light_vec[1] + view_matrix[2 * 3 + r] * light_vec[2];
    norm(ld);
    if (!(std::fabs(ld[0]) + std::fabs(ld[1]) + std::fabs(ld[2]) > 0.5f)) { ld[0] = up[0]; ld[1] = up[1]; ld[2] = up[2]; }
    float e = ld[0] * up[0] + ld[1] * up[1] + ld[2] * up[2];
    if (e < 0) { for (float& x : ld) x = -x; e = -e; }
    const float min_e = 0.574f;
    if (e < min_e) {
        float hz[3] = {ld[0] - up[0] * e, ld[1] - up[1] * e, ld[2] - up[2] * e};
        norm(hz);
        const float ce = std::sqrt(1.0f - min_e * min_e);
        for (int k = 0; k < 3; ++k) ld[k] = hz[k] * ce + up[k] * min_e;
    }
    out[0] = ld[0]; out[1] = ld[1]; out[2] = ld[2];
}

// The extent of the picture that is shown: the arcade frustum widened for the aspect ratio exactly as select_wide() does
// (side strips), full height so that the rows beside the 4:3 HUD band count too. scale grows radius, margin and depth.
inline Region make_region(const gdl::scene::ViewState& v, float aspect, float radius, float scale = 1.0f, const float* light_view = nullptr) {
    const float game_w = 512.0f * aspect / (4.0f / 3.0f);
    const float extra = std::max(0.0f, (game_w - 512.0f) * 0.5f);
    const float horizontal = v.xscale > 0 ? game_w * 0.5f / v.xscale : v.tan_h;
    const auto bound = [](float original, float pixels, float s) { return s > 0.0f ? std::max(original, pixels / s) : original; };
    Region g;
    const float r = radius * scale;
    g.radius = r;
    g.margin = r * margin_ratio();
    g.far_z = r * far_ratio();
    g.reach = reach_k();
    if (light_view) { g.light[0] = light_view[0]; g.light[1] = light_view[1]; g.light[2] = light_view[2]; g.sweep = r; g.sweep_min = r * margin_ratio(); g.sweep_k = sweep_k(); }
    g.tl = bound(horizontal, v.xcenter + extra - std::max(0.0f, v.clip_xmin), v.xscale);
    g.tr = bound(horizontal, std::min(512.0f, v.clip_xmax) + extra - v.xcenter, v.xscale);
    g.tb = bound(v.tan_v, v.ycenter, v.yscale);
    g.tt = bound(v.tan_v, std::min(384.0f, v.clip_ymax) - v.ycenter, v.yscale);
    g.cl = 1.0f / std::sqrt(1.0f + g.tl * g.tl); g.cr = 1.0f / std::sqrt(1.0f + g.tr * g.tr);
    g.cb = 1.0f / std::sqrt(1.0f + g.tb * g.tb); g.ct = 1.0f / std::sqrt(1.0f + g.tt * g.tt);
    return g;
}

// c: object centre in view space, r: its bounding radius.
inline bool relevant(const Region& g, const float c[3], float r) {
    const float reach = g.radius + std::max(0.0f, r);
    if (c[0] * c[0] + c[1] * c[1] + c[2] * c[2] <= reach * reach) return true;
    const float m = g.margin + g.reach * std::max(0.0f, r);
    // Is there a t in [0, sweep] with c - t * light inside the grown view volume? (every constraint is linear in t)
    float lo = 0.0f, hi = std::min(g.sweep, g.sweep_min + g.sweep_k * std::max(0.0f, r));
    bool ok = true;
    const auto plane = [&](float a0, float a1, float a2) {      // (a . (c - t L)) > -m
        const float g0 = a0 * c[0] + a1 * c[1] + a2 * c[2], gl = a0 * g.light[0] + a1 * g.light[1] + a2 * g.light[2];
        if (gl > 1e-6f) hi = std::min(hi, (g0 + m) / gl);
        else if (gl < -1e-6f) lo = std::max(lo, (g0 + m) / gl);
        else if (!(g0 + m > 0.0f)) ok = false;
    };
    plane(g.cl, 0.0f, g.tl * g.cl);
    plane(-g.cr, 0.0f, g.tr * g.cr);
    plane(0.0f, g.cb, g.tb * g.cb);
    plane(0.0f, -g.ct, g.tt * g.ct);
    plane(0.0f, 0.0f, 1.0f);                                    // z - t Lz > -m: not farther behind the eye than the margin
    {   // z - t Lz - r <= far_z
        const float z0 = c[2] - r - g.far_z, lz = g.light[2];
        if (lz > 1e-6f) lo = std::max(lo, z0 / lz);
        else if (lz < -1e-6f) hi = std::min(hi, z0 / lz);
        else if (z0 > 0.0f) ok = false;
    }
    return ok && lo <= hi;
}

// Admission with hysteresis: a resident object (in the structure last frame) is judged against the relaxed region.
inline bool admit(const Region& strict, const Region& relaxed, bool resident, const float c[3], float r) {
    return relevant(resident ? relaxed : strict, c, r);
}

} // namespace gdl::scene_render::rtw
