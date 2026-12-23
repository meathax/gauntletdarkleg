#pragma once
#include "scene/gore_motion.h"

namespace gdl::scene_render::viscera {
using namespace gdl::scene;
struct TissuePoint {
    short x, y, z;
};
struct TissueFace {
    unsigned short a, b, c, material;
};
struct TissueMesh {
    const TissuePoint *points;
    const TissueFace *faces;
    size_t nv, nf;
};
#include "viscera_data.inl"
static_assert(std::size(tissue_mesh) + 1 == static_cast<unsigned>(Organ::Bowel));
static_assert(std::size(tissue_map) == 128 * 128);
using V = std::array<float, 3>;
inline V sub(V a, V b) { return {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; }
inline V cross(V a, V b) { return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]}; }
inline float dot(V a, V b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
inline V unit(V a) {
    float inv = 1 / std::sqrt(std::max(1e-18f, dot(a, a)));
    return {a[0] * inv, a[1] * inv, a[2] * inv};
}
struct Geometry {
    std::vector<V> now, old;
    std::vector<TissueFace> tube;
    std::vector<std::array<float, 2>> uv;
    std::span<const TissueFace> faces;
    static unsigned sides(bool high) { return high ? 8 : 4; }
    static size_t triangles(const GoreFragment &g, bool high) {
        if (g.bowel)
            return 2 * sides(high) * (BowelTrack::nodes - 1);
        return tissue_mesh[unsigned(g.organ) - 1][!high].nf;
    }
    void solid(const GoreFragment &g, const GoreFragmentPose &p, const float *m, float sink, const TissueMesh &mesh,
               std::vector<V> &dst) {
        float bottom = 0;
        for (size_t i = 0; i < mesh.nv; ++i) {
            auto [x, y, z] = mesh.points[i];
            // Blender +Z is up. Mirror paired organs about the sagittal plane.
            V local{x * g.cm * .01f, z * std::abs(g.cm) * .01f, y * std::abs(g.cm) * .01f};
            for (int k = 0; k < 3; ++k)
                dst[i][k] = (1 - p.shrink) * (k == 1 ? 1 - p.flatten : 1) *
                            (m[k * 3] * local[0] + m[k * 3 + 1] * local[1] + m[k * 3 + 2] * local[2]);
            bottom = std::min(bottom, dst[i][1]);
        }
        // Settle onto the actual lowest point, including the brainstem and projecting ribs.
        float lift = p.position[1] - (gore_rest_lift(g) + bottom) * (p.resting ? 1.f : std::min(1.f, p.flatten / .16f));
        lift = std::max(g.floor_y - bottom, lift) - sink;
        for (auto &a : dst) {
            a[0] += p.position[0];
            a[1] += lift;
            a[2] += p.position[2];
        }
    }
    void sweep(const GoreFragment &g, float t, unsigned rings, float sink, float shrink, std::vector<V> &dst) {
        const auto frames = g.bowel->frames();
        float at = std::clamp(t * BowelTrack::hz, 0.f, float(frames.size() - 1));
        size_t lo = size_t(at), hi = std::min(lo + 1, frames.size() - 1);
        BowelTrack::Frame line;
        for (size_t i = 0; i < line.size(); ++i)
            for (int k = 0; k < 3; ++k)
                line[i][k] = g.origin[k] + std::lerp(frames[lo][i][k], frames[hi][i][k], at - lo);
        V u{0, 1, 0};
        for (unsigned i = 0; i < line.size(); ++i) {
            V tangent = unit(sub(line[std::min(i + 1, BowelTrack::nodes - 1)], line[i ? i - 1 : 0]));
            if (std::abs(dot(tangent, u)) > .995f)
                u = std::abs(tangent[0]) < .8f ? V{1, 0, 0} : V{0, 0, 1};
            V v = unit(cross(tangent, u));
            u = cross(v, tangent);
            float radius = g.cm * (1.55f + .12f * std::sin(i * 1.68f)) * (1 - shrink);
            for (unsigned j = 0; j < rings; ++j) {
                float angle = j * 2 * kGorePi / rings;
                auto &q = dst[i * rings + j];
                for (int k = 0; k < 3; ++k)
                    q[k] = line[i][k] + radius * (std::cos(angle) * u[k] + std::sin(angle) * v[k]);
                q[1] -= sink;
            }
        }
    }
    void build(const GoreFragment &g, bool high, float age, float dt, float sink, const GoreFragmentPose &p,
               const GoreFragmentPose &prev, const float *m, const float *pm) {
        if (g.bowel) {
            unsigned n = sides(high);
            now.resize(n * BowelTrack::nodes);
            old.resize(now.size());
            uv.resize(now.size());
            sweep(g, age, n, sink, p.shrink, now);
            sweep(g, age - dt, n, sink, prev.shrink, old);
            tube.clear();
            for (unsigned i = 0; i < BowelTrack::nodes; ++i)
                for (unsigned j = 0; j < n; ++j) {
                    unsigned short a = i * n + j, b = i * n + (j + 1) % n;
                    uv[a] = {float(i % 13) / 12, float(j) / n};
                    if (!i)
                        continue;
                    tube.push_back({static_cast<unsigned short>(a - n), static_cast<unsigned short>(b - n), b, 9});
                    tube.push_back({static_cast<unsigned short>(a - n), b, a, 9});
                }
            faces = tube;
        } else {
            const auto &mesh = tissue_mesh[unsigned(g.organ) - 1][!high];
            now.resize(mesh.nv);
            old.resize(mesh.nv);
            uv.resize(mesh.nv);
            solid(g, p, m, sink, mesh, now);
            solid(g, prev, pm, sink, mesh, old);
            for (size_t i = 0; i < mesh.nv; ++i) {
                auto [x, y, z] = mesh.points[i];
                float d = std::max(1.f, g.radius / std::abs(g.cm) * 240);
                uv[i] = {std::clamp(.5f + (x + .28f * y) / d, 0.f, 1.f),
                         std::clamp(.5f + (z - .42f * y) / d, 0.f, 1.f)};
            }
            faces = {mesh.faces, mesh.nf};
        }
    }
};
} // namespace gdl::scene_render::viscera
