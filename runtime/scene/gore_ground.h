#pragma once
// Where Blood & Guts remains meet the real floor. A read-only, port-side copy of the game's own floor probe
// (CollProbeVertical / CollFloorHeight, src/game/collision_query.c and collision_trace.c): the level's collision
// grid (level header 0x8022BFF0) lists, per cell, the collision objects and the triangles of each that lie in it;
// cell 0 lists the objects that are everywhere. Objects framed by a node (flags 0x1000 / 0x1000000: lifts, boats,
// drawbridges) move with it, so a hit on one names that node as the carrier the remains ride on. Nothing is written
// to the guest.

#include "scene_capture.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace gdl::scene {

// World matrix of a guest node: its local matrices concatenated up through the parents (scene_capture's rule).
inline bool node_world(const GuestRam& ram, uint32_t node, Mat34& out) {
    std::array<uint32_t, 24> chain{};
    unsigned n = 0;
    for (; node && n < chain.size(); node = ram.u32(node + 0x18u)) {
        if (!ram.ok(node, 0x70u)) return false;
        chain[n++] = node;
    }
    if (node) return false;
    out = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
    while (n) {
        const uint32_t at = chain[--n];
        Mat34 local;
        for (unsigned k = 0; k < 12; ++k) local[k] = ram.f32(at + 0x3Cu + 4u * k);
        if (ram.u32(at + 4u) & 8u) {
            const float scale[3] = {ram.f32(at + 0x30u), ram.f32(at + 0x34u), ram.f32(at + 0x38u)};
            out = mat_concat_scaled(out, local, scale);
        } else {
            out = mat_concat(out, local);
        }
    }
    for (float v : out) if (!std::isfinite(v)) return false;
    return true;
}

// General affine inverse (carriers may be scaled); false when singular.
inline bool affine_inverse(const Mat34& m, Mat34& o) {
    const float a = m[0], b = m[3], c = m[6], d = m[1], e = m[4], f = m[7], g = m[2], h = m[5], i = m[8];
    const float A = e * i - f * h, B = f * g - d * i, C = d * h - e * g;
    const float det = a * A + b * B + c * C;
    if (!(std::fabs(det) > 1.0e-8f)) return false;
    const float r = 1.0f / det;
    const float inv[3][3] = {{A * r, (c * h - b * i) * r, (b * f - c * e) * r},
                             {B * r, (a * i - c * g) * r, (c * d - a * f) * r},
                             {C * r, (b * g - a * h) * r, (a * e - b * d) * r}};
    for (unsigned col = 0; col < 3; ++col)
        for (unsigned row = 0; row < 3; ++row) o[3 * col + row] = inv[row][col];
    for (unsigned row = 0; row < 3; ++row)
        o[9 + row] = -(inv[row][0] * m[9] + inv[row][1] * m[10] + inv[row][2] * m[11]);
    return true;
}

// kUnknown: the level has no usable collision grid (keep the creature's floor). kVoid: nothing below (a pit or the
// edge of the world): the remains fall away.
enum class Ground : uint8_t { kUnknown, kHit, kVoid };
struct GroundHit {
    float y = 0.0f;
    uint32_t carrier = 0;   // node of the moving collision object hit, 0 = static level geometry
};

// How far below the probe start a floor is searched for, and how far remains fall into the void before they go.
inline constexpr float kGroundSearch = 200.0f;
inline constexpr float kGroundFallDepth = 120.0f;

class GroundProbe {
public:
    explicit GroundProbe(const GuestRam& ram) : ram_(ram) {
        constexpr uint32_t H = 0x8022BFF0u;
        objects_ = ram.u32(H); tris_ = ram.u32(H + 4u); rows_ = ram.u32(H + 8u);
        cells_ = ram.u32(H + 0xCu); entries_ = ram.u32(H + 0x10u);
        org_u_ = ram.f32(H + 0x14u); org_v_ = ram.f32(H + 0x1Cu); inv_ = ram.f32(H + 0x48u);
        cols_ = ram.i32(H + 0x4Cu); nrows_ = ram.i32(H + 0x50u);
        valid_ = ram.ok(objects_, 0x3C) && ram.ok(tris_, 0x28) && ram.ok(rows_, 8) && ram.ok(cells_) &&
                 ram.ok(entries_) && cols_ > 0 && cols_ <= 4096 && nrows_ > 0 && nrows_ <= 4096 &&
                 std::isfinite(org_u_) && std::isfinite(org_v_) && std::isfinite(inv_) && inv_ > 0.0f;
    }
    bool valid() const { return valid_; }

