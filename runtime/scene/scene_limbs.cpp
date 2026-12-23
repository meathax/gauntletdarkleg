// Dismemberment of qualifying deaths into the creature's real anatomical body parts. See scene_limbs.h.
#include "scene_capture.h"
#include "scene_geometry.h"
#include "gore_ground.h"
#include "destruction_sequence.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <deque>
#include <limits>
#include <memory>
#include <numeric>
#include <unordered_map>

namespace gdl::scene {

namespace {
constexpr size_t kMaxLimbs = 360;      // settled pieces stay on the floor until level change or oldest eviction
constexpr uint32_t kLimbNodeBase = 0xC0000000u;   // outside KSEG0: never a guest node

float rnd(uint32_t& s) {
    s ^= s << 13; s ^= s >> 17; s ^= s << 5;
    return static_cast<float>(s & 0xFFFFFFu) / 16777215.0f;
}
float len3(const float* v) { return std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); }

// first t > 0 with y0 + vy t - g t^2 / 2 = floor
float contact(float y0, float vy, float g, float floor) {
    const float disc = vy * vy + 2.0f * g * (y0 - floor);
    if (!(disc > 0.0f) || !(g > 0.0f)) return 0.0f;
    return std::max(0.0f, (vy + std::sqrt(disc)) / g);
}

void rodrigues_matrix(const float axis[3], float angle, float R[9]) {
    const float c = std::cos(angle), s = std::sin(angle), C = 1.0f - c;
    const float x = axis[0], y = axis[1], z = axis[2];
    R[0] = c + x * x * C; R[1] = x * y * C - z * s; R[2] = x * z * C + y * s;
    R[3] = y * x * C + z * s; R[4] = c + y * y * C; R[5] = y * z * C - x * s;
    R[6] = z * x * C - y * s; R[7] = z * y * C + x * s; R[8] = c + z * z * C;
}

void mul_mat3_vec(const float R[9], const float v[3], float out[3]) {
    out[0] = R[0] * v[0] + R[1] * v[1] + R[2] * v[2];
    out[1] = R[3] * v[0] + R[4] * v[1] + R[5] * v[2];
    out[2] = R[6] * v[0] + R[7] * v[1] + R[8] * v[2];
}

struct WeldedMesh {
    std::vector<uint32_t> v_pid;              // vertex index -> welded position id
    std::vector<std::array<float, 3>> pos;    // canonical 3D position per welded id
    float bmin[3] = {0, 0, 0}, bmax[3] = {0, 0, 0};
    float diag = 1.0f;
};

WeldedMesh weld_mesh_positions(const Mesh& mesh) {
    WeldedMesh w;
    const size_t nv = mesh.pos.size() / 3;
    w.v_pid.assign(nv, 0);
    if (nv == 0) return w;
    bool any = false;
    for (int a = 0; a < 3; ++a) { w.bmin[a] = 1e30f; w.bmax[a] = -1e30f; }
    for (size_t v = 0; v < nv; ++v) {
        const float x = mesh.pos[3 * v], y = mesh.pos[3 * v + 1], z = mesh.pos[3 * v + 2];
        if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) continue;
        w.bmin[0] = std::min(w.bmin[0], x); w.bmax[0] = std::max(w.bmax[0], x);
        w.bmin[1] = std::min(w.bmin[1], y); w.bmax[1] = std::max(w.bmax[1], y);
        w.bmin[2] = std::min(w.bmin[2], z); w.bmax[2] = std::max(w.bmax[2], z);
        any = true;
    }
    if (!any) {
        for (int a = 0; a < 3; ++a) w.bmin[a] = w.bmax[a] = 0.0f;
        w.pos.push_back({0.0f, 0.0f, 0.0f});
        return w;
    }
    const float dx = w.bmax[0] - w.bmin[0], dy = w.bmax[1] - w.bmin[1], dz = w.bmax[2] - w.bmin[2];
    w.diag = std::max(1.0e-4f, std::sqrt(dx * dx + dy * dy + dz * dz));
    const float eps = std::max(1.0e-5f, w.diag * 1.5e-3f);
    const float inv_eps = 1.0f / eps;

    struct Key {
        int32_t x, y, z;
        uint32_t v;
        bool operator<(const Key& o) const {
            if (x != o.x) return x < o.x;
            if (y != o.y) return y < o.y;
            return z < o.z;
        }
        bool same_pos(const Key& o) const { return x == o.x && y == o.y && z == o.z; }
    };
    std::vector<Key> keys;
    keys.reserve(nv);
    for (size_t v = 0; v < nv; ++v) {
        const float x = mesh.pos[3 * v], y = mesh.pos[3 * v + 1], z = mesh.pos[3 * v + 2];
        const bool ok = std::isfinite(x) && std::isfinite(y) && std::isfinite(z);
        const int32_t ix = ok ? static_cast<int32_t>(std::lround((x - w.bmin[0]) * inv_eps)) : 0;
        const int32_t iy = ok ? static_cast<int32_t>(std::lround((y - w.bmin[1]) * inv_eps)) : 0;
        const int32_t iz = ok ? static_cast<int32_t>(std::lround((z - w.bmin[2]) * inv_eps)) : 0;
        keys.push_back({ix, iy, iz, static_cast<uint32_t>(v)});
    }
    std::sort(keys.begin(), keys.end());
    w.pos.reserve(nv);
    for (size_t i = 0; i < keys.size();) {
        size_t j = i + 1;
        while (j < keys.size() && keys[j].same_pos(keys[i])) ++j;
        const uint32_t pid = static_cast<uint32_t>(w.pos.size());
        double sx = 0, sy = 0, sz = 0;
        size_t cnt = 0;
        for (size_t k = i; k < j; ++k) {
            const uint32_t vi = keys[k].v;
            w.v_pid[vi] = pid;
            const float x = mesh.pos[3 * vi], y = mesh.pos[3 * vi + 1], z = mesh.pos[3 * vi + 2];
            if (std::isfinite(x) && std::isfinite(y) && std::isfinite(z)) { sx += x; sy += y; sz += z; ++cnt; }
        }
        if (cnt) w.pos.push_back({static_cast<float>(sx / cnt), static_cast<float>(sy / cnt), static_cast<float>(sz / cnt)});
        else w.pos.push_back({0.0f, 0.0f, 0.0f});
        i = j;
    }
    return w;
}

uint64_t welded_edge_key(uint32_t a, uint32_t b) {
    return (static_cast<uint64_t>(std::min(a, b)) << 32) | std::max(a, b);
}

struct PartComp {
    std::vector<uint32_t> tris;
    std::vector<uint32_t> pids;
    float ctr[3] = {};
    float bmin[3] = {}, bmax[3] = {};
    float extent = 0.0f;
};

void refresh_comp(PartComp& c, const Mesh& mesh, const WeldedMesh& w, const std::vector<float>& tri_ctr) {
    c.pids.clear();
    c.pids.reserve(c.tris.size() * 3);
    double sum[3] = {};
    for (int a = 0; a < 3; ++a) { c.bmin[a] = 1e30f; c.bmax[a] = -1e30f; }
    for (uint32_t t : c.tris) {
        for (int a = 0; a < 3; ++a) sum[a] += tri_ctr[3 * t + a];
        const MeshTri& tr = mesh.tris[t];
        for (uint32_t vi : {tr.i0, tr.i1, tr.i2}) {
            const uint32_t p = w.v_pid[vi];
            c.pids.push_back(p);
            const auto& vp = w.pos[p];
            for (int a = 0; a < 3; ++a) { c.bmin[a] = std::min(c.bmin[a], vp[a]); c.bmax[a] = std::max(c.bmax[a], vp[a]); }
        }
    }
    std::sort(c.pids.begin(), c.pids.end());
    c.pids.erase(std::unique(c.pids.begin(), c.pids.end()), c.pids.end());
    if (!c.tris.empty()) {
        for (int a = 0; a < 3; ++a) c.ctr[a] = static_cast<float>(sum[a] / static_cast<double>(c.tris.size()));
        const float dx = c.bmax[0] - c.bmin[0], dy = c.bmax[1] - c.bmin[1], dz = c.bmax[2] - c.bmin[2];
        c.extent = std::sqrt(dx * dx + dy * dy + dz * dz);
    } else {
        for (int a = 0; a < 3; ++a) c.ctr[a] = c.bmin[a] = c.bmax[a] = 0.0f;
        c.extent = 0.0f;
    }
}

float comp_min_dist(const PartComp& a, const PartComp& b, const WeldedMesh& w) {
    // Fast AABB lower bound
    float box_d2 = 0.0f;
    for (int k = 0; k < 3; ++k) {
        if (a.bmax[k] < b.bmin[k]) { const float d = b.bmin[k] - a.bmax[k]; box_d2 += d * d; }
        else if (b.bmax[k] < a.bmin[k]) { const float d = a.bmin[k] - b.bmax[k]; box_d2 += d * d; }
    }
    if (a.pids.empty() || b.pids.empty()) return std::sqrt(box_d2);
    float best_d2 = std::numeric_limits<float>::infinity();
    for (uint32_t pa : a.pids) {
        const auto& va = w.pos[pa];
        for (uint32_t pb : b.pids) {
            if (pa == pb) return 0.0f;
            const auto& vb = w.pos[pb];
            const float dx = va[0] - vb[0], dy = va[1] - vb[1], dz = va[2] - vb[2];
            const float d2 = dx * dx + dy * dy + dz * dz;
            if (d2 < best_d2) best_d2 = d2;
        }
    }
    return std::sqrt(best_d2);
}

// Cleanly bisect one connected component along its longest principal axis at its narrowest anatomical pinch
// (minimum welded-edge cut in the middle third), then absorb any tiny disconnected sliver on the cut line.
bool bisect_comp(const PartComp& src, const Mesh& mesh, const WeldedMesh& w, const std::vector<float>& tri_ctr,
                 PartComp& out_a, PartComp& out_b) {
    const size_t n = src.tris.size();
    if (n < 2) return false;
    // Principal axis via covariance power iteration seeded by longest AABB axis
    float cov[6] = {};
    for (uint32_t t : src.tris) {
        const float dx = tri_ctr[3 * t] - src.ctr[0];
        const float dy = tri_ctr[3 * t + 1] - src.ctr[1];
        const float dz = tri_ctr[3 * t + 2] - src.ctr[2];
        cov[0] += dx * dx; cov[1] += dx * dy; cov[2] += dx * dz;
        cov[3] += dy * dy; cov[4] += dy * dz; cov[5] += dz * dz;
    }
    float ext[3] = {src.bmax[0] - src.bmin[0], src.bmax[1] - src.bmin[1], src.bmax[2] - src.bmin[2]};
    float ax[3] = {0, 0, 0};
    ax[(ext[1] >= ext[0] && ext[1] >= ext[2]) ? 1 : (ext[0] >= ext[2] ? 0 : 2)] = 1.0f;
    for (int iter = 0; iter < 10; ++iter) {
        float nx[3] = {
            cov[0] * ax[0] + cov[1] * ax[1] + cov[2] * ax[2],
            cov[1] * ax[0] + cov[3] * ax[1] + cov[4] * ax[2],
            cov[2] * ax[0] + cov[4] * ax[1] + cov[5] * ax[2]
        };
        const float l = len3(nx);
        if (l < 1e-8f) break;
        ax[0] = nx[0] / l; ax[1] = nx[1] / l; ax[2] = nx[2] / l;
    }

    struct Proj { float p; uint32_t local_idx; uint32_t tri; };
    std::vector<Proj> order;
    order.reserve(n);
    for (uint32_t i = 0; i < n; ++i) {
        const uint32_t t = src.tris[i];
        const float p = (tri_ctr[3 * t] - src.ctr[0]) * ax[0] +
                        (tri_ctr[3 * t + 1] - src.ctr[1]) * ax[1] +
                        (tri_ctr[3 * t + 2] - src.ctr[2]) * ax[2];
        order.push_back({p, i, t});
    }
    std::sort(order.begin(), order.end(), [](const Proj& a, const Proj& b) {
        return a.p != b.p ? a.p < b.p : a.tri < b.tri;
    });

    // Map local triangle index to sorted rank + build welded-edge adjacency inside src
    std::vector<uint32_t> rank_of(n, 0);
    for (uint32_t r = 0; r < n; ++r) rank_of[order[r].local_idx] = r;
    struct ERef { uint64_t key; uint32_t rank; };
    std::vector<ERef> edges;
    edges.reserve(n * 3);
    for (uint32_t r = 0; r < n; ++r) {
        const MeshTri& tr = mesh.tris[order[r].tri];
        const uint32_t p0 = w.v_pid[tr.i0], p1 = w.v_pid[tr.i1], p2 = w.v_pid[tr.i2];
        edges.push_back({welded_edge_key(p0, p1), r});
        edges.push_back({welded_edge_key(p1, p2), r});
        edges.push_back({welded_edge_key(p2, p0), r});
    }
    std::sort(edges.begin(), edges.end(), [](const ERef& a, const ERef& b) {
        return a.key != b.key ? a.key < b.key : a.rank < b.rank;
    });
    // Prefix-difference array of crossing welded edges for every cut position m in [1..n-1]
    std::vector<int> cross_diff(n + 1, 0);
    std::vector<std::vector<uint32_t>> adj(n);
    for (size_t i = 0; i < edges.size();) {
        size_t j = i + 1;
        while (j < edges.size() && edges[j].key == edges[i].key) ++j;
        if (j - i >= 2) {
            const uint32_t r_min = edges[i].rank, r_max = edges[j - 1].rank;
            if (r_min < r_max) {
                cross_diff[r_min + 1] += 1;
                cross_diff[r_max + 1] -= 1;
            }
            for (size_t a = i; a < j; ++a)
                for (size_t b = a + 1; b < j; ++b) {
                    const uint32_t ra = edges[a].rank, rb = edges[b].rank;
                    if (ra != rb) { adj[ra].push_back(rb); adj[rb].push_back(ra); }
                }
        }
        i = j;
    }
    std::vector<int> cross(n, 0);
    int acc = 0;
    for (size_t m = 1; m < n; ++m) { acc += cross_diff[m]; cross[m] = acc; }

    // Choose cut position in middle third [0.33 .. 0.67] minimizing crossing edges + mild balance preference
    const size_t lo = std::max<size_t>(1, n / 3);
    const size_t hi = std::min<size_t>(n - 1, std::max(lo, (n * 2 + 1) / 3));
    size_t best_m = n / 2;
    float best_cost = std::numeric_limits<float>::infinity();
    for (size_t m = lo; m <= hi; ++m) {
        const float frac = static_cast<float>(m) / static_cast<float>(n);
        const float bal = std::fabs(frac - 0.5f) * 2.0f; // 0 at exact half, ~0.34 at ends
        const float cost = static_cast<float>(cross[m]) + bal * bal * std::max(2.0f, static_cast<float>(n) * 0.08f);
        if (cost < best_cost) { best_cost = cost; best_m = m; }
    }

    std::vector<uint8_t> side(n, 0);
    for (size_t r = best_m; r < n; ++r) side[r] = 1;

    // Topological cleanup: if either side split into disconnected islands, flip tiny detached islands that touch the other side.
    for (uint8_t s = 0; s < 2; ++s) {
        std::vector<int> vis(n, -1);
        std::vector<std::vector<uint32_t>> islands;
        std::vector<uint32_t> q;
        for (uint32_t r = 0; r < n; ++r) {
            if (side[r] != s || vis[r] >= 0) continue;
            const int id = static_cast<int>(islands.size());
            islands.emplace_back();
            q.clear();
            q.push_back(r);
            vis[r] = id;
            for (size_t qi = 0; qi < q.size(); ++qi) {
                const uint32_t u = q[qi];
                islands.back().push_back(u);
                for (uint32_t v : adj[u])
                    if (side[v] == s && vis[v] < 0) { vis[v] = id; q.push_back(v); }
            }
        }
        if (islands.size() <= 1) continue;
        size_t main_id = 0;
        for (size_t k = 1; k < islands.size(); ++k)
            if (islands[k].size() > islands[main_id].size()) main_id = k;
        for (size_t k = 0; k < islands.size(); ++k) {
            if (k == main_id) continue;
            bool touches_other = false;
            for (uint32_t u : islands[k])
                for (uint32_t v : adj[u])
                    if (side[v] != s) { touches_other = true; break; }
            if (touches_other)
                for (uint32_t u : islands[k]) side[u] = 1u - s;
        }
    }

    out_a.tris.clear();
    out_b.tris.clear();
    for (size_t r = 0; r < n; ++r) {
        if (side[r] == 0) out_a.tris.push_back(order[r].tri);
        else out_b.tris.push_back(order[r].tri);
    }
    if (out_a.tris.empty() || out_b.tris.empty()) return false;
    refresh_comp(out_a, mesh, w, tri_ctr);
    refresh_comp(out_b, mesh, w, tri_ctr);
    return true;
}

