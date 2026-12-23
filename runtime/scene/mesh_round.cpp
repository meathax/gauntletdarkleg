// Round shapes from the arcade's low-polygon meshes. See mesh_round.h.
#include "mesh_round.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace gdl::scene {

namespace {
using V3 = RoundShape::V3;
constexpr float kDegrees = 57.29578f;

V3 add(const V3& a, const V3& b) { return {a[0] + b[0], a[1] + b[1], a[2] + b[2]}; }
V3 sub(const V3& a, const V3& b) { return {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; }
V3 mul(const V3& a, float s) { return {a[0] * s, a[1] * s, a[2] * s}; }
V3 mix(const V3& a, const V3& b, float t) { return {a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t, a[2] + (b[2] - a[2]) * t}; }
float dot(const V3& a, const V3& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
V3 cross(const V3& a, const V3& b) { return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]}; }
float length(const V3& a) { return std::sqrt(dot(a, a)); }
V3 unit(const V3& a) { const float l = length(a); return l > 1e-12f ? mul(a, 1.0f / l) : V3{0, 0, 0}; }
float angle_of(float cosine) { return std::acos(std::clamp(cosine, -1.0f, 1.0f)) * kDegrees; }

uint32_t table_size(size_t entries) {
    uint32_t n = 16;
    while (n < entries * 2) n <<= 1;
    return n;
}
uint64_t scramble(uint64_t k) {
    k ^= k >> 33; k *= 0xff51afd7ed558ccdull; k ^= k >> 33; k *= 0xc4ceb9fe1a85ec53ull; k ^= k >> 33;
    return k;
}
constexpr uint64_t kFree = ~0ull;

// Key -> number, for keys below kFree. Sized once for the number of keys that can come.
struct Numbers {
    std::vector<uint64_t> key;
    std::vector<uint32_t> value;
    uint32_t mask;
    explicit Numbers(size_t entries) : key(table_size(entries), kFree), value(key.size()), mask(static_cast<uint32_t>(key.size() - 1)) {}
    // The number of the key; a new key gets `fresh`.
    uint32_t get(uint64_t k, uint32_t fresh, bool& added) {
        uint32_t i = static_cast<uint32_t>(scramble(k)) & mask;
        while (key[i] != kFree && key[i] != k) i = (i + 1) & mask;
        added = key[i] == kFree;
        if (added) { key[i] = k; value[i] = fresh; }
        return value[i];
    }
};

struct Sets {                        // union-find
    std::vector<uint32_t> up;
    explicit Sets(size_t n) : up(n) { for (size_t i = 0; i < n; ++i) up[i] = static_cast<uint32_t>(i); }
    uint32_t root(uint32_t i) { while (up[i] != i) { up[i] = up[up[i]]; i = up[i]; } return i; }
    void join(uint32_t a, uint32_t b) { a = root(a); b = root(b); if (a != b) up[std::max(a, b)] = std::min(a, b); }
};

// What counts as round (degrees, world units; 1 unit is about 45 cm).
constexpr float kFlat = 2.5f;               // triangles of one facet
constexpr float kAnyFold = 12.0f;           // sloppy planes and gentle ground: always one surface
constexpr float kSoftFold = 22.0f;          // many-sided enough to be meant round at any size
constexpr float kRingFold = 50.0f;          // above it the facets must go round: a pyramid's four sides are no cone
constexpr float kRoundFold = 75.0f;         // hexagon 60, pentagon 72; a box has 90
constexpr float kCreatureFold = 100.0f;     // four-sided limbs
constexpr float kArchitecture = 4.5f;       // radius from which the few sides of a tower or a hall are its design
constexpr float kPropRadius = 10.0f;
constexpr float kWorldBulge = 0.30f;        // how far a wall may come out of its arcade plane
constexpr float kGround = 0.65f;            // normal.y from which people walk on it
constexpr float kSmallThing = 5.0f;         // width up to which an up-facing round thing is an object, not ground
constexpr float kDarkLight = 0.04f;          // baked light below this is noise
constexpr float kMostGain = 3.0f;
constexpr float kSteepest = 45.0f;          // largest angle between an edge and its curve's tangent
constexpr float kTip = 0.53f;               // cosine: a corner whose facets all stand steeper than this (58 degrees) to its normal is a point
} // namespace

// For each vertex the first one at the same place (whole = false), or the first one equal in place and texture coordinates.
static void first_equal(const Mesh& mesh, bool whole, uint32_t* out) {
    const size_t n = mesh.vertex_count();
    const uint32_t buckets = table_size(n);
    std::vector<uint32_t> slot(buckets, 0xFFFFFFFFu);
    auto equal = [&](uint32_t a, uint32_t b) {
        const float *p = &mesh.pos[3 * a], *q = &mesh.pos[3 * b];
        if (p[0] != q[0] || p[1] != q[1] || p[2] != q[2]) return false;
        return !whole || (mesh.uv[2 * a] == mesh.uv[2 * b] && mesh.uv[2 * a + 1] == mesh.uv[2 * b + 1] && mesh.uv2[2 * a] == mesh.uv2[2 * b] &&
                          mesh.uv2[2 * a + 1] == mesh.uv2[2 * b + 1] && mesh.vflags[a] == mesh.vflags[b]);
    };
    for (uint32_t i = 0; i < n; ++i) {
        const float p[3] = {mesh.pos[3 * i] + 0.0f, mesh.pos[3 * i + 1] + 0.0f, mesh.pos[3 * i + 2] + 0.0f};      // -0 and 0 are one place
        uint32_t u[3];
        std::memcpy(u, p, sizeof u);
        uint32_t at = static_cast<uint32_t>(scramble(static_cast<uint64_t>(u[0]) << 32 ^ static_cast<uint64_t>(u[1]) << 13 ^ u[2])) & (buckets - 1);
        while (slot[at] != 0xFFFFFFFFu && !equal(slot[at], i)) at = (at + 1) & (buckets - 1);
        if (slot[at] == 0xFFFFFFFFu) slot[at] = i;
        out[i] = slot[at];
    }
}

uint64_t mesh_connectivity(const Mesh& mesh) {
    const size_t n = mesh.vertex_count();
    uint64_t h = 1469598103934665603ull ^ n;
    std::vector<uint32_t> id(n);
    for (const bool whole : {false, true}) {
        first_equal(mesh, whole, id.data());
        for (uint32_t i : id) h = (h ^ i) * 1099511628211ull;
    }
    for (const MeshTri& t : mesh.tris) {
        h = (h ^ (static_cast<uint64_t>(t.i0) << 42 | static_cast<uint64_t>(t.i1) << 21 | t.i2)) * 1099511628211ull;
        h = (h ^ (static_cast<uint64_t>(t.cull) << 1 | t.sign)) * 1099511628211ull;
    }
    return h;
}

uint32_t RoundMap::find(uint32_t tri, const float weight[3], float out[3]) const {
    uint32_t best = first[tri];
    float best_low = -1e30f;
    for (uint32_t i = first[tri]; i < first[tri + 1]; ++i) {
        const std::array<float, 6>& c = weights[i];
        const float x1 = c[2] - c[0], y1 = c[3] - c[1], x2 = c[4] - c[0], y2 = c[5] - c[1];
        const float det = x1 * y2 - x2 * y1;
        if (std::fabs(det) < 1e-9f) continue;
        const float px = weight[1] - c[0], py = weight[2] - c[1];
        const float b1 = (px * y2 - x2 * py) / det, b2 = (x1 * py - px * y1) / det, b0 = 1.0f - b1 - b2;
        const float low = std::min({b0, b1, b2});
        if (low > best_low) { best_low = low; best = i; out[0] = b0; out[1] = b1; out[2] = b2; }
        if (low >= 0.0f) break;
    }
    if (best_low < 0.0f) {           // on the border, or outside by rounding
        float sum = 0.0f;
        for (int k = 0; k < 3; ++k) { out[k] = best_low > -1e30f ? std::max(out[k], 0.0f) : weight[k]; sum += out[k]; }
        for (int k = 0; k < 3; ++k) out[k] /= sum > 0.0f ? sum : 1.0f;
    }
    return best;
}