    // Highest floor (local normal.y >= 0.5, as CollProbeVertical) crossed by the vertical segment from (x, top, z)
    // down kGroundSearch units. A miss is retried `slack` units to the four sides: creatures stand up to ~0.7 past a
    // collision edge where the floor art goes on (checked on the realm RAM snapshots of build/cinematic-grade-states).
    Ground probe(float x, float z, float top, GroundHit& out, float slack = 0.75f) const {
        if (!valid_) return Ground::kUnknown;
        if (!std::isfinite(x) || !std::isfinite(z) || !std::isfinite(top)) return Ground::kVoid;
        best_ = -1.0e30f; carrier_ = 0;
        scan(x, z, top);
        if (!(best_ > -1.0e29f) && slack > 0.0f) {
            const float side[4][2] = {{slack, 0}, {-slack, 0}, {0, slack}, {0, -slack}};
            for (const auto& s : side) scan(x + s[0], z + s[1], top);
        }
        if (!(best_ > -1.0e29f)) return Ground::kVoid;
        out.y = best_;
        out.carrier = carrier_;
        return Ground::kHit;
    }

private:
    void scan(float x, float z, float top) const {
        from_[0] = x; from_[1] = top; from_[2] = z;
        to_[0] = x; to_[1] = top - kGroundSearch; to_[2] = z;
        // CollTrace finds nothing for a segment before the grid origin and clamps one past its far side.
        if (x >= org_u_ && z >= org_v_) {
            // clamp in float first: a far-away finite point must not overflow the float->int conversion
            const int col = static_cast<int>(std::min((x - org_u_) * inv_, static_cast<float>(cols_ - 1)));
            const int row = static_cast<int>(std::min((z - org_v_) * inv_, static_cast<float>(nrows_ - 1)));
            const uint32_t rec = rows_ + static_cast<uint32_t>(row) * 8u;
            if (ram_.ok(rec, 8)) {
                const int first = ram_.u16(rec), last = ram_.u16(rec + 2u);
                if (col >= first && col <= last) {
                    const uint32_t at = cells_ + static_cast<uint32_t>(ram_.i32(rec + 4u) + (col - first)) * 4u;
                    if (ram_.ok(at)) {
                        const uint32_t cell = ram_.u32(at);
                        uint32_t off = cell & 0x3FFFFFu;
                        for (uint32_t n = 0, count = cell >> 22; n < count; ++n) {
                            const uint32_t ent = entries_ + off;
                            if (!ram_.ok(ent, 4)) break;
                            const int k = ram_.s16(ent + 2u);
                            if (k <= 0) break;
                            object(ram_.s16(ent), k, ent + 4u);
                            off += static_cast<uint32_t>(k) * 2u + 4u;
                        }
                    }
                }
            }
            const uint32_t everywhere = ram_.u32(cells_);
            uint32_t off = everywhere & 0x3FFFFFu;
            for (uint32_t n = 0, count = everywhere >> 22; n < count; ++n, off += 2u) {
                if (!ram_.ok(entries_ + off, 2)) break;
                const uint32_t obj = objects_ + static_cast<uint32_t>(static_cast<int32_t>(ram_.s16(entries_ + off))) * 0x3Cu;
                if (!ram_.ok(obj, 0x3C) || (ram_.u32(obj + 0x10u) & 0x10000000u)) continue;
                object(ram_.s16(entries_ + off), ram_.s16(obj + 0x36u), 0);
            }
        }
    }

    struct Frame { uint32_t node; bool ok; Mat34 world, inverse; };
    const GuestRam& ram_;
    uint32_t objects_ = 0, tris_ = 0, rows_ = 0, cells_ = 0, entries_ = 0;
    float org_u_ = 0, org_v_ = 0, inv_ = 0;
    int cols_ = 0, nrows_ = 0;
    bool valid_ = false;
    mutable float best_ = 0, from_[3] = {}, to_[3] = {};
    mutable uint32_t carrier_ = 0;
    mutable std::vector<Frame> frames_;

