#pragma once
#include "scene_capture.h"
#include <algorithm>
#include <cmath>

namespace gdl::scene_render {

// Local bounds are available only for static world geometry. Carry their
// view-space envelope through every mirror replay in this frame.
struct MirrorBounds {
    float centre[3]{}, extent[3]{-1, 0, 0};
};
inline MirrorBounds mirror_bounds(const float centre[3], const float extent[3], const gdl::scene::Mat34& mv) {
    MirrorBounds box;
    gdl::scene::mat_xform(mv, centre, box.centre);
    for (int k = 0; k < 3; ++k)
        box.extent[k] = std::fabs(mv[k]) * extent[0] + std::fabs(mv[k+3]) * extent[1] +
                        std::fabs(mv[k+6]) * extent[2];
    return box;
}
// Inflate a view-space box through the same reflection as VSWaterMirror.
// Keep the full guard band and jitter, since later tiles share the mirror.
inline bool outside_mirror(const MirrorBounds& box, const gdl::scene::ViewState& v, float mirror_y,
                           float game_w, float inv_width, float inv_height) {
    const auto& c = box.centre;
    const auto& e = box.extent;
    if (e[0] < 0) return false;     // animated model, no static bounds
    const auto& m = v.cam_matrix;
    const float height = (m[10] - mirror_y) + m[1]*c[0] + m[4]*c[1] + m[7]*c[2];
    const float dh = std::fabs(m[1])*e[0] + std::fabs(m[4])*e[1] + std::fabs(m[7])*e[2];
    constexpr float pad = 0.05f;
    if (height + dh < -pad) return true;
    // The rows of I - 2 up up^T map the original half widths to the
    // reflected ones. Sum their absolute contributions for each axis.
    auto radius = [&](int k) {
        const float a = 2 * m[1 + 3*k];
        return std::fabs(float(k == 0) - a*m[1])*e[0] + std::fabs(float(k == 1) - a*m[4])*e[1] +
               std::fabs(float(k == 2) - a*m[7])*e[2] + pad;
    };
    const float z = c[2] - 2*m[7]*height, rz = radius(2);
    if (z + rz < (v.near_z > 0 ? v.near_z : 1.0f)) return true;
    for (int k = 0; k < 2; ++k) {
        const float size = k ? 384.0f : game_w, scale = k ? v.yscale : v.xscale;
        const float mid = k ? v.ycenter - 192.0f : v.xcenter - 256.0f;
        const float guard = (0.54f + (k ? inv_height : inv_width)) * size;
        const float axis = (c[k] - 2*m[1 + 3*k]*height) * scale + mid*z;
        const float spread = radius(k) * std::fabs(scale) + std::fabs(mid)*rz;
        if (std::fabs(axis) > (z + rz)*guard + spread) return true;
    }
    return false;
}

// Test against the mirror's frustum, independent of the main camera's near
// and side planes. Projecting a reflected sphere keeps its radius intact.
inline bool mirror_intersects(const gdl::scene::ViewState& v, const gdl::scene::SceneObject& o,
                              float mirror_y, float game_w) {
    const float wide_dx = (game_w - 512.0f) * 0.5f;
    float r = std::max(0.5f, o.radius);
    if (o.has_scale) {
        float norm2 = 0;
        for (unsigned i = 0; i < 9; ++i) norm2 += o.world[i] * o.world[i];
        r *= std::max(1.0f, std::sqrt(norm2));
    }
    float p[3] = {o.world[9], o.world[10], o.world[11]};
    if (!std::isfinite(p[0] + p[1] + p[2] + r) || p[1] + r < mirror_y) return false;
    p[1] = 2.0f * mirror_y - p[1];
    float q[3];
    gdl::scene::mat_xform(v.view_matrix, p, q);
    if (q[2] + r < v.near_z) return false;
    // Lower bound for the reflected leg over the whole sphere. Beyond
    // the shader's fade distance these draws cannot contribute a pixel.
    const float height = o.world[10] - mirror_y - r;
    const float eye = v.cam_matrix[10] - mirror_y;
    if (height > 0 && eye > 0) {
        const float limit = r + 110.0f * (eye + height) / height;
        if (q[0]*q[0] + q[1]*q[1] + q[2]*q[2] > limit * limit) return false;
    }
    auto inside = [&](float axis, float scale, float centre, float extent) {
        const float guard = 0.04f * extent;  // VSWaterMirror overscan
        const float a = centre + guard, b = extent - centre + guard;
        return axis * scale + q[2] * a >= -r * std::sqrt(scale * scale + a * a) &&
              -axis * scale + q[2] * b >= -r * std::sqrt(scale * scale + b * b);
    };
    return inside(q[0], v.xscale, v.xcenter + wide_dx, game_w) && inside(q[1], v.yscale, v.ycenter, 384.0f);
}

} // namespace gdl::scene_render