void RoundShape::plan(std::span<const RoundPart> parts, RoundKind kind) {
    kind_ = kind;
    stats_ = {};
    weld(parts);
    same_.resize(first_vertex_.back());
    for (size_t i = 0; i < parts.size(); ++i) if (parts[i].mesh->vertex_count()) first_equal(*parts[i].mesh, true, &same_[first_vertex_[i]]);
    link(parts);
    orient();
    measure();
    find_facets();
    judge_folds();
    make_groups();
    set_normals();
    sharpen_tips();
    set_shades(parts);
    set_curves();
    hold_edges();
    lock_touching();
    set_curves();
    set_cuts();
    set_lights(parts);
    mark_parts(parts.size());
}

void RoundShape::pose(std::span<const RoundPart> parts) {
    place(parts);
    for (size_t i = 0; i < corner_.size(); ++i) corner_[i] = pos_[origin_[i]];
    measure();
    set_normals();
    set_shades(parts);
    set_curves();
}

void RoundShape::place(std::span<const RoundPart> parts) {
    size_t n = 0;
    for (const RoundPart& p : parts) n += p.mesh->vertex_count();
    pos_.resize(n);
    size_t at = 0;
    for (const RoundPart& p : parts) {
        const std::vector<float>& s = p.mesh->pos;
        for (size_t i = 0, e = p.mesh->vertex_count(); i < e; ++i, ++at) {
            const float x = s[3 * i], y = s[3 * i + 1], z = s[3 * i + 2];
            if (const float* m = p.world) for (int k = 0; k < 3; ++k) pos_[at][k] = m[k] * x + m[3 + k] * y + m[6 + k] * z + m[9 + k];
            else pos_[at] = {x + 0.0f, y + 0.0f, z + 0.0f};        // -0 and 0 are one place
        }
    }
}

void RoundShape::weld(std::span<const RoundPart> parts) {
    first_vertex_.assign(1, 0); first_tri_.assign(1, 0);
    has_world_.clear(); inverse_.clear();
    uint32_t nv = 0, nt = 0;
    bool moved = false;
    for (const RoundPart& p : parts) {
        nv += static_cast<uint32_t>(p.mesh->vertex_count()); nt += static_cast<uint32_t>(p.mesh->tris.size());
        first_vertex_.push_back(nv); first_tri_.push_back(nt);
        has_world_.push_back(p.world != nullptr);
        std::array<float, 12> inv{};
        if (const float* m = p.world) {
            moved = true;
            const V3 x{m[0], m[1], m[2]}, y{m[3], m[4], m[5]}, z{m[6], m[7], m[8]}, t{m[9], m[10], m[11]};
            const V3 yz = cross(y, z), zx = cross(z, x), xy = cross(x, y);
            const float det = dot(x, yz), d = std::fabs(det) > 1e-12f ? 1.0f / det : 0.0f;
            const V3 rows[3] = {mul(yz, d), mul(zx, d), mul(xy, d)};     // rows of the inverse
            for (int r = 0; r < 3; ++r) {
                for (int c = 0; c < 3; ++c) inv[3 * c + r] = rows[r][c];
                inv[9 + r] = -dot(rows[r], t);
            }
        }
        inverse_.push_back(inv);
    }
    place(parts);
    V3 lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
    for (const V3& p : pos_) for (int k = 0; k < 3; ++k) { lo[k] = std::min(lo[k], p[k]); hi[k] = std::max(hi[k], p[k]); }
    size_ = nv ? std::max({hi[0] - lo[0], hi[1] - lo[1], hi[2] - lo[2], 1e-3f}) : 1.0f;
    // Corners of different pieces differ in the last bits of their matrices. In a prop the lid may lie a hair off the rim (the red
    // barrel: 0.008 of 2.7): one piece all the same, or the rim turns round and the lid stays a hexagon. Creatures: equal is equal,
    // in every key alike.
    const float tolerance = moved ? 0.004f : kind_ == RoundKind::kProp ? std::min(0.012f, size_ * 0.004f) : 0.0f, cell = 0.03125f;
    weld_.resize(nv);
    corner_.clear(); origin_.clear();
    const uint32_t buckets = table_size(nv);
    std::vector<uint32_t> head(buckets, kNone), next;
    auto bucket = [&](int64_t x, int64_t y, int64_t z) {
        return static_cast<uint32_t>(scramble(static_cast<uint64_t>(x) * 0x9E3779B97F4A7C15ull ^ static_cast<uint64_t>(y) * 0xC2B2AE3D27D4EB4Full ^
                                              static_cast<uint64_t>(z) * 0x165667B19E3779F9ull)) & (buckets - 1);
    };
    for (uint32_t i = 0; i < nv; ++i) {
        const V3& p = pos_[i];
        int64_t a[3], b[3];
        for (int k = 0; k < 3; ++k) {
            a[k] = static_cast<int64_t>(std::floor((p[k] - tolerance) / cell)); b[k] = static_cast<int64_t>(std::floor((p[k] + tolerance) / cell));
        }
        uint32_t found = kNone;
        for (int64_t x = a[0]; x <= b[0] && found == kNone; ++x) for (int64_t y = a[1]; y <= b[1] && found == kNone; ++y)
            for (int64_t z = a[2]; z <= b[2] && found == kNone; ++z)
                for (uint32_t c = head[bucket(x, y, z)]; c != kNone; c = next[c]) {
                    const V3 d = sub(corner_[c], p);
                    if (tolerance > 0.0f ? dot(d, d) <= tolerance * tolerance : corner_[c] == p) { found = c; break; }
                }
        if (found == kNone) {
            found = static_cast<uint32_t>(corner_.size());
            corner_.push_back(p); origin_.push_back(i);
            uint32_t& h = head[bucket(static_cast<int64_t>(std::floor(p[0] / cell)), static_cast<int64_t>(std::floor(p[1] / cell)),
                                      static_cast<int64_t>(std::floor(p[2] / cell)))];
            next.push_back(h); h = found;
        }
        weld_[i] = found;
    }
}

uint32_t RoundShape::find_edge(uint32_t a, uint32_t b) const {
    if (a > b) std::swap(a, b);
    const uint64_t k = static_cast<uint64_t>(a) << 32 | b;
    const uint32_t mask = static_cast<uint32_t>(edge_keys_.size() - 1);
    for (uint32_t i = static_cast<uint32_t>(scramble(k)) & mask;; i = (i + 1) & mask) {
        if (edge_keys_[i] == k) return edge_slots_[i];
        if (edge_keys_[i] == kFree) return kNone;
    }
}