// The deterministic topological partition (connected parts, tiny-part absorption, waist min-cut, principal-axis
// min-cuts, agglomerative merging, torso first). limb_split serves it through the anatomy cache (limb_anatomy.inl).
void limb_partition(const Mesh& mesh, unsigned pieces, std::vector<uint8_t>* assign, float (*centres)[4], float (*wounds)[4]) {
    pieces = std::clamp(pieces, 1u, kLimbMaxPieces);
    const size_t nt = mesh.tris.size(), nv = mesh.pos.size() / 3;
    std::vector<float> tri_ctr(nt * 3, 0.0f);
    std::vector<uint8_t> valid(nt, 0), piece(nt, 0);
    double mean[3] = {};
    size_t valid_n = 0;
    for (size_t t = 0; t < nt; ++t) {
        const MeshTri& tri = mesh.tris[t];
        if (tri.i0 >= nv || tri.i1 >= nv || tri.i2 >= nv) continue;
        bool finite = true;
        for (int a = 0; a < 3; ++a) {
            const float v = (mesh.pos[3 * tri.i0 + a] + mesh.pos[3 * tri.i1 + a] + mesh.pos[3 * tri.i2 + a]) / 3.0f;
            finite = finite && std::isfinite(v);
            tri_ctr[3 * t + a] = v;
        }
        if (!finite) continue;
        valid[t] = 1;
        for (int a = 0; a < 3; ++a) mean[a] += tri_ctr[3 * t + a];
        ++valid_n;
    }
    const float body_ctr[3] = {
        valid_n ? static_cast<float>(mean[0] / static_cast<double>(valid_n)) : 0.0f,
        valid_n ? static_cast<float>(mean[1] / static_cast<double>(valid_n)) : 0.0f,
        valid_n ? static_cast<float>(mean[2] / static_cast<double>(valid_n)) : 0.0f
    };

    const WeldedMesh w = weld_mesh_positions(mesh);
    std::vector<PartComp> comps;
    if (valid_n > 0) {
        // Build connected components via Union-Find over welded 3D positions
        std::vector<int> uf(nt, -1);
        for (size_t t = 0; t < nt; ++t) if (valid[t]) uf[t] = static_cast<int>(t);
        auto uf_find = [&](auto&& self, int x) -> int { return uf[x] == x ? x : uf[x] = self(self, uf[x]); };
        std::vector<int> pid_owner(w.pos.size(), -1);
        for (size_t t = 0; t < nt; ++t) {
            if (!valid[t]) continue;
            const MeshTri& tr = mesh.tris[t];
            for (uint32_t vi : {tr.i0, tr.i1, tr.i2}) {
                const uint32_t pid = w.v_pid[vi];
                if (pid_owner[pid] < 0) pid_owner[pid] = static_cast<int>(t);
                else {
                    const int ra = uf_find(uf_find, static_cast<int>(t));
                    const int rb = uf_find(uf_find, pid_owner[pid]);
                    if (ra != rb) uf[ra] = rb;
                }
            }
        }
        std::unordered_map<int, size_t> comp_map;
        for (size_t t = 0; t < nt; ++t) {
            if (!valid[t]) continue;
            const int r = uf_find(uf_find, static_cast<int>(t));
            auto [it, added] = comp_map.emplace(r, comps.size());
            if (added) comps.emplace_back();
            comps[it->second].tris.push_back(static_cast<uint32_t>(t));
        }
        for (PartComp& c : comps) refresh_comp(c, mesh, w, tri_ctr);

        const unsigned target = std::min<unsigned>(pieces, static_cast<unsigned>(valid_n));
        if (target == 1) {
            // Merge everything into one single component
            for (size_t k = 1; k < comps.size(); ++k)
                comps[0].tris.insert(comps[0].tris.end(), comps[k].tris.begin(), comps[k].tris.end());
            comps.resize(1);
            refresh_comp(comps[0], mesh, w, tri_ctr);
        } else {
            // 1. Absorb tiny decorative sub-components (ears, fangs, eyes, tiny 1-2 tri helmet trim) into their parent body part.
            for (;;) {
                if (comps.size() <= 1) break;
                size_t tiny_idx = comps.size();
                for (size_t i = 0; i < comps.size(); ++i) {
                    if (comps[i].tris.size() <= 2 && comps[i].extent < w.diag * 0.24f) {
                        tiny_idx = i;
                        break;
                    }
                }
                if (tiny_idx == comps.size()) break;
                size_t best_parent = comps.size();
                float best_d = w.diag * 0.22f;
                for (size_t j = 0; j < comps.size(); ++j) {
                    if (j == tiny_idx || comps[j].tris.size() <= comps[tiny_idx].tris.size()) continue;
                    const float d = comp_min_dist(comps[tiny_idx], comps[j], w);
                    if (d < best_d) { best_d = d; best_parent = j; }
                }
                if (best_parent == comps.size()) break;
                comps[best_parent].tris.insert(comps[best_parent].tris.end(),
                                               comps[tiny_idx].tris.begin(), comps[tiny_idx].tris.end());
                refresh_comp(comps[best_parent], mesh, w, tri_ctr);
                comps.erase(comps.begin() + static_cast<ptrdiff_t>(tiny_idx));
            }

            // 2. If a humanoid has one giant fused trunk+leg component (e.g. Grunt 45t, Ice Grunt 68t, Sorcerer 82t)
            //    and we want >= 5 pieces, cleanly min-cut it at the waist before merging smaller accessories.
            if (target >= 5 && comps.size() >= 2) {
                size_t big = 0;
                for (size_t i = 1; i < comps.size(); ++i)
                    if (comps[i].tris.size() > comps[big].tris.size()) big = i;
                if (comps[big].tris.size() >= 36 &&
                    static_cast<float>(comps[big].tris.size()) > static_cast<float>(valid_n) * 0.29f &&
                    comps[big].extent > w.diag * 0.42f) {
                    PartComp a, b;
                    if (bisect_comp(comps[big], mesh, w, tri_ctr, a, b)) {
                        comps[big] = std::move(a);
                        comps.push_back(std::move(b));
                    }
                }
            }

            // 3. If we have fewer components than requested, min-cut the largest component(s) along their principal axis.
            while (comps.size() < target) {
                size_t big = comps.size();
                for (size_t i = 0; i < comps.size(); ++i) {
                    if (comps[i].tris.size() < 2) continue;
                    if (big == comps.size() || comps[i].tris.size() > comps[big].tris.size()) big = i;
                }
                if (big == comps.size()) break;
                PartComp a, b;
                if (!bisect_comp(comps[big], mesh, w, tri_ctr, a, b)) break;
                comps[big] = std::move(a);
                comps.push_back(std::move(b));
            }

            // 4. If we have more components than requested, agglomeratively merge the closest touching/smallest pairs
            //    (e.g. helmet+head, foot+shin, neck+skull) so distinct anatomical limbs stay intact.
            while (comps.size() > target) {
                size_t best_a = 0, best_b = 1;
                float best_score = std::numeric_limits<float>::infinity();
                for (size_t i = 0; i < comps.size(); ++i) {
                    for (size_t j = i + 1; j < comps.size(); ++j) {
                        const float dmin = comp_min_dist(comps[i], comps[j], w);
                        const float dx = comps[i].ctr[0] - comps[j].ctr[0];
                        const float dy = comps[i].ctr[1] - comps[j].ctr[1];
                        const float dz = comps[i].ctr[2] - comps[j].ctr[2];
                        const float dctr = std::sqrt(dx * dx + dy * dy + dz * dz);
                        const float mass = static_cast<float>(comps[i].tris.size() + comps[j].tris.size()) /
                                           static_cast<float>(valid_n);
                        const float score = dmin + 0.12f * dctr + 0.35f * w.diag * mass;
                        if (score < best_score) { best_score = score; best_a = i; best_b = j; }
                    }
                }
                comps[best_a].tris.insert(comps[best_a].tris.end(),
                                          comps[best_b].tris.begin(), comps[best_b].tris.end());
                refresh_comp(comps[best_a], mesh, w, tri_ctr);
                comps.erase(comps.begin() + static_cast<ptrdiff_t>(best_b));
            }

            // 5. Place the core torso at index 0 (central + heavy) so physics treats piece 0 as the main trunk.
            size_t torso_idx = 0;
            float best_torso = -1.0f;
            for (size_t i = 0; i < comps.size(); ++i) {
                const float dx = comps[i].ctr[0] - body_ctr[0];
                const float dy = comps[i].ctr[1] - body_ctr[1];
                const float dz = comps[i].ctr[2] - body_ctr[2];
                const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
                const float score = static_cast<float>(comps[i].tris.size()) / (d + 0.25f * w.diag);
                if (score > best_torso) { best_torso = score; torso_idx = i; }
            }
            if (torso_idx != 0) std::swap(comps[0], comps[torso_idx]);
        }

        for (size_t k = 0; k < comps.size(); ++k)
            for (uint32_t t : comps[k].tris) piece[t] = static_cast<uint8_t>(k);
    }

    const unsigned k_used = static_cast<unsigned>(comps.size());
    if (assign) assign->assign(piece.begin(), piece.end());
    if (centres) {
        for (unsigned k = 0; k < kLimbMaxPieces; ++k) {
            if (k < k_used) {
                for (int a = 0; a < 3; ++a) centres[k][a] = comps[k].ctr[a];
            } else {
                for (int a = 0; a < 3; ++a) centres[k][a] = body_ctr[a];
            }
            centres[k][3] = 0.0f;
        }
        for (size_t t = 0; t < nt; ++t) {
            if (!valid[t]) continue;
            float* ce = centres[piece[t]];
            for (uint32_t vi : {mesh.tris[t].i0, mesh.tris[t].i1, mesh.tris[t].i2}) {
                const float dx = mesh.pos[3 * vi] - ce[0], dy = mesh.pos[3 * vi + 1] - ce[1], dz = mesh.pos[3 * vi + 2] - ce[2];
                ce[3] = std::max(ce[3], std::sqrt(dx * dx + dy * dy + dz * dz));
            }
        }
    }
    if (wounds) {
        for (unsigned k = 0; k < kLimbMaxPieces; ++k) {
            for (int a = 0; a < 3; ++a) wounds[k][a] = (k < k_used) ? comps[k].ctr[a] : body_ctr[a];
            wounds[k][3] = 0.0f;
        }
        if (k_used >= 2) {
            // Find welded vertices shared across different pieces (cut seams)
            std::vector<uint16_t> pid_mask(w.pos.size(), 0);
            for (unsigned k = 0; k < k_used; ++k)
                for (uint32_t pid : comps[k].pids) pid_mask[pid] |= static_cast<uint16_t>(1u << k);

            for (unsigned k = 0; k < k_used; ++k) {
                const uint16_t self_bit = static_cast<uint16_t>(1u << k);
                double wx = 0, wy = 0, wz = 0;
                size_t wn = 0;
                for (uint32_t pid : comps[k].pids) {
                    if (pid_mask[pid] & ~self_bit) {
                        wx += w.pos[pid][0]; wy += w.pos[pid][1]; wz += w.pos[pid][2];
                        ++wn;
                    }
                }
                if (wn > 0) {
                    wounds[k][0] = static_cast<float>(wx / wn);
                    wounds[k][1] = static_cast<float>(wy / wn);
                    wounds[k][2] = static_cast<float>(wz / wn);
                    wounds[k][3] = 1.0f;
                } else {
                    // Separate artist component (e.g. shoulder/neck/hip socket): average vertices closest to another piece.
                    float best_d = std::numeric_limits<float>::infinity();
                    std::vector<float> min_per_v(comps[k].pids.size(), std::numeric_limits<float>::infinity());
                    for (size_t vi = 0; vi < comps[k].pids.size(); ++vi) {
                        const auto& vp = w.pos[comps[k].pids[vi]];
                        float md2 = std::numeric_limits<float>::infinity();
                        for (unsigned q = 0; q < k_used; ++q) {
                            if (q == k) continue;
                            for (uint32_t op : comps[q].pids) {
                                const auto& vo = w.pos[op];
                                const float dx = vp[0] - vo[0], dy = vp[1] - vo[1], dz = vp[2] - vo[2];
                                const float d2 = dx * dx + dy * dy + dz * dz;
                                if (d2 < md2) md2 = d2;
                            }
                        }
                        min_per_v[vi] = std::sqrt(md2);
                        if (min_per_v[vi] < best_d) best_d = min_per_v[vi];
                    }
                    const float band = best_d + w.diag * 0.085f;
                    for (size_t vi = 0; vi < comps[k].pids.size(); ++vi) {
                        if (min_per_v[vi] <= band) {
                            const auto& vp = w.pos[comps[k].pids[vi]];
                            wx += vp[0]; wy += vp[1]; wz += vp[2];
                            ++wn;
                        }
                    }
                    if (wn > 0) {
                        wounds[k][0] = static_cast<float>(wx / wn);
                        wounds[k][1] = static_cast<float>(wy / wn);
                        wounds[k][2] = static_cast<float>(wz / wn);
                        wounds[k][3] = 1.0f;
                    }
                }
            }
        }
    }
}