    const Frame& world_frame(uint32_t node) const {
        const auto it = std::lower_bound(frames_.begin(), frames_.end(), node,
                                         [](const Frame& f, uint32_t n) { return f.node < n; });
        if (it != frames_.end() && it->node == node) return *it;
        Frame f{node, false, {}, {}};
        f.ok = node_world(ram_, node, f.world) && affine_inverse(f.world, f.inverse);
        return *frames_.insert(it, f);
    }

    // One collision object (record of 0x3C bytes): `count` triangles from its first (+0x38), through `indices`
    // (int16, relative to that first triangle) when given.
    void object(int index, int count, uint32_t indices) const {
        const uint32_t obj = objects_ + static_cast<uint32_t>(index) * 0x3Cu;
        if (count <= 0 || !ram_.ok(obj, 0x3C)) return;
        const uint32_t flags = ram_.u32(obj + 0x10u);
        const int32_t base = ram_.i32(obj + 0x38u);
        if (!(flags & 0x23Cu) || base < 0) return;       // CollProbeVertical's trace flags
        const uint32_t node = ram_.u32(obj + 0x28u);
        // CollTraceObject's reach test: the object's position (by its frame) within its radius of the vertical line.
        {
            float px = ram_.f32(obj + 0x1Cu), pz = ram_.f32(obj + 0x24u);
            if (flags & 0x1000000u) {
                const Frame& f = world_frame(node);
                if (!f.ok) return;
                px = f.world[9]; pz = f.world[11];
            } else if (flags & 0x1000u) {
                if (!ram_.ok(node, 0x70)) return;
                px = ram_.f32(node + 0x60u); pz = ram_.f32(node + 0x68u);
            }
            const float reach = ram_.f32(obj + 0x30u), dx = px - from_[0], dz = pz - from_[2];
            if (!(dx * dx + dz * dz < reach * reach)) return;
        }
        // The segment in the object's frame (CollTraceObject); the hit fraction is the same in both frames.
        float a[3] = {from_[0], from_[1], from_[2]}, b[3] = {to_[0], to_[1], to_[2]};
        uint32_t carrier = 0;
        if ((flags & 0x1000000u) || ((flags & 0x1000u) && !(flags & 1u))) {
            if (!ram_.ok(node, 0x70)) return;
            Mat34 m, inv;
            if (flags & 0x1000000u) {
                const Frame& f = world_frame(node);
                if (!f.ok) return;
                inv = f.inverse;
            } else {
                for (unsigned k = 0; k < 12; ++k) m[k] = ram_.f32(node + 0x3Cu + 4u * k);
                if (!affine_inverse(m, inv)) return;
            }
            mat_xform(inv, from_, a);
            mat_xform(inv, to_, b);
            carrier = node;
        } else if (flags & 0x1000u) {
            if (!ram_.ok(node, 0x70)) return;
            for (unsigned k = 0; k < 3; ++k) {
                const float t = ram_.f32(node + 0x60u + 4u * k);
                a[k] -= t; b[k] -= t;
            }
            carrier = node;
        }
        const bool unfiltered = (flags & 0x40u) != 0;
        const float lo = std::min(a[1], b[1]) * 64.0f - 64.0f, hi = std::max(a[1], b[1]) * 64.0f + 64.0f;
        for (int i = 0; i < count; ++i) {
            int idx = base + i;
            if (indices) {
                if (!ram_.ok(indices + 2u * static_cast<uint32_t>(i), 2)) return;
                idx = base + ram_.s16(indices + 2u * static_cast<uint32_t>(i));
            }
            if (idx < 0) continue;
            const uint32_t tri = tris_ + static_cast<uint32_t>(idx) * 0x28u;
            if (!ram_.ok(tri, 0x28)) continue;
            const float n[3] = {ram_.f32(tri + 8u), ram_.f32(tri + 12u), ram_.f32(tri + 16u)};
            if (!unfiltered && !(n[1] >= 0.5f)) continue;
            if (!unfiltered && (ram_.s16(tri + 2u) < lo || ram_.s16(tri) > hi)) continue;
            float f;
            if (!crosses(tri, n, a, b, f)) continue;
            const float y = from_[1] + (to_[1] - from_[1]) * f;
            if (y > best_) { best_ = y; carrier_ = carrier; }
        }
    }