void RoundShape::link(std::span<const RoundPart> parts) {
    tris_.clear(); edges_.clear();
    tris_.reserve(first_tri_.back());
    const uint32_t size = table_size(static_cast<size_t>(first_tri_.back()) * 3 + 1);
    edge_keys_.assign(size, kFree); edge_slots_.assign(size, kNone);
    Numbers seen(first_tri_.back() + 1u);
    for (size_t part = 0; part < parts.size(); ++part) {
        const Mesh& m = *parts[part].mesh;
        for (size_t i = 0; i < m.tris.size(); ++i) {
            const MeshTri& s = m.tris[i];
            Tri t{};
            t.part = static_cast<uint32_t>(part);
            t.cull = s.cull != 0; t.sign = s.sign != 0;
            t.hard = parts[part].hard && parts[part].hard[i];
            t.shared = parts[part].shared;
            const uint32_t local[3] = {s.i0, s.i1, s.i2};
            for (int k = 0; k < 3; ++k) { t.v[k] = first_vertex_[part] + local[k]; t.w[k] = weld_[t.v[k]]; t.e[k] = kNone; t.group[k] = kNone; }
            const V3 n = cross(sub(corner_[t.w[1]], corner_[t.w[0]]), sub(corner_[t.w[2]], corner_[t.w[0]]));
            const float longest = std::max({length(sub(corner_[t.w[1]], corner_[t.w[0]])), length(sub(corner_[t.w[2]], corner_[t.w[1]])),
                                            length(sub(corner_[t.w[0]], corner_[t.w[2]]))});
            t.dead = t.w[0] == t.w[1] || t.w[1] == t.w[2] || t.w[2] == t.w[0] || length(n) < 1e-4f * longest * longest || longest < 1e-6f;
            const uint32_t id = static_cast<uint32_t>(tris_.size());
            if (!t.dead) {
                uint32_t o[3] = {t.w[0], t.w[1], t.w[2]};
                std::sort(o, o + 3);
                bool added = false;      // 21 bits a corner: more corners than that do not occur (a level has some ten thousand)
                const uint32_t first = seen.get(static_cast<uint64_t>(o[0] & 0x1FFFFF) << 42 | static_cast<uint64_t>(o[1] & 0x1FFFFF) << 21 | (o[2] & 0x1FFFFF), id, added);
                if (!added) t.twin = first;
                for (int k = 0; k < 3; ++k) {
                    uint32_t a = t.w[k], b = t.w[(k + 1) % 3];
                    if (a > b) std::swap(a, b);
                    const uint64_t key = static_cast<uint64_t>(a) << 32 | b;
                    uint32_t slot = static_cast<uint32_t>(scramble(key)) & (size - 1);
                    while (edge_keys_[slot] != kFree && edge_keys_[slot] != key) slot = (slot + 1) & (size - 1);
                    if (edge_keys_[slot] == kFree) {
                        edge_keys_[slot] = key; edge_slots_[slot] = static_cast<uint32_t>(edges_.size());
                        Edge e; e.a = a; e.b = b;
                        edges_.push_back(e);
                    }
                    t.e[k] = edge_slots_[slot];
                    if (t.twin != kNone) continue;
                    Edge& e = edges_[t.e[k]];
                    if (e.count == 0) { e.t0 = id; e.s0 = static_cast<uint8_t>(k); }
                    else if (e.count == 1) { e.t1 = id; e.s1 = static_cast<uint8_t>(k); }
                    ++e.count;
                }
            }
            tris_.push_back(t);
        }
    }
}

// Which side of each triangle is the front. Culled triangles say so themselves; the others follow their neighbours.
void RoundShape::orient() {
    std::vector<uint8_t> known(tris_.size(), 0);
    std::vector<uint32_t> queue;
    for (uint32_t i = 0; i < tris_.size(); ++i) {
        Tri& t = tris_[i];
        t.flip = !t.sign;
        if (t.cull || t.dead || t.twin != kNone) { known[i] = 1; if (!t.dead && t.twin == kNone) queue.push_back(i); }
    }
    size_t at = 0;
    uint32_t seed = 0;
    while (true) {
        for (; at < queue.size(); ++at) {
            const Tri& t = tris_[queue[at]];
            for (int k = 0; k < 3; ++k) {
                const Edge& e = edges_[t.e[k]];
                if (e.count != 2) continue;
                const uint32_t other = e.t0 == queue[at] ? e.t1 : e.t0;
                if (known[other]) continue;
                Tri& u = tris_[other];
                const int s = e.t0 == other ? e.s0 : e.s1;
                const bool mine = (t.w[k] < t.w[(k + 1) % 3]) != t.flip, raw = u.w[s] < u.w[(s + 1) % 3];
                u.flip = raw == mine;        // neighbours that face the same way run along their edge in opposite directions
                known[other] = 1;
                queue.push_back(other);
            }
        }
        while (seed < tris_.size() && known[seed]) ++seed;
        if (seed == tris_.size()) break;
        known[seed] = 1;
        queue.push_back(seed);
    }
}

void RoundShape::measure() {
    tri_normal_.resize(tris_.size()); tri_area_.resize(tris_.size());
    for (size_t i = 0; i < tris_.size(); ++i) {
        const Tri& t = tris_[i];
        const V3 n = cross(sub(corner_[t.w[1]], corner_[t.w[0]]), sub(corner_[t.w[2]], corner_[t.w[0]]));
        const float l = length(n);
        tri_area_[i] = 0.5f * l;
        tri_normal_[i] = l > 1e-12f ? mul(n, (t.flip ? -1.0f : 1.0f) / l) : V3{0, 0, 0};
    }
}

// Facets: triangles of one plane. Also the angle of every fold.
void RoundShape::find_facets() {
    Sets sets(tris_.size());
    for (Edge& e : edges_) {
        if (e.count != 2) continue;
        const Tri& t = tris_[e.t0];
        const Tri& u = tris_[e.t1];
        const bool along_t = (t.w[e.s0] < t.w[(e.s0 + 1) % 3]) != t.flip, along_u = (u.w[e.s1] < u.w[(e.s1 + 1) % 3]) != u.flip;
        if (along_t == along_u) continue;               // a front meets a back: a real edge
        const V3& n0 = tri_normal_[e.t0];
        const V3& n1 = tri_normal_[e.t1];
        e.fold = true;
        e.angle = angle_of(dot(n0, n1));
        const uint32_t opposite = u.w[(e.s1 + 2) % 3];
        e.convex = dot(n0, sub(corner_[opposite], corner_[e.a])) < 0.0f;
        if (e.angle <= kFlat) { e.smooth = true; sets.join(e.t0, e.t1); }
    }
    facets_ = 0;
    std::vector<uint32_t> number(tris_.size(), kNone);
    facet_area_.clear();
    for (uint32_t i = 0; i < tris_.size(); ++i) {
        if (tris_[i].dead || tris_[i].twin != kNone) continue;
        uint32_t& n = number[sets.root(i)];
        if (n == kNone) { n = facets_++; facet_area_.push_back(0.0f); }
        tris_[i].facet = n;
        facet_area_[n] += tri_area_[i];
    }
}

