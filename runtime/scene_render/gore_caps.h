#pragma once
// Modelled stumps on the severed ends of a piece: bends the stump models of the gore kit (gore_kit.h, art_sources/gore/stumps)
// onto the real outline of every opening that limb_submesh recorded in Mesh::cut_loops. No Direct3D here; the renderer keeps
// the result per piece shape and draws it with the atlas of the stumps kit.
//
// A stump model stands on the unit disc: its rim ring (radius 1, height 0) is welded to the outline, corner on corner, what is
// inside follows the outline more and more towards the rim, what hangs over the edge lies along the skin of the piece (not
// along the axis), and what sticks out follows the bone. Towards a far corner only the muscle is stretched: the middle and the ring
// of skin and fat at the edge keep their size. Bones, vessels and splinters are not bent at all: the stumps kit numbers them
// 1..127 in the free fourth byte of the normal, and each number is moved as a whole.

#include "../scene/scene_geometry.h"
#include "../scene/scene_limbs.h"
#include "gore_kit.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

namespace gdl::scene_render {

struct CapMesh {
    std::vector<KitVertex> vertices;
    std::vector<uint16_t> indices;
    float centre[3] = {};           // bounding sphere, object space of the piece
    float radius = 0.0f;
};

namespace caps {

using scene::CutKind;
using scene::CutLoop;
using scene::CutSite;
using scene::GoreMaterial;

inline constexpr float kTurn = 6.283185307f;
inline float dot(const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
inline void cross(const float* a, const float* b, float* o) {
    const float x = a[1] * b[2] - a[2] * b[1], y = a[2] * b[0] - a[0] * b[2], z = a[0] * b[1] - a[1] * b[0];
    o[0] = x; o[1] = y; o[2] = z;
}
inline bool unit(float* v) {
    const float l = std::sqrt(dot(v, v));
    if (!(l > 1e-12f) || !std::isfinite(l)) return false;
    for (int k = 0; k < 3; ++k) v[k] /= l;
    return true;
}
inline void mix(const float* a, const float* b, float t, float* o) { for (int k = 0; k < 3; ++k) o[k] = a[k] + (b[k] - a[k]) * t; }
inline uint32_t hash(uint32_t x) { x ^= x >> 16; x *= 0x7FEB352Du; x ^= x >> 15; x *= 0x846CA68Bu; x ^= x >> 16; return x; }

// The model for a cut: by what the body is made of, then by the place of the cut; -1 for bodies without substance.
inline int choose_part(const GoreKit& kit, uint8_t limb_mat, CutSite site, uint32_t pick) {
    const GoreMaterial m = scene::limb_material(limb_mat);
    const char* family = "stump_small_";
    if (limb_mat & scene::kLimbArmourCap) family = "stump_metal_";
    else switch (m) {
        case GoreMaterial::kEctoplasm: case GoreMaterial::kGlow: return -1;
        case GoreMaterial::kIchor: case GoreMaterial::kAcid: family = "stump_chitin_"; break;
        case GoreMaterial::kBone: family = "stump_bone_"; break;
        case GoreMaterial::kWood: family = "stump_wood_"; break;
        case GoreMaterial::kStone: family = "stump_stone_"; break;
        case GoreMaterial::kIce: family = "stump_ice_"; break;
        default:
            switch (site) {
                case CutSite::kArm: family = "stump_arm_"; break;
                case CutSite::kLeg: family = "stump_leg_"; break;
                case CutSite::kNeck: family = "stump_neck_"; break;
                case CutSite::kWaist: family = "stump_waist_"; break;
                case CutSite::kShoulder: family = "stump_shoulder_"; break;
                case CutSite::kTail: family = "stump_tail_"; break;
                case CutSite::kSmall: break;
            }
    }
    for (const char* f : {family, "stump_arm_", "stump_small_"}) {
        int found[8], n = 0;
        const size_t len = std::strlen(f);
        for (size_t i = 0; i < kit.parts.size() && n < 8; ++i)
            if (!std::strncmp(kit.parts[i].name, f, len) && kit.parts[i].index_count[0]) found[n++] = static_cast<int>(i);
        if (n) return found[pick % static_cast<uint32_t>(n)];
    }
    return -1;
}

// The outline of a cut as a function of the angle on the model.
struct Outline {
    struct Corner {
        float t = 0, inv = 0;       // angle on the model, 1 / (angle to the next corner)
        float phi = 0;              // angle in the plane of the cut
        float p[3], d[3], dc[3];    // corner - centre; change per radian to the next corner; the same smoothed over this corner
        float s[3], n[3], sc[3], nc[3];   // the skin at the edge to the next corner: way along it, normal; smoothed
        float reach = 0;
    };
    std::vector<Corner> c;          // the first corner again at the end, a turn later
    std::array<uint8_t, 64> bin{};
    float u[3], v[3], axis[3];
    float centre[3] = {};           // the middle of the model lies here
    float inner = 0, scale = 0;     // radius of the round middle, size of heights and lips

    const Corner& at(float t) const {
        const size_t last = c.size() - 2;
        size_t i = bin[static_cast<size_t>(std::clamp((t - c[0].t) * (64.0f / kTurn), 0.0f, 63.0f))];
        while (i < last && t >= c[i + 1].t) ++i;
        return c[i];
    }
};

// Angles of the model's rim ring (radius 1, height 0) after the turn, ascending from the first.
inline void rim_angles(const std::vector<KitVertex>& v, std::vector<float>& out) {
    out.clear();
    for (const KitVertex& k : v)
        if (std::fabs(k.pos[2]) < 0.002f && std::fabs(k.pos[0] * k.pos[0] + k.pos[1] * k.pos[1] - 1.0f) < 0.004f) out.push_back(std::atan2(k.pos[1], k.pos[0]));
    std::sort(out.begin(), out.end());
    size_t n = 0;
    for (float a : out) if (!n || a - out[n - 1] > 0.01f) out[n++] = a;
    if (n > 1 && out[n - 1] - out[0] > kTurn - 0.01f) --n;
    out.resize(n);
}

// The place inside an outline (x, y round its centre of mass) from which all of it can be seen, or nearly: straight ways from there
// to the outline do not leave the cut. The centre of mass itself where that is good enough. Returns the distance to the nearest edge.
inline float middle(const float* x, const float* y, size_t n, float radius, float& cx, float& cy) {
    float area = 0;
    for (size_t i = 0; i < n; ++i) { const size_t j = i + 1 < n ? i + 1 : 0; area += x[i] * y[j] - x[j] * y[i]; }
    const float turn = area < 0.0f ? -1.0f : 1.0f;
    auto nearest = [&](float px, float py, float& nx, float& ny) {
        float d = 1e30f;
        for (size_t i = 0; i < n; ++i) {
            const size_t j = i + 1 < n ? i + 1 : 0;
            const float ex = x[j] - x[i], ey = y[j] - y[i], l = std::sqrt(ex * ex + ey * ey);
            if (l < 0.06f * radius) continue;                       // a tiny edge may point anywhere
            const float inx = -ey * turn / l, iny = ex * turn / l, q = (px - x[i]) * inx + (py - y[i]) * iny;
            if (q < d) { d = q; nx = inx; ny = iny; }
        }
        return d;
    };
    const float enough = 0.25f * radius;
    float px = 0, py = 0, step = 0.30f * radius, nx = 0, ny = 0, best = nearest(0, 0, nx, ny);
    cx = cy = 0;
    if (!(best < 1e29f)) return radius;
    for (int k = 0; k < 40 && best < enough; ++k, step *= 0.92f) {
        px += step * nx; py += step * ny;
        const float d = nearest(px, py, nx, ny);
        if (d > best) { best = d; cx = px; cy = py; }
    }
    return best;
}

inline bool make_outline(const CutLoop& loop, const std::vector<float>& rim, Outline& o) {
    const size_t n = loop.ring.size() / 3;
    if (n < 3 || n > 200 || loop.skin.size() < 7 * n || !(loop.radius > 0.0f) || !std::isfinite(loop.radius)) return false;
    float normal[3] = {loop.normal[0], loop.normal[1], loop.normal[2]}, e[3] = {};
    if (!unit(normal)) return false;
    const float a[3] = {std::fabs(normal[0]), std::fabs(normal[1]), std::fabs(normal[2])};
    e[a[0] < a[1] ? (a[0] < a[2] ? 0 : 2) : (a[1] < a[2] ? 1 : 2)] = 1.0f;
    cross(e, normal, o.u);
    unit(o.u);
    cross(normal, o.u, o.v);
    std::copy_n(loop.axis, 3, o.axis);
    if (!unit(o.axis) || dot(o.axis, normal) < 0.3f) std::copy_n(normal, 3, o.axis);

    o.c.assign(n + 1, {});
    std::vector<float> step(n), px(n), py(n);
    float rmin, len = 0, sum = 0, cx, cy;
    for (size_t i = 0; i < n; ++i) {
        for (int k = 0; k < 3; ++k) o.c[i].p[k] = loop.ring[3 * i + k] - loop.centre[k];
        px[i] = dot(o.c[i].p, o.u); py[i] = dot(o.c[i].p, o.v);
    }
    rmin = middle(px.data(), py.data(), n, loop.radius, cx, cy);
    std::copy_n(loop.centre, 3, o.centre);
    if (cx != 0.0f || cy != 0.0f) {
        // its height: what the heights of the corners say there (mean value coordinates: right for every flat outline)
        float high = 0, all = 0;
        for (size_t i = 0; i < n; ++i) {
            const size_t h = i ? i - 1 : n - 1, j = i + 1 < n ? i + 1 : 0;
            const float ax = px[h] - cx, ay = py[h] - cy, bx = px[i] - cx, by = py[i] - cy, dx = px[j] - cx, dy = py[j] - cy;
            const float la = std::hypot(ax, ay), lb = std::hypot(bx, by), ld = std::hypot(dx, dy);
            const float s0 = ax * by - ay * bx, c0 = la * lb + ax * bx + ay * by, s1 = bx * dy - by * dx, c1 = lb * ld + bx * dx + by * dy;
            const float w = (std::fabs(s0) / std::max(c0, 0.02f * la * lb) + std::fabs(s1) / std::max(c1, 0.02f * lb * ld)) / std::max(lb, 1e-4f * loop.radius);
            high += w * dot(o.c[i].p, normal); all += w;
        }
        high = all > 0.0f ? high / all : 0.0f;
        for (int k = 0; k < 3; ++k) {
            const float move = cx * o.u[k] + cy * o.v[k] + high * normal[k];
            o.centre[k] += move;
            for (size_t i = 0; i < n; ++i) o.c[i].p[k] -= move;
        }
    }
    for (size_t i = 0; i < n; ++i) {
        o.c[i].phi = std::atan2(py[i] - cy, px[i] - cx);
        std::copy_n(&loop.skin[7 * i], 3, o.c[i].s);
        std::copy_n(&loop.skin[7 * i + 3], 3, o.c[i].n);
        o.c[i].reach = loop.skin[7 * i + 6];
    }
    auto edge_len = [&](size_t i) {
        const float *p = o.c[i].p, *q = o.c[(i + 1) % n].p, d[3] = {q[0] - p[0], q[1] - p[1], q[2] - p[2]};
        return std::sqrt(dot(d, d));
    };
    for (size_t i = 0; i < n; ++i) len += edge_len(i);
    for (size_t i = 0; i < n; ++i) {
        float d = o.c[(i + 1) % n].phi - o.c[i].phi;
        d -= kTurn * std::floor((d + 0.5f * kTurn) / kTurn);
        step[i] = d;
        sum += d;
    }
    // an outline that turns back or does not go round its centre: at least a share of the length of each edge
    const bool round = sum > 0.75f * kTurn;
    sum = 0;
    for (size_t i = 0; i < n; ++i) {
        const float share = kTurn * edge_len(i) / std::max(len, 1e-12f);
        step[i] = round ? std::max(step[i], 0.2f * share) : share;
        sum += step[i];
    }
    if (!(sum > 0.0f) || !std::isfinite(sum)) return false;
    float phi = o.c[0].phi;
    for (size_t i = 0; i < n; ++i) { o.c[i].phi = phi; o.c[i].t = phi; phi += step[i] * kTurn / sum; }

    // corner on corner: every corner of the outline takes a vertex of the model's rim
    const size_t m = rim.size();
    if (m >= n) {
        std::vector<int> pick(n);
        auto angle = [&](int k) {
            const int im = static_cast<int>(m), turn = k >= 0 ? k / im : -((im - 1 - k) / im);
            return rim[static_cast<size_t>(k - turn * im)] + kTurn * static_cast<float>(turn);
        };
        int k = -static_cast<int>(m);
        for (size_t i = 0; i < n; ++i) {
            while (std::fabs(angle(k + 1) - o.c[i].phi) <= std::fabs(angle(k) - o.c[i].phi)) ++k;
            if (i && k <= pick[i - 1]) k = pick[i - 1] + 1;
            pick[i] = k;
        }
        for (size_t i = n; i-- > 0;) pick[i] = std::min(pick[i], i + 1 < n ? pick[i + 1] - 1 : pick[0] + static_cast<int>(m) - 1);
        bool ok = true;
        for (size_t i = 1; i < n; ++i) ok = ok && pick[i] > pick[i - 1];
        ok = ok && pick[n - 1] < pick[0] + static_cast<int>(m);
        if (ok) for (size_t i = 0; i < n; ++i) o.c[i].t = angle(pick[i]);
    }
    o.c[n] = o.c[0];
    o.c[n].t = o.c[0].t + kTurn;
    o.c[n].phi = o.c[0].phi + kTurn;
    for (size_t i = 0; i < n; ++i) {
        Outline::Corner &p = o.c[i], &q = o.c[i + 1];
        const float dt = q.t - p.t;
        if (!(dt > 1e-6f)) return false;
        p.inv = 1.0f / dt;
        for (int k = 0; k < 3; ++k) p.d[k] = (q.p[k] - p.p[k]) * p.inv;
    }
    for (size_t i = 0; i < n; ++i) {
        const Outline::Corner& q = o.c[(i + n - 1) % n];
        Outline::Corner& p = o.c[i];
        for (int k = 0; k < 3; ++k) { p.dc[k] = 0.5f * (p.d[k] + q.d[k]); p.sc[k] = p.s[k] + q.s[k]; p.nc[k] = p.n[k] + q.n[k]; }
        if (!unit(p.sc)) std::copy_n(p.s, 3, p.sc);
        if (!unit(p.nc)) std::copy_n(p.n, 3, p.nc);
    }
    const float t0 = o.c[0].t;
    o.c[n] = o.c[0];
    o.c[n].t = t0 + kTurn;
    o.c[n].phi = o.c[0].phi + kTurn;
    for (size_t b = 0, i = 0; b < o.bin.size(); ++b) {
        const float t = t0 + kTurn * static_cast<float>(b) / 64.0f;
        while (i + 2 < o.c.size() && t >= o.c[i + 1].t) ++i;
        o.bin[b] = static_cast<uint8_t>(i);
    }
    const float inside = std::max(rmin, 0.35f * loop.radius);
    o.inner = std::min(loop.radius, 1.7f * std::max(rmin, 0.3f * loop.radius));
    o.scale = std::min(loop.radius, 1.35f * inside);
    return true;
}

// How far a point at the radius rho of the model follows the outline (0 the round middle, 1 the outline), and the change of that.
struct Bend { float s, ds; };
inline Bend bend(float rho) {
    const float q = std::min(rho * (1.0f / 0.96f), 1.0f);
    return {q * q * (3.0f - 2.0f * q), 6.0f * q * (1.0f - q) * (1.0f / 0.96f)};
}

// Something on the model that is moved as a whole.
struct Whole {
    float x = 0, y = 0, z = 1e30f, n = 0, rho = 0;      // its foot on the model
    float p[3] = {}, ex[3] = {}, ey[3] = {};            // its place, and where x and y of the model point there
};

// The direction of the longer side of an outline, as an angle in its plane; false when it is about round.
inline bool long_side(const Outline& o, float& angle) {
    float xx = 0, xy = 0, yy = 0;
    for (size_t i = 0; i + 1 < o.c.size(); ++i) {
        const float *p = o.c[i].p, *q = o.c[i + 1].p, m[3] = {0.5f * (p[0] + q[0]), 0.5f * (p[1] + q[1]), 0.5f * (p[2] + q[2])};
        const float d[3] = {q[0] - p[0], q[1] - p[1], q[2] - p[2]}, l = std::sqrt(dot(d, d)), x = dot(m, o.u), y = dot(m, o.v);
        xx += l * x * x; xy += l * x * y; yy += l * y * y;
    }
    const float mean = 0.5f * (xx + yy), dev = std::hypot(0.5f * (xx - yy), xy);
    angle = 0.5f * std::atan2(2.0f * xy, xx - yy);
    return dev > 0.22f * mean;
}

}  // namespace caps

// Stumps for every cut and joint of a severed piece (object space of the piece, counter-clockwise from outside), welded to its
// outlines. False when the piece has none, or is made of something without an inside (ghosts, light).
// seed: the same piece of another creature looks different. lod: 0 near .. 2 far.
inline bool build_caps(const gdl::scene::Mesh& piece, uint8_t limb_mat, const GoreKit& stumps, uint32_t seed, unsigned lod, CapMesh& out) {
    using namespace caps;
    out.vertices.clear();
    out.indices.clear();
    out.radius = 0.0f;
    float largest = 0.0f;
    for (const CutLoop& l : piece.cut_loops) if (l.kind != CutKind::kOpening) largest = std::max(largest, l.radius);
    if (!(largest > 0.0f)) return false;
    std::vector<int32_t> slot;
    std::vector<KitVertex> v;
    std::vector<uint16_t> tri;
    std::vector<float> rim;
    std::vector<Whole> whole(128);
    Outline line;
    std::array<uint8_t, 24> order{};              // the large cuts first: they get the finest models
    size_t cuts = 0;
    for (size_t i = 0; i < piece.cut_loops.size() && i < 250 && cuts < order.size(); ++i)
        if (piece.cut_loops[i].kind != CutKind::kOpening && piece.cut_loops[i].radius >= 0.06f * largest) order[cuts++] = static_cast<uint8_t>(i);
    std::stable_sort(order.begin(), order.begin() + static_cast<ptrdiff_t>(cuts), [&](uint8_t a, uint8_t b) { return piece.cut_loops[a].radius > piece.cut_loops[b].radius; });
    for (size_t c = 0; c < cuts; ++c) {
        const CutLoop& l = piece.cut_loops[order[c]];
        const uint32_t h = hash(seed * 0x9E3779B1u + (order[c] + 1u) * 0x85EBCA6Bu);
        const int id = choose_part(stumps, limb_mat, l.site, h >> 8);
        if (id < 0) continue;
        const KitPart& part = stumps.parts[static_cast<size_t>(id)];
        const unsigned level = std::min(lod + (l.radius < 0.4f * largest ? 1u : 0u) + (out.vertices.size() > 3200 ? 1u : 0u), kKitLods - 1);
        const uint32_t count = part.index_count[level];
        const uint16_t* src = stumps.indices.data() + part.first_index[level];
        if (!count) continue;

        // this level's own vertices, mirrored and turned for variety
        slot.assign(part.vertex_count, -1);
        v.clear();
        tri.clear();
        const bool mirror = (h & 1u) != 0;
        if (!make_outline(l, {}, line)) continue;
        float turn;
        if (long_side(line, turn)) turn += (h & 2u) ? 0.5f * kTurn : 0.0f;      // a wide cut: the model's wide side along it
        else turn = kTurn * static_cast<float>((h >> 12) & 1023u) / 1024.0f;
        const float ct = std::cos(turn), st = std::sin(turn);
        for (uint32_t i = 0; i < count; ++i) {
            int32_t& s = slot[src[i]];
            if (s < 0) {
                s = static_cast<int32_t>(v.size());
                KitVertex k = stumps.vertices[part.first_vertex + src[i]];
                const float x = mirror ? -k.pos[0] : k.pos[0], y = k.pos[1];
                k.pos[0] = ct * x - st * y; k.pos[1] = st * x + ct * y;
                v.push_back(k);
            }
            tri.push_back(static_cast<uint16_t>(s));
        }
        if (mirror) for (size_t i = 0; i < tri.size(); i += 3) std::swap(tri[i + 1], tri[i + 2]);
        if (out.vertices.size() + v.size() > 65535) break;
        rim_angles(v, rim);
        if (!make_outline(l, rim, line)) continue;

        const float R = line.scale, t0 = line.c[0].t;
        const float room[2] = {0.85f * l.room[0] / R, 0.85f * l.room[1] / R};       // hollows of the model stay inside the piece

        // the foot of everything that is moved as a whole: the middle of its lowest vertices
        for (Whole& w : whole) w = {};
        for (const KitVertex& k : v) if (k.normal[3] > 0) { Whole& w = whole[static_cast<size_t>(k.normal[3])]; w.z = std::min(w.z, k.pos[2]); }
        for (const KitVertex& k : v) {
            if (k.normal[3] <= 0) continue;
            Whole& w = whole[static_cast<size_t>(k.normal[3])];
            if (k.pos[2] < w.z + 0.03f) { w.x += k.pos[0]; w.y += k.pos[1]; w.n += 1.0f; }
        }
        for (Whole& w : whole) {
            if (!(w.n > 0.0f)) continue;
            w.x /= w.n; w.y /= w.n;
            w.rho = std::min(std::sqrt(w.x * w.x + w.y * w.y), 1.0f);
            float t = std::atan2(w.y, w.x);
            const float t1 = t;
            t += kTurn * std::ceil((t0 - t) / kTurn);
            const Outline::Corner &a = line.at(t), &b = *(&a + 1);
            const float f = std::clamp((t - a.t) * a.inv, 0.0f, 1.0f), phi = a.phi + (b.phi - a.phi) * f, S = bend(w.rho).s;
            for (int i = 0; i < 3; ++i) {
                const float round = line.inner * (std::cos(phi) * line.u[i] + std::sin(phi) * line.v[i]);
                w.p[i] = w.rho * round + S * (a.p[i] + (b.p[i] - a.p[i]) * f - round);
                w.ex[i] = R * (std::cos(phi - t1) * line.u[i] + std::sin(phi - t1) * line.v[i]);
                w.ey[i] = R * (std::cos(phi - t1) * line.v[i] - std::sin(phi - t1) * line.u[i]);
            }
        }
        for (KitVertex& k : v) {
            const Whole* const part_of = k.normal[3] > 0 ? &whole[static_cast<size_t>(k.normal[3])] : nullptr;
            const float x = k.pos[0], y = k.pos[1], z = k.pos[2], rho = part_of ? part_of->rho : std::sqrt(x * x + y * y);
            float deep = 1.0f;
            if (z < 0.0f && rho < 0.93f) {
                const float free = rho < 0.55f ? room[0] + (room[1] - room[0]) * rho * (1.0f / 0.55f) : room[1] * (1.0f - rho) * (1.0f / 0.45f);
                deep = free / (free - z);                                       // half the room for a hollow as deep as the room
            }
            float B[3], dB[3], dir[3], side[3], S[3], N[3], P[3], Er[3], Et[3], Ez[3], cs = 1.0f, sn = 0.0f;
            if (part_of) {
                for (int i = 0; i < 3; ++i) {
                    Er[i] = part_of->ex[i]; Et[i] = part_of->ey[i]; Ez[i] = R * deep * line.axis[i];
                    P[i] = part_of->p[i] + (x - part_of->x) * Er[i] + (y - part_of->y) * Et[i];
                }
            } else {
                if (rho > 1e-6f) { cs = x / rho; sn = y / rho; }
                float t = std::atan2(y, x);
                t += kTurn * std::ceil((t0 - t) / kTurn);
                const Outline::Corner &a = line.at(t), &b = *(&a + 1);
                const float f = std::clamp((t - a.t) * a.inv, 0.0f, 1.0f);
                const float phi = a.phi + (b.phi - a.phi) * f, dphi = (b.phi - a.phi) * a.inv, cp = std::cos(phi), sp = std::sin(phi);
                mix(a.p, b.p, f, B);
                if (f < 0.5f) mix(a.dc, a.d, 2.0f * f, dB); else mix(a.d, b.dc, 2.0f * f - 1.0f, dB);
                for (int i = 0; i < 3; ++i) { dir[i] = cp * line.u[i] + sp * line.v[i]; side[i] = cp * line.v[i] - sp * line.u[i]; }
                // height: along the bone, but what hangs over the edge follows the skin
                const float over = z < 0.0f ? std::clamp((rho - 0.93f) * 16.0f, 0.0f, 1.0f) : 0.0f;
                if (over > 0.0f || rho > 1.0f) {
                    if (f < 0.2f) { mix(a.sc, a.s, 5.0f * f, S); mix(a.nc, a.n, 5.0f * f, N); }
                    else if (f > 0.8f) { mix(b.sc, a.s, 5.0f * (1.0f - f), S); mix(b.nc, a.n, 5.0f * (1.0f - f), N); }
                    else { std::copy_n(a.s, 3, S); std::copy_n(a.n, 3, N); }
                    const float fit = std::min(1.0f, a.reach / (0.30f * R));
                    for (int i = 0; i < 3; ++i) S[i] *= -fit;
                }
                for (int i = 0; i < 3; ++i) Ez[i] = R * deep * (over > 0.0f ? line.axis[i] + (S[i] - line.axis[i]) * over : line.axis[i]);
                if (rho <= 1.0f) {
                    const float in = line.inner;
                    const Bend e = bend(rho);
                    const float share = rho > 1e-6f ? e.s / rho : 0.0f;
                    for (int i = 0; i < 3; ++i) {
                        P[i] = rho * in * dir[i] + e.s * (B[i] - in * dir[i]);
                        Er[i] = in * dir[i] + e.ds * (B[i] - in * dir[i]);
                        Et[i] = in * dphi * side[i] + share * (dB[i] - in * dphi * side[i]);
                    }
                } else {
                    const float w = std::clamp(0.5f - z * 8.0f, 0.0f, 1.0f);
                    float lip[3];
                    mix(dir, N, w, lip);
                    unit(lip);
                    for (int i = 0; i < 3; ++i) { P[i] = B[i] + (rho - 1.0f) * R * lip[i]; Er[i] = R * lip[i]; Et[i] = dB[i] / rho; }
                }
            }
            for (int i = 0; i < 3; ++i) k.pos[i] = line.centre[i] + P[i] + Ez[i] * k.pos[2];

            const float mx = mirror ? -1.0f : 1.0f;
            auto turned = [&](const int8_t* q, float* o) {        // into radius / round / height
                const float qx = mx * static_cast<float>(q[0]), qy = static_cast<float>(q[1]);
                const float rx = ct * qx - st * qy, ry = st * qx + ct * qy;
                o[0] = rx * cs + ry * sn; o[1] = ry * cs - rx * sn; o[2] = static_cast<float>(q[2]);
            };
            float n[3], g[3], c0[3], c1[3], c2[3], nn[3], tt[3];
            turned(k.normal, n);
            turned(k.tangent, g);
            cross(Et, Ez, c0); cross(Ez, Er, c1); cross(Er, Et, c2);
            for (int i = 0; i < 3; ++i) { nn[i] = n[0] * c0[i] + n[1] * c1[i] + n[2] * c2[i]; tt[i] = g[0] * Er[i] + g[1] * Et[i] + g[2] * Ez[i]; }
            if (!unit(nn)) std::copy_n(l.normal, 3, nn);
            const float along = dot(tt, nn);
            for (int i = 0; i < 3; ++i) tt[i] -= along * nn[i];
            if (!unit(tt)) { cross(nn, std::fabs(nn[0]) < 0.7f ? std::array<float, 3>{1, 0, 0}.data() : std::array<float, 3>{0, 1, 0}.data(), tt); unit(tt); }
            for (int i = 0; i < 3; ++i) {
                k.normal[i] = static_cast<int8_t>(std::lround(nn[i] * 127.0f));
                k.tangent[i] = static_cast<int8_t>(std::lround(tt[i] * 127.0f));
            }
            k.normal[3] = 0;
            if (mirror) k.tangent[3] = static_cast<int8_t>(-std::max<int>(k.tangent[3], -127));
        }
        const uint32_t base = static_cast<uint32_t>(out.vertices.size());
        out.vertices.insert(out.vertices.end(), v.begin(), v.end());
        for (uint16_t i : tri) out.indices.push_back(static_cast<uint16_t>(base + i));
    }
    if (out.indices.empty()) return false;
    float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
    for (const KitVertex& k : out.vertices) for (int i = 0; i < 3; ++i) { lo[i] = std::min(lo[i], k.pos[i]); hi[i] = std::max(hi[i], k.pos[i]); }
    float r2 = 0.0f;
    for (int i = 0; i < 3; ++i) out.centre[i] = 0.5f * (lo[i] + hi[i]);
    for (const KitVertex& k : out.vertices) {
        const float d[3] = {k.pos[0] - out.centre[0], k.pos[1] - out.centre[1], k.pos[2] - out.centre[2]};
        r2 = std::max(r2, dot(d, d));
    }
    out.radius = std::sqrt(r2);
    if (!std::isfinite(out.radius)) { out.vertices.clear(); out.indices.clear(); out.radius = 0.0f; return false; }
    return true;
}

}  // namespace gdl::scene_render
