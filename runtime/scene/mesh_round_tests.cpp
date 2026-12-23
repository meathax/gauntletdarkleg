// Round shapes (mesh_round.h): what becomes round, what stays as the arcade drew it, and that nothing tears.
#include "mesh_round.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <map>
#include <numbers>
#include <tuple>

using namespace gdl::scene;

namespace {

int failures = 0;
void check(bool ok, const char* what) {
    if (ok) return;
    std::fprintf(stderr, "FAILED: %s\n", what);
    ++failures;
}

struct Builder {
    Mesh m;
    uint32_t vertex(float x, float y, float z, float u = 0.0f, float v = 0.0f) {
        m.pos.insert(m.pos.end(), {x, y, z});
        m.uv.insert(m.uv.end(), {u, v});
        m.uv2.insert(m.uv2.end(), {0.0f, 0.0f});
        m.nrm.insert(m.nrm.end(), {0.0f, 0.0f, 0.0f});
        m.shade.push_back(-1);
        m.vflags.push_back(0);
        return static_cast<uint32_t>(m.shade.size() - 1);
    }
    void tri(uint32_t a, uint32_t b, uint32_t c) {
        MeshTri t{};
        t.i0 = a; t.i1 = b; t.i2 = c; t.lightmap = -1;
        m.tris.push_back(t);
    }
    void quad(uint32_t a, uint32_t b, uint32_t c, uint32_t d) { tri(a, b, c); tri(a, c, d); }
};

// A closed drum with `sides` flat sides round the y axis. first..last: only these sides, without lids.
Mesh drum(int sides, float radius, float height, int first = 0, int last = -1, bool lids = true) {
    Builder b;
    if (last < 0) last = sides;
    const auto rim = [&](int i, float y) {
        const float a = 2.0f * std::numbers::pi_v<float> * static_cast<float>(i % sides) / static_cast<float>(sides);
        return std::array<float, 3>{radius * std::cos(a), y, radius * std::sin(a)};
    };
    for (int i = first; i < last; ++i) {
        const auto p = rim(i, 0.0f), q = rim(i + 1, 0.0f), r = rim(i + 1, height), s = rim(i, height);
        b.quad(b.vertex(p[0], p[1], p[2]), b.vertex(s[0], s[1], s[2]), b.vertex(r[0], r[1], r[2]), b.vertex(q[0], q[1], q[2]));
        if (!lids) continue;
        b.tri(b.vertex(0, height, 0), b.vertex(r[0], r[1], r[2]), b.vertex(s[0], s[1], s[2]));
        b.tri(b.vertex(0, 0, 0), b.vertex(p[0], p[1], p[2]), b.vertex(q[0], q[1], q[2]));
    }
    b.m.mesh_type = 9;
    return b.m;
}

Mesh box(float x, float y, float z) {
    Builder b;
    const float p[8][3] = {{0, 0, 0}, {x, 0, 0}, {x, y, 0}, {0, y, 0}, {0, 0, z}, {x, 0, z}, {x, y, z}, {0, y, z}};
    for (const auto& f : {std::array<int, 4>{0, 3, 2, 1}, {4, 5, 6, 7}, {0, 1, 5, 4}, {2, 3, 7, 6}, {1, 2, 6, 5}, {0, 4, 7, 3}}) {
        uint32_t v[4];
        for (int k = 0; k < 4; ++k) v[k] = b.vertex(p[f[k]][0], p[f[k]][1], p[f[k]][2]);
        b.quad(v[0], v[1], v[2], v[3]);
    }
    b.m.mesh_type = 9;
    return b.m;
}

using Key = std::array<long, 3>;
Key key(const float* p) { return {std::lround(p[0] * 4096.0f), std::lround(p[1] * 4096.0f), std::lround(p[2] * 4096.0f)}; }

// Edges that belong to one triangle only, over all meshes together.
size_t open_edges(std::span<const Mesh* const> meshes) {
    std::map<std::pair<Key, Key>, int> edges;
    for (const Mesh* m : meshes)
        for (const MeshTri& t : m->tris) {
            const Key k[3] = {key(&m->pos[3 * t.i0]), key(&m->pos[3 * t.i1]), key(&m->pos[3 * t.i2])};
            if (k[0] == k[1] || k[1] == k[2] || k[2] == k[0]) continue;
            for (int i = 0; i < 3; ++i) ++edges[std::minmax(k[i], k[(i + 1) % 3])];
        }
    return static_cast<size_t>(std::count_if(edges.begin(), edges.end(), [](const auto& e) { return e.second % 2 != 0; }));
}

// The largest distance of the sides from the circle the corners stand on (centres of the triangles that are not part of a lid).
float out_of_round(const Mesh& m, float radius) {
    float worst = 0.0f;
    for (const MeshTri& t : m.tris) {
        float c[3] = {};
        for (uint32_t v : {t.i0, t.i1, t.i2}) for (int k = 0; k < 3; ++k) c[k] += m.pos[3 * v + k] / 3.0f;
        const auto [low, high] = std::minmax({m.pos[3 * t.i0 + 1], m.pos[3 * t.i1 + 1], m.pos[3 * t.i2 + 1]});
        const bool lid = high - low < 1.0e-3f;
        if (!lid) worst = std::max(worst, std::fabs(std::hypot(c[0], c[2]) - radius));
    }
    return worst / radius;
}

RoundShape planned(const Mesh& m, RoundKind kind, const uint8_t* hard = nullptr, bool shared = false) {
    RoundPart p;
    p.mesh = &m; p.hard = hard; p.shared = shared;
    RoundShape s;
    s.plan({&p, 1}, kind);
    return s;
}

void barrel_becomes_round() {
    for (const int sides : {6, 8, 12}) {
        const Mesh source = drum(sides, 1.0f, 2.0f);
        const RoundShape shape = planned(source, RoundKind::kProp);
        check(shape.changes(0), "a drum has round sides");
        Mesh out;
        shape.emit(0, source, out);
        const float before = out_of_round(source, 1.0f), after = out_of_round(out, 1.0f);
        check(after < 0.045f && after < before * 0.35f, "the sides of a drum follow the circle");
        const Mesh* all[] = {&out};
        check(open_edges(all) == 0, "a closed drum stays closed");
        // the arcade's own corners stay where they are
        for (size_t v = 0; v < source.vertex_count(); ++v) {
            bool found = false;
            for (size_t w = 0; w < out.vertex_count() && !found; ++w) found = key(&out.pos[3 * w]) == key(&source.pos[3 * v]);
            check(found, "a corner of the arcade mesh is still there");
        }
        // smooth round the side, sharp at the rim of the lid; all normals of the side on the same side of it
        bool radial = true, lid = true;
        int out_side = 0, in_side = 0;
        for (const MeshTri& t : out.tris) {
            const bool top = out.pos[3 * t.i0 + 1] > 1.99f && out.pos[3 * t.i1 + 1] > 1.99f && out.pos[3 * t.i2 + 1] > 1.99f;
            const bool bottom = out.pos[3 * t.i0 + 1] < 0.01f && out.pos[3 * t.i1 + 1] < 0.01f && out.pos[3 * t.i2 + 1] < 0.01f;
            for (uint32_t v : {t.i0, t.i1, t.i2}) {
                const float *p = &out.pos[3 * v], *n = &out.nrm[3 * v];
                if (top || bottom) lid &= std::fabs(n[1]) > 0.99f;
                else {
                    const float d = (p[0] * n[0] + p[2] * n[2]) / std::max(std::hypot(p[0], p[2]), 0.1f);
                    radial &= std::fabs(d) > 0.98f;
                    ++(d > 0.0f ? out_side : in_side);
                }
            }
        }
        check(radial && (out_side == 0 || in_side == 0), "the normals of the side stand straight on the circle");
        check(lid, "the lid stays flat");
    }
}

// What is painted on a lid stays straight: only the outermost row of it follows the round rim.
void lids_keep_their_boards() {
    for (const int sides : {6, 8}) {
        Builder b;
        b.m = drum(sides, 1.0f, 2.0f, 0, -1, false);
        std::vector<uint32_t> rim;
        for (int i = 0; i < sides; ++i) {
            const float a = 2.0f * std::numbers::pi_v<float> * static_cast<float>(i) / static_cast<float>(sides), x = std::cos(a), z = std::sin(a);
            rim.push_back(b.vertex(x, 2.0f, z, x, z));
        }
        for (int i = 1; i + 1 < sides; ++i) b.tri(rim[0], rim[static_cast<size_t>(i) + 1], rim[static_cast<size_t>(i)]);
        const RoundShape shape = planned(b.m, RoundKind::kProp);
        check(shape.changes(0), "a drum with a lid of its own is round");
        Mesh out;
        shape.emit(0, b.m, out);
        const Mesh* all[] = {&out};
        Mesh top = out, rest = out;      // the rim is open in either alone and closed in both together
        const auto is_lid = [&](const MeshTri& t) { return out.pos[3 * t.i0 + 1] > 1.999f && out.pos[3 * t.i1 + 1] > 1.999f && out.pos[3 * t.i2 + 1] > 1.999f; };
        std::erase_if(top.tris, [&](const MeshTri& t) { return !is_lid(t); });
        std::erase_if(rest.tris, is_lid);
        const Mesh *one[] = {&top}, *two[] = {&rest};
        check(open_edges(one) > static_cast<size_t>(sides) && open_edges(two) == open_edges(all) + open_edges(one), "the lid fits the sides all round");
        float inside = 0.0f, most = 0.0f;
        for (const MeshTri& t : out.tris) for (uint32_t v : {t.i0, t.i1, t.i2}) {
            const float *p = &out.pos[3 * v], *n = &out.nrm[3 * v];
            if (p[1] < 1.999f || std::fabs(n[1]) < 0.9f) continue;
            const float off = std::hypot(out.uv[2 * v] - p[0], out.uv[2 * v + 1] - p[2]);
            most = std::max(most, off);
            if (std::hypot(p[0], p[2]) < 0.80f) inside = std::max(inside, off);
        }
        check(most > 0.01f && most < 0.15f, "the rim of the lid is round");
        check(inside < 1.0e-4f, "the boards of a lid stay straight");
    }
}

// The arcade's red barrel: the corners of its lid lie a few thousandths above and below the rim.
void sloppy_lids_fit() {
    Builder b;
    b.m = drum(6, 1.0f, 2.0f, 0, -1, false);
    std::vector<uint32_t> rim;
    for (int i = 0; i < 6; ++i) {
        const float a = 2.0f * std::numbers::pi_v<float> * static_cast<float>(i) / 6.0f, x = std::cos(a), z = std::sin(a);
        rim.push_back(b.vertex(x, 2.0f + (i % 3 == 0 ? 0.004f : i % 3 == 1 ? -0.006f : 0.0f), z, x, z));
    }
    for (size_t i = 1; i + 1 < 6; ++i) b.tri(rim[0], rim[i + 1], rim[i]);
    const RoundShape shape = planned(b.m, RoundKind::kProp);
    Mesh out;
    shape.emit(0, b.m, out);
    float reach = 10.0f;                 // of the middle of the lid's outer edges
    std::map<int, float> far;
    for (const MeshTri& t : out.tris) for (uint32_t v : {t.i0, t.i1, t.i2}) {
        const float *p = &out.pos[3 * v], *n = &out.nrm[3 * v];
        if (std::fabs(n[1]) < 0.9f || p[1] < 1.9f) continue;
        float& f = far[static_cast<int>(std::floor((std::atan2(p[2], p[0]) + std::numbers::pi_v<float>) * 12.0f / std::numbers::pi_v<float>))];
        f = std::max(f, std::hypot(p[0], p[2]));
    }
    for (const auto& [k, f] : far) reach = std::min(reach, f);
    check(far.size() >= 18 && reach > 0.96f, "a lid that lies a hair off the rim is as round as the rim");
    const Mesh* all[] = {&out};
    check(open_edges(all) == 24, "and no light shines through between them");      // only the floor is missing: 6 x 4 pieces
}

// A troll's body: the two rings of its belly have corners of their own that lie a hair apart, and each side has its own normals.
void sloppy_seams_stay_shut() {
    Builder b;
    std::vector<uint32_t> ring[4];
    const float high[4] = {0.0f, 2.0f, 2.0f, 4.0f}, wide[4] = {0.8f, 1.4f, 1.4f, 0.7f};
    for (int r = 0; r < 4; ++r) for (int i = 0; i < 6; ++i) {
        const float a = 2.0f * std::numbers::pi_v<float> * static_cast<float>(i) / 6.0f, off = r == 2 ? 0.012f : 0.0f;
        ring[r].push_back(b.vertex(wide[r] * std::cos(a), high[r] + off, wide[r] * std::sin(a), std::cos(a), std::sin(a)));
    }
    for (int r : {0, 2}) for (int i = 0; i < 6; ++i) {
        const int j = (i + 1) % 6;
        b.tri(ring[r][i], ring[r + 1][i], ring[r][j]);
        b.tri(ring[r][j], ring[r + 1][i], ring[r + 1][j]);
    }
    const RoundShape shape = planned(b.m, RoundKind::kCreature);
    Mesh out;
    shape.emit(0, b.m, out);
    float gap = 0.0f;                    // of a corner of one side from the nearest piece edge of the arcade's seam
    for (size_t v = 0; v < out.pos.size() / 3; ++v) {
        const float* p = &out.pos[3 * v];
        if (std::fabs(p[1] - 2.0f) > 0.3f) continue;
        float best = 1e9f;
        for (int i = 0; i < 6; ++i) {
            const float a = 2.0f * std::numbers::pi_v<float> * static_cast<float>(i) / 6.0f, e = 2.0f * std::numbers::pi_v<float> * static_cast<float>(i + 1) / 6.0f;
            const float x0 = 1.4f * std::cos(a), z0 = 1.4f * std::sin(a), dx = 1.4f * std::cos(e) - x0, dz = 1.4f * std::sin(e) - z0;
            const float t = std::clamp(((p[0] - x0) * dx + (p[2] - z0) * dz) / (dx * dx + dz * dz), 0.0f, 1.0f);
            best = std::min(best, std::hypot(p[0] - x0 - t * dx, p[2] - z0 - t * dz));
        }
        gap = std::max(gap, best);
    }
    check(shape.changes(0) && gap < 0.012f, "a seam whose corners lie a hair apart does not open");
}

// A spike is a cone: round, but its sides run straight into the tip.
void spikes_stay_pointed() {
    for (const int sides : {6, 8}) for (const RoundKind kind : {RoundKind::kProp, RoundKind::kWorld}) {
        constexpr float kHigh = 8.0f;
        Builder b;
        const auto rim = [&](int i) { const float a = 2.0f * std::numbers::pi_v<float> * static_cast<float>(i % sides) / static_cast<float>(sides); return std::array<float, 2>{std::cos(a), std::sin(a)}; };
        for (int i = 0; i < sides; ++i) {
            const auto p = rim(i), q = rim(i + 1);
            b.tri(b.vertex(p[0], 0, p[1]), b.vertex(0, kHigh, 0), b.vertex(q[0], 0, q[1]));
            b.tri(b.vertex(0, 0, 0), b.vertex(p[0], 0, p[1]), b.vertex(q[0], 0, q[1]));
        }
        b.m.mesh_type = 9;
        const RoundShape shape = planned(b.m, kind);
        check(shape.changes(0), "a spike is round");
        Mesh out;
        shape.emit(0, b.m, out);
        const Mesh* all[] = {&out};
        check(open_edges(all) == 0, "a spike stays closed");
        float most = 0.0f;
        for (size_t v = 0; v < out.vertex_count(); ++v) {
            const float cone = 1.0f - out.pos[3 * v + 1] / kHigh;
            most = std::max(most, std::hypot(out.pos[3 * v], out.pos[3 * v + 2]) - cone);
        }
        check(most < 0.03f, "the sides of a spike run straight to its tip");
    }
}

void edges_stay_sharp() {
    const Mesh cube = box(1.0f, 1.0f, 1.0f), plank = box(4.0f, 0.2f, 1.0f);
    for (const RoundKind kind : {RoundKind::kProp, RoundKind::kWorld}) {
        check(!planned(cube, kind).changes(0), "a box stays a box");
        check(!planned(plank, kind).changes(0), "a plank stays a plank");
    }
    const Mesh crystal = drum(6, 1.0f, 2.0f);
    const std::vector<uint8_t> hard(crystal.tris.size(), 1);
    check(!planned(crystal, RoundKind::kProp, hard.data()).changes(0), "a crystal keeps its facets");
}

// Two halves of a pillar that are different meshes, one of them turned and moved in its own space.
void halves_fit_together() {
    const Mesh one = drum(8, 1.0f, 3.0f, 0, 4, false), two = drum(8, 1.0f, 3.0f, 4, 8, false);
    Mesh turned = two;       // stored a quarter turn round y and 10 to the side
    for (size_t v = 0; v < two.vertex_count(); ++v) {
        turned.pos[3 * v] = two.pos[3 * v + 2] - 10.0f;
        turned.pos[3 * v + 2] = -two.pos[3 * v];
    }
    // object x axis -> world +z, object z axis -> world -x; the translation takes back the 10
    const float back[12] = {0, 0, 1, 0, 1, 0, -1, 0, 0, 0, 0, 10};
    for (size_t v = 0; v < two.vertex_count(); ++v) {
        const float* p = &turned.pos[3 * v];
        for (int k = 0; k < 3; ++k) {
            const float w = p[0] * back[k] + p[1] * back[3 + k] + p[2] * back[6 + k] + back[9 + k];
            check(std::fabs(w - two.pos[3 * v + k]) < 1.0e-5f, "the test's own matrix");
        }
    }
    RoundPart parts[2];
    parts[0].mesh = &one; parts[1].mesh = &turned; parts[1].world = back;
    RoundShape shape;
    shape.plan(parts, RoundKind::kWorld);
    check(shape.changes(0) && shape.changes(1), "both halves are round");
    Mesh a, b;
    shape.emit(0, one, a);
    shape.emit(1, turned, b);
    check(out_of_round(a, 1.0f) < 0.03f, "the first half follows the circle, up to its border");
    // put the second one back and look for the seam: only the two open rims are left (as many pieces as the shape says)
    for (size_t v = 0; v < b.vertex_count(); ++v) {
        const float p[3] = {b.pos[3 * v], b.pos[3 * v + 1], b.pos[3 * v + 2]};
        for (int k = 0; k < 3; ++k) b.pos[3 * v + k] = p[0] * back[k] + p[1] * back[3 + k] + p[2] * back[6 + k] + back[9 + k];
    }
    size_t seam = 0;
    std::map<std::pair<Key, Key>, int> edges;
    for (const Mesh* m : {&a, &b})
        for (const MeshTri& t : m->tris) {
            const Key k[3] = {key(&m->pos[3 * t.i0]), key(&m->pos[3 * t.i1]), key(&m->pos[3 * t.i2])};
            for (int i = 0; i < 3; ++i) ++edges[std::minmax(k[i], k[(i + 1) % 3])];
        }
    for (const auto& [e, n] : edges) {
        const bool rim = (e.first[1] < 8 && e.second[1] < 8) || (e.first[1] > 3 * 4096 - 8 && e.second[1] > 3 * 4096 - 8);
        seam += n % 2 != 0 && !rim;
    }
    check(seam == 0, "no gap between the halves");
}

// A corner of one mesh in the middle of the other's edge: that edge must not bend away from it.
void touching_corner_holds() {
    const float h = 3.0f;
    const Mesh pillar = drum(8, 1.0f, h, 0, 8, false);
    // a small plate with a corner on the middle of the pillar's bottom edge between its corners 0 and 1
    const float a = 2.0f * std::numbers::pi_v<float> / 8.0f;
    const float mx = 0.5f * (1.0f + std::cos(a)), mz = 0.5f * std::sin(a);
    Builder b;
    b.tri(b.vertex(mx, 0, mz), b.vertex(mx + 2.0f, 0, mz), b.vertex(mx + 2.0f, 0, mz + 2.0f));
    b.m.mesh_type = 7;
    RoundPart parts[2];
    parts[0].mesh = &pillar; parts[1].mesh = &b.m;
    RoundShape shape;
    shape.plan(parts, RoundKind::kWorld);
    Mesh out;
    shape.emit(0, pillar, out);
    float nearest = 1.0e9f;
    for (const MeshTri& t : out.tris)
        for (const auto& [p, q] : {std::pair{t.i0, t.i1}, {t.i1, t.i2}, {t.i2, t.i0}}) {
            const float *u = &out.pos[3 * p], *v = &out.pos[3 * q];
            if (std::fabs(u[1]) > 1.0e-4f || std::fabs(v[1]) > 1.0e-4f) continue;
            const float d[2] = {v[0] - u[0], v[2] - u[2]}, e[2] = {mx - u[0], mz - u[2]}, l = d[0] * d[0] + d[1] * d[1];
            const float s = l > 0.0f ? std::clamp((d[0] * e[0] + d[1] * e[1]) / l, 0.0f, 1.0f) : 0.0f;
            nearest = std::min(nearest, std::hypot(e[0] - s * d[0], e[1] - s * d[1]));
        }
    check(nearest < 1.0e-3f, "an edge with a neighbour's corner on it stays straight");
}

void shared_outline_is_straight() {
    const Mesh half = drum(8, 1.0f, 3.0f, 0, 4, false);
    const RoundShape shape = planned(half, RoundKind::kWorld, nullptr, true);
    Mesh out;
    if (shape.changes(0)) shape.emit(0, half, out); else out = half;
    // the bottom rim is open: every point on it lies on a chord of the arcade's octagon
    const float inner = std::cos(std::numbers::pi_v<float> / 8.0f);
    bool chord = true;
    std::map<std::pair<Key, Key>, std::pair<int, std::array<float, 2>>> edges;
    for (const MeshTri& t : out.tris) {
        const uint32_t v[3] = {t.i0, t.i1, t.i2};
        for (int i = 0; i < 3; ++i) {
            const float *p = &out.pos[3 * v[i]], *q = &out.pos[3 * v[(i + 1) % 3]];
            auto& e = edges[std::minmax(key(p), key(q))];
            ++e.first; e.second = {(p[0] + q[0]) * 0.5f, (p[2] + q[2]) * 0.5f};
            if (p[1] > 1.0e-4f || q[1] > 1.0e-4f) e.first = 2;
        }
    }
    for (const auto& [k, e] : edges) {
        if (e.first != 1) continue;
        float along = 0.0f;      // distance of the point in the direction of the nearest side's middle
        for (int i = 0; i < 8; ++i) {
            const float at = 2.0f * std::numbers::pi_v<float> * (static_cast<float>(i) + 0.5f) / 8.0f;
            along = std::max(along, e.second[0] * std::cos(at) + e.second[1] * std::sin(at));
        }
        chord &= std::fabs(along - inner) < 1.0e-3f;
    }
    check(chord, "the outline of a piece that is used in several places stays the arcade's");
}

// The keys of a flipbook: one plan, the same triangles in every key.
void keys_blend() {
    const Mesh one = drum(4, 1.0f, 3.0f);
    Mesh two = one;
    for (size_t v = 0; v < two.vertex_count(); ++v) {       // bent sideways
        const float y = two.pos[3 * v + 1];
        two.pos[3 * v] += 0.1f * y * y;
    }
    check(mesh_connectivity(one) == mesh_connectivity(two), "the keys of a flipbook share one plan");
    RoundShape shape = planned(one, RoundKind::kCreature);
    check(shape.changes(0), "a limb with four sides is round");
    Mesh a, b;
    shape.emit(0, one, a);
    const RoundPart p{&two};
    shape.pose({&p, 1});
    shape.emit(0, two, b);
    bool same = a.vertex_count() == b.vertex_count() && a.tris.size() == b.tris.size() && a.uv == b.uv;
    for (size_t i = 0; same && i < a.tris.size(); ++i) same = a.tris[i].i0 == b.tris[i].i0 && a.tris[i].i1 == b.tris[i].i1 && a.tris[i].i2 == b.tris[i].i2;
    check(same, "both keys have the same triangles");
    const Mesh* all[] = {&b};
    check(open_edges(all) == 0, "the second key is closed");
}

// A mark on an arcade triangle finds its place on the round one.
void marks_follow() {
    const Mesh source = drum(6, 1.0f, 2.0f);
    const RoundShape shape = planned(source, RoundKind::kProp);
    Mesh out;
    RoundMap map;
    shape.emit(0, source, out, &map);
    float worst = 0.0f;
    for (uint32_t t = 0; t < source.tris.size(); ++t)
        for (const auto& w : {std::array<float, 3>{0.34f, 0.33f, 0.33f}, {0.8f, 0.1f, 0.1f}, {0.05f, 0.05f, 0.9f}, {0.5f, 0.5f, 0.0f}}) {
            float in[3];
            const uint32_t r = map.find(t, w.data(), in);
            check(r < out.tris.size(), "the mark is on a triangle");
            if (r >= out.tris.size()) continue;
            const MeshTri &s = source.tris[t], &o = out.tris[r];
            float p[3], q[3];
            for (int k = 0; k < 3; ++k) {
                p[k] = source.pos[3 * s.i0 + k] * w[0] + source.pos[3 * s.i1 + k] * w[1] + source.pos[3 * s.i2 + k] * w[2];
                q[k] = out.pos[3 * o.i0 + k] * in[0] + out.pos[3 * o.i1 + k] * in[1] + out.pos[3 * o.i2 + k] * in[2];
            }
            worst = std::max(worst, std::hypot(p[0] - q[0], p[1] - q[1], p[2] - q[2]));
        }
    check(worst < 0.20f, "the mark is where it was, moved out with the surface");
}

// Baked light that changes from plate to plate is even in the corners the plates share.
void baked_light_is_even() {
    Mesh source = drum(8, 1.0f, 2.0f, 0, 8, false);
    source.mesh_type = 7;
    std::vector<float> light;
    const auto level = [](size_t tri, int channel) { return 0.2f + 0.1f * static_cast<float>(tri / 2 % 4) + 0.05f * static_cast<float>(channel); };
    for (size_t t = 0; t < source.tris.size(); ++t) {
        source.tris[t].lightmap = static_cast<int32_t>(t / 2);        // one light map per side of the drum
        for (int k = 0; k < 9; ++k) light.push_back(level(t, k % 3));
    }
    RoundPart p;
    p.mesh = &source; p.light = light.data();
    RoundShape shape;
    shape.plan({&p, 1}, RoundKind::kWorld);
    Mesh out;
    shape.emit(0, source, out);
    check(out.gain.size() == out.vertex_count(), "every vertex says what its light map is multiplied with");
    std::map<Key, std::array<float, 2>> range;                         // of the red light that arrives at each place
    for (const MeshTri& t : out.tris)
        for (uint32_t v : {t.i0, t.i1, t.i2}) {
            const float gain = std::exp2((static_cast<float>(out.gain[v] & 255u) - 128.0f) / 64.0f);
            const float lit = level(static_cast<size_t>(t.lightmap) * 2, 0) * gain;
            auto [it, fresh] = range.try_emplace(key(&out.pos[3 * v]), std::array<float, 2>{lit, lit});
            if (!fresh) { it->second[0] = std::min(it->second[0], lit); it->second[1] = std::max(it->second[1], lit); }
        }
    float worst = 1.0f;
    for (const auto& [place, r] : range) worst = std::max(worst, r[1] / r[0]);
    check(worst < 1.12f, "no jump of the baked light at the edges of a round thing");
    p.light = nullptr;
    shape.plan({&p, 1}, RoundKind::kWorld);
    shape.emit(0, source, out);
    check(out.gain.empty(), "without light maps nothing is multiplied");
}

void nothing_to_do() {
    Mesh empty;
    const RoundShape none = planned(empty, RoundKind::kProp);
    check(!none.changes(0), "an empty mesh stays empty");
    RoundShape no_parts;
    no_parts.plan({}, RoundKind::kWorld);
    check(!no_parts.changes(0), "no parts, no change");
}

} // namespace

int main() {
    barrel_becomes_round();
    lids_keep_their_boards();
    sloppy_lids_fit();
    sloppy_seams_stay_shut();
    spikes_stay_pointed();
    edges_stay_sharp();
    halves_fit_together();
    touching_corner_holds();
    shared_outline_is_straight();
    keys_blend();
    marks_follow();
    baked_light_is_even();
    nothing_to_do();
    if (failures) { std::fprintf(stderr, "%d checks failed\n", failures); return 1; }
    std::puts("round shapes: all checks passed");
    return 0;
}