// Which folds belong to something round.
void RoundShape::judge_folds() {
    if (kind_ == RoundKind::kCreature) {
        for (Edge& e : edges_) if (e.fold && e.angle <= kCreatureFold) e.smooth = true;
        return;
    }
    // the folds around each facet
    std::vector<uint32_t> start(facets_ + 1u, 0), list;
    auto usable = [&](const Edge& e) { return e.fold && e.angle > kFlat && e.angle <= kRoundFold && tris_[e.t0].facet != tris_[e.t1].facet; };
    for (const Edge& e : edges_) if (usable(e)) { ++start[tris_[e.t0].facet + 1]; ++start[tris_[e.t1].facet + 1]; }
    for (uint32_t i = 0; i < facets_; ++i) start[i + 1] += start[i];
    list.resize(start.back());
    std::vector<uint32_t> fill(start.begin(), start.end() - 1);
    for (uint32_t i = 0; i < edges_.size(); ++i) if (usable(edges_[i])) { list[fill[tris_[edges_[i].t0].facet]++] = i; list[fill[tris_[edges_[i].t1].facet]++] = i; }
    auto beyond = [&](uint32_t edge, uint32_t facet) { const Edge& e = edges_[edge]; const uint32_t f = tris_[e.t0].facet; return f == facet ? tris_[e.t1].facet : f; };
    // The fold on the other side of the facet that carries the bend of this one on, or kNone.
    auto next_fold = [&](uint32_t edge, uint32_t facet) {
        const Edge& e = edges_[edge];
        const V3 along = unit(sub(corner_[e.b], corner_[e.a]));
        const uint32_t from = beyond(edge, facet);
        uint32_t best = kNone;
        float best_score = 0.0f;
        for (uint32_t i = start[facet]; i < start[facet + 1]; ++i) {
            const uint32_t other = list[i];
            if (other == edge || beyond(other, facet) == from) continue;
            const Edge& f = edges_[other];
            const float big = std::max(e.angle, f.angle), ratio = std::min(e.angle, f.angle) / big;
            if (f.convex != e.convex && big > 25.0f) continue;
            if (ratio < 0.4f && big > kAnyFold) continue;
            const float parallel = std::fabs(dot(along, unit(sub(corner_[f.b], corner_[f.a]))));
            const bool touch = f.a == e.a || f.a == e.b || f.b == e.a || f.b == e.b;
            if (parallel < (touch ? 0.45f : 0.64f)) continue;
            const float score = parallel * (0.5f + 0.5f * ratio);
            if (score > best_score) { best_score = score; best = other; }
        }
        return best;
    };
    // How far a facet reaches from the line of an edge.
    std::vector<float> reach_of(edges_.size(), -1.0f);
    std::vector<uint32_t> tri_start(facets_ + 1u, 0), tri_list;
    for (const Tri& t : tris_) if (t.facet != kNone) ++tri_start[t.facet + 1];
    for (uint32_t i = 0; i < facets_; ++i) tri_start[i + 1] += tri_start[i];
    tri_list.resize(tri_start.back());
    fill.assign(tri_start.begin(), tri_start.end() - 1);
    for (uint32_t i = 0; i < tris_.size(); ++i) if (tris_[i].facet != kNone) tri_list[fill[tris_[i].facet]++] = i;
    auto reach = [&](const Edge& e, uint32_t facet) {
        const V3 along = unit(sub(corner_[e.b], corner_[e.a]));
        float far2 = 0.0f;
        for (uint32_t i = tri_start[facet]; i < tri_start[facet + 1]; ++i) for (uint32_t w : tris_[tri_list[i]].w) {
            const V3 d = sub(corner_[w], corner_[e.a]);
            const float on = dot(d, along);
            far2 = std::max(far2, dot(d, d) - on * on);
        }
        return std::sqrt(std::max(far2, 0.0f));
    };
    const float limit = kind_ == RoundKind::kWorld ? kArchitecture : kPropRadius;
    for (uint32_t i = 0; i < edges_.size(); ++i) {
        Edge& e = edges_[i];
        if (!usable(e)) continue;
        ++stats_.folds;
        const uint32_t f0 = tris_[e.t0].facet, f1 = tris_[e.t1].facet;
        if ((tris_[e.t0].hard || tris_[e.t1].hard) && e.angle > kAnyFold) continue;
        if (e.angle <= kAnyFold) { e.smooth = true; continue; }
        const uint32_t n0 = next_fold(i, f0), n1 = next_fold(i, f1);
        if (n0 == kNone && n1 == kNone) continue;
        if (e.angle > kSoftFold) {
            const float radius = std::min(reach(e, f0), reach(e, f1)) / (2.0f * std::sin(e.angle * 0.5f / kDegrees));
            if (radius > limit) continue;
        }
        if (e.angle > kRingFold) {
            uint32_t at = i, facet = f0, folds = 1;
            bool closed = false;
            for (; folds < 8; ++folds) {
                at = next_fold(at, facet);
                if (at == kNone) break;
                if (at == i) { closed = true; break; }
                facet = beyond(at, facet);
            }
            if (closed && folds < 5) continue;
        }
        e.smooth = true;
    }
}

uint32_t RoundShape::group_at(uint32_t tri, uint32_t corner) const {
    const Tri& t = tris_[tri];
    for (int k = 0; k < 3; ++k) if (t.w[k] == corner) return t.group[k];
    return kNone;
}

// Corners of neighbouring triangles share a normal where the edge between them is smooth.
void RoundShape::make_groups() {
    Sets sets(tris_.size() * 3);
    for (const Edge& e : edges_) {
        if (!e.smooth || e.count != 2) continue;
        const Tri& t = tris_[e.t0];
        const Tri& u = tris_[e.t1];
        for (int end = 0; end < 2; ++end) {
            const uint32_t w = t.w[(e.s0 + end) % 3];
            const uint32_t other = u.w[e.s1] == w ? e.s1 : (e.s1 + 1u) % 3u;
            sets.join(e.t0 * 3 + (e.s0 + end) % 3, e.t1 * 3 + other);
        }
    }
    groups_ = 0;
    std::vector<uint32_t> number(tris_.size() * 3, kNone);
    for (uint32_t i = 0; i < tris_.size(); ++i) {
        Tri& t = tris_[i];
        if (t.dead || t.twin != kNone) continue;
        for (uint32_t k = 0; k < 3; ++k) {
            uint32_t& n = number[sets.root(i * 3 + k)];
            if (n == kNone) n = groups_++;
            t.group[k] = n;
        }
    }
    for (Tri& t : tris_) if (t.twin != kNone) for (uint32_t k = 0; k < 3; ++k) t.group[k] = group_at(t.twin, t.w[k]);
}

// The end of a spike, a roof or a post cut to a point: no facet there comes near to the normal they would share. It would point
// along the spike, and the long edges would leave the tip sideways: a pear. Each facet keeps its own normal at such a corner, so
// the edges run straight into it and the sides are round all the same.
void RoundShape::sharpen_tips() {
    if (kind_ == RoundKind::kCreature) return;
    std::vector<float> nearest(groups_, -1.0f);
    for (size_t i = 0; i < tris_.size(); ++i) {
        const Tri& t = tris_[i];
        if (t.facet == kNone) continue;
        for (const uint32_t g : t.group) nearest[g] = std::max(nearest[g], dot(group_normal_[g], tri_normal_[i]));
    }
    const uint32_t before = groups_;
    Numbers own(3 * tris_.size() + 1u);
    for (Tri& t : tris_) {
        if (t.facet == kNone) continue;
        for (uint32_t& g : t.group) {
            if (g >= before || nearest[g] > kTip) continue;
            bool added = false;
            const uint32_t split = own.get(static_cast<uint64_t>(g) << 32 | t.facet, groups_, added);
            if (added) ++groups_;
            g = split;
        }
    }
    if (groups_ == before) return;
    for (Tri& t : tris_) if (t.twin != kNone) for (uint32_t k = 0; k < 3; ++k) t.group[k] = group_at(t.twin, t.w[k]);
    set_normals();
}

// The normal of a group: every triangle counts with its angle at the corner and with the size of its facet, so a narrow
// bevel between two walls turns from one to the other and the walls stay flat.
void RoundShape::set_normals() {
    group_normal_.assign(groups_, V3{0, 0, 0});
    for (size_t i = 0; i < tris_.size(); ++i) {
        const Tri& t = tris_[i];
        if (t.facet == kNone) continue;
        const float weight = facet_area_[t.facet];
        for (int k = 0; k < 3; ++k) {
            const V3 a = unit(sub(corner_[t.w[(k + 1) % 3]], corner_[t.w[k]])), b = unit(sub(corner_[t.w[(k + 2) % 3]], corner_[t.w[k]]));
            const float angle = std::acos(std::clamp(dot(a, b), -1.0f, 1.0f));
            group_normal_[t.group[k]] = add(group_normal_[t.group[k]], mul(tri_normal_[i], weight * angle));
        }
    }
    for (V3& n : group_normal_) n = unit(n);
}

// The arcade baked the light of many models into their corners, face by face. On a smooth surface the faces that meet in a
// corner share the mean of it, or the old plates would show as patches of light.
void RoundShape::set_shades(std::span<const RoundPart> parts) {
    group_shade_.assign(groups_, 0.0f);
    std::vector<float> weight(groups_, 0.0f);
    for (size_t i = 0; i < tris_.size(); ++i) {
        const Tri& t = tris_[i];
        if (t.facet == kNone) continue;
        const std::vector<int16_t>& shade = parts[t.part].mesh->shade;
        for (int k = 0; k < 3; ++k) {
            const float s = shade[t.v[k] - first_vertex_[t.part]], w = tri_area_[i] + 1e-9f;
            if (s < 0.0f) { weight[t.group[k]] = -1e30f; continue; }          // lit some other way
            group_shade_[t.group[k]] += s * w; weight[t.group[k]] += w;
        }
    }
    for (uint32_t g = 0; g < groups_; ++g) group_shade_[g] = weight[g] > 0.0f ? group_shade_[g] / weight[g] : -1.0f;
}