// ---- shells and their open ends -----------------------------------------------------------------------------------------
float dot3(const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
void cross3(const float* a, const float* b, float* o) {
    const float x = a[1] * b[2] - a[2] * b[1], y = a[2] * b[0] - a[0] * b[2], z = a[0] * b[1] - a[1] * b[0];
    o[0] = x; o[1] = y; o[2] = z;
}
bool unit3(float* v) {
    const float l = len3(v);
    if (!(l > 1e-9f) || !std::isfinite(l)) return false;
    for (int k = 0; k < 3; ++k) v[k] /= l;
    return true;
}

// The triangles of a mesh over welded corners, each with the piece it belongs to: connected shells (within one piece), and the
// rings of their open edges. The arcade meshes are consistently wound (MeshTri::sign gives the outside), so a ring knows which
// way is out of the body.
struct MeshTopology {
    struct Tri { uint32_t p[3]; uint32_t v[3]; uint32_t src; int shell; uint8_t piece; float n[3], area; };   // p: welded corners, v: mesh vertices; counter-clockwise from outside
    struct Shell { float area = 0, volume = 0, cut_area = 0, hole_area = 0, com[3] = {}, lo[3], hi[3]; uint8_t piece = 0; bool solid = false, bowl = false, turned = false; std::vector<uint32_t> tris, corners; };   // turned: MeshTri::sign gives the inside
    struct Ring {
        std::vector<uint32_t> p, v;      // corners, counter-clockwise seen from outside
        std::vector<uint32_t> tri;       // edge i -> i + 1 belongs to this triangle (index into tris)
        std::vector<uint8_t> beyond;     // the piece on the other side of that edge, kNone: a hole
        int shell = 0;
        unsigned cuts = 0;               // edges with another piece beyond
    };
    static constexpr uint8_t kNone = 0xFF;
    static constexpr uint32_t kChord = 0xFFFFFFFFu;      // Ring::tri: no triangle there, a line across the opening
    std::vector<Tri> tris;
    std::vector<Shell> shells;
    std::vector<Ring> rings;
};

// A shell with something inside: not a card, a blade, a cape or a skirt (little volume), nor a hat, a hood or a sleeve (as good
// as open on one side before anything was cut). Those last ones are bowls: closed they would hold something.
float shell_roundness(const MeshTopology::Shell& s) {
    const float total = s.area + s.cut_area + s.hole_area;
    if (!(s.volume > 0.0f) || !(total > 0.0f)) return 0.0f;
    return 1.4646f * std::pow(6.0f * s.volume, 2.0f / 3.0f) / total;       // 1 = a ball, 0.8 a cube, 0.45 a 10:1 rod
}
bool solid_shell(const MeshTopology::Shell& s, float open_limit) {
    return s.hole_area <= open_limit * s.area && shell_roundness(s) > (s.cut_area > 0.15f * s.area ? 0.17f : 0.24f);
}

MeshTopology mesh_topology(const std::vector<MeshTri>& tris, const std::vector<uint8_t>& piece, const WeldedMesh& w, float open_limit = 0.42f) {
    MeshTopology topo;
    const size_t nv = w.v_pid.size();
    topo.tris.reserve(tris.size());
    for (size_t t = 0; t < tris.size(); ++t) {
        const MeshTri& m = tris[t];
        if (m.i0 >= nv || m.i1 >= nv || m.i2 >= nv || piece[t] == MeshTopology::kNone) continue;
        MeshTopology::Tri q;
        q.v[0] = m.i0; q.v[1] = m.sign ? m.i2 : m.i1; q.v[2] = m.sign ? m.i1 : m.i2;
        for (int k = 0; k < 3; ++k) q.p[k] = w.v_pid[q.v[k]];
        if (q.p[0] == q.p[1] || q.p[1] == q.p[2] || q.p[2] == q.p[0]) continue;
        q.src = static_cast<uint32_t>(t);
        q.shell = -1;
        q.piece = piece[t];
        const float *a = w.pos[q.p[0]].data(), *b = w.pos[q.p[1]].data(), *c = w.pos[q.p[2]].data();
        const float u[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, v[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
        cross3(u, v, q.n);
        q.area = 0.5f * len3(q.n);
        if (!unit3(q.n)) q.n[0] = q.n[1] = q.n[2] = 0.0f;
        topo.tris.push_back(q);
    }
    const int nh = static_cast<int>(topo.tris.size()) * 3;
    auto from = [&](int h) { return topo.tris[h / 3].p[h % 3]; };
    auto to = [&](int h) { return topo.tris[h / 3].p[(h + 1) % 3]; };
    auto next = [](int h) { return h % 3 == 2 ? h - 2 : h + 1; };
    // the two sides of an edge: opposite directions in one piece; where more than two triangles meet (fins, double cards) the
    // flattest pair
    std::vector<std::pair<uint64_t, int>> edges(static_cast<size_t>(nh));
    for (int h = 0; h < nh; ++h) edges[h] = {welded_edge_key(from(h), to(h)), h};
    std::sort(edges.begin(), edges.end());
    std::vector<int> twin(static_cast<size_t>(nh), -1);
    std::vector<uint8_t> beyond(static_cast<size_t>(nh), MeshTopology::kNone);
    for (size_t i = 0; i < edges.size();) {
        size_t j = i + 1;
        while (j < edges.size() && edges[j].first == edges[i].first) ++j;
        for (size_t n = (j - i) / 2; n > 0; --n) {
            float best = -2.0f;
            int ba = -1, bb = -1;
            for (size_t a = i; a < j; ++a) for (size_t b = a + 1; b < j; ++b) {
                const int ha = edges[a].second, hb = edges[b].second;
                const MeshTopology::Tri &ta = topo.tris[ha / 3], &tb = topo.tris[hb / 3];
                if (twin[ha] >= 0 || twin[hb] >= 0 || ta.piece != tb.piece || from(ha) != to(hb)) continue;
                const float d = dot3(ta.n, tb.n);
                if (d > best) { best = d; ba = ha; bb = hb; }
            }
            if (ba < 0) break;
            twin[ba] = bb; twin[bb] = ba;
        }
        for (size_t a = i; a < j; ++a) if (twin[edges[a].second] < 0)
            for (size_t b = i; b < j; ++b) {
                const uint8_t o = topo.tris[edges[b].second / 3].piece;
                if (o != topo.tris[edges[a].second / 3].piece) beyond[edges[a].second] = o;
            }
        i = j;
    }
    // shells
    auto local = [&](uint32_t p, float* o) { for (int k = 0; k < 3; ++k) o[k] = w.pos[p][k] - w.bmin[k]; };
    for (size_t t = 0; t < topo.tris.size(); ++t) {
        if (topo.tris[t].shell >= 0) continue;
        const int id = static_cast<int>(topo.shells.size());
        topo.shells.emplace_back();
        MeshTopology::Shell& sh = topo.shells.back();
        sh.piece = topo.tris[t].piece;
        for (int k = 0; k < 3; ++k) { sh.lo[k] = 1e30f; sh.hi[k] = -1e30f; }
        topo.tris[t].shell = id;
        sh.tris.push_back(static_cast<uint32_t>(t));
        for (size_t at = 0; at < sh.tris.size(); ++at) {
            const uint32_t c = sh.tris[at];
            const MeshTopology::Tri& q = topo.tris[c];
            float a[3], b[3], d[3], x[3];
            local(q.p[0], a); local(q.p[1], b); local(q.p[2], d);
            cross3(b, d, x);
            sh.volume += dot3(a, x) / 6.0f;
            sh.area += q.area;
            for (int k = 0; k < 3; ++k) sh.com[k] += q.area * (a[k] + b[k] + d[k]) / 3.0f;
            for (int e = 0; e < 3; ++e) {
                const int o = twin[3 * c + e];
                if (o >= 0 && topo.tris[o / 3].shell < 0) { topo.tris[o / 3].shell = id; sh.tris.push_back(static_cast<uint32_t>(o / 3)); }
                sh.corners.push_back(q.p[e]);
            }
        }
        for (int k = 0; k < 3; ++k) sh.com[k] = sh.com[k] / std::max(sh.area, 1e-20f) + w.bmin[k];
        std::sort(sh.corners.begin(), sh.corners.end());
        sh.corners.erase(std::unique(sh.corners.begin(), sh.corners.end()), sh.corners.end());
        for (uint32_t p : sh.corners) for (int k = 0; k < 3; ++k) { sh.lo[k] = std::min(sh.lo[k], w.pos[p][k]); sh.hi[k] = std::max(sh.hi[k], w.pos[p][k]); }
    }
    // rings: from an open edge a -> b, turn round b through the shell to the open edge that leaves b
    std::vector<uint8_t> seen(static_cast<size_t>(nh), 0);
    std::vector<int> walk;
    for (int h0 = 0; h0 < nh; ++h0) {
        if (twin[h0] >= 0 || seen[h0]) continue;
        walk.clear();
        int h = h0;
        do {
            seen[h] = 1;
            walk.push_back(h);
            int g = next(h);
            for (int guard = 0; twin[g] >= 0 && guard < nh; ++guard) g = next(twin[g]);
            h = g;
        } while (h != h0 && !seen[h] && walk.size() <= static_cast<size_t>(nh));
        // where the walk comes back to a corner it has already passed, a loop of its own closes
        size_t top = 0;
        for (const int e : walk) {
            walk[top++] = e;
            size_t j = 0;
            while (j < top && from(walk[j]) != to(e)) ++j;
            if (j == top) continue;
            const size_t n = top - j;
            const int* loop = walk.data() + j;
            top = j;
            if (n < 3) continue;
            MeshTopology::Ring r;
            r.shell = topo.tris[h0 / 3].shell;
            for (size_t i = 0; i < n; ++i) {     // the shell lies left of its edges: from outside the hole runs the other way
                const int c = loop[n - 1 - i], q = loop[(2 * n - 2 - i) % n];
                r.p.push_back(from(c));
                r.v.push_back(topo.tris[c / 3].v[c % 3]);
                r.tri.push_back(static_cast<uint32_t>(q / 3));
                r.beyond.push_back(beyond[q]);
                r.cuts += beyond[q] != MeshTopology::kNone;
            }
            // its area closes the shell
            float c[3] = {}, x[3], sum[3] = {}, a[3], b[3];
            for (uint32_t p : r.p) { local(p, a); for (int k = 0; k < 3; ++k) c[k] += a[k] / static_cast<float>(n); }
            MeshTopology::Shell& sh = topo.shells[r.shell];
            for (size_t i = 0; i < n; ++i) {
                local(r.p[i], a); local(r.p[(i + 1) % n], b);
                cross3(a, b, x);
                sh.volume += dot3(c, x) / 6.0f;
                const float ac[3] = {a[0] - c[0], a[1] - c[1], a[2] - c[2]}, bc[3] = {b[0] - c[0], b[1] - c[1], b[2] - c[2]};
                cross3(ac, bc, x);
                for (int k = 0; k < 3; ++k) sum[k] += 0.5f * x[k];
            }
            (r.cuts * 4 >= n ? sh.cut_area : sh.hole_area) += len3(sum);
            topo.rings.push_back(std::move(r));
        }
    }
    // Parts wound the other way round, inside out: a closed one shows it by its volume, the open ones go with the closed ones.
    float vote = 0.0f, volume = 0.0f;
    auto closed = [](const MeshTopology::Shell& s) { return s.hole_area < 0.45f * s.area && std::pow(6.0f * std::fabs(s.volume), 2.0f / 3.0f) > 0.13f * s.area; };
    for (const MeshTopology::Shell& s : topo.shells) { volume += s.volume; if (closed(s)) vote += s.volume > 0.0f ? s.area : -s.area; }
    if (vote == 0.0f) vote = volume;
    for (MeshTopology::Shell& s : topo.shells) s.turned = closed(s) ? s.volume < 0.0f : vote < 0.0f;
    for (MeshTopology::Tri& t : topo.tris) {
        if (!topo.shells[t.shell].turned) continue;
        std::swap(t.p[1], t.p[2]);
        std::swap(t.v[1], t.v[2]);
        for (float& x : t.n) x = -x;
    }
    for (MeshTopology::Ring& r : topo.rings) {
        if (!topo.shells[r.shell].turned) continue;
        std::reverse(r.p.begin(), r.p.end());
        std::reverse(r.v.begin(), r.v.end());
        std::reverse(r.tri.begin(), r.tri.end() - 1);
        std::reverse(r.beyond.begin(), r.beyond.end() - 1);
    }
    for (MeshTopology::Shell& s : topo.shells) if (s.turned) s.volume = -s.volume;
    for (MeshTopology::Shell& s : topo.shells) {
        s.solid = solid_shell(s, open_limit);
        s.bowl = !s.solid && s.tris.size() >= 5 && shell_roundness(s) > 0.30f;
    }
    return topo;
}

// Bodies and cards drawn from both sides are two layers in some meshes: every triangle again, turned round. Finds the layer to
// leave out of a severed piece (drawn from both sides anyway), so that a body has one skin with an outside: 1 per such triangle.
std::vector<uint8_t> second_layer(const Mesh& mesh, const WeldedMesh& w) {
    const size_t nt = mesh.tris.size(), nv = w.v_pid.size();
    std::vector<uint8_t> drop(nt, 0);
    struct Face { std::array<uint32_t, 3> key; uint32_t tri; };
    std::vector<Face> faces;
    faces.reserve(nt);
    auto corners = [&](uint32_t t) {
        const MeshTri& m = mesh.tris[t];
        return std::array<uint32_t, 3>{w.v_pid[m.i0], w.v_pid[m.sign ? m.i2 : m.i1], w.v_pid[m.sign ? m.i1 : m.i2]};
    };
    for (size_t t = 0; t < nt; ++t) {
        const MeshTri& m = mesh.tris[t];
        if (m.i0 >= nv || m.i1 >= nv || m.i2 >= nv) continue;
        std::array<uint32_t, 3> k = corners(static_cast<uint32_t>(t));
        if (k[0] == k[1] || k[1] == k[2] || k[2] == k[0]) continue;
        std::sort(k.begin(), k.end());
        faces.push_back({k, static_cast<uint32_t>(t)});
    }
    std::sort(faces.begin(), faces.end(), [](const Face& a, const Face& b) { return a.key != b.key ? a.key < b.key : a.tri < b.tri; });
    struct Group { uint32_t first, count; int32_t pick = -1; };
    std::vector<Group> groups;
    bool any = false;
    for (size_t i = 0; i < faces.size();) {
        size_t j = i + 1;
        while (j < faces.size() && faces[j].key == faces[i].key && mesh.tris[faces[j].tri].tex == mesh.tris[faces[i].tri].tex) ++j;
        groups.push_back({static_cast<uint32_t>(i), static_cast<uint32_t>(j - i)});
        any = any || j - i > 1;
        i = j;
    }
    if (!any) return drop;
    std::vector<std::pair<uint64_t, uint32_t>> edges;          // edge -> group
    for (size_t g = 0; g < groups.size(); ++g) {
        const auto& k = faces[groups[g].first].key;
        for (int e = 0; e < 3; ++e) edges.push_back({welded_edge_key(k[e], k[(e + 1) % 3]), static_cast<uint32_t>(g)});
    }
    std::sort(edges.begin(), edges.end());
    auto pick_with = [&](Group& g, uint32_t a, uint32_t b) {   // the copy that runs a -> b
        for (uint32_t i = 0; i < g.count; ++i) {
            const auto k = corners(faces[g.first + i].tri);
            for (int e = 0; e < 3; ++e) if (k[e] == a && k[(e + 1) % 3] == b) { g.pick = static_cast<int32_t>(i); return; }
        }
        g.pick = 0;
    };
    std::vector<uint32_t> list;
    for (int singles = 1; singles >= 0; --singles)             // a side that is there once knows its outside: start from those
        for (size_t s = 0; s < groups.size(); ++s) {
            if (groups[s].pick >= 0 || (singles && groups[s].count > 1)) continue;
            list.assign(1, static_cast<uint32_t>(s));
            groups[s].pick = 0;
            bool given = false;
            double volume = 0;
            const float* o = w.pos[faces[groups[s].first].key[0]].data();
            for (size_t at = 0; at < list.size(); ++at) {
                const Group g = groups[list[at]];
                given = given || g.count == 1;
                const auto k = corners(faces[g.first + static_cast<uint32_t>(g.pick)].tri);
                float q[3][3], x[3];
                for (int i = 0; i < 3; ++i) for (int c = 0; c < 3; ++c) q[i][c] = w.pos[k[i]][c] - o[c];
                cross3(q[1], q[2], x);
                volume += dot3(q[0], x);
                for (int e = 0; e < 3; ++e) {
                    const uint32_t a = k[e], b = k[(e + 1) % 3];
                    const uint64_t key = welded_edge_key(a, b);
                    for (auto it = std::lower_bound(edges.begin(), edges.end(), std::pair<uint64_t, uint32_t>{key, 0}); it != edges.end() && it->first == key; ++it)
                        if (groups[it->second].pick < 0) { pick_with(groups[it->second], b, a); list.push_back(it->second); }
                }
            }
            if (!given && volume < 0) for (uint32_t g : list) {
                const auto k = corners(faces[groups[g].first + static_cast<uint32_t>(groups[g].pick)].tri);
                pick_with(groups[g], k[1], k[0]);
            }
        }
    for (const Group& g : groups)
        for (uint32_t i = 0; i < g.count; ++i) if (static_cast<int32_t>(i) != g.pick) drop[faces[g.first + i].tri] = 1;
    return drop;
}

// The outline of a ring in the plane of the opening.
struct RingShape {
    float c[3] = {}, n[3] = {0, 1, 0}, u[3] = {1, 0, 0}, v[3] = {0, 0, 1};
    float area = 0, radius = 0, min_radius = 0, max_radius = 0, height = 0;
    bool ok = false;
};
RingShape ring_shape(const WeldedMesh& w, const std::vector<uint32_t>& ring) {
    RingShape s;
    const size_t n = ring.size();
    if (n < 3) return s;
    float m[3] = {}, x[3], sum[3] = {};
    for (uint32_t p : ring) for (int k = 0; k < 3; ++k) m[k] += w.pos[p][k] / static_cast<float>(n);
    for (size_t i = 0; i < n; ++i) {
        const float *p0 = w.pos[ring[i]].data(), *p1 = w.pos[ring[(i + 1) % n]].data();
        const float a[3] = {p0[0] - m[0], p0[1] - m[1], p0[2] - m[2]}, b[3] = {p1[0] - m[0], p1[1] - m[1], p1[2] - m[2]};
        cross3(a, b, x);
        for (int k = 0; k < 3; ++k) sum[k] += 0.5f * x[k];
    }
    s.area = len3(sum);
    std::copy_n(sum, 3, s.n);
    if (!unit3(s.n)) return s;
    const int least = std::fabs(s.n[0]) < std::fabs(s.n[1]) ? (std::fabs(s.n[0]) < std::fabs(s.n[2]) ? 0 : 2) : (std::fabs(s.n[1]) < std::fabs(s.n[2]) ? 1 : 2);
    float e[3] = {};
    e[least] = 1.0f;
    cross3(e, s.n, s.u);
    if (!unit3(s.u)) return s;
    cross3(s.n, s.u, s.v);
    std::vector<std::array<float, 2>> q(n);
    double cu = 0, cv = 0, ca = 0;
    for (size_t i = 0; i < n; ++i) {
        const float d[3] = {w.pos[ring[i]][0] - m[0], w.pos[ring[i]][1] - m[1], w.pos[ring[i]][2] - m[2]};
        q[i] = {dot3(d, s.u), dot3(d, s.v)};
    }
    for (size_t i = 0; i < n; ++i) {
        const auto &a = q[i], &b = q[(i + 1) % n];
        const double cr = static_cast<double>(a[0]) * b[1] - static_cast<double>(b[0]) * a[1];
        ca += cr; cu += (a[0] + b[0]) * cr; cv += (a[1] + b[1]) * cr;
    }
    float o[2] = {0, 0};
    if (ca > 1e-12) { o[0] = static_cast<float>(cu / (3.0 * ca)); o[1] = static_cast<float>(cv / (3.0 * ca)); }
    // distance to the outline; negative outside
    auto inside = [&](float px, float py) {
        float d2 = 1e30f;
        bool in = false;
        for (size_t i = 0; i < n; ++i) {
            const auto &a = q[i], &b = q[(i + 1) % n];
            const float ex = b[0] - a[0], ey = b[1] - a[1], l2 = ex * ex + ey * ey;
            const float t = l2 > 0 ? std::clamp(((px - a[0]) * ex + (py - a[1]) * ey) / l2, 0.0f, 1.0f) : 0.0f;
            const float dx = a[0] + t * ex - px, dy = a[1] + t * ey - py;
            d2 = std::min(d2, dx * dx + dy * dy);
            if ((a[1] > py) != (b[1] > py) && px < a[0] + (py - a[1]) * ex / (b[1] - a[1])) in = !in;
        }
        return in ? std::sqrt(d2) : -std::sqrt(d2);
    };
    float best = inside(o[0], o[1]);
    const float eq = std::sqrt(std::max(0.0f, s.area) / 3.14159265f);
    if (best < 0.35f * eq) {       // a bent outline: move to its widest place
        float lo[2] = {1e30f, 1e30f}, hi[2] = {-1e30f, -1e30f};
        for (const auto& p : q) for (int k = 0; k < 2; ++k) { lo[k] = std::min(lo[k], p[k]); hi[k] = std::max(hi[k], p[k]); }
        float step[2] = {(hi[0] - lo[0]) / 9.0f, (hi[1] - lo[1]) / 9.0f}, at[2] = {0.5f * (lo[0] + hi[0]), 0.5f * (lo[1] + hi[1])};
        for (int pass = 0; pass < 3; ++pass) {
            const float mid[2] = {at[0], at[1]};
            for (int i = -4; i <= 4; ++i) for (int j = -4; j <= 4; ++j) {
                const float x0 = mid[0] + static_cast<float>(i) * step[0], y0 = mid[1] + static_cast<float>(j) * step[1], d = inside(x0, y0);
                if (d > best) { best = d; at[0] = o[0] = x0; at[1] = o[1] = y0; }
            }
            step[0] *= 0.25f; step[1] *= 0.25f;
        }
    }
    s.min_radius = std::max(0.0f, best);
    double len = 0, acc = 0;
    float hsum = 0;
    for (size_t i = 0; i < n; ++i) {
        const auto &a = q[i], &b = q[(i + 1) % n];
        const float l = std::hypot(b[0] - a[0], b[1] - a[1]);
        acc += l * std::hypot(0.5f * (a[0] + b[0]) - o[0], 0.5f * (a[1] + b[1]) - o[1]);
        len += l;
        s.max_radius = std::max(s.max_radius, std::hypot(a[0] - o[0], a[1] - o[1]));
    }
    s.radius = len > 0 ? static_cast<float>(acc / len) : 0.0f;
    for (int k = 0; k < 3; ++k) s.c[k] = m[k] + s.u[k] * o[0] + s.v[k] * o[1];
    for (uint32_t p : ring) {
        const float d[3] = {w.pos[p][0] - s.c[0], w.pos[p][1] - s.c[1], w.pos[p][2] - s.c[2]};
        hsum += dot3(d, s.n) / static_cast<float>(n);
    }
    for (int k = 0; k < 3; ++k) s.c[k] += s.n[k] * hsum;
    for (uint32_t p : ring) {
        const float d[3] = {w.pos[p][0] - s.c[0], w.pos[p][1] - s.c[1], w.pos[p][2] - s.c[2]};
        s.height = std::max(s.height, std::fabs(dot3(d, s.n)));
    }
    s.ok = s.radius > 0 && s.area > 0;
    return s;
}

// How often a shell goes round a point (1: inside, 0: outside, between: near one of its openings).
float shell_winding(const MeshTopology& topo, const MeshTopology::Shell& s, const WeldedMesh& w, const float p[3]) {
    float sum = 0.0f;
    for (uint32_t ti : s.tris) {
        float q[3][3], l[3];
        for (int c = 0; c < 3; ++c) { for (int k = 0; k < 3; ++k) q[c][k] = w.pos[topo.tris[ti].p[c]][k] - p[k]; l[c] = len3(q[c]); }
        float x[3];
        cross3(q[1], q[2], x);
        sum += std::atan2(dot3(q[0], x), l[0] * l[1] * l[2] + dot3(q[0], q[1]) * l[2] + dot3(q[1], q[2]) * l[0] + dot3(q[2], q[0]) * l[1]);
    }
    return sum / 6.283185307f;
}

// Weapons, plates, horns: nothing but themselves inside.
bool hard_part(LimbRole r) { return r == LimbRole::kAccessory || r == LimbRole::kArmour || r == LimbRole::kHorn; }

// Is the place `in` radii behind (or, negative, before) the middle of an opening inside another solid shell of the same piece?
bool inside_other(const MeshTopology& topo, int shell, const RingShape& s, const WeldedMesh& w, float in) {
    const float p[3] = {s.c[0] - in * s.radius * s.n[0], s.c[1] - in * s.radius * s.n[1], s.c[2] - in * s.radius * s.n[2]};
    for (size_t i = 0; i < topo.shells.size(); ++i) {
        const MeshTopology::Shell& o = topo.shells[i];
        if (static_cast<int>(i) == shell || o.piece != topo.shells[shell].piece || !o.solid) continue;
        bool box = true;
        for (int k = 0; k < 3; ++k) box = box && p[k] > o.lo[k] && p[k] < o.hi[k];
        if (box && shell_winding(topo, o, w, p) > 0.6f) return true;
    }
    return false;
}

// The sole of a foot, the hem of a robe near the ground.
bool sole(const RingShape& s, const WeldedMesh& w) {
    const float h = std::max(w.bmax[1] - w.bmin[1], 1e-4f);
    return s.n[1] < -0.35f && s.c[1] - w.bmin[1] < 0.24f * h;
}

// An opening of a body shell that no cut made: does the body show its inside there? Not in a crack, and not at the sole of a
// foot, nor where the end lies hidden inside another part of the same piece: those are closed with their own surface.
enum class Hole : uint8_t { kCrack, kClosed, kWound };
Hole judge_hole(const MeshTopology& topo, const MeshTopology::Ring& r, const RingShape& s, const WeldedMesh& w) {
    if (!s.ok || s.radius < 0.004f * w.diag || s.area < 0.05f * s.radius * s.radius) return Hole::kCrack;
    if (s.radius < 0.012f * w.diag || s.area < 0.28f * s.radius * s.radius || sole(s, w)) return Hole::kClosed;
    return inside_other(topo, r.shell, s, w, -0.2f) ? Hole::kClosed : Hole::kWound;
}

// An open shell with a part of the same piece in it that shows (a head in its hood, a chest in its breastplate).
bool filled_bowl(const MeshTopology& topo, int shell, const WeldedMesh& w) {
    for (const MeshTopology::Ring& r : topo.rings) {
        if (r.shell != shell || r.p.size() < 3) continue;
        const RingShape s = ring_shape(w, r.p);
        if (s.ok && s.radius > 0.012f * w.diag && (inside_other(topo, shell, s, w, 0.1f) || inside_other(topo, shell, s, w, 0.4f))) return true;
    }
    return false;
}

// Squared distance from p to a triangle; near: the nearest point.
float point_triangle_dist2(const float p[3], const float a[3], const float b[3], const float c[3], float near[3]) {
    const float ab[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, ac[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
    const float ap[3] = {p[0] - a[0], p[1] - a[1], p[2] - a[2]};
    const float d1 = dot3(ab, ap), d2 = dot3(ac, ap);
    float s, t;                              // nearest point a + s ab + t ac
    const float bb = dot3(ab, ab), cc = dot3(ac, ac), bc = dot3(ab, ac), det = bb * cc - bc * bc;
    s = det > 1e-20f ? (cc * d1 - bc * d2) / det : 0.0f;
    t = det > 1e-20f ? (bb * d2 - bc * d1) / det : 0.0f;
    if (!(s >= 0.0f && t >= 0.0f && s + t <= 1.0f && det > 1e-20f)) {      // outside: the nearest of the three edges
        float best = 1e30f, bs = 0, bt = 0;
        auto edge = [&](float s0, float t0, float ds, float dt) {
            const float e[3] = {ds * ab[0] + dt * ac[0], ds * ab[1] + dt * ac[1], ds * ab[2] + dt * ac[2]};
            const float q[3] = {ap[0] - s0 * ab[0] - t0 * ac[0], ap[1] - s0 * ab[1] - t0 * ac[1], ap[2] - s0 * ab[2] - t0 * ac[2]};
            const float l = dot3(e, e), k = l > 0.0f ? std::clamp(dot3(q, e) / l, 0.0f, 1.0f) : 0.0f;
            const float r[3] = {q[0] - k * e[0], q[1] - k * e[1], q[2] - k * e[2]};
            const float d = dot3(r, r);
            if (d < best) { best = d; bs = s0 + k * ds; bt = t0 + k * dt; }
        };
        edge(0, 0, 1, 0); edge(0, 0, 0, 1); edge(1, 0, -1, 1);
        for (int k = 0; k < 3; ++k) near[k] = a[k] + bs * ab[k] + bt * ac[k];
        return best;
    }
    const float r[3] = {ap[0] - s * ab[0] - t * ac[0], ap[1] - s * ab[1] - t * ac[1], ap[2] - s * ab[2] - t * ac[2]};
    for (int k = 0; k < 3; ++k) near[k] = a[k] + s * ab[k] + t * ac[k];
    return dot3(r, r);
}

// The other piece with the surface nearest to p; above kLimbMaxPieces if there is none.
unsigned nearest_piece(const MeshTopology& topo, const WeldedMesh& w, const float p[3], unsigned own, float* dist2 = nullptr) {
    float best = 1e30f, near[3];
    unsigned piece = 11u;
    for (const MeshTopology::Tri& t : topo.tris) {
        if (t.piece == own) continue;
        const float d2 = point_triangle_dist2(p, w.pos[t.p[0]].data(), w.pos[t.p[1]].data(), w.pos[t.p[2]].data(), near);
        if (d2 < best) { best = d2; piece = t.piece; }
    }
    if (dist2) *dist2 = best;
    return piece;
}

}  // namespace

}  // namespace gdl::scene

#include "limb_anatomy.inl"

namespace gdl::scene {

void limb_split(const Mesh& mesh, unsigned pieces, std::vector<uint8_t>* assign, float (*centres)[4], float (*wounds)[4]) {
    const std::shared_ptr<const LimbAnalysis> a = limb_analyse(mesh, pieces);
    if (assign) *assign = a->assign;
    if (centres) std::memcpy(centres, a->centres, sizeof(a->centres));
    if (wounds) std::memcpy(wounds, a->wounds, sizeof(a->wounds));
}

bool limb_strip_bomb(Mesh& mesh) {
    const size_t nt = mesh.tris.size(), nv = mesh.pos.size() / 3;
    if (nt < 28) return false;
    const WeldedMesh w = weld_mesh_positions(mesh);
    if (w.v_pid.size() < nv) return false;
    // connected parts over welded positions, as limb_split
    std::vector<int> uf(nt, -1), owner(w.pos.size(), -1);
    auto find = [&uf](int x) { while (uf[x] != x) { uf[x] = uf[uf[x]]; x = uf[x]; } return x; };
    for (size_t t = 0; t < nt; ++t) {
        const MeshTri& tr = mesh.tris[t];
        if (tr.i0 >= nv || tr.i1 >= nv || tr.i2 >= nv) continue;
        uf[t] = static_cast<int>(t);
        for (uint32_t vi : {tr.i0, tr.i1, tr.i2}) {
            const uint32_t pid = w.v_pid[vi];
            if (pid >= owner.size()) continue;
            if (owner[pid] < 0) { owner[pid] = static_cast<int>(t); continue; }
            const int a = find(static_cast<int>(t)), b = find(owner[pid]);
            if (a != b) uf[a] = b;
        }
    }
    std::unordered_map<int, std::vector<uint32_t>> parts;
    std::unordered_map<uint32_t, std::vector<uint32_t>> users;      // texture -> triangles
    for (size_t t = 0; t < nt; ++t) {
        if (uf[t] < 0) continue;
        parts[find(static_cast<int>(t))].push_back(static_cast<uint32_t>(t));
        users[mesh.tris[t].tex].push_back(static_cast<uint32_t>(t));
    }
    // triangles outside the part with a texture of the part
    auto elsewhere = [&](int root, const std::vector<uint32_t>& tris, size_t& kinds) {
        std::vector<uint32_t> tex;
        size_t n = 0;
        for (uint32_t t : tris) if (std::find(tex.begin(), tex.end(), mesh.tris[t].tex) == tex.end()) tex.push_back(mesh.tris[t].tex);
        for (uint32_t x : tex) for (uint32_t t : users[x]) n += find(static_cast<int>(t)) != root;
        kinds = tex.size();
        return n;
    };
    auto corner = [&](uint32_t t, int k) { const MeshTri& m = mesh.tris[t]; return w.pos[w.v_pid[k == 0 ? m.i0 : k == 1 ? m.i1 : m.i2]].data(); };
    // the bomb: the one part with textures of its own that bulges nowhere inwards (a barrel; limbs and trunks are far from it)
    int bomb = -1;
    float best = 0.075f, lo[3] = {}, hi[3] = {}, size = 0.0f;
    for (const auto& [root, tris] : parts) {
        size_t kinds = 0;
        if (tris.size() < 22 || tris.size() > 40 || elsewhere(root, tris, kinds) > 4 || kinds > 2) continue;
        float l[3] = {1e30f, 1e30f, 1e30f}, h[3] = {-1e30f, -1e30f, -1e30f}, over = 0.0f, under = 0.0f, area = 0.0f;
        for (uint32_t t : tris) for (int c = 0; c < 3; ++c) for (int k = 0; k < 3; ++k) { l[k] = std::min(l[k], corner(t, c)[k]); h[k] = std::max(h[k], corner(t, c)[k]); }
        const float diag = std::sqrt((h[0] - l[0]) * (h[0] - l[0]) + (h[1] - l[1]) * (h[1] - l[1]) + (h[2] - l[2]) * (h[2] - l[2]));
        for (uint32_t t : tris) {
            const float *p0 = corner(t, 0), *p1 = corner(t, mesh.tris[t].sign ? 2 : 1), *p2 = corner(t, mesh.tris[t].sign ? 1 : 2);
            const float u[3] = {p1[0] - p0[0], p1[1] - p0[1], p1[2] - p0[2]}, v[3] = {p2[0] - p0[0], p2[1] - p0[1], p2[2] - p0[2]};
            float n[3] = {u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]};
            const float a = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
            if (!(a > 0.0f)) continue;
            float out = 0.0f, in = 0.0f;
            for (uint32_t q : tris) for (int c = 0; c < 3; ++c) {
                const float* p = corner(q, c);
                const float d = ((p[0] - p0[0]) * n[0] + (p[1] - p0[1]) * n[1] + (p[2] - p0[2]) * n[2]) / a;
                out = std::max(out, d); in = std::max(in, -d);
            }
            over += a * out; under += a * in; area += a;
        }
        const float dent = std::min(over, under) / std::max(area * diag, 1e-12f);
        if (dent >= best) continue;
        best = dent; bomb = root; size = diag;
        std::copy_n(l, 3, lo); std::copy_n(h, 3, hi);
    }
    if (bomb < 0) return false;
    // its fuse and spark: loose cards on it with a texture that nothing else uses
    std::vector<int> gone{bomb};
    for (const auto& [root, tris] : parts) {
        size_t kinds = 0;
        if (root == bomb || tris.size() > 4) continue;
        bool on = false;
        for (uint32_t t : tris) for (int c = 0; c < 3; ++c) {
            const float* p = corner(t, c);
            float d2 = 0.0f;
            for (int k = 0; k < 3; ++k) { const float d = std::max({lo[k] - p[k], p[k] - hi[k], 0.0f}); d2 += d * d; }
            on = on || d2 < 0.0025f * size * size;
        }
        if (!on) continue;
        const size_t others = elsewhere(root, tris, kinds);
        size_t bombs = 0;                           // the bomb's own texture counts as its own
        for (uint32_t t : parts[bomb]) bombs += kinds == 1 && mesh.tris[t].tex == mesh.tris[tris[0]].tex;
        if (others <= bombs) gone.push_back(root);
    }
    size_t keep = 0;
    for (size_t t = 0; t < nt; ++t)
        if (uf[t] < 0 || std::find(gone.begin(), gone.end(), find(static_cast<int>(t))) == gone.end()) mesh.tris[keep++] = mesh.tris[t];
    mesh.tris.resize(keep);
    return true;
}

namespace {
// Wound-cap cross-sections (docs/NEXTGEN_GORE.md 4.2): concentric rings from the cut seam inward, each offset along
// the cut normal (protruding bone stub, splinters, facets, a recessed metal lip) with deterministic jitter.
enum class CapStyle : uint8_t { kPlain, kMeat, kMeatLimb, kInsect, kBone, kWood, kStone, kIce, kMetal, kSpectral };
struct CapRing { float frac, offset, jitter, spike, uv; bool lip; int16_t shade; };
struct CapRecipe { const CapRing* rings; unsigned count; float centre_offset, centre_jitter; int16_t centre_shade; };

CapRecipe cap_recipe(CapStyle s) {
    static const CapRing meat[] = {{0.58f, 0.05f, 0.05f, 0.0f, 0.62f, false, 200}};
    static const CapRing meat_limb[] = {{0.60f, 0.05f, 0.04f, 0.0f, 0.62f, false, 200},
                                        {0.24f, 0.06f, 0.00f, 0.0f, 0.18f, false, 225},
                                        {0.21f, 0.30f, 0.02f, 0.0f, 0.16f, false, 235}};
    static const CapRing insect[] = {{0.86f, -0.05f, 0.02f, 0.0f, 0.90f, true, 150},
                                     {0.50f, 0.09f, 0.03f, 0.0f, 0.50f, false, 215}};
    static const CapRing bone[] = {{0.55f, 0.00f, 0.06f, 0.16f, 0.55f, false, 140}};
    static const CapRing wood[] = {{0.72f, 0.00f, 0.05f, 0.42f, 0.72f, false, 150},
                                   {0.35f, 0.08f, 0.06f, 0.0f, 0.35f, false, 160}};
    static const CapRing stone[] = {{0.62f, 0.00f, 0.14f, 0.0f, 0.62f, false, 125},
                                    {0.30f, 0.02f, 0.12f, 0.0f, 0.30f, false, 118}};
    static const CapRing ice[] = {{0.50f, 0.20f, 0.03f, 0.0f, 0.50f, false, 230}};
    static const CapRing metal[] = {{0.86f, -0.10f, 0.07f, 0.0f, 0.90f, true, 160},
                                    {0.50f, -0.14f, 0.03f, 0.0f, 0.50f, false, 80}};
    static const CapRing spectral[] = {{0.60f, 0.16f, 0.05f, 0.0f, 0.60f, false, 255}};
    switch (s) {
        case CapStyle::kMeat: return {meat, 1, -0.02f, 0.03f, 212};
        case CapStyle::kMeatLimb: return {meat_limb, 3, 0.36f, 0.0f, 240};
        case CapStyle::kInsect: return {insect, 2, 0.13f, 0.02f, 220};
        case CapStyle::kBone: return {bone, 1, -0.10f, 0.03f, 90};
        case CapStyle::kWood: return {wood, 2, 0.12f, 0.06f, 165};
        case CapStyle::kStone: return {stone, 2, 0.00f, 0.12f, 112};
        case CapStyle::kIce: return {ice, 1, 0.45f, 0.0f, 245};
        case CapStyle::kMetal: return {metal, 2, -0.16f, 0.0f, 70};
        case CapStyle::kSpectral: return {spectral, 1, 0.32f, 0.0f, 255};
        default: return {nullptr, 0, 0.0f, 0.0f, 135};
    }
}

float cap_noise(uint32_t pid, uint32_t salt) {
    uint32_t h = pid * 0x9E3779B1u ^ salt * 0x85EBCA77u;
    h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12;
    return static_cast<float>(h & 0xFFFFu) / 32767.5f - 1.0f;
}
}  // namespace

namespace {
bool torso_like(LimbRole r) { return r == LimbRole::kTorso || r == LimbRole::kUpperTorso || r == LimbRole::kLowerTorso; }

// Which wound a loop shows, from the anatomy on both sides of the cut, its size in body heights and where it is (0 the feet, 1
// the top). side: 1 the end of a limb that was pushed into the other piece, -1 the hole it leaves there, 0 cut through the body.
CutSite cut_site(LimbRole self, LimbRole other, bool core, int side, float size, float level) {
    using L = LimbRole;
    auto is = [](L r, std::initializer_list<L> set) { return std::find(set.begin(), set.end(), r) != set.end(); };
    if (size < 0.016f) return CutSite::kSmall;
    const L limb = side < 0 ? other : self;
    if (is(limb, {L::kHead, L::kNeck}) || (!side && is(other, {L::kHead, L::kNeck}))) return size > 0.16f ? CutSite::kWaist : CutSite::kNeck;   // a hunched beast: that wide it is the chest
    if (is(limb, {L::kTail}) || (!side && is(other, {L::kTail}))) return CutSite::kTail;
    if (size < 0.045f && is(limb, {L::kHorn, L::kArmour, L::kAccessory})) return CutSite::kSmall;
    if (side < 0) return size > 0.15f ? CutSite::kWaist : CutSite::kShoulder;
    const bool self_torso = torso_like(self) || (core && self == L::kUnknown);
    if (!side && self_torso && is(other, {L::kArm, L::kHand, L::kClaw, L::kWing, L::kLeg, L::kFoot})) return size > 0.15f ? CutSite::kWaist : CutSite::kShoulder;
    if (is(self, {L::kArm, L::kHand, L::kClaw, L::kWing})) return CutSite::kArm;
    if (is(self, {L::kLeg, L::kFoot})) return CutSite::kLeg;
    if (size > 0.12f) return CutSite::kWaist;
    if (is(self, {L::kSegment})) return CutSite::kTail;
    return side > 0 ? (level > 0.5f ? CutSite::kArm : CutSite::kLeg) : size > 0.045f ? CutSite::kLeg : CutSite::kArm;
}

// Ear clipping of a ring in the plane of its opening; corners as indices into the ring.
void triangulate_ring(const WeldedMesh& w, const std::vector<uint32_t>& ring, const RingShape& s, std::vector<std::array<uint32_t, 3>>& out) {
    std::vector<std::array<float, 2>> q(ring.size());
    std::vector<uint32_t> left(ring.size());
    for (size_t i = 0; i < ring.size(); ++i) {
        const float d[3] = {w.pos[ring[i]][0] - s.c[0], w.pos[ring[i]][1] - s.c[1], w.pos[ring[i]][2] - s.c[2]};
        q[i] = {dot3(d, s.u), dot3(d, s.v)};
        left[i] = static_cast<uint32_t>(i);
    }
    auto area2 = [&](uint32_t a, uint32_t b, uint32_t c) {
        return (q[b][0] - q[a][0]) * (q[c][1] - q[a][1]) - (q[b][1] - q[a][1]) * (q[c][0] - q[a][0]);
    };
    while (left.size() > 3) {
        size_t pick = 0;
        float best = -1e30f;
        for (size_t i = 0; i < left.size(); ++i) {
            const uint32_t a = left[(i + left.size() - 1) % left.size()], b = left[i], c = left[(i + 1) % left.size()];
            const float ar = area2(a, b, c);
            bool ear = ar > 0.0f;
            for (size_t j = 0; ear && j < left.size(); ++j) {
                const uint32_t p = left[j];
                if (p == a || p == b || p == c) continue;
                ear = !(area2(a, b, p) > 0.0f && area2(b, c, p) > 0.0f && area2(c, a, p) > 0.0f);
            }
            const float len = std::hypot(q[a][0] - q[c][0], q[a][1] - q[c][1]);
            const float score = ear ? ar / std::max(len * len, 1e-12f) : -1e20f + ar;     // fat ears first; without one take the least bad
            if (score > best) { best = score; pick = i; }
        }
        out.push_back({left[(pick + left.size() - 1) % left.size()], left[pick], left[(pick + 1) % left.size()]});
        left.erase(left.begin() + static_cast<ptrdiff_t>(pick));
    }
    if (left.size() == 3) out.push_back({left[0], left[1], left[2]});
}
// Opens the joints of a piece (LimbJoint): own[t] is the place of the mesh's triangle t in out.tris, or -1. New corners go into
// `out` and `w`; mark[corner] is the piece that was attached there.
struct JointCutter {
    const Mesh& mesh;
    Mesh& out;
    WeldedMesh& w;
    std::vector<int32_t>& own;
    std::vector<uint8_t>& mark;
    std::vector<uint8_t> dropped;                 // of out.tris
    size_t first_new;
    struct Point { float b[3]; float p[3]; };     // in one triangle: weights of its corners, position

    // the vertex of a point; far = 1: an old corner itself
    uint32_t vertex(const MeshTri& t, const Point& q, uint8_t other) {
        const uint32_t v[3] = {t.i0, t.i1, t.i2};
        for (int k = 0; k < 3; ++k) if (q.b[k] > 0.9995f) return v[k];
        const uint32_t id = static_cast<uint32_t>(out.pos.size() / 3);
        const int main = q.b[0] >= q.b[1] ? (q.b[0] >= q.b[2] ? 0 : 2) : (q.b[1] >= q.b[2] ? 1 : 2);
        auto blend = [&](std::vector<float>& a, unsigned n) {
            if (a.size() < static_cast<size_t>(id) * n) return;
            for (unsigned k = 0; k < n; ++k) a.push_back(q.b[0] * a[n * v[0] + k] + q.b[1] * a[n * v[1] + k] + q.b[2] * a[n * v[2] + k]);
        };
        out.pos.insert(out.pos.end(), {q.p[0], q.p[1], q.p[2]});
        if (!out.uv.empty()) blend(out.uv, 2);
        if (!out.uv2.empty()) blend(out.uv2, 2);
        if (!out.nrm.empty()) blend(out.nrm, 3);
        if (!out.shade.empty()) {
            const int16_t *s = out.shade.data();
            const int16_t a = s[v[0]], b = s[v[1]], c = s[v[2]];
            out.shade.push_back(a < 0 || b < 0 || c < 0 ? int16_t(-1) : static_cast<int16_t>(q.b[0] * static_cast<float>(a) + q.b[1] * static_cast<float>(b) + q.b[2] * static_cast<float>(c) + 0.5f));
        }
        if (!out.vflags.empty()) out.vflags.push_back(out.vflags[v[main]]);
        const float eps2 = 4.0e-6f * w.diag * w.diag;       // the same place as an earlier corner?
        auto same = [&](uint32_t pid) {
            const float d[3] = {w.pos[pid][0] - q.p[0], w.pos[pid][1] - q.p[1], w.pos[pid][2] - q.p[2]};
            return dot3(d, d) < eps2;
        };
        uint32_t pid = static_cast<uint32_t>(w.pos.size());
        for (int k = 0; k < 3; ++k) if (same(w.v_pid[v[k]])) pid = w.v_pid[v[k]];
        for (size_t i = first_new; i < w.pos.size() && pid == w.pos.size(); ++i) if (same(static_cast<uint32_t>(i))) pid = static_cast<uint32_t>(i);
        if (pid == w.pos.size()) { w.pos.push_back({q.p[0], q.p[1], q.p[2]}); mark.push_back(other); }
        else mark[pid] = other;
        w.v_pid.push_back(pid);
        return id;
    }
    void drop(uint32_t t) { dropped[static_cast<size_t>(own[t])] = 1; own[t] = -1; }
    void add(const MeshTri& like, uint32_t a, uint32_t b, uint32_t c) {
        if (a == b || b == c || c == a) return;
        MeshTri t = like;
        t.i0 = a; t.i1 = b; t.i2 = c;
        out.tris.push_back(t);
        dropped.push_back(0);
    }
    Point corner(const MeshTri& t, int k) const {
        const uint32_t v = k == 0 ? t.i0 : k == 1 ? t.i1 : t.i2;
        Point q{{0, 0, 0}, {mesh.pos[3 * v], mesh.pos[3 * v + 1], mesh.pos[3 * v + 2]}};
        q.b[k] = 1.0f;
        return q;
    }
    static Point between(const Point& a, const Point& b, float f) {
        Point q;
        for (int k = 0; k < 3; ++k) { q.b[k] = a.b[k] + f * (b.b[k] - a.b[k]); q.p[k] = a.p[k] + f * (b.p[k] - a.p[k]); }
        return q;
    }

    void slice(const LimbJoint& j) {
        for (const auto& [t, bits] : j.limb_tris) {
            if (own[t] < 0) continue;
            const MeshTri tri = out.tris[static_cast<size_t>(own[t])];
            drop(t);
            const int g[3] = {bits & 1, (bits >> 1) & 1, (bits >> 2) & 1}, gone = g[0] + g[1] + g[2];
            if (gone == 3) continue;
            int k = 0;
            while (g[k] != (gone == 1)) ++k;
            const Point a = corner(tri, k), b = corner(tri, (k + 1) % 3), c = corner(tri, (k + 2) % 3);
            auto high = [&](const Point& q) { return (q.p[0] - j.at[0]) * j.out[0] + (q.p[1] - j.at[1]) * j.out[1] + (q.p[2] - j.at[2]) * j.out[2]; };
            const float ha = high(a), hb = high(b), hc = high(c);
            const uint32_t p = vertex(tri, between(a, b, std::clamp(ha / (ha - hb), 0.0f, 1.0f)), j.other), q = vertex(tri, between(a, c, std::clamp(ha / (ha - hc), 0.0f, 1.0f)), j.other);
            if (gone == 1) {
                const uint32_t vb = vertex(tri, b, j.other), vc = vertex(tri, c, j.other);
                add(tri, p, vb, vc);
                add(tri, p, vc, q);
            } else add(tri, vertex(tri, a, j.other), p, q);
        }
    }

    void hole(const LimbJoint& j) {
        const size_t m = j.hole.size() / 3;
        std::vector<Point> rest, in, off, split;
        std::vector<std::vector<Point>> parts;
        for (uint32_t t : j.other_tris) {
            if (own[t] < 0) continue;
            const MeshTri tri = out.tris[static_cast<size_t>(own[t])];
            auto dist = [&](size_t i, const Point& q) {
                const float *h0 = &j.hole[3 * i], *h1 = &j.hole[3 * ((i + 1) % m)], e[3] = {h1[0] - h0[0], h1[1] - h0[1], h1[2] - h0[2]};
                float n[3];
                cross3(j.out, e, n);
                unit3(n);
                return (q.p[0] - h0[0]) * n[0] + (q.p[1] - h0[1]) * n[1] + (q.p[2] - h0[2]) * n[2];
            };
            const float eps = 1.0e-3f * w.diag;
            auto clip = [&](size_t i, bool keep_outside) {
                in.clear(); off.clear();
                for (size_t k = 0; k < rest.size(); ++k) {
                    const Point &a = rest[k], &b = rest[(k + 1) % rest.size()];
                    float da = dist(i, a), db = dist(i, b);
                    if (std::fabs(da) < eps) da = 0; if (std::fabs(db) < eps) db = 0;
                    if (da >= 0) in.push_back(a);
                    if (da <= 0) off.push_back(a);
                    if ((da > 0 && db < 0) || (da < 0 && db > 0)) { const Point c = between(a, b, da / (da - db)); in.push_back(c); off.push_back(c); if (keep_outside) split.push_back(c); }
                }
            };
            rest = {corner(tri, 0), corner(tri, 1), corner(tri, 2)};
            for (size_t i = 0; i < m && rest.size() >= 3; ++i) { clip(i, false); rest = in; }
            if (rest.size() < 3) continue;                     // only its box is touched
            std::vector<uint8_t> matters(m, 0);
            for (size_t i = 0; i < m; ++i) { int on = 0; for (const Point& q : rest) on += std::fabs(dist(i, q)) < 1.5f * eps; matters[i] = on >= 2; }
            for (int k = 0; k < 3; ++k) {                      // corners that vanish, or stay on a side that is not opened
                const Point c = corner(tri, k);
                bool inside = true;
                for (size_t i = 0; i < m; ++i) inside = inside && dist(i, c) > -eps;
                if (inside) mark[w.v_pid[k == 0 ? tri.i0 : k == 1 ? tri.i1 : tri.i2]] = j.limb;
            }
            drop(t);
            parts.clear(); split.clear();
            rest = {corner(tri, 0), corner(tri, 1), corner(tri, 2)};
            for (size_t i = 0; i < m && rest.size() >= 3; ++i) {
                if (!matters[i]) continue;
                clip(i, true);
                if (off.size() >= 3) parts.push_back(off);
                rest = in;
            }
            for (std::vector<Point>& poly : parts) {
                std::vector<Point> full;                       // with the points of the neighbours on its edges
                for (size_t k = 0; k < poly.size(); ++k) {
                    const Point &a = poly[k], &b = poly[(k + 1) % poly.size()];
                    full.push_back(a);
                    const float e[3] = {b.p[0] - a.p[0], b.p[1] - a.p[1], b.p[2] - a.p[2]}, l2 = dot3(e, e);
                    std::vector<std::pair<float, const Point*>> on;
                    for (const Point& c : split) {
                        const float d[3] = {c.p[0] - a.p[0], c.p[1] - a.p[1], c.p[2] - a.p[2]}, f = l2 > 0 ? dot3(d, e) / l2 : 0.0f;
                        if (f * f * l2 < eps * eps || (1 - f) * (1 - f) * l2 < eps * eps || f <= 0 || f >= 1) continue;
                        const float r[3] = {d[0] - f * e[0], d[1] - f * e[1], d[2] - f * e[2]};
                        if (dot3(r, r) < 0.25f * eps * eps) on.push_back({f, &c});
                    }
                    std::sort(on.begin(), on.end(), [](const auto& x, const auto& y) { return x.first < y.first; });
                    for (size_t i = 0; i < on.size(); ++i) if (!i || (on[i].first - on[i - 1].first) * std::sqrt(l2) > eps) full.push_back(*on[i].second);
                }
                size_t from = 0;                               // the fan with the fattest thinnest triangle
                float best = -1;
                auto area = [&](size_t a, size_t b, size_t c) {
                    const float u[3] = {full[b].p[0] - full[a].p[0], full[b].p[1] - full[a].p[1], full[b].p[2] - full[a].p[2]}, v[3] = {full[c].p[0] - full[a].p[0], full[c].p[1] - full[a].p[1], full[c].p[2] - full[a].p[2]};
                    float x[3];
                    cross3(u, v, x);
                    return len3(x);
                };
                const size_t n = full.size();
                for (size_t o = 0; o < n; ++o) {
                    float least = 1e30f;
                    for (size_t k = 1; k + 1 < n; ++k) least = std::min(least, area(o, (o + k) % n, (o + k + 1) % n));
                    if (least > best) { best = least; from = o; }
                }
                std::vector<uint32_t> v(n);
                for (size_t k = 0; k < n; ++k) v[k] = vertex(tri, full[k], j.limb);
                for (size_t k = 1; k + 1 < n; ++k) add(tri, v[from], v[(from + k) % n], v[(from + k + 1) % n]);
            }
        }
    }

    void run(const LimbAnalysis& an, unsigned index) {
        dropped.assign(out.tris.size(), 0);
        first_new = w.pos.size();
        for (const LimbJoint& j : an.joints) {
            if (j.limb == index && !j.limb_tris.empty()) slice(j);
            if (j.other == index && !j.other_tris.empty()) hole(j);
        }
        size_t keep = 0;
        for (size_t i = 0; i < out.tris.size(); ++i) if (!dropped[i]) out.tris[keep++] = out.tris[i];
        out.tris.resize(keep);
    }
};
}  // namespace

std::unique_ptr<Mesh> limb_submesh(const Mesh& mesh, uint8_t code, uint8_t limb_mat, bool modelled) {
    if (limb_mat & kLimbNoBomb) {       // a bomber's piece: cut from the body without the bomb, as GoreTracker planned it
        Mesh body = mesh;
        limb_strip_bomb(body);
        return limb_submesh(body, code, static_cast<uint8_t>(limb_mat & ~kLimbNoBomb), modelled);
    }
    const bool whole = code == 0;       // a part of an articulated rig, thrown whole
    const unsigned pieces = whole ? 1u : code >> 4, index = whole ? 0u : (code & 15u) - 1u;
    // pieces == 1 only for a secondary-breakage half of a whole articulated part (limb_piece_code(1, 0) | kLimbHalf)
    if (pieces < 1 || pieces > kLimbMaxPieces || index >= pieces) return nullptr;
    if (!whole && pieces == 1 && !(limb_mat & kLimbHalf)) return nullptr;
    const std::shared_ptr<const LimbAnalysis> an = limb_analyse(mesh, pieces);
    const std::vector<uint8_t>& assign = an->assign;
    if (assign.size() != mesh.tris.size()) return nullptr;
    const bool halved = (limb_mat & kLimbHalf) != 0;
    if (halved && !an->breakable[index]) return nullptr;
    const uint8_t half_sel = (limb_mat & kLimbHalfB) ? 1u : 0u;
    // cell per triangle: the piece index; the other half of a broken piece is cell 10
    auto cell = [&](size_t t) -> unsigned {
        const unsigned c = assign[t];
        return (halved && c == index && an->half[t] != half_sel) ? 10u : c;
    };
    auto out = std::make_unique<Mesh>();
    out->path = mesh.path; out->mesh_type = mesh.mesh_type; out->complete = mesh.complete; out->notes = mesh.notes;
    out->strips = mesh.strips; out->two_texture_items = mesh.two_texture_items;
    out->model = mesh.model; out->lodrec = mesh.lodrec; out->model_base = mesh.model_base;
    out->pos = mesh.pos; out->uv = mesh.uv; out->uv2 = mesh.uv2; out->nrm = mesh.nrm;
    out->shade = mesh.shade; out->vflags = mesh.vflags; out->lightmaps = mesh.lightmaps;
    std::vector<int32_t> own(mesh.tris.size(), -1);
    for (size_t t = 0; t < mesh.tris.size(); ++t) {
        if (cell(t) == index && !an->second_layer[t]) {
            MeshTri tri = mesh.tris[t];
            tri.cull = 0;   // double-sided so tumbling severed parts never vanish from behind
            own[t] = static_cast<int32_t>(out->tris.size());
            out->tris.push_back(tri);
        }
    }
    if (out->tris.empty()) return nullptr;

    // Every open end of the piece's solid shells: cut seams, joints with another piece, other holes.
    WeldedMesh w = weld_mesh_positions(mesh);
    if (w.pos.empty()) return out;
    std::vector<uint8_t> mark(w.pos.size(), MeshTopology::kNone);
    if (!an->joints.empty()) JointCutter{mesh, *out, w, own, mark, {}, 0}.run(*an, index);
    std::vector<MeshTri> all = out->tris;
    std::vector<uint8_t> owner(all.size(), static_cast<uint8_t>(index));
    for (size_t t = 0; t < mesh.tris.size(); ++t) {
        const unsigned c = cell(t);
        if (c != index && !an->second_layer[t]) { all.push_back(mesh.tris[t]); owner.push_back(static_cast<uint8_t>(c)); }
    }
    MeshTopology topo = mesh_topology(all, owner, w, whole ? 2.5f : 0.42f);
    const float body_h = std::max(w.bmax[1] - w.bmin[1], 1e-4f);
    LimbRole roles[kLimbMaxPieces + 1];
    limb_piece_roles(mesh, *an, roles);
    roles[kLimbMaxPieces] = roles[index];
    // Hoods, robes, breastplates: open shells. With nothing of the piece inside they would look hollow, so they count as bodies.
    for (size_t i = 0; i < topo.shells.size(); ++i) {
        MeshTopology::Shell& c = topo.shells[i];
        if (c.piece == index && c.bowl && !hard_part(roles[index]) && !filled_bowl(topo, static_cast<int>(i), w)) c.solid = true;
    }
    struct Opening { const MeshTopology::Ring* ring; RingShape shape; CutKind kind; unsigned other; bool made, part; };
    std::vector<Opening> openings;
    std::deque<MeshTopology::Ring> parts;
    std::vector<uint8_t> cut;                     // per edge: 1 = the cut went through here, 2 = a joint opened it
    auto take = [&](const MeshTopology::Ring& r, const RingShape& shape, size_t seams, size_t made, bool part) {
        const size_t n = r.p.size();
        const bool joint = made * 3 >= n;
        if (!topo.shells[r.shell].solid && !joint) return;
        Opening o{&r, shape, CutKind::kOpening, 11u, joint, part};
        const Hole hole = judge_hole(topo, r, o.shape, w);
        if (hole == Hole::kCrack) return;
        // the piece on the other side: across the cut edges, else the nearest one
        unsigned votes[kLimbMaxPieces + 1] = {};
        for (size_t i = 0; i < n; ++i) {
            if (r.beyond[i] <= kLimbMaxPieces) ++votes[r.beyond[i]];
            else if (joint && mark[r.p[i]] <= kLimbMaxPieces) ++votes[mark[r.p[i]]];
        }
        const unsigned* most = std::max_element(votes, votes + kLimbMaxPieces + 1);
        if (*most) o.other = static_cast<unsigned>(most - votes);
        if (seams * 4 >= n && !joint) o.kind = CutKind::kSeam;
        else if (joint || whole || (hole == Hole::kWound && !topo.shells[r.shell].bowl)) {
            o.kind = CutKind::kJoint;
            if (o.other > kLimbMaxPieces) o.other = nearest_piece(topo, w, o.shape.c, index);
        }
        if (o.shape.area < 0.28f * o.shape.radius * o.shape.radius) o.kind = CutKind::kOpening;      // a slit
        openings.push_back(std::move(o));
    };
    for (const MeshTopology::Ring& r : topo.rings) {
        const size_t n = r.p.size();
        if (topo.shells[r.shell].piece != index || n < 3 || n > 96) continue;
        cut.assign(n, 0);
        size_t seams = 0, made = 0;
        for (size_t i = 0; i < n; ++i) {
            if (r.beyond[i] != MeshTopology::kNone) { cut[i] = 1; ++seams; }
            else if (mark[r.p[i]] != MeshTopology::kNone && mark[r.p[(i + 1) % n]] == mark[r.p[i]]) { cut[i] = 2; ++made; }
        }
        // a cut across an open shell (the back of a robe): the cut and what was open before are two openings
        if (seams + made >= 2 && n - seams - made >= 2) {
            size_t best = 0, at = 0;
            for (size_t from = 0; from < n; ++from) {
                if (!cut[from] || cut[(from + n - 1) % n]) continue;
                size_t len = 0;
                for (size_t k = 0, gap = 0; k < n && gap < 2; ++k) { if (cut[(from + k) % n]) { len = k + 1; gap = 0; } else ++gap; }
                if (len > best) { best = len; at = from; }
            }
            if (best >= 2 && n - best >= 2) {
                RingShape shape[2];
                size_t count[2][3] = {};
                for (int q = 0; q < 2; ++q) {
                    const size_t from = q ? at + best : at, edges = q ? n - best : best;
                    MeshTopology::Ring& h = parts.emplace_back();
                    h.shell = r.shell;
                    for (size_t k = 0; k <= edges; ++k) {
                        const size_t i = (from + k) % n;
                        h.p.push_back(r.p[i]); h.v.push_back(r.v[i]);
                        h.tri.push_back(k < edges ? r.tri[i] : MeshTopology::kChord);
                        h.beyond.push_back(k < edges ? r.beyond[i] : MeshTopology::kNone);
                        if (k < edges) ++count[q][cut[i]];
                    }
                    h.cuts = count[q][1];
                    shape[q] = ring_shape(w, h.p);
                }
                if (shape[0].ok && shape[1].ok && shape[1].area > 0.3f * shape[0].area && shape[0].area > 0.04f * shape[1].area) {
                    take(parts[parts.size() - 2], shape[0], count[0][1], count[0][2], true);
                    take(parts.back(), shape[1], count[1][1], count[1][2], true);
                    continue;
                }
            }
        }
        take(r, ring_shape(w, r.p), seams, made, false);
    }
    // still without a wound: the opening next to the rest of the body is one
    if (!whole && !hard_part(roles[index]) && std::none_of(openings.begin(), openings.end(), [](const Opening& o) { return o.kind != CutKind::kOpening; })) {
        Opening* best = nullptr;
        float near = 1e30f;
        for (Opening& o : openings) {
            if (o.shape.radius < 0.03f * w.diag || o.shape.area < 0.28f * o.shape.radius * o.shape.radius || sole(o.shape, w)) continue;
            float d2 = 0.0f;
            const unsigned other = nearest_piece(topo, w, o.shape.c, index, &d2);
            if (other <= kLimbMaxPieces && d2 < near) { near = d2; best = &o; o.other = other; }
        }
        if (best) best->kind = CutKind::kJoint;
    }

    // what the back of a triangle shows: raw flesh inside a body, its own cloth or metal on a sheet
    if (!out->vflags.empty())
        for (const MeshTopology::Tri& t : topo.tris)
            if (t.piece == index) for (uint32_t v : t.v) { if (topo.shells[t.shell].solid) out->vflags[v] |= kVertexInsideFlesh; }

    const GoreMaterial m = limb_material(limb_mat);
    const bool armour = (limb_mat & kLimbArmourCap) != 0;
    const bool flesh_cap = m == GoreMaterial::kFlesh || m == GoreMaterial::kCharred;
    const bool ichor_cap = m == GoreMaterial::kIchor || m == GoreMaterial::kAcid;
    const bool limb_piece = index != 0 && an->shape[index].elongated();   // an arm / leg / tail: a bone stub shows
    const CapStyle style = armour ? CapStyle::kMetal :
                           flesh_cap ? (limb_piece ? CapStyle::kMeatLimb : CapStyle::kMeat) :
                           ichor_cap ? CapStyle::kInsect :
                           m == GoreMaterial::kBone ? CapStyle::kBone :
                           m == GoreMaterial::kWood ? CapStyle::kWood :
                           m == GoreMaterial::kStone ? CapStyle::kStone :
                           m == GoreMaterial::kIce ? CapStyle::kIce :
                           (m == GoreMaterial::kEctoplasm || m == GoreMaterial::kGlow) ? CapStyle::kSpectral : CapStyle::kPlain;
    const bool behind = modelled && style != CapStyle::kSpectral && style != CapStyle::kPlain;      // a modelled stump covers it
    const CapRecipe recipe = cap_recipe(style);
    const bool ext = kLimbExtendedCapTextures;
    const bool has_normals = !out->vflags.empty() && (out->vflags[0] & kVertexHasNormal) != 0;
    const float charred = m == GoreMaterial::kCharred ? 0.55f : 1.0f;
    auto shade_of = [&](int16_t s) -> int16_t {
        return has_normals ? int16_t(-1) : static_cast<int16_t>(std::clamp(static_cast<int>(s * charred), 0, 255));
    };
    const int16_t rim_shade = shade_of(m == GoreMaterial::kCharred ? 168 : (flesh_cap || ichor_cap) ? 188 : 112);
    const uint8_t cap_vflag = has_normals ? kVertexHasNormal : uint8_t(0);
    auto append_cap_vert = [&](const float p[3], float u, float v, const float nrm[3], int16_t sh) -> uint32_t {
        const uint32_t idx = static_cast<uint32_t>(out->pos.size() / 3);
        out->pos.push_back(p[0]); out->pos.push_back(p[1]); out->pos.push_back(p[2]);
        if (!out->uv.empty()) { out->uv.push_back(u); out->uv.push_back(v); }
        if (!out->uv2.empty()) { out->uv2.push_back(0.0f); out->uv2.push_back(0.0f); }
        if (!out->nrm.empty()) { out->nrm.push_back(nrm[0]); out->nrm.push_back(nrm[1]); out->nrm.push_back(nrm[2]); }
        if (!out->shade.empty()) out->shade.push_back(sh);
        if (!out->vflags.empty()) out->vflags.push_back(cap_vflag);
        return idx;
    };
    auto add_tri = [&](uint32_t a, uint32_t b, uint32_t c, uint32_t tex, bool one_sided = false, bool turned = false) {
        MeshTri cap{};
        cap.i0 = a; cap.i1 = b; cap.i2 = c;
        cap.tex = tex; cap.tex2 = kNoTexture; cap.lightmap = -1;
        cap.cull = one_sided; cap.sign = turned;
        out->tris.push_back(cap);
    };
    std::vector<std::array<uint32_t, 3>> ears;
    std::vector<std::array<uint32_t, 4>> ring_vert;
    uint32_t loop_no = 0;
    for (Opening& o : openings) {
        RingShape& s = o.shape;
        const std::vector<uint32_t>& ring = o.ring->p;
        const size_t n = ring.size();
        // room behind the cut, in the middle and half way out: to the inner side of the body's far wall, from the highest corner on,
        // or to another part of the piece in there
        float depth = 0.0f, room[2] = {1e30f, 1e30f}, wall[9];
        std::fill_n(wall, 9, 1e30f);
        for (uint32_t p : topo.shells[o.ring->shell].corners) {
            const float d[3] = {s.c[0] - w.pos[p][0], s.c[1] - w.pos[p][1], s.c[2] - w.pos[p][2]};
            depth = std::max(depth, dot3(d, s.n));
        }
        const bool hem = o.kind == CutKind::kOpening && sole(s, w);      // legs that stand in a skirt do not close it
        for (const MeshTopology::Tri& t : topo.tris) {
            if (t.piece != index || (hem && t.shell != o.ring->shell)) continue;
            const float along = -dot3(t.n, s.n);           // the lines run in along -n
            if (std::fabs(along) < 1e-4f || (along < 0.0f && t.shell == o.ring->shell)) continue;
            const float *A = w.pos[t.p[0]].data(), *B = w.pos[t.p[1]].data(), *C = w.pos[t.p[2]].data();
            float a[3][2], a0 = 1e30f, a1 = -1e30f;
            for (int e = 0; e < 3; ++e) {
                const float *P = e == 0 ? A : e == 1 ? B : C, d[3] = {P[0] - s.c[0], P[1] - s.c[1], P[2] - s.c[2]};
                a[e][0] = dot3(d, s.u); a[e][1] = dot3(d, s.v);
                a0 = std::min(a0, a[e][0]); a1 = std::max(a1, a[e][0]);
            }
            if (a0 > 0.56f * s.min_radius || a1 < -0.56f * s.min_radius) continue;
            const float cA[3] = {A[0] - s.c[0], A[1] - s.c[1], A[2] - s.c[2]};
            for (int q = 0; q < 9; ++q) {
                static constexpr float kAt[9][2] = {{0, 0}, {1, 0}, {0.70710678f, 0.70710678f}, {0, 1}, {-0.70710678f, 0.70710678f}, {-1, 0}, {-0.70710678f, -0.70710678f}, {0, -1}, {0.70710678f, -0.70710678f}};
                const float x = 0.55f * s.min_radius * kAt[q][0], y = 0.55f * s.min_radius * kAt[q][1];
                bool in = true;
                for (int e = 0; e < 3 && in; ++e) {        // counter-clockwise from outside: clockwise for who looks in
                    const float *P = a[e], *Q = a[(e + 1) % 3];
                    in = ((Q[0] - P[0]) * (y - P[1]) - (Q[1] - P[1]) * (x - P[0])) * along <= 0.0f;
                }
                if (!in) continue;
                const float d[3] = {cA[0] - x * s.u[0] - y * s.v[0], cA[1] - x * s.u[1] - y * s.v[1], cA[2] - x * s.u[2] - y * s.v[2]}, far = dot3(d, t.n) / along;
                if (far > -1.05f * s.height - 0.01f * s.radius) wall[q] = std::min(wall[q], far);
            }
        }
        room[0] = wall[0];
        room[1] = *std::min_element(wall + 1, wall + 9);
        // a bent opening whose middle lies behind that wall: the stump bulges over it
        const float lift = std::min(0.10f * s.radius - std::min({room[0], room[1], depth}), s.height);
        if (lift > 0.0f) {
            for (int k = 0; k < 3; ++k) s.c[k] += lift * s.n[k];
            depth += lift; room[0] += lift; room[1] += lift;
        }
        room[0] = std::min(room[0], depth);
        room[1] = std::min({room[1], room[0] + 0.55f * s.radius, depth});
        // the border of a card, not the mouth of a body; or closed already by a face of its own: over most of a cut, not only where the
        // tip of something inside comes near it (the throat of a trunk)
        if (o.kind == CutKind::kOpening) {
            if (room[0] < 0.2f * s.radius || room[1] < 0.1f * s.radius) continue;
        } else if (std::count_if(wall, wall + 9, [&](float d) { return std::min(d + std::max(lift, 0.0f), depth) < 0.07f * s.radius; }) >= 5) continue;
        room[0] = std::max(room[0], 0.0f);
        room[1] = std::max(room[1], 0.0f);
        // the bone follows the limb: from the corners next to the ring to its centre, at most about 35 degrees off the normal
        float in[3] = {}, cnt = 0;
        for (const MeshTopology::Tri& t : topo.tris) {
            if (t.shell != o.ring->shell) continue;
            bool touches = false;
            for (uint32_t p : t.p) touches = touches || std::find(ring.begin(), ring.end(), p) != ring.end();
            if (!touches) continue;
            for (uint32_t p : t.p)
                if (std::find(ring.begin(), ring.end(), p) == ring.end()) { for (int k = 0; k < 3; ++k) in[k] += w.pos[p][k]; cnt += 1; }
        }
        float axis[3] = {s.n[0], s.n[1], s.n[2]};
        if (cnt > 0) {
            float d[3] = {s.c[0] - in[0] / cnt, s.c[1] - in[1] / cnt, s.c[2] - in[2] / cnt};
            if (unit3(d)) {
                const float c = dot3(d, s.n);
                if (c > 0.0f) {
                    const float k = c > 0.82f ? 1.0f : 0.82f / std::max(c, 0.2f) * 0.6f;
                    for (int i = 0; i < 3; ++i) axis[i] = s.n[i] * (c > 0.82f ? 0.0f : 1.0f) + d[i] * k;
                    if (!unit3(axis)) std::copy_n(s.n, 3, axis);
                }
            }
        }
        uint32_t skin_tex = kNoTexture;       // the piece's own texture along the ring
        for (const MeshTopology::Tri& t : topo.tris)
            if (t.shell == o.ring->shell && (t.v[0] == o.ring->v[0] || t.v[1] == o.ring->v[0] || t.v[2] == o.ring->v[0])) { skin_tex = all[t.src].tex; break; }
        if (o.kind == CutKind::kOpening) {     // closed with the piece's own surface, a little darker: a sole, a sleeve
            ears.clear();
            triangulate_ring(w, ring, s, ears);
            std::vector<uint32_t> vi(n);
            for (size_t i = 0; i < n; ++i) {
                const uint32_t v = o.ring->v[i];
                const int16_t sh = out->shade.empty() || out->shade[v] < 0 ? int16_t(-1) : static_cast<int16_t>(out->shade[v] * 6 / 10);
                vi[i] = append_cap_vert(w.pos[ring[i]].data(), out->uv.empty() ? 0.0f : out->uv[2 * v], out->uv.empty() ? 0.0f : out->uv[2 * v + 1], s.n, sh);
            }
            for (const auto& e : ears) add_tri(vi[e[0]], vi[e[1]], vi[e[2]], skin_tex);
        } else if (behind) {
            // the same way in as the stump that will cover it (build_caps, gore_caps.h), a little deeper than its deepest hollow
            const float scale = std::min(s.radius, 1.35f * std::max(s.min_radius, 0.35f * s.radius));
            float near = 1e30f;
            for (uint32_t p : ring) near = std::min(near, std::hypot(dot3(w.pos[p].data(), s.u) - dot3(s.c, s.u), dot3(w.pos[p].data(), s.v) - dot3(s.c, s.v)));
            const float inner = std::min(s.radius, 1.7f * std::max(near, 0.3f * s.radius));
            auto deep = [&](float f) {
                const float free = 0.92f * (f < 0.55f ? room[0] + (room[1] - room[0]) * f / 0.55f : room[1] * (1.0f - f) / 0.45f) / scale;
                return scale * 0.5f * free / (free + 0.5f);
            };
            // (a shallow or a bent end has no room for both)
            if (!o.part && room[0] > 0.7f * scale && room[1] > 0.45f * scale && s.height < 0.3f * s.radius) {
                static constexpr float kAt[2] = {0.88f, 0.55f};
                const bool turned = topo.shells[o.ring->shell].turned;
                const float cc[3] = {s.c[0] - axis[0] * deep(0.0f), s.c[1] - axis[1] * deep(0.0f), s.c[2] - axis[2] * deep(0.0f)};
                const uint32_t tex = flesh_cap ? kLimbCapFleshTex : ichor_cap ? kLimbCapIchorTex : style == CapStyle::kBone ? kLimbCapBoneTex : style == CapStyle::kWood ? kLimbCapWoodTex :
                                     style == CapStyle::kStone ? kLimbCapStoneTex : style == CapStyle::kIce ? kLimbCapIceTex : kLimbCapMetalTex;
                const uint32_t centre = append_cap_vert(cc, 128.0f, 128.0f, s.n, shade_of(90));
                ring_vert.assign(n, {});
                for (size_t i = 0; i < n; ++i) {
                    const float* vp = w.pos[ring[i]].data();
                    const float d[3] = {vp[0] - s.c[0], vp[1] - s.c[1], vp[2] - s.c[2]}, x = dot3(d, s.u), y = dot3(d, s.v), r = std::max(std::hypot(x, y), 1e-9f);
                    ring_vert[i][0] = append_cap_vert(vp, 128.0f + 116.0f * x / s.max_radius, 128.0f + 116.0f * y / s.max_radius, s.n, rim_shade);
                    for (int q = 0; q < 2; ++q) {
                        const float f = kAt[q], out_ = f * (1.0f - f) * inner / r, down = deep(f);
                        float p[3];
                        for (int k = 0; k < 3; ++k) p[k] = s.c[k] + out_ * (x * s.u[k] + y * s.v[k]) + f * f * d[k] - axis[k] * down;
                        ring_vert[i][q + 1] = append_cap_vert(p, 128.0f + 64.0f * f * x / s.max_radius, 128.0f + 64.0f * f * y / s.max_radius, s.n, shade_of(q ? 100 : 120));
                    }
                }
                for (size_t i = 0; i < n; ++i) {
                    const std::array<uint32_t, 4>&a = ring_vert[i], &b = ring_vert[(i + 1) % n];
                    for (int q = 0; q < 2; ++q) { add_tri(a[q], b[q], b[q + 1], tex, true, turned); add_tri(a[q], b[q + 1], a[q + 1], tex, true, turned); }
                    add_tri(a[2], b[2], centre, tex, true, turned);     // from behind it would show through a thin wall
                }
            }
        } else {
            ++loop_no;
            const uint32_t interior_tex = flesh_cap ? kLimbCapFleshTex : ichor_cap ? kLimbCapIchorTex :
                                          !ext ? skin_tex :
                                          style == CapStyle::kBone ? kLimbCapBoneTex : style == CapStyle::kWood ? kLimbCapWoodTex :
                                          style == CapStyle::kStone ? kLimbCapStoneTex : style == CapStyle::kIce ? kLimbCapIceTex :
                                          style == CapStyle::kMetal ? kLimbCapMetalTex :
                                          style == CapStyle::kSpectral ? kLimbCapSpectralTex : skin_tex;
            // a cut through a thin plate (wing, blade) gets the plain flat fan: no rings sticking out of a sliver
            const bool thin = s.max_radius < 0.02f * w.diag;
            const unsigned rings = thin ? 0u : recipe.count;
            const float R = s.max_radius;
            const float centre_off = thin ? 0.0f : (recipe.centre_offset + recipe.centre_jitter * cap_noise(loop_no, 0xC0u)) * R;
            const float cc[3] = {s.c[0] + s.n[0] * centre_off, s.c[1] + s.n[1] * centre_off, s.c[2] + s.n[2] * centre_off};
            const uint32_t centre = append_cap_vert(cc, 128.0f, 128.0f, s.n, shade_of(thin ? 135 : recipe.centre_shade));
            ring_vert.assign(n, {});
            for (size_t i = 0; i < n; ++i) {          // per corner: level 0 = the rim itself
                const float* vp = w.pos[ring[i]].data();
                const float d[3] = {vp[0] - s.c[0], vp[1] - s.c[1], vp[2] - s.c[2]};
                const float pu = std::clamp(dot3(d, s.u) / s.max_radius, -1.0f, 1.0f), pv = std::clamp(dot3(d, s.v) / s.max_radius, -1.0f, 1.0f);
                ring_vert[i][0] = append_cap_vert(vp, 128.0f + pu * 116.0f, 128.0f + pv * 116.0f, s.n, rim_shade);
                for (unsigned r = 0; r < rings; ++r) {
                    const CapRing& ring_r = recipe.rings[r];
                    const float spike = ring_r.spike > 0.0f && (cap_noise(ring[i], 0x51u + r) > 0.0f) ? ring_r.spike : 0.0f;
                    const float off = (ring_r.offset + ring_r.jitter * cap_noise(ring[i], 0xA0u + r) + spike) * R;
                    float p[3], nr[3] = {s.n[0], s.n[1], s.n[2]};
                    for (int k = 0; k < 3; ++k) p[k] = s.c[k] + d[k] * ring_r.frac + s.n[k] * off;
                    if (style == CapStyle::kIce) {      // facet normals tilt outward so the crystal catches light
                        const float dl = std::max(1e-6f, len3(d));
                        for (int k = 0; k < 3; ++k) nr[k] = s.n[k] + 0.6f * d[k] / dl;
                        unit3(nr);
                    }
                    ring_vert[i][r + 1] = append_cap_vert(p, 128.0f + pu * 116.0f * ring_r.uv, 128.0f + pv * 116.0f * ring_r.uv, nr, shade_of(ring_r.shade));
                }
            }
            for (size_t i = 0; i < n; ++i) {
                const std::array<uint32_t, 4>&a = ring_vert[i], &b = ring_vert[(i + 1) % n];
                for (unsigned r = 0; r < rings; ++r) {
                    const uint32_t tex = recipe.rings[r].lip ? skin_tex : interior_tex;    // a lip shows the shell / plate itself
                    add_tri(a[r], b[r], b[r + 1], tex);
                    add_tri(a[r], b[r + 1], a[r + 1], tex);
                }
                add_tri(a[rings], b[rings], centre, interior_tex);
            }
        }
        CutLoop l;
        // a stump has 36 corners round its rim: leave out what bends the outline least
        std::vector<uint32_t> keep(n);
        std::iota(keep.begin(), keep.end(), 0u);
        while (keep.size() > 32) {
            size_t least = 0;
            float bend = 1e30f;
            for (size_t i = 0; i < keep.size(); ++i) {
                const float *a = w.pos[ring[keep[(i + keep.size() - 1) % keep.size()]]].data(), *b = w.pos[ring[keep[i]]].data(), *c = w.pos[ring[keep[(i + 1) % keep.size()]]].data();
                const float ab[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, ac[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
                float x[3];
                cross3(ab, ac, x);
                if (const float h = len3(x); h < bend) { bend = h; least = i; }
            }
            keep.erase(keep.begin() + static_cast<ptrdiff_t>(least));
        }
        l.ring.reserve(3 * keep.size());
        for (uint32_t i : keep) l.ring.insert(l.ring.end(), w.pos[ring[i]].begin(), w.pos[ring[i]].end());
        l.skin.reserve(7 * keep.size());
        for (size_t at = 0; at < keep.size(); ++at) {
            const size_t i = keep[at];
            const float *a = w.pos[ring[keep[(at + 1) % keep.size()]]].data(), *b = w.pos[ring[i]].data();   // the triangle's own direction of the edge
            if (o.ring->tri[i] == MeshTopology::kChord) {     // no skin here: the closing of the other part, about square to the cut
                float mid[3] = {0.5f * (a[0] + b[0]) - s.c[0], 0.5f * (a[1] + b[1]) - s.c[1], 0.5f * (a[2] + b[2]) - s.c[2]};
                const float up = dot3(mid, s.n);
                for (int k = 0; k < 3; ++k) mid[k] -= up * s.n[k];
                if (!unit3(mid)) std::copy_n(s.u, 3, mid);
                l.skin.insert(l.skin.end(), {-s.n[0], -s.n[1], -s.n[2], mid[0], mid[1], mid[2], 0.35f * s.radius});
                continue;
            }
            const MeshTopology::Tri& t = topo.tris[o.ring->tri[i]];
            const float *p0 = w.pos[t.p[0]].data(), *p1 = w.pos[t.p[1]].data(), *p2 = w.pos[t.p[2]].data();
            const float e1[3] = {p1[0] - p0[0], p1[1] - p0[1], p1[2] - p0[2]}, e2[3] = {p2[0] - p0[0], p2[1] - p0[1], p2[2] - p0[2]};
            float fn[3], along[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, away[3];
            cross3(e1, e2, fn);
            if (!unit3(fn) || !unit3(along)) { std::copy_n(s.n, 3, fn); for (int k = 0; k < 3; ++k) away[k] = -s.n[k]; }
            else cross3(fn, along, away);
            float reach = 0.0f;
            for (const float* q : {p0, p1, p2}) { const float d[3] = {q[0] - a[0], q[1] - a[1], q[2] - a[2]}; reach = std::max(reach, dot3(d, away)); }
            if (o.made) reach = std::max(reach, 0.35f * s.radius);      // the skin goes on beyond the slivers next to the cut
            l.skin.insert(l.skin.end(), {away[0], away[1], away[2], fn[0], fn[1], fn[2], reach});
        }
        std::copy_n(s.c, 3, l.centre);
        std::copy_n(s.n, 3, l.normal);
        std::copy_n(axis, 3, l.axis);
        l.radius = s.radius; l.min_radius = s.min_radius; l.room[0] = room[0]; l.room[1] = room[1];
        l.kind = o.kind;
        int side = 0;
        if (float best = 1e30f; o.made)
            for (const LimbJoint& j : an->joints) {
                const float d[3] = {j.at[0] - s.c[0], j.at[1] - s.c[1], j.at[2] - s.c[2]};
                if ((j.limb != index && j.other != index) || len3(d) >= best) continue;
                best = len3(d);
                side = j.limb == index ? 1 : -1;
            }
        l.site = cut_site(roles[index], o.other < 11u ? roles[o.other] : LimbRole::kUnknown, index == 0, side, s.radius / body_h, (s.c[1] - w.bmin[1]) / body_h);
        out->cut_loops.push_back(std::move(l));
    }
    return out;
}

namespace {
constexpr size_t kMaxLimbsCarnage = 480;   // Carnage keeps more remains (still bounded)
constexpr size_t kMaxEventPieces = 96;     // limit per articulated body

bool carnage_level(GoreLevel level) { return static_cast<unsigned>(level) > static_cast<unsigned>(GoreLevel::kExtreme); }

bool torso_role(LimbRole r) { return r == LimbRole::kTorso || r == LimbRole::kUpperTorso || r == LimbRole::kLowerTorso; }
}  // namespace

// Contact schedule after the first landing: material restitution, bounce durations, slide fractions and the wet skid.
// The piece's t1, velocity, gravity and rest_y are set. Shared by severed pieces and their secondary-breakage halves.
static void limb_plan_bounces(float& t1, float& t2, float& t3, float& bounce_vy, float& bounce2_vy, float& slide, float& slide2,
                       float& skid, const float velocity[3], float gravity, bool falls, GoreMaterial mat,
                       const LimbMaterialPhysics& mp, float e_scale, float slide_mult, float skid_mult) {
    const float vy_contact = velocity[1] - gravity * t1;
    const float e1 = std::clamp(mp.restitution * e_scale, 0.0f, 0.62f);
    const float e2 = std::clamp(mp.restitution2 * e_scale, 0.0f, 0.5f);
    slide = std::min(0.75f, mp.friction * slide_mult);
    slide2 = slide * 0.52f;
    bounce_vy = std::max(0.0f, -vy_contact * e1);
    t2 = bounce_vy > 0.35f ? 2.0f * bounce_vy / gravity : 0.0f;
    bounce2_vy = t2 > 0.0f ? bounce_vy * e2 : 0.0f;
    t3 = bounce2_vy > 0.28f ? 2.0f * bounce2_vy / gravity : 0.0f;
    const float hspeed = std::hypot(velocity[0], velocity[2]);
    const float skid_scale = mat == GoreMaterial::kIce ? 0.075f : mat == GoreMaterial::kFlesh ? 0.048f : 0.032f;
    skid = falls ? 0.0f : std::clamp(hspeed * skid_scale * skid_mult, 0.04f, mat == GoreMaterial::kIce ? 0.42f : 0.34f);
}

void LimbTracker::spawn(const DismemberEvent& ev, const SceneObject& part, float birth_time, uint32_t seed,
                        const float* piece, const float* wound, uint8_t code,
                        const GuestRam& ram, const GroundProbe& ground, GoreLevel gore_level, const PieceInfo& info) {
    const bool carnage = carnage_level(gore_level);
    const size_t cap = carnage ? kMaxLimbsCarnage : kMaxLimbs;
    while (limbs_.size() >= cap) limbs_.erase(limbs_.begin());
    Limb l;
    l.obj = part;
    l.obj.limb_piece = code;
    // Strip all death-flash / hit-flash / keyframe-morph / cull state so severed body parts show their
    // genuine enemy textures and raw-meat cut caps instead of glowing bright white or vanishing on edges.
    l.obj.tex_override = 0;
    l.obj.tex_sel = -1;
    l.obj.bright = 0;
    l.obj.vis |= 0x10u;
    l.obj.key_prev_lodrec = 0;
    l.obj.key_period = static_cast<uint8_t>(std::min<uint32_t>(ev.kind, 253) + 1);   // limb pieces: enemy type + 1 (blood and flesh colours of the stumps)
    l.obj.key_age = 0;
    l.obj.morph_lodrec = 0;
    l.obj.morph_w = 0.0f;
    // Each piece gets its own unique synthetic node immediately so frame interpolation matches every
    // piece 1:1 across frames without colliding on the original creature's shared node address.
    l.obj.node = kLimbNodeBase + ((++serial_ & 0x3FFFFFu) << 4);
    l.obj.generation = 1;
    l.obj.parent = 0;
    l.obj.alpha_list = -1;
    l.obj.billboard_applied = 0;
    l.obj.billboard = 0;

    const GoreProfile& prof = gore_profile(ev.kind);
    const LimbKindInfo kinfo = limb_kind_info(ev.kind, ev.anatomy);
    if (prof.material != GoreMaterial::kEctoplasm) {
        l.obj.transparency = 0;
        l.obj.flags &= ~0x800u;
        l.obj.deferred = 0;
    }

    for (int k = 0; k < 9; ++k) l.basis[k] = part.world[k];
    float base_pos[3] = {
        part.world[9] + (ev.use_prev_pose ? ev.shift[0] : 0.0f),
        part.world[10] + (ev.use_prev_pose ? ev.shift[1] : 0.0f),
        part.world[11] + (ev.use_prev_pose ? ev.shift[2] : 0.0f)
    };
    // origin = the pivot in world space at death: the piece's centre of mass (anatomy cache), else its centroid
    if (info.has_com) for (int k = 0; k < 3; ++k) l.pivot[k] = info.com[k];
    else if (piece) for (int k = 0; k < 3; ++k) l.pivot[k] = piece[k];
    for (int k = 0; k < 3; ++k)
        l.origin[k] = base_pos[k] + part.world[k] * l.pivot[0] + part.world[3 + k] * l.pivot[1] + part.world[6 + k] * l.pivot[2];
    for (int k = 0; k < 3; ++k) l.last[k] = base_pos[k];
    l.has_last = true;
    l.born = birth_time;
    if (ev.separation > 0 && ev.element && ev.element <= 4) {
        l.obj.fracture_element = static_cast<uint8_t>(ev.element);
        l.fracture_start = birth_time - std::min(0.085f, ev.separation);
    }

    const float h = ev.height;
    const GoreMaterial mat = ev.element == 3 ? GoreMaterial::kIce :
                             (ev.element == 1 || ev.element == 2) && prof.material == GoreMaterial::kFlesh ? GoreMaterial::kCharred :
                             prof.material;
    l.obj.limb_mat = static_cast<uint8_t>((static_cast<uint8_t>(mat) & 0x0Fu) | (ev.bomb_stripped ? kLimbNoBomb : 0) |
                                          (kinfo.armoured && ev.element != 3 ? kLimbArmourCap : 0));
    const LimbMaterialPhysics mp = limb_material_physics(mat);
    const LimbRole role = info.reliable ? info.role : LimbRole::kUnknown;
    l.role = info.role;
    if (ev.separation > 0 && !ev.element && (mat == GoreMaterial::kFlesh || mat == GoreMaterial::kIchor) &&
        (role == LimbRole::kArm || role == LimbRole::kLeg || role == LimbRole::kTail ||
         role == LimbRole::kClaw || role == LimbRole::kAppendage))
        l.twitch = (seed & 1u ? 1.0f : -1.0f) * (role == LimbRole::kTail ? 0.34f : 0.20f);

    const float scale = len3(&l.basis[0]);
    const float local_r = piece && std::isfinite(piece[3]) && piece[3] > 0.0f ? piece[3] : part.radius;
    const float r = std::isfinite(local_r) ? local_r * (scale > 1e-6f ? scale : 1.0f) : 0.2f * h;

    // World position of this piece's severed wound / joint socket at death
    float wound_w[3] = {};
    if (wound && wound[3] > 0.5f) {
        for (int k = 0; k < 3; ++k)
            wound_w[k] = base_pos[k] + part.world[k] * wound[0] + part.world[3 + k] * wound[1] + part.world[6 + k] * wound[2];
    } else {
        // Articulated sub-part without an explicit cut seam: joint faces the body centre
        float to_c[3] = {ev.center[0] - l.origin[0], ev.center[1] - l.origin[1], ev.center[2] - l.origin[2]};
        const float cl = len3(to_c);
        const float step = std::min(cl * 0.6f, r * 0.55f);
        for (int k = 0; k < 3; ++k) wound_w[k] = l.origin[k] + (cl > 1e-4f ? to_c[k] / cl * step : 0.0f);
    }

    // Anatomical breakapart direction: pieces split directly away from their severed joint AND outward from body centre,
    // carried by the killing blow so limbs fan out naturally from their real starting sockets.
    float out[2] = {l.origin[0] - ev.center[0], l.origin[2] - ev.center[2]};
    float ol = std::hypot(out[0], out[1]);
    float away_w[2] = {l.origin[0] - wound_w[0], l.origin[2] - wound_w[2]};
    float awl = std::hypot(away_w[0], away_w[1]);
    if (ol > 1e-4f) { out[0] /= ol; out[1] /= ol; }
    if (awl > 1e-4f) { away_w[0] /= awl; away_w[1] /= awl; }
    if (ol > 1e-4f && awl > 1e-4f) {
        out[0] = out[0] * 0.62f + away_w[0] * 0.38f;
        out[1] = out[1] * 0.62f + away_w[1] * 0.38f;
        const float nl = std::hypot(out[0], out[1]);
        if (nl > 1e-4f) { out[0] /= nl; out[1] /= nl; }
    } else if (awl > 1e-4f) {
        out[0] = away_w[0]; out[1] = away_w[1];
    } else if (ol <= 1e-4f) {
        const float a = rnd(seed) * 6.2831853f;
        out[0] = std::cos(a); out[1] = std::sin(a);
    }

    const bool extreme = gore_level == GoreLevel::kExtreme || carnage;
    const bool explosive = ev.explosive || ev.element == 1 || ev.element == 2 || ev.element == 3;
    const bool overkill = ev.overkill || ev.blow.strength > 1.15f;
    const DeathStyle style = ev.style;
    const float conf = ev.blow.confidence();
    // Keep severed body parts landing fairly close, right in the same zone as the blood spray & pools.
    float push = h * 1.45f * std::clamp(ev.blow.strength, 0.35f, 1.50f) * conf;
    float spread = h * (0.72f + 0.90f * rnd(seed));
    // Damp backward radial kick when a blow direction is known so parts follow the blood instead of flying behind.
    if (conf > 0.0f) {
        const float back = out[0] * ev.blow.dir[0] + out[1] * ev.blow.dir[1];
        if (back < 0.0f) {
            out[0] -= ev.blow.dir[0] * back * (0.85f * conf);
            out[1] -= ev.blow.dir[1] * back * (0.85f * conf);
        }
    }
    // Higher parts (head, shoulders, raised arms) pop up briskly; lower legs kick out low and sideways.
    const float rel = std::clamp((l.origin[1] - ev.floor_y) / h, 0.0f, 1.30f);
    const float up_joint = std::clamp((l.origin[1] - wound_w[1]) / std::max(r, 0.15f * h), -0.4f, 1.0f);
    float boost = ((explosive && overkill) ? 1.28f : explosive ? 1.18f : overkill ? 1.14f : 1.00f) *
                  std::clamp(ev.energy, 0.85f, 1.18f);
    if (extreme) boost *= 1.05f;
    if (carnage) boost *= 1.06f;
    const float intensity = std::clamp(ev.intensity, 0.0f, 1.0f);   // visual overkill (gore-core), 0 = legacy
    boost *= 1.0f + 0.15f * intensity;
    float vy_scale = 1.0f, style_spin = 1.0f, skid_mult = 1.0f, slide_mult = 1.0f;
    switch (style) {
        case DeathStyle::kCleave:
            spread *= 0.90f; push *= 1.15f; vy_scale = 0.94f; style_spin = 0.92f;
            break;
        case DeathStyle::kBlast:
            spread *= 1.18f; vy_scale = 1.12f; style_spin = 1.24f;
            break;
        case DeathStyle::kFountain:
            spread *= 0.78f; push *= 0.78f; vy_scale = 1.28f; style_spin = 1.20f;
            break;
        case DeathStyle::kSkid:
            spread *= 1.08f; push *= 1.25f; vy_scale = 0.72f; skid_mult = 1.32f; slide_mult = 1.14f;
            break;
        case DeathStyle::kRupture:
        default:
            break;
    }

    // Attack response (gore-core's validated class): a crush flattens the blow into a radial burst, a slash or a
    // projectile drives the pieces along the blow. Elemental classes already act through ev.element.
    switch (ev.attack) {
        case AttackClass::kCrush: push *= 0.6f; spread *= 1.2f; vy_scale *= 0.85f; break;
        case AttackClass::kSlash: push *= 1.15f; style_spin *= 1.1f; break;
        case AttackClass::kProjectile: push *= 1.1f; break;
        case AttackClass::kExplosive: spread *= 1.1f; vy_scale *= 1.05f; break;
        default: break;
    }

    // Anatomical role response (only when the reading is reliable): skulls pop and roll, legs kick out low,
    // wings flutter down, tails whip, armour plates and weapons clatter away.
    float role_g = 1.0f, role_drag = 1.0f, role_spin = 1.0f;
    switch (role) {
        case LimbRole::kHead: vy_scale *= 1.12f; role_spin = 1.25f; break;
        case LimbRole::kLeg: case LimbRole::kFoot: vy_scale *= 0.88f; break;
        case LimbRole::kArm: case LimbRole::kHand: case LimbRole::kClaw: case LimbRole::kHorn: role_spin = 1.15f; break;
        case LimbRole::kWing: role_g = 0.75f; role_drag = 2.2f; role_spin = 0.7f; break;
        case LimbRole::kTail: case LimbRole::kSegment: role_spin = 1.2f; break;
        case LimbRole::kArmour: case LimbRole::kAccessory: role_spin = 1.2f; push *= 1.1f; break;
        default: break;
    }

    // Mass response: the anatomy cache gives each piece a mass (volume x density); heavy pieces stay near the body,
    // light ones fly farther and spin faster. Without an analysis the old size heuristic applies.
    const bool torso = role != LimbRole::kUnknown ? torso_role(role)
                                                  : ((piece && (code & 15u) == 1u) || (!code && r > 0.42f * h));
    const bool mass_known = info.mass_rel > 0.0f;
    float mass_speed, spin_mass;
    if (mass_known) {
        mass_speed = std::clamp(std::pow(info.mass_rel, -0.25f), 0.60f, 1.42f);
        spin_mass = std::clamp(std::pow(info.mass_rel, -1.0f / 3.0f), 0.55f, 1.8f);
        if (kinfo.heavy) mass_speed *= 0.92f;
    } else {
        const float size_ratio = std::clamp(r / std::max(0.25f * h, 0.25f), 0.35f, 1.65f);
        mass_speed = torso ? 1.0f : std::clamp(1.16f - 0.20f * size_ratio, 0.88f, 1.16f);
        spin_mass = mass_speed;
    }
    const float piece_jitter = (0.86f + 0.28f * rnd(seed)) * mass_speed;

    l.velocity[0] = (out[0] * spread + ev.blow.dir[0] * push) * boost * piece_jitter;
    l.velocity[2] = (out[1] * spread + ev.blow.dir[1] * push) * boost * piece_jitter;
    l.velocity[1] = h * (0.85f + 1.50f * rel + 0.38f * std::max(0.0f, up_joint) + 0.62f * rnd(seed)) *
                    boost * kGoreLaunchLift * vy_scale * (0.90f + 0.20f * rnd(seed));
    if (torso) {
        float tk = style == DeathStyle::kCleave ? 0.74f :
                   style == DeathStyle::kSkid ? 0.78f :
                   (explosive || overkill) ? 0.70f : 0.56f;
        if (mass_known) tk = 0.5f * (tk + 1.0f);     // its mass already holds it back
        for (float& v : l.velocity) v *= tk;
    }
    const float max_hspeed = h * ((explosive || overkill) ? 3.1f : 2.5f) * (carnage ? 1.12f : 1.0f);
    const float cur_hspeed = std::hypot(l.velocity[0], l.velocity[2]);
    if (cur_hspeed > max_hspeed && cur_hspeed > 1e-4f) {
        const float clamp_k = max_hspeed / cur_hspeed;
        l.velocity[0] *= clamp_k;
        l.velocity[2] *= clamp_k;
    }
    l.gravity = h * 9.5f * mp.gravity * role_g;

    float ax[3] = {rnd(seed) - 0.5f, rnd(seed) - 0.5f, rnd(seed) - 0.5f};
    // Tumble naturally end-over-end perpendicular to flight direction (like a severed limb whipped by impact)
    ax[0] += -l.velocity[2] * 0.55f / h; ax[2] += l.velocity[0] * 0.55f / h;
    const float al = len3(ax);
    if (al > 1e-5f) for (int k = 0; k < 3; ++k) l.axis[k] = ax[k] / al;
    const float spin_boost = ((explosive || overkill) ? 1.42f : 1.14f) * style_spin * spin_mass * role_spin;
    l.spin = (6.8f + 11.2f * rnd(seed)) * spin_boost * (rnd(seed) < 0.5f ? -1.0f : 1.0f);
    if (torso) l.spin *= (explosive || overkill || style == DeathStyle::kCleave) ? 0.66f : 0.46f;
    // Keep angular speed below SceneInterpolator's flip_deg threshold at 30 Hz (and mild hitches) so
    // tumbling limbs always slerp smoothly across interpolated frames.
    l.spin = std::clamp(l.spin, -28.0f, 28.0f);

    const float lift = std::clamp(r * 0.22f, 0.02f * h, 0.18f * h);
    // Material / size drag, closed form: the horizontal flight decelerates as v e^(-kt) but is scaled so the piece
    // still lands exactly where the ground probe planned it (pivot_at).
    l.drag = mp.drag * role_drag * std::clamp(std::pow(mass_known ? info.mass_rel : 1.0f, -1.0f / 3.0f), 0.6f, 2.2f);
    {
        const float t1e = contact(l.origin[1], l.velocity[1], l.gravity, ev.floor_y + lift);
        const float kt = l.drag * t1e;
        if (kt > 1e-3f) {
            const float fk = (1.0f - std::exp(-kt)) / kt;
            l.velocity[0] *= fk;
            l.velocity[2] *= fk;
        }
    }
    // The real floor under where the piece comes down (the creature's own floor without collision data).
    float floor = ev.floor_y;
    GroundHit hit;
    const Ground landed = ground_arc(ground, l.origin, l.velocity, l.origin[1] + 0.5f, [&](float y) {
        return contact(l.origin[1], l.velocity[1], l.gravity, y + lift);
    }, hit);
    if (landed == Ground::kHit) {
        floor = hit.y;
        if (hit.carrier && node_world(ram, hit.carrier, l.carrier_world)) {
            l.carrier = hit.carrier;
            l.carrier_type = ram.u8(hit.carrier);
            l.carrier_payload = ram.u32(hit.carrier + 0x14u);
            l.carrier_parent = ram.u32(hit.carrier + 0x18u);
        }
    } else if (landed == Ground::kVoid) {
        floor = l.origin[1] - kGroundFallDepth;
        l.falls = true;
    }
    l.rest_y = floor + lift;
    l.t1 = contact(l.origin[1], l.velocity[1], l.gravity, l.rest_y);
    const float vy_contact = l.velocity[1] - l.gravity * l.t1;
    // Material restitution (bone / wood / ice clatter, meat thuds, slime splats); heavy pieces bounce less.
    float e_scale = mass_known ? std::clamp(std::pow(info.mass_rel, -0.1f), 0.85f, 1.1f) : 1.0f;
    if (kinfo.heavy) e_scale *= 0.88f;
    if (kinfo.armoured && (role == LimbRole::kArmour || role == LimbRole::kAccessory || role == LimbRole::kHead)) e_scale *= 1.25f;
    limb_plan_bounces(l.t1, l.t2, l.t3, l.bounce_vy, l.bounce2_vy, l.slide, l.slide2, l.skid, l.velocity, l.gravity,
                      l.falls, mat, mp, e_scale, slide_mult, skid_mult);

    const float total_travel = l.t1 + l.t2 * l.slide + l.t3 * l.slide2 + 0.5f * l.skid * l.slide2;
    if (landed == Ground::kHit) {
        // a bounce or skid that would take it off an edge or onto another level stops where it lands
        GroundHit rest;
        if (ground.probe(l.origin[0] + l.velocity[0] * total_travel, l.origin[2] + l.velocity[2] * total_travel,
                         floor + 0.6f, rest) != Ground::kHit ||
            std::fabs(rest.y - floor) > 0.35f) {
            l.slide = 0.0f;
            l.slide2 = 0.0f;
            l.skid = 0.0f;
        }
    }

    // Secondary breakage: a brittle piece (stone, ice, wood, bone; any piece at Carnage on a violent kill) that has a
    // clean half split may shatter into its two halves on its first heavy landing. Deterministic per seed.
    const unsigned lvl = static_cast<unsigned>(gore_level);
    bool breaks = false;
    if (info.analysis && info.index < kLimbMaxPieces && info.analysis->breakable[info.index] && !l.falls &&
        lvl >= static_cast<unsigned>(GoreLevel::kHigh) && (!torso || carnage) &&
        -vy_contact > 2.0f * h && (mp.brittle || (carnage && (explosive || overkill)))) {
        float p = lvl >= static_cast<unsigned>(GoreLevel::kExtreme) ? 0.50f : 0.32f;
        if (carnage) p = mp.brittle ? 0.80f : 0.30f;
        if (explosive || overkill) p += 0.15f;
        if (ev.attack == AttackClass::kCrush) p += 0.15f;
        p += 0.2f * intensity;
        breaks = rnd(seed) < p;
    }
    if (breaks) {
        l.break_t = l.t1;
    }
    const float final_travel = breaks ? l.t1 : l.t1 + l.t2 * l.slide + l.t3 * l.slide2 + 0.5f * l.skid * l.slide2;

    // Populate LimbBleed with exact severed-stump geometry so blood sprays out of the real spinning stump
    // in mid-air AND keeps spilling out of the severed end onto the floor once the body part lands!
    LimbBleed b;
    b.kind = ev.kind; b.element = ev.element; b.seed = seed ^ 0xB1EEDu;
    b.height = ev.height; b.floor_y = floor;
    b.born = birth_time; b.flight = l.t1;
    b.bounce_t = (l.t2 > 0.0f && !breaks) ? l.t1 + l.t2 : 0.0f;
    b.settle = breaks ? l.t1 : l.t1 + l.t2 + l.t3 + l.skid;
    for (int k = 0; k < 3; ++k) { b.origin[k] = l.origin[k]; b.velocity[k] = l.velocity[k]; b.axis[k] = l.axis[k]; }
    b.spin = l.spin;
    b.gravity = l.gravity;
    b.land[0] = l.origin[0] + l.velocity[0] * l.t1;
    b.land[1] = l.rest_y;
    b.land[2] = l.origin[2] + l.velocity[2] * l.t1;
    b.rest[0] = l.origin[0] + l.velocity[0] * final_travel;
    b.rest[1] = l.rest_y;
    b.rest[2] = l.origin[2] + l.velocity[2] * final_travel;
    b.radius = r;
    b.torso = torso;
    b.overkill = overkill || explosive;
    b.falls = l.falls;

    // Severed stump offset & outward spray vector in world space at t = 0
    for (int k = 0; k < 3; ++k) b.stump_offset[k] = wound_w[k] - l.origin[k];
    const float sol = len3(b.stump_offset);
    if (sol > 1e-4f) {
        for (int k = 0; k < 3; ++k) b.stump_dir[k] = b.stump_offset[k] / sol;
    } else {
        // Piece centre coincides with wound (torso): spurt upward and outward
        b.stump_dir[0] = out[0] * 0.6f; b.stump_dir[1] = 0.8f; b.stump_dir[2] = out[1] * 0.6f;
    }

    // Exact severed stump world position & outward spill direction once the piece settles on the floor
    const float rest_angle = breaks ? l.spin * l.t1 : l.spin * (l.t1 + 0.50f * l.t2 + 0.25f * l.t3 + 0.06f * l.skid);
    float R_rest[9], rot_off[3], rot_dir[3];
    rodrigues_matrix(l.axis, rest_angle, R_rest);
    mul_mat3_vec(R_rest, b.stump_offset, rot_off);
    mul_mat3_vec(R_rest, b.stump_dir, rot_dir);
    b.rest_stump[0] = b.rest[0] + rot_off[0];
    b.rest_stump[1] = std::max(floor + 0.03f, b.rest[1] + rot_off[1]);
    b.rest_stump[2] = b.rest[2] + rot_off[2];
    const float rhl = std::hypot(rot_dir[0], rot_dir[2]);
    if (rhl > 1e-3f) {
        b.rest_stump_dir[0] = rot_dir[0] / rhl; b.rest_stump_dir[1] = 0.0f; b.rest_stump_dir[2] = rot_dir[2] / rhl;
    } else {
        b.rest_stump_dir[0] = out[0]; b.rest_stump_dir[1] = 0.0f; b.rest_stump_dir[2] = out[1];
    }

    bleed_.push_back(b);
    limbs_.push_back(l);
    note_impacts(l, ev.kind, mat, mass_known ? info.mass_rel : 1.0f, false);
    if (breaks) shatter(Limb(l), ev, info, seed ^ 0x5EC0DA41u, mat, carnage);
}

// The two halves of a piece that breaks on its first landing: they start from the piece's exact pose at the contact,
// separate along the break, bounce off with what is left of the impact and skid to rest.
void LimbTracker::shatter(const Limb& parent, const DismemberEvent& ev, const PieceInfo& info, uint32_t seed,
                          GoreMaterial mat, bool carnage) {
    const LimbAnalysis& a = *info.analysis;
    const unsigned k = info.index;
    const float h = ev.height;
    const float tb = parent.t1;
    float pp[3], angle;
    pivot_at(parent, tb, pp, angle);
    const Mat34 m = pose(parent, parent.born + tb);
    const LimbMaterialPhysics mp = limb_material_physics(mat);
    const size_t cap = carnage ? kMaxLimbsCarnage : kMaxLimbs;
    for (unsigned hk = 0; hk < 2; ++hk) {
        while (limbs_.size() >= cap) limbs_.erase(limbs_.begin());
        Limb c = parent;
        c.obj.node = kLimbNodeBase + ((++serial_ & 0x3FFFFFu) << 4);
        c.obj.limb_mat = static_cast<uint8_t>(parent.obj.limb_mat | kLimbHalf | (hk ? kLimbHalfB : 0));
        c.child = true;
        if (!c.obj.limb_piece) c.obj.limb_piece = limb_piece_code(1, 0);   // a whole rig part: its halves need a code
        c.break_t = 0.0f;
        c.born = parent.born + tb;
        for (int i = 0; i < 9; ++i) c.basis[i] = m[i];
        for (int i = 0; i < 3; ++i) c.pivot[i] = a.half_com[k][hk][i];
        for (int i = 0; i < 3; ++i)
            c.origin[i] = m[9 + i] + m[i] * c.pivot[0] + m[3 + i] * c.pivot[1] + m[6 + i] * c.pivot[2];
        c.origin[1] = std::max(c.origin[1], parent.rest_y);
        float sep[2] = {c.origin[0] - pp[0], c.origin[2] - pp[2]};
        float sl = std::hypot(sep[0], sep[1]);
        if (sl < 1e-4f) {
            const float hv = std::max(1e-4f, std::hypot(parent.velocity[0], parent.velocity[2]));
            sep[0] = -parent.velocity[2] / hv; sep[1] = parent.velocity[0] / hv;
            if (hk) { sep[0] = -sep[0]; sep[1] = -sep[1]; }
            sl = 1.0f;
        }
        sep[0] /= sl; sep[1] /= sl;
        const float light = std::clamp(std::pow(std::max(0.05f, 2.0f * a.half_mass[k][hk]), -0.3f), 0.8f, 1.4f);
        const float kick = h * (0.55f + 0.45f * rnd(seed)) * light;
        const float carry = 0.45f * parent.slide;
        c.velocity[0] = parent.velocity[0] * carry + sep[0] * kick;
        c.velocity[2] = parent.velocity[2] * carry + sep[1] * kick;
        c.velocity[1] = std::max(parent.bounce_vy * 0.9f, 0.55f * h) * (0.8f + 0.4f * rnd(seed));
        float ax[3] = {rnd(seed) - 0.5f, rnd(seed) - 0.5f, rnd(seed) - 0.5f};
        ax[0] += -c.velocity[2] * 0.5f / h; ax[2] += c.velocity[0] * 0.5f / h;
        const float al = len3(ax);
        if (al > 1e-5f) for (int i = 0; i < 3; ++i) c.axis[i] = ax[i] / al;
        c.spin = std::clamp(parent.spin * (hk ? -1.0f : 1.0f) * (1.1f + 0.4f * rnd(seed)) * light, -28.0f, 28.0f);
        c.drag = 0.0f;
        c.t1 = contact(c.origin[1], c.velocity[1], c.gravity, c.rest_y);
        limb_plan_bounces(c.t1, c.t2, c.t3, c.bounce_vy, c.bounce2_vy, c.slide, c.slide2, c.skid, c.velocity, c.gravity,
                          false, mat, mp, 0.9f, 0.8f, 0.8f);
        std::copy_n(c.origin, 3, c.last);
        c.has_last = true;
        limbs_.push_back(c);
        note_impacts(c, ev.kind, mat, a.half_mass[k][hk] * std::max(info.mass_rel, 0.05f), true);
    }
}

void LimbTracker::note_impacts(const Limb& l, uint32_t kind, GoreMaterial mat, float mass_rel, bool fragment) {
    if (l.falls) return;
    const float times[3] = {l.t1, l.t2 > 0.0f ? l.t1 + l.t2 : -1.0f, l.t3 > 0.0f ? l.t1 + l.t2 + l.t3 : -1.0f};
    const float speeds[3] = {std::fabs(l.velocity[1] - l.gravity * l.t1), l.bounce_vy, l.bounce2_vy};
    for (uint8_t i = 0; i < 3; ++i) {
        if (times[i] < 0.0f || (l.break_t > 0.0f && i > 0)) continue;
        LimbImpact im;
        im.time = l.born + times[i];
        float angle;
        pivot_at(l, times[i], im.pos, angle);
        im.speed = speeds[i];
        im.mass = mass_rel;
        im.kind = kind;
        im.material = mat;
        im.role = l.role;
        im.contact = i;
        im.breaks = i == 0 && l.break_t > 0.0f;
        im.fragment = fragment;
        impacts_.push_back(im);
    }
}

void LimbTracker::pivot_at(const Limb& l, float t, float p[3], float& angle) const {
    t = std::max(0.0f, t);
    if (t < l.t1) {
        // horizontal flight with drag: v e^(-kt), normalised to reach the planned landing (velocity * t1) at t1
        float travel = t;
        if (l.drag > 1e-4f && l.t1 > 1e-4f) {
            const float den = 1.0f - std::exp(-l.drag * l.t1);
            if (den > 1e-6f) travel = l.t1 * (1.0f - std::exp(-l.drag * t)) / den;
        }
        p[0] = l.origin[0] + l.velocity[0] * travel;
        p[2] = l.origin[2] + l.velocity[2] * travel;
        p[1] = l.origin[1] + l.velocity[1] * t - 0.5f * l.gravity * t * t;
        angle = l.spin * t;
    } else if (t < l.t1 + l.t2) {
        const float tb = t - l.t1;
        const float travel = l.t1 + tb * l.slide;
        p[0] = l.origin[0] + l.velocity[0] * travel;
        p[2] = l.origin[2] + l.velocity[2] * travel;
        p[1] = l.rest_y + l.bounce_vy * tb - 0.5f * l.gravity * tb * tb;
        angle = l.spin * (l.t1 + 0.50f * tb);
    } else if (t < l.t1 + l.t2 + l.t3) {
        const float tb2 = t - l.t1 - l.t2;
        const float travel = l.t1 + l.t2 * l.slide + tb2 * l.slide2;
        p[0] = l.origin[0] + l.velocity[0] * travel;
        p[2] = l.origin[2] + l.velocity[2] * travel;
        p[1] = l.rest_y + l.bounce2_vy * tb2 - 0.5f * l.gravity * tb2 * tb2;
        angle = l.spin * (l.t1 + 0.50f * l.t2 + 0.25f * tb2);
    } else {
        const float ts = l.skid > 0.0f ? std::min(t - l.t1 - l.t2 - l.t3, l.skid) : 0.0f;
        const float skid_k = l.skid > 0.0f ? (ts - 0.5f * ts * ts / l.skid) : 0.0f;
        const float travel = l.t1 + l.t2 * l.slide + l.t3 * l.slide2 + skid_k * l.slide2;
        p[0] = l.origin[0] + l.velocity[0] * travel;
        p[2] = l.origin[2] + l.velocity[2] * travel;
        p[1] = l.rest_y;
        angle = l.spin * (l.t1 + 0.50f * l.t2 + 0.25f * l.t3 + 0.12f * skid_k);
    }
}

Mat34 LimbTracker::pose(const Limb& l, float now) const {
    float p[3], angle;
    pivot_at(l, now - l.born, p, angle);
    if (l.twitch != 0) {
        const float t = now - l.born - l.t1 - l.t2 - l.t3 - l.skid - 0.07f;
        if (t > 0 && t < 0.56f) {
            const float envelope = 1 - t / 0.56f;
            angle += l.twitch * std::sin(36 * t) * envelope * envelope;
        }
    }
    // Rodrigues rotation about the tumble axis, applied to the part's death basis
    float R[9];
    rodrigues_matrix(l.axis, angle, R);
    Mat34 m{};
    for (int col = 0; col < 3; ++col)
        for (int row = 0; row < 3; ++row)
            m[col * 3 + row] = R[row * 3 + 0] * l.basis[col * 3 + 0] + R[row * 3 + 1] * l.basis[col * 3 + 1] +
                               R[row * 3 + 2] * l.basis[col * 3 + 2];
    // p is where the pivot is: the origin sits at p minus the turned pivot offset
    for (int k = 0; k < 3; ++k)
        m[9 + k] = p[k] - (m[k] * l.pivot[0] + m[3 + k] * l.pivot[1] + m[6 + k] * l.pivot[2]);
    return m;
}

// Seed bits from a scaled game time (as scene_gore.cpp time_bits): a float to integer conversion that does not fit
// is undefined, so a negative or non-finite clock gives 0. Identical to the plain cast for every value that fit.
static uint32_t limb_time_bits(float x) {
    return std::isfinite(x) && std::fabs(x) < 4.0e18f ? static_cast<uint32_t>(static_cast<int64_t>(x)) : 0u;
}

// Pieces lying on a moving floor (a lift, the Sky boat) ride it: the carrier's motion since the previous capture is
// applied rigidly to the closed-form flight (start, velocity, death basis, tumble axis and floor height).
void LimbTracker::carry(const GuestRam& ram) {
    for (Limb& l : limbs_) {
        if (!l.carrier) continue;
        Mat34 now, inv;
        const bool valid_world = node_world(ram, l.carrier, now);
        const bool same_identity = valid_world &&
                                   ram.u8(l.carrier) == l.carrier_type &&
                                   ram.u32(l.carrier + 0x14u) == l.carrier_payload &&
                                   ram.u32(l.carrier + 0x18u) == l.carrier_parent;
        const float jump = valid_world ? (std::fabs(now[9] - l.carrier_world[9]) +
                                          std::fabs(now[10] - l.carrier_world[10]) +
                                          std::fabs(now[11] - l.carrier_world[11])) : 0.0f;
        if (!valid_world || !same_identity || jump > 8.0f || !affine_inverse(l.carrier_world, inv)) {
            // node unmapped, reused for another object, or teleported: detach instead of dragging
            l.carrier = 0;
            continue;
        }
        const Mat34 d = mat_concat(now, inv);
        l.carrier_world = now;
        float o[3];
        const float rest[3] = {l.origin[0], l.rest_y, l.origin[2]};
        mat_xform(d, rest, o);
        l.rest_y = o[1];
        mat_xform(d, l.origin, o); std::copy_n(o, 3, l.origin);
        mat_xform(d, l.last, o); std::copy_n(o, 3, l.last);
        mat_rotate(d, l.velocity, o); std::copy_n(o, 3, l.velocity);
        mat_rotate(d, l.axis, o);
        const float al = len3(o);
        if (al > 1e-5f) for (int k = 0; k < 3; ++k) l.axis[k] = o[k] / al;
        for (int c = 0; c < 3; ++c) { mat_rotate(d, &l.basis[c * 3], o); std::copy_n(o, 3, &l.basis[c * 3]); }
    }
}

void LimbTracker::apply(const GoreTracker& gore, SceneFrame& f, const GuestRam& ram) {
    if (gore.level_epoch() != epoch_ || !gore.dismembers()) { clear(); epoch_ = gore.level_epoch(); }
    if (!gore.dismembers()) return;
    const float now = f.state.game_time;
    // Hold the last real pose until the scheduled separation. Legacy pieces leave immediately.
    const float birth_time = now - std::clamp(f.state.dt, 0.0f, 0.05f) * 0.5f;
    bleed_.clear();
    impacts_.clear();
    carry(ram);
    const GroundProbe ground(ram);

    auto find_part = [&](uint64_t id, bool prefer_prev) -> const SceneObject* {
        if (prefer_prev) {
            for (const SceneObject& o : prev_objects_)
                if (((uint64_t(o.generation) << 32) | o.node) == id) return &o;
            for (const SceneObject& o : f.objects)
                if (((uint64_t(o.generation) << 32) | o.node) == id) return &o;
        } else {
            for (const SceneObject& o : f.objects)
                if (((uint64_t(o.generation) << 32) | o.node) == id) return &o;
            for (const SceneObject& o : prev_objects_)
                if (((uint64_t(o.generation) << 32) | o.node) == id) return &o;
        }
        // Fallback: match by node address if generation bumped
        const uint32_t target_node = static_cast<uint32_t>(id & 0xFFFFFFFFu);
        if (prefer_prev) {
            for (const SceneObject& o : prev_objects_) if (o.node == target_node) return &o;
            for (const SceneObject& o : f.objects) if (o.node == target_node) return &o;
        } else {
            for (const SceneObject& o : f.objects) if (o.node == target_node) return &o;
            for (const SceneObject& o : prev_objects_) if (o.node == target_node) return &o;
        }
        return nullptr;
    };
    // One death's pieces: anatomy (cached analyses of the meshes the gore tracker just cut), mass, role.
    struct Pending {
        const SceneObject* part = nullptr;
        const float* piece = nullptr;
        const float* wound = nullptr;
        uint8_t code = 0;
        uint32_t seed = 0;
        PieceInfo info;
        float mass = 0.0f;
    };
    std::vector<Pending> pend;
    std::vector<LimbPieceIn> ins;
    std::vector<LimbRole> roles;
    for (const DismemberEvent& ev : gore.dismember_events()) {
        uint32_t seed = 0x6D2B79F5u ^ (ev.kind * 0x9E3779B9u) ^ (ev.slot * 0x85EBCA6Bu) ^
                        limb_time_bits(now * 1000.0f) ^ serial_;
        if (!seed) seed = 1;
        const float density = limb_material_physics(gore_profile(ev.kind).material).density;
        pend.clear();
        ins.clear();
        for (unsigned j = 0; j < ev.count && j < kMaxPoseParts; ++j) {
            const SceneObject* part = find_part(ev.parts[j], ev.use_prev_pose);
            if (!part) continue;
            const unsigned pieces = ev.splits[j];
            const unsigned n = pieces >= 2 ? pieces : 1u;
            limb_note_kind(part->lodrec, part->obj_id >> 16, ev.kind, ev.anatomy);
            // the analysis the gore tracker produced for this part on this capture (same mesh: same piece centres)
            std::shared_ptr<const LimbAnalysis> an =
                part->lodrec ? limb_analysis_lookup(part->lodrec, part->obj_id >> 16, n) : nullptr;
            if (an) {
                for (unsigned k = 0; k < n && an; ++k)
                    for (int a = 0; a < 3; ++a)
                        if (std::fabs(an->centres[k][a] - ev.piece[j][k][a]) > 1e-3f * (1.0f + std::fabs(ev.piece[j][k][a]))) {
                            an = nullptr;
                            break;
                        }
            }
            const float sc = (len3(&part->world[0]) + len3(&part->world[3]) + len3(&part->world[6])) / 3.0f;
            const float scale = std::isfinite(sc) && sc > 1e-6f ? sc : 1.0f;
            const float base[3] = {part->world[9] + (ev.use_prev_pose ? ev.shift[0] : 0.0f),
                                   part->world[10] + (ev.use_prev_pose ? ev.shift[1] : 0.0f),
                                   part->world[11] + (ev.use_prev_pose ? ev.shift[2] : 0.0f)};
            for (unsigned k = 0; k < n; ++k) {
                Pending pd;
                pd.part = part;
                if (pieces >= 2) {
                    pd.piece = ev.piece[j][k];
                    pd.wound = ev.wound[j][k];
                    pd.code = limb_piece_code(pieces, k);
                    pd.seed = seed + j * 0x2545F491u + k * 0x9E3779B9u;
                } else {
                    pd.piece = (ev.piece[j][0][3] > 0.0f) ? ev.piece[j][0] : nullptr;
                    pd.wound = (ev.wound[j][0][3] > 0.5f) ? ev.wound[j][0] : nullptr;
                    pd.seed = seed + j * 0x2545F491u;
                }
                LimbPieceIn in;
                in.from_split = pieces >= 2;
                in.split_torso = pieces >= 2 && k == 0;
                float local[3] = {};
                if (an && k < an->used && an->shape[k].tris) {
                    const LimbPieceShape& s = an->shape[k];
                    pd.info.analysis = an;
                    pd.info.index = k;
                    pd.info.has_com = true;
                    std::copy_n(s.com, 3, pd.info.com);
                    std::copy_n(s.com, 3, local);
                    float axw[3];
                    for (int a = 0; a < 3; ++a)
                        axw[a] = part->world[a] * s.axis[0] + part->world[3 + a] * s.axis[1] + part->world[6 + a] * s.axis[2];
                    const float axl = len3(axw);
                    if (axl > 1e-6f) for (int a = 0; a < 3; ++a) in.axis[a] = axw[a] / axl;
                    for (int a = 0; a < 3; ++a) in.ext[a] = s.ext[a] * scale;
                    pd.mass = s.volume * scale * scale * scale * density;
                } else {
                    float rr = part->radius;
                    if (pd.piece) { std::copy_n(pd.piece, 3, local); rr = pd.piece[3]; }
                    if (!std::isfinite(rr) || rr <= 0.0f) rr = 0.1f * ev.height / scale;
                    in.ext[0] = rr * scale; in.ext[1] = 0.6f * rr * scale; in.ext[2] = 0.4f * rr * scale;
                    pd.mass = 0.4f * rr * rr * rr * scale * scale * scale * density;
                }
                for (int a = 0; a < 3; ++a)
                    in.com[a] = base[a] + part->world[a] * local[0] + part->world[3 + a] * local[1] + part->world[6 + a] * local[2];
                in.mass = pd.mass;
                pend.push_back(pd);
                ins.push_back(in);
            }
        }
        if (pend.empty()) continue;
        // anatomy of the whole death (single-mesh cut or articulated rig alike) in world space
        roles.assign(pend.size(), LimbRole::kUnknown);
        const LimbClassification cls = limb_classify(ev.kind, ins.data(), ins.size(), ev.floor_y, ev.height, ev.center,
                                                     roles.data(), ev.anatomy);
        double mean = 0.0;
        for (const Pending& pd : pend) mean += pd.mass;
        mean /= static_cast<double>(pend.size());
        for (size_t i = 0; i < pend.size(); ++i) {
            pend[i].info.role = roles[i];
            pend[i].info.reliable = cls.reliable;
            pend[i].info.mass_rel = (pend.size() >= 2 && mean > 0.0 && pend[i].mass > 0.0f)
                                        ? static_cast<float>(pend[i].mass / mean) : 0.0f;
        }
        // Large rigs keep their heaviest, most recognisable pieces.
        std::vector<size_t> order(pend.size());
        std::iota(order.begin(), order.end(), size_t(0));
        if (order.size() > kMaxEventPieces) {
            std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return pend[a].mass > pend[b].mass; });
            order.resize(kMaxEventPieces);
            std::sort(order.begin(), order.end());
        }
        for (size_t i : order) {
            spawn(ev, *pend[i].part, birth_time + ev.separation, pend[i].seed, pend[i].piece, pend[i].wound, pend[i].code,
                  ram, ground, gore.level(), pend[i].info);
        }
    }
    // Discard pieces that fell off into a void and pieces that have broken into their halves; settled body parts
    // remain resting on the floor.
    limbs_.erase(std::remove_if(limbs_.begin(), limbs_.end(),
                                [&](const Limb& l) {
                                    return (l.falls && (now - l.born > l.t1 + 0.2f)) ||
                                           (l.break_t > 0.0f && now - l.born > l.break_t + 0.1f);
                                }),
                 limbs_.end());
    const auto hidden = gore.dismembered_nodes();
    if (!hidden.empty()) {
        auto cut = [&](const SceneObject& o) {
            return std::binary_search(hidden.begin(), hidden.end(), o.node);
        };
        f.objects.erase(std::remove_if(f.objects.begin(), f.objects.end(), cut), f.objects.end());
    }
    // Cache living guest objects (after hiding dismembered bodies, before adding synthetic limb pieces)
    // so dying enemies immediately break apart from their clean living pose rather than a death animation frame.
    // The next capture looks in this cache only for parts of the creature poses observe() just recorded
    // (use_prev_pose events; every other lookup finds its part in that capture's own objects first), so only
    // objects on those nodes are kept, in capture order: every object such a lookup can match, by identity or
    // by node, is still there and still first. Copying every object (~650-1750 x 312 B) took most of apply()'s
    // 32 us per capture on the simulation thread; with the second draw-order sort gone too it is 7 us
    // (74 gameplay snapshots, gore High, c_gore-7, 2026-12-17).
    prev_nodes_.clear();
    gore.pose_nodes(prev_nodes_);
    std::sort(prev_nodes_.begin(), prev_nodes_.end());
    prev_nodes_.erase(std::unique(prev_nodes_.begin(), prev_nodes_.end()), prev_nodes_.end());
    prev_objects_.clear();
    if (!prev_nodes_.empty())
        for (const SceneObject& o : f.objects)
            if (o.node < kLimbNodeBase && std::binary_search(prev_nodes_.begin(), prev_nodes_.end(), o.node))
                prev_objects_.push_back(o);
    if (limbs_.empty()) return;

    DebrisWaves waves;
    if (gore.level() >= GoreLevel::kHigh) for (const auto& d : f.gore.deaths) waves.consider(d, now);
    for (Limb& l : limbs_) {
        if (f.objects.size() >= 0xFFF0u) break;
        if (l.child && now < l.born) continue;                          // a half that has not broken off yet
        if (l.break_t > 0.0f && now - l.born >= l.break_t) continue;     // a piece that has broken into its halves
        SceneObject o = l.obj;
        o.key_age = static_cast<uint8_t>(std::clamp((now - l.born) * 8.0f, 0.0f, 255.0f));   // limb pieces: age in 1/8 s (drying)
        o.world = pose(l, now);
        if (o.fracture_element && !l.child && now >= l.fracture_start && now < l.born + 0.08f) {
            const float ramp = std::min(1.0f, (now - l.fracture_start) / 0.025f);
            const float fade = std::min(1.0f, (l.born + 0.08f - now) / 0.08f);
            o.fracture_glow = static_cast<uint8_t>(158.0f * ramp * fade);
        }
        if (waves.count && !l.falls && !l.carrier) {
            const float settled = l.born + l.t1 + l.t2 + l.t3 + l.skid;
            const float lift = waves.lift(now, o.world[9], l.rest_y, o.world[11], settled);
            o.world[10] += lift * (torso_role(l.role) ? 0.24f : 0.54f);
        }
        o.mv_raw = mat_concat(f.view.view_matrix, o.world);
        o.model_view = o.mv_raw;
        o.step = l.has_last ? std::sqrt((o.world[9] - l.last[0]) * (o.world[9] - l.last[0]) +
                                        (o.world[10] - l.last[1]) * (o.world[10] - l.last[1]) +
                                        (o.world[11] - l.last[2]) * (o.world[11] - l.last[2])) : -1.0f;
        o.sort_key = alpha_sort_key(o.model_view, o.flags);
        for (int k = 0; k < 3; ++k) l.last[k] = o.world[9 + k];
        l.has_last = true;
        f.objects.push_back(o);
    }
}

}  // namespace gdl::scene