    // Does the segment a -> b pass down through the triangle? Its frame as CollTraceCrossesTri: the origin at the
    // first corner, heights along the normal, the plane coordinates of VecAlignFromNormal (the frame the corners
    // (x1, z1), (x2, z2) are stored in, 1/64 units). f = fraction of the segment at the crossing.
    bool crosses(uint32_t tri, const float n[3], const float a[3], const float b[3], float& f) const {
        const float o[3] = {ram_.f32(tri + 0x14u), ram_.f32(tri + 0x18u), ram_.f32(tri + 0x1Cu)};
        const float ra[3] = {a[0] - o[0], a[1] - o[1], a[2] - o[2]};
        const float rb[3] = {b[0] - o[0], b[1] - o[1], b[2] - o[2]};
        const float ya = ra[0] * n[0] + ra[1] * n[1] + ra[2] * n[2];
        const float yb = rb[0] * n[0] + rb[1] * n[1] + rb[2] * n[2];
        if (!(ya >= 0.0f) || !(yb <= 0.0f) || !(ya > yb)) return false;
        f = ya / (ya - yb);
        const float v[3] = {ra[0] + (rb[0] - ra[0]) * f, ra[1] + (rb[1] - ra[1]) * f, ra[2] + (rb[2] - ra[2]) * f};
        float hx, hz;
        if (n[1] > 0.999999f) { hx = v[0]; hz = v[2]; }
        else if (n[1] < -0.999999f) { hx = v[0]; hz = -v[2]; }
        else {
            const float k = ram_.f32(tri + 4u);
            hx = (v[2] * n[0] - v[0] * n[2]) * k;
            hz = (v[1] * (1.0f - n[1] * n[1]) - n[1] * (v[0] * n[0] + v[2] * n[2])) * k;
        }
        constexpr float s = 1.0f / 64.0f;
        const float x1 = ram_.s16(tri + 0x20u) * s, z1 = ram_.s16(tri + 0x22u) * s;
        const float x2 = ram_.s16(tri + 0x24u) * s, z2 = ram_.s16(tri + 0x26u) * s;
        // Outside an edge when the cross product is positive (the game's sign tests); a hair of slack closes the
        // seams between neighbouring triangles.
        auto outside = [&](float c, float ex, float ez) { return c > 0.01f * std::sqrt(ex * ex + ez * ez); };
        if (outside(x1 * hz - z1 * hx, x1, z1)) return false;
        if (outside((x2 - x1) * (hz - z1) - (z2 - z1) * (hx - x1), x2 - x1, z2 - z1)) return false;
        if (outside(z2 * (hx - x2) - x2 * (hz - z2), x2, z2)) return false;
        return true;
    }
};

// Floor under a closed-form arc: contact(floor) gives the landing time for a floor height, the landing point is
// origin + velocity * time. The floor is searched under the landing point until it settles (a higher floor lands the
// arc earlier and nearer). `top`: highest point a floor may have (above the arc's start).
template <class Contact>
Ground ground_arc(const GroundProbe& ground, const float origin[3], const float velocity[3], float top,
                  Contact contact, GroundHit& out) {
    Ground g = ground.probe(origin[0], origin[2], top, out);
    if (g == Ground::kUnknown) return g;
    float floor = g == Ground::kHit ? out.y : origin[1] - 1.0f;
    for (unsigned i = 0; i < 4; ++i) {
        const float t = contact(floor);
        GroundHit hit;
        const Ground at = ground.probe(origin[0] + velocity[0] * t, origin[2] + velocity[2] * t, top, hit);
        if (at != Ground::kHit) return Ground::kVoid;
        const bool settled = std::fabs(hit.y - floor) < 0.01f;
        out = hit;
        g = Ground::kHit;
        floor = hit.y;
        if (settled) break;
    }
    return g;
}

} // namespace gdl::scene