// The light maps of the level were baked plate by plate: a round pillar has a dark side next to a bright one, and floor tiles
// show their seams. On a smooth surface the triangles that meet in a corner agree on the mean of their light there; what each
// has to be multiplied with for that fades out over the triangle.
void RoundShape::set_lights(std::span<const RoundPart> parts) {
    light_id_.clear(); gain_.clear();
    size_t corners = 0;
    for (size_t p = 0; p < parts.size(); ++p) if (parts[p].light) corners += 3 * static_cast<size_t>(first_tri_[p + 1] - first_tri_[p]);
    if (!corners) return;
    struct Sum { V3 rgb{0, 0, 0}; float weight = 0.0f; };
    std::vector<Sum> own, all(2 * static_cast<size_t>(groups_));         // own: of one light map in one corner; all: the two sides of a group
    std::vector<uint32_t> side;
    Numbers numbers(corners + 1);
    light_id_.assign(3 * tris_.size(), kNone);
    for (size_t i = 0; i < tris_.size(); ++i) {
        const Tri& t = tris_[i];
        const float* light = parts[t.part].light ? parts[t.part].light + 9 * (i - first_tri_[t.part]) : nullptr;
        const MeshTri& s = parts[t.part].mesh->tris[i - first_tri_[t.part]];
        if (!light || light[0] < 0.0f || t.dead) continue;
        const V3 &a = corner_[t.w[0]], &b = corner_[t.w[1]], &c = corner_[t.w[2]];
        const V3 n = cross(sub(b, a), sub(c, a));
        for (int k = 0; k < 3; ++k) {
            if (t.group[k] == kNone) continue;
            // the back of a sheet has a light of its own
            const uint32_t back = t.cull && (dot(n, group_normal_[t.group[k]]) < 0.0f) == t.sign ? 1u : 0u;
            bool added = false;
            const uint64_t key = static_cast<uint64_t>(first_vertex_[t.part] + same_[t.v[k]]) << 40 | static_cast<uint64_t>(t.group[k] & 0xFFFFFFu) << 16 | back << 15 | (static_cast<uint32_t>(s.lightmap + 1) & 0x7FFFu);
            const uint32_t id = numbers.get(key, static_cast<uint32_t>(own.size()), added);
            if (added) { own.emplace_back(); side.push_back(2 * t.group[k] + back); }
            light_id_[3 * i + k] = id;
            const float w = tri_area_[i] + 1e-9f;
            for (Sum* to : {&own[id], &all[2 * t.group[k] + back]}) { for (int j = 0; j < 3; ++j) to->rgb[j] += light[3 * k + j] * w; to->weight += w; }
        }
    }
    gain_.resize(own.size());
    for (size_t i = 0; i < own.size(); ++i)
        for (int k = 0; k < 3; ++k) {
            const float mean = all[side[i]].rgb[k] / all[side[i]].weight, mine = own[i].rgb[k] / own[i].weight;
            gain_[i][k] = std::clamp((mean + kDarkLight) / (mine + kDarkLight), 1.0f / kMostGain, kMostGain);
        }
}

uint32_t pack_gain(const float rgb[3]) {
    uint32_t out = 0;
    for (int k = 0; k < 3; ++k) out |= static_cast<uint32_t>(std::clamp(std::lround(128.0f + 64.0f * std::log2(std::max(rgb[k], 0.01f))), 0l, 255l)) << (8 * k);
    return out;
}

// The curve that stands for an edge: a cubic whose tangents lie in the surface at both ends, exact for a circle.
void RoundShape::curve(Edge& e) const {
    const V3& p = corner_[e.a];
    const V3& q = corner_[e.b];
    const V3 d = sub(q, p);
    e.ca = mix(p, q, 1.0f / 3.0f); e.cb = mix(p, q, 2.0f / 3.0f);
    const float c = length(d);
    if (e.straight || e.count == 0 || e.count > 2 || c < 1e-6f) return;
    const V3 dir = mul(d, 1.0f / c);
    auto handle = [&](uint32_t corner, const V3& along, V3& out) {        // along: from this end to the other
        const uint32_t g0 = group_at(e.t0, corner), g1 = e.count == 2 ? group_at(e.t1, corner) : g0;
        if (g0 == kNone || g1 == kNone) return;
        const V3& n0 = group_normal_[g0];
        const V3& n1 = group_normal_[g1];
        V3 tangent = sub(along, mul(n0, dot(along, n0)));
        if (g0 != g1) {              // a real edge between two surfaces: it runs where their planes meet
            const V3 x = cross(n0, n1);
            if (dot(x, x) > 0.09f) tangent = mul(x, dot(x, along) < 0.0f ? -1.0f : 1.0f);
            else { const V3 m = unit(add(n0, n1)); tangent = sub(along, mul(m, dot(along, m))); }
        }
        tangent = unit(tangent);
        float cosine = dot(tangent, along);
        if (cosine < 0.35f) return;  // folded over: no sensible tangent
        const float steepest = std::cos(kSteepest / kDegrees);
        if (cosine < steepest) {     // turn it back towards the edge
            const V3 side = unit(sub(tangent, mul(along, cosine)));
            tangent = add(mul(along, steepest), mul(side, std::sqrt(1.0f - steepest * steepest)));
            cosine = steepest;
        }
        const float reach = 2.0f * c / (3.0f * (1.0f + cosine));
        for (int k = 0; k < 3; ++k) out[k] = corner_[corner][k] + tangent[k] * reach;
    };
    handle(e.a, dir, e.ca);
    handle(e.b, mul(dir, -1.0f), e.cb);
}

void RoundShape::set_curves() { for (Edge& e : edges_) curve(e); }

// Edges that must stay where the arcade has them: outlines of pieces drawn in several places, ground people walk on (feet
// must not sink or float) and walls that would come out so far that torches and pictures on them disappear.
void RoundShape::hold_edges() {
    std::vector<uint8_t> ground;
    if (kind_ == RoundKind::kWorld) {
        // connected round things: a mushroom's cap faces up as well, but nobody walks on it
        Sets sets(tris_.size());
        for (const Edge& e : edges_) if (e.smooth && e.count == 2) sets.join(e.t0, e.t1);
        struct Box { float x0 = 1e30f, x1 = -1e30f, z0 = 1e30f, z1 = -1e30f; };
        std::vector<Box> box(tris_.size());
        for (uint32_t i = 0; i < tris_.size(); ++i) {
            if (tris_[i].facet == kNone) continue;
            Box& b = box[sets.root(i)];
            for (uint32_t w : tris_[i].w) { const V3& p = corner_[w]; b.x0 = std::min(b.x0, p[0]); b.x1 = std::max(b.x1, p[0]); b.z0 = std::min(b.z0, p[2]); b.z1 = std::max(b.z1, p[2]); }
        }
        ground.assign(tris_.size(), 0);
        for (uint32_t i = 0; i < tris_.size(); ++i) {
            if (tris_[i].facet == kNone || tri_normal_[i][1] < kGround) continue;
            const Box& b = box[sets.root(i)];
            ground[i] = std::max(b.x1 - b.x0, b.z1 - b.z0) > kSmallThing;
        }
    }
    for (Edge& e : edges_) {
        if (e.count == 0 || e.count > 2) { e.straight = true; continue; }
        const bool open = e.count == 1;
        if (open ? tris_[e.t0].shared : tris_[e.t0].part != tris_[e.t1].part && (tris_[e.t0].shared || tris_[e.t1].shared)) { e.straight = true; continue; }
        if (kind_ != RoundKind::kWorld) continue;
        const V3 off_a = sub(e.ca, mix(corner_[e.a], corner_[e.b], 1.0f / 3.0f)), off_b = sub(e.cb, mix(corner_[e.a], corner_[e.b], 2.0f / 3.0f));
        if (0.375f * (length(off_a) + length(off_b)) > kWorldBulge) { e.straight = true; continue; }
        for (uint32_t t : {e.t0, e.t1}) {
            if (t == kNone || !ground[t]) continue;
            const V3& n = tri_normal_[t];
            if (std::fabs(dot(off_a, n)) > 0.01f || std::fabs(dot(off_b, n)) > 0.01f) { e.straight = true; break; }
        }
    }
}

// An edge with the corner of another triangle on it (one long edge against two short ones) has no single partner to bend
// with: it stays straight, and so do the short ones on it.
void RoundShape::lock_touching() {
    if (corner_.empty() || edges_.empty()) return;
    double sum = 0.0;
    for (const Edge& e : edges_) sum += length(sub(corner_[e.b], corner_[e.a]));
    const float cell = std::max(static_cast<float>(sum / static_cast<double>(edges_.size())), 1e-3f), near_by = kind_ == RoundKind::kWorld ? 0.02f : std::min(0.01f, size_ * 0.004f);
    const uint32_t buckets = table_size(corner_.size());
    std::vector<uint32_t> head(buckets, kNone), next(corner_.size());
    auto bucket = [&](int64_t x, int64_t y, int64_t z) {
        return static_cast<uint32_t>(scramble(static_cast<uint64_t>(x) * 0x9E3779B97F4A7C15ull ^ static_cast<uint64_t>(y) * 0xC2B2AE3D27D4EB4Full ^
                                              static_cast<uint64_t>(z) * 0x165667B19E3779F9ull)) & (buckets - 1);
    };
    auto cell_of = [&](float v) { return static_cast<int64_t>(std::floor(v / cell)); };
    for (uint32_t i = 0; i < corner_.size(); ++i) {
        uint32_t& h = head[bucket(cell_of(corner_[i][0]), cell_of(corner_[i][1]), cell_of(corner_[i][2]))];
        next[i] = h; h = i;
    }
    // A seam whose two sides lie a hair apart: two edges to the topology, and each would bend its own way and open a gap. Straight, both
    // stay as close as the arcade has them, in every key of a creature.
    {
        const float seam = kind_ == RoundKind::kWorld ? near_by : std::min(0.02f, size_ * 0.008f);
        Sets near_corner(corner_.size());
        for (uint32_t i = 0; i < corner_.size(); ++i) {
            const V3& p = corner_[i];
            for (int64_t x = cell_of(p[0] - seam); x <= cell_of(p[0] + seam); ++x) for (int64_t y = cell_of(p[1] - seam); y <= cell_of(p[1] + seam); ++y)
                for (int64_t z = cell_of(p[2] - seam); z <= cell_of(p[2] + seam); ++z)
                    for (uint32_t c = head[bucket(x, y, z)]; c != kNone; c = next[c]) {
                        if (c >= i) continue;
                        const V3 off = sub(corner_[c], p);
                        if (dot(off, off) < seam * seam) near_corner.join(c, i);
                    }
        }
        bool added = false;
        Numbers seams(edges_.size() + 1u);
        for (uint32_t i = 0; i < edges_.size(); ++i) {
            const uint64_t a = near_corner.root(edges_[i].a), b = near_corner.root(edges_[i].b);
            const uint32_t first = seams.get(std::min(a, b) << 32 | std::max(a, b), i, added);
            if (!added) edges_[i].straight = edges_[first].straight = true;
        }
    }
    std::vector<std::pair<float, uint32_t>> on;
    for (uint32_t i = 0; i < edges_.size(); ++i) {
        const uint32_t ea = edges_[i].a, eb = edges_[i].b;
        const V3 p = corner_[ea], d = sub(corner_[eb], p);
        const float len2 = dot(d, d);
        if (len2 < 1e-10f) continue;
        on.clear();
        // walk along the edge; the box of each step covers the cells it can touch
        const int steps = std::clamp(static_cast<int>(std::ceil(std::sqrt(len2) / cell)), 1, 256);
        int64_t last[6] = {1, 0, 0, 0, 0, 0};
        for (int s = 0; s < steps; ++s) {
            const V3 u = add(p, mul(d, static_cast<float>(s) / static_cast<float>(steps))), w = add(p, mul(d, static_cast<float>(s + 1) / static_cast<float>(steps)));
            int64_t r[6];
            for (int k = 0; k < 3; ++k) { r[k] = cell_of(std::min(u[k], w[k]) - near_by); r[3 + k] = cell_of(std::max(u[k], w[k]) + near_by); }
            if (std::equal(r, r + 6, last)) continue;
            std::copy(r, r + 6, last);
            for (int64_t x = r[0]; x <= r[3]; ++x) for (int64_t y = r[1]; y <= r[4]; ++y) for (int64_t z = r[2]; z <= r[5]; ++z)
                for (uint32_t c = head[bucket(x, y, z)]; c != kNone; c = next[c]) {
                    if (c == ea || c == eb) continue;
                    const V3 v = sub(corner_[c], p);
                    const float t = dot(v, d) / len2;
                    if (t <= 0.0f || t >= 1.0f) continue;
                    const V3 off = sub(v, mul(d, t));
                    if (dot(off, off) < near_by * near_by) on.push_back({t, c});
                }
        }
        if (on.empty()) continue;
        std::sort(on.begin(), on.end());
        on.erase(std::unique(on.begin(), on.end()), on.end());
        edges_[i].straight = true;
        uint32_t from = ea;
        for (size_t k = 0; k <= on.size(); ++k) {
            const uint32_t to = k < on.size() ? on[k].second : eb;
            if (const uint32_t e = find_edge(from, to); e != kNone) edges_[e].straight = true;
            from = to;
        }
    }
}

void RoundShape::set_cuts() {
    for (Edge& e : edges_) {
        const V3 d = sub(corner_[e.b], corner_[e.a]);
        const float c = length(d);
        e.cuts = 1;
        if (e.straight || c < 1e-6f) { ++stats_.locked; continue; }
        const V3 dir = mul(d, 1.0f / c);
        const float turn = angle_of(dot(unit(sub(e.ca, corner_[e.a])), dir)) + angle_of(dot(unit(sub(corner_[e.b], e.cb)), dir));
        if (kind_ == RoundKind::kCreature) {
            // Limbs bend: an edge that is straight in this pose may be curved in the next. Every edge on a smooth surface is cut.
            const bool soft = e.smooth || turn > 2.0f;
            if (soft && c > size_ * 0.02f) e.cuts = turn > 50.0f && c > size_ * 0.12f ? 3 : 2;
        } else {
            const float out = 0.375f * (length(sub(e.ca, mix(corner_[e.a], corner_[e.b], 1.0f / 3.0f))) + length(sub(e.cb, mix(corner_[e.a], corner_[e.b], 2.0f / 3.0f))));
            if (turn > 4.0f && out > 0.003f) e.cuts = static_cast<uint8_t>(std::clamp(static_cast<int>(std::ceil(turn / 15.0f - 0.02f)), 2, out < 0.012f ? 2 : 6));
        }
        if (e.cuts > 1) ++stats_.curved;
    }
    for (const Edge& e : edges_) if (e.count == 1) stats_.open_pieces += e.cuts;
}

void RoundShape::mark_parts(size_t parts) {
    const auto uneven = [](const V3& gain) { return std::fabs(gain[0] - 1.0f) > 0.04f || std::fabs(gain[1] - 1.0f) > 0.04f || std::fabs(gain[2] - 1.0f) > 0.04f; };
    part_changed_.assign(parts, 0);
    for (const Edge& e : edges_) if (e.smooth && e.angle > kFlat) ++stats_.smooth;
    stats_.triangles = static_cast<uint32_t>(tris_.size()); stats_.edges = static_cast<uint32_t>(edges_.size());
    for (size_t i = 0; i < tris_.size(); ++i) {
        const Tri& t = tris_[i];
        if (t.dead || part_changed_[t.part]) continue;
        const V3& n = tri_normal_[t.twin != kNone ? t.twin : i];
        for (int k = 0; k < 3; ++k)
            if ((!light_id_.empty() && light_id_[3 * i + k] != kNone && uneven(gain_[light_id_[3 * i + k]])) || (t.e[k] != kNone && edges_[t.e[k]].cuts > 1) || (t.group[k] != kNone && dot(group_normal_[t.group[k]], n) < 0.9995f)) { part_changed_[t.part] = 1; break; }
    }
}

V3 RoundShape::edge_point(const Edge& e, float t) const {
    const V3& p = corner_[e.a];
    const V3& q = corner_[e.b];
    const float s = 1.0f - t, a = s * s * s, b = 3.0f * s * s * t, c = 3.0f * s * t * t, d = t * t * t;
    V3 r;
    for (int k = 0; k < 3; ++k) r[k] = p[k] * a + e.ca[k] * b + e.cb[k] * c + q[k] * d;
    return r;
}

V3 RoundShape::patch_point(const Tri& t, float w0, float w1, float w2) const {
    const V3& p0 = corner_[t.w[0]];
    const V3& p1 = corner_[t.w[1]];
    const V3& p2 = corner_[t.w[2]];
    // the six control points on the edges, each next to the corner it is named after first
    auto near_corner = [&](int side, bool start) -> const V3& {
        const Edge& e = edges_[t.e[side]];
        return (t.w[side] == e.a) == start ? e.ca : e.cb;
    };
    const V3 &c01 = near_corner(0, true), &c10 = near_corner(0, false), &c12 = near_corner(1, true), &c21 = near_corner(1, false),
             &c20 = near_corner(2, true), &c02 = near_corner(2, false);
    V3 r;
    for (int k = 0; k < 3; ++k) {
        const float mean = (c01[k] + c10[k] + c12[k] + c21[k] + c20[k] + c02[k]) / 6.0f, flat = (p0[k] + p1[k] + p2[k]) / 3.0f;
        const float mid = mean + (mean - flat) * 0.5f;
        r[k] = p0[k] * w0 * w0 * w0 + p1[k] * w1 * w1 * w1 + p2[k] * w2 * w2 * w2 +
               3.0f * (c01[k] * w0 * w0 * w1 + c10[k] * w0 * w1 * w1 + c12[k] * w1 * w1 * w2 + c21[k] * w1 * w2 * w2 + c20[k] * w2 * w2 * w0 + c02[k] * w2 * w0 * w0) +
               6.0f * mid * w0 * w1 * w2;
    }
    return r;
}

void RoundShape::emit(size_t part, const Mesh& src, Mesh& out, RoundMap* map) const {
    out.path = src.path; out.mesh_type = src.mesh_type; out.complete = src.complete; out.notes = src.notes; out.strips = src.strips;
    out.two_texture_items = src.two_texture_items; out.model = src.model; out.lodrec = src.lodrec; out.model_base = src.model_base;
    out.lightmaps = src.lightmaps; out.cut_loops = src.cut_loops;
    out.pos.clear(); out.uv.clear(); out.uv2.clear(); out.nrm.clear(); out.shade.clear(); out.vflags.clear(); out.gain.clear(); out.tris.clear();
    const uint32_t t0 = first_tri_[part], t1 = first_tri_[part + 1], v0 = first_vertex_[part];
    size_t points = 0, triangles = 0;
    for (uint32_t i = t0; i < t1; ++i) {
        size_t n = 1;
        for (uint32_t e : tris_[i].e) if (e != kNone) n = std::max<size_t>(n, edges_[e].cuts);
        points += 3 + 3 * (n - 1); triangles += n * n;
    }
    const size_t expect = src.vertex_count() + triangles;
    out.pos.reserve(expect * 3); out.uv.reserve(expect * 2); out.uv2.reserve(expect * 2); out.nrm.reserve(expect * 3); out.shade.reserve(expect); out.vflags.reserve(expect);
    out.tris.reserve(triangles);
    if (map) { map->first.clear(); map->weights.clear(); map->first.reserve(t1 - t0 + 1); map->weights.reserve(triangles); }
    // Vertices are shared by what they are (corner and group, place on an edge), not by where they are: every pose of a
    // flipbook gets the same list.
    Numbers shared(points + 1);
    const std::array<float, 12>& inv = inverse_[part];
    const bool moved = has_world_[part] != 0;
    float shade[3] = {};                 // of the corners of the triangle at hand
    const uint32_t* light = nullptr;     // and their entries in gain_
    const bool gains = !light_id_.empty();
    auto add_vertex = [&](const V3& p, bool own, uint32_t vertex, const V3& n, const uint32_t v[3], const float w[3]) {
        if (own) out.pos.insert(out.pos.end(), &src.pos[3 * vertex], &src.pos[3 * vertex] + 3);
        else if (moved) for (int k = 0; k < 3; ++k) out.pos.push_back(inv[k] * p[0] + inv[3 + k] * p[1] + inv[6 + k] * p[2] + inv[9 + k]);
        else out.pos.insert(out.pos.end(), p.begin(), p.end());
        V3 m = n;
        if (moved) { for (int k = 0; k < 3; ++k) m[k] = inv[k] * n[0] + inv[3 + k] * n[1] + inv[6 + k] * n[2]; m = unit(m); }
        out.nrm.insert(out.nrm.end(), m.begin(), m.end());
        for (int k = 0; k < 2; ++k) {
            out.uv.push_back(src.uv[2 * v[0] + k] * w[0] + src.uv[2 * v[1] + k] * w[1] + src.uv[2 * v[2] + k] * w[2]);
            out.uv2.push_back(src.uv2[2 * v[0] + k] * w[0] + src.uv2[2 * v[1] + k] * w[1] + src.uv2[2 * v[2] + k] * w[2]);
        }
        out.shade.push_back(static_cast<int16_t>(std::lround(shade[0] * w[0] + shade[1] * w[1] + shade[2] * w[2])));
        out.vflags.push_back(src.vflags[v[0]] & src.vflags[v[1]] & src.vflags[v[2]]);
        if (gains) {
            V3 g{0, 0, 0};
            for (int k = 0; k < 3; ++k) g = add(g, mul(light[k] == kNone ? V3{1, 1, 1} : gain_[light[k]], w[k]));
            out.gain.push_back(pack_gain(g.data()));
        }
        return static_cast<uint32_t>(out.shade.size() - 1);
    };
    const V3 none{0, 0, 0};
    for (uint32_t i = t0; i < t1; ++i) {
        const Tri& t = tris_[i];
        const MeshTri& s = src.tris[i - t0];
        const uint32_t v[3] = {t.v[0] - v0, t.v[1] - v0, t.v[2] - v0};
        if (map) map->first.push_back(static_cast<uint32_t>(out.tris.size()));
        for (int k = 0; k < 3; ++k) shade[k] = t.group[k] != kNone && group_shade_[t.group[k]] >= 0.0f ? group_shade_[t.group[k]] : src.shade[v[k]];
        if (gains) light = &light_id_[3 * static_cast<size_t>(i)];
        uint32_t id[3];                  // the triangle's corners in the output
        for (int k = 0; k < 3; ++k) {
            bool added = false;
            const uint64_t key = gains && light[k] != kNone ? 1ull << 62 | light[k] : static_cast<uint64_t>(same_[t.v[k]]) << 32 | t.group[k];
            id[k] = shared.get(key == kFree ? kFree - 1 : key, static_cast<uint32_t>(out.shade.size()), added);
            float w[3] = {0, 0, 0};
            w[k] = 1.0f;
            // (a prop's corners that were joined over a hair's breadth meet in one point: no light shines through)
            if (added) add_vertex(corner_[t.w[k]], kind_ != RoundKind::kProp || moved, v[k], t.group[k] == kNone ? none : group_normal_[t.group[k]], v, w);
        }
        // bent: out of the plane of the arcade triangle (a floor cut round a pillar is not)
        bool bent = false;
        if (!t.dead) for (int k = 0; k < 3; ++k) bent |= t.group[k] != kNone && std::fabs(dot(group_normal_[t.group[k]], tri_normal_[i])) < 0.9994f;
        auto put = [&](uint32_t a, uint32_t b, uint32_t c, const float wa[2], const float wb[2], const float wc[2]) {
            if (a == b || b == c || c == a) return;
            MeshTri n = s;
            n.i0 = a; n.i1 = b; n.i2 = c; n.bent = bent;
            out.tris.push_back(n);
            if (map) map->weights.push_back({wa[0], wa[1], wb[0], wb[1], wc[0], wc[1]});
        };
        uint32_t cuts[3] = {1, 1, 1};
        for (int k = 0; k < 3; ++k) if (t.e[k] != kNone) cuts[k] = edges_[t.e[k]].cuts;
        const uint32_t most = std::max({cuts[0], cuts[1], cuts[2]});
        struct Point { uint32_t id; float w[2]; };
        const Point c0{id[0], {0, 0}}, c1{id[1], {1, 0}}, c2{id[2], {0, 1}};
        if (t.dead || most == 1) { put(id[0], id[1], id[2], c0.w, c1.w, c2.w); continue; }
        auto normal_at = [&](const float w[3]) {
            V3 n{0, 0, 0};
            for (int k = 0; k < 3; ++k) if (t.group[k] != kNone) n = add(n, mul(group_normal_[t.group[k]], w[k]));
            return unit(n);
        };
        // Point j of the pieces of side k, counted from corner k.
        auto on_side = [&](int k, uint32_t j) -> Point {
            const int l = (k + 1) % 3;
            const uint32_t n = cuts[k];
            float w[3] = {0, 0, 0};
            w[l] = static_cast<float>(j) / static_cast<float>(n); w[k] = 1.0f - w[l];
            Point p{0, {w[1], w[2]}};
            if (j == 0) { p.id = id[k]; return p; }
            if (j == n) { p.id = id[l]; return p; }
            const Edge& e = edges_[t.e[k]];
            const bool forward = t.w[k] == e.a;
            const uint32_t at = forward ? j : n - j;         // counted from the edge's own first corner: the same point from both sides
            const uint64_t from = std::min(id[k], id[l]), to = std::max(id[k], id[l]);
            const uint32_t step = id[k] < id[l] ? j : n - j;
            bool added = false;                              // 28 bits a vertex, 3 for the step; the top bit keeps clear of the corners
            p.id = shared.get(1ull << 63 | from << 35 | to << 7 | step, static_cast<uint32_t>(out.shade.size()), added);
            if (added) add_vertex(edge_point(e, static_cast<float>(at) / static_cast<float>(n)), false, 0, normal_at(w), v, w);
            return p;
        };
        // A flat piece with a round rim (the lid of a barrel): only the outermost row follows the rim, the rest stays where the arcade
        // has it, or the boards painted on it would bend all the way across.
        const uint32_t rows = most <= 2 ? 4 : most == 3 ? 6 : most;
        bool lid = !bent && kind_ != RoundKind::kCreature;
        for (int k = 0; k < 3 && lid; ++k) {
            if (cuts[k] == 1) continue;
            const Edge& e = edges_[t.e[k]];
            const V3 &a = corner_[t.w[k]], &b = corner_[t.w[(k + 1) % 3]];
            const V3 along = unit(sub(b, a)), to_tip = sub(corner_[t.w[(k + 2) % 3]], a), in = sub(to_tip, mul(along, dot(to_tip, along)));
            const float high = length(in), inward = high > 0.0f ? dot(sub(edge_point(e, 0.5f), mix(a, b, 0.5f)), in) / high : 0.0f;
            lid = std::fabs(inward) < 0.75f * high / static_cast<float>(rows) || inward < 0.0f;       // a hole's rim must not cross the next row
        }
        const int curved = (cuts[0] > 1) + (cuts[1] > 1) + (cuts[2] > 1);
        if (curved == 1 && !lid) {       // a fan from the opposite corner
            const int k = cuts[0] > 1 ? 0 : cuts[1] > 1 ? 1 : 2;
            const Point tip = k == 0 ? c2 : k == 1 ? c0 : c1;
            Point last = on_side(k, 0);
            for (uint32_t j = 1; j <= cuts[k]; ++j) { const Point p = on_side(k, j); put(last.id, p.id, tip.id, last.w, p.w, tip.w); last = p; }
            continue;
        }
        const int flat_side = cuts[0] == 1 ? 0 : cuts[1] == 1 ? 1 : cuts[2] == 1 ? 2 : -1;
        if (curved == 2 && !lid && cuts[(flat_side + 1) % 3] == cuts[(flat_side + 2) % 3]) {
            // rungs between the two curved sides, which meet in the corner opposite the straight one (the side of a barrel)
            const int up = (flat_side + 1) % 3, down = (flat_side + 2) % 3;      // up ends in that corner, down starts there
            const uint32_t n = cuts[up];
            Point l = on_side(up, 0), r = on_side(down, n);
            for (uint32_t j = 1; j <= n; ++j) {
                const Point l2 = on_side(up, j), r2 = on_side(down, n - j);
                put(r.id, l.id, l2.id, r.w, l.w, l2.w);
                if (j < n) put(r.id, l2.id, r2.id, r.w, l2.w, r2.w);
                l = l2; r = r2;
            }
            continue;
        }
        // a lattice as fine as the finest side; on the other sides its border points move to the nearest point of the edge
        const uint32_t n = lid ? rows : most;
        std::array<Point, 45> grid;      // up to 8 pieces a side
        auto at = [&](uint32_t x, uint32_t y) -> Point& { return grid[y * (n + 1) - y * (y - 1) / 2 + x]; };
        for (uint32_t y = 0; y <= n; ++y) for (uint32_t x = 0; x + y <= n; ++x) {
            auto snap = [&](uint32_t j, uint32_t m) { return (2 * j * m + n) / (2 * n); };
            if (y == 0) at(x, y) = on_side(0, snap(x, cuts[0]));
            else if (x + y == n) at(x, y) = on_side(1, snap(y, cuts[1]));
            else if (x == 0) at(x, y) = on_side(2, cuts[2] - snap(y, cuts[2]));
            else {
                const float w[3] = {static_cast<float>(n - x - y) / static_cast<float>(n), static_cast<float>(x) / static_cast<float>(n), static_cast<float>(y) / static_cast<float>(n)};
                Point p{0, {w[1], w[2]}};
                const V3 flat = add(add(mul(corner_[t.w[0]], w[0]), mul(corner_[t.w[1]], w[1])), mul(corner_[t.w[2]], w[2]));
                p.id = add_vertex(lid ? flat : patch_point(t, w[0], w[1], w[2]), false, 0, normal_at(w), v, w);
                at(x, y) = p;
            }
        }
        for (uint32_t y = 0; y < n; ++y) for (uint32_t x = 0; x + y < n; ++x) {
            const Point &a = at(x, y), &b = at(x + 1, y), &c = at(x, y + 1);
            put(a.id, b.id, c.id, a.w, b.w, c.w);
            if (x + y + 1 < n) { const Point& d = at(x + 1, y + 1); put(b.id, d.id, c.id, b.w, d.w, c.w); }
        }
    }
    if (map) map->first.push_back(static_cast<uint32_t>(out.tris.size()));
}

} // namespace gdl::scene
