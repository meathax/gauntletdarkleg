// Dismemberment of qualifying deaths into the creature's real anatomical body parts. See scene_limbs.h.
#include "scene_capture.h"
#include "scene_geometry.h"
#include "gore_ground.h"
#include "destruction_sequence.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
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
    struct Part { uint32_t tex[2] = {}, count[2] = {}, kinds = 0, tris = 0; };
    std::unordered_map<int, Part> parts;
    std::unordered_map<uint32_t, int> tex_part;     // texture -> the one part that uses it, -2 = several
    for (size_t t = 0; t < nt; ++t) {
        if (uf[t] < 0) continue;
        const int root = find(static_cast<int>(t));
        const uint32_t tex = mesh.tris[t].tex;
        Part& p = parts[root];
        ++p.tris;
        uint32_t k = 0;
        while (k < std::min<uint32_t>(p.kinds, 2u) && p.tex[k] != tex) ++k;
        if (k < 2) {
            if (k == p.kinds) { p.tex[k] = tex; ++p.kinds; }
            ++p.count[k];
        } else {
            p.kinds = 3;                            // a third texture: not the bomb
        }
        auto [it, fresh] = tex_part.try_emplace(tex, root);
        if (!fresh && it->second != root) it->second = -2;
    }
    int bomb = -1;
    unsigned found = 0;
    for (const auto& [root, p] : parts) {
        if (p.kinds != 2 || p.tris < 28 || p.tris > 36 || std::max(p.count[0], p.count[1]) != 24) continue;
        if (tex_part[p.tex[0]] != root || tex_part[p.tex[1]] != root) continue;
        bomb = root;
        ++found;
    }
    if (found != 1) return false;
    size_t keep = 0;
    for (size_t t = 0; t < nt; ++t)
        if (uf[t] < 0 || find(static_cast<int>(t)) != bomb) mesh.tris[keep++] = mesh.tris[t];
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

std::unique_ptr<Mesh> limb_submesh(const Mesh& mesh, uint8_t code, uint8_t limb_mat) {
    if (limb_mat & kLimbNoBomb) {       // a bomber's piece: cut from the body without the bomb, as GoreTracker planned it
        Mesh body = mesh;
        limb_strip_bomb(body);
        return limb_submesh(body, code, static_cast<uint8_t>(limb_mat & ~kLimbNoBomb));
    }
    const unsigned pieces = code >> 4, index = (code & 15u) - 1u;
    // pieces == 1 only for a secondary-breakage half of a whole articulated part (limb_piece_code(1, 0) | kLimbHalf)
    if (pieces < 1 || pieces > kLimbMaxPieces || index >= pieces) return nullptr;
    if (pieces == 1 && !(limb_mat & kLimbHalf)) return nullptr;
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
    for (size_t t = 0; t < mesh.tris.size(); ++t) {
        if (cell(t) == index) {
            MeshTri tri = mesh.tris[t];
            tri.cull = 0;   // double-sided so tumbling severed parts never vanish from behind
            out->tris.push_back(tri);
        }
    }
    if (out->tris.empty()) return nullptr;

    // Close every severed cut seam (and closed limb-socket openings facing adjacent pieces) with its own
    // material-specific cross-section cap and radial UVs.
    const size_t nv = out->pos.size() / 3;
    const WeldedMesh w = weld_mesh_positions(mesh);
    if (w.pos.empty()) return out;

    // Track welded edges across the full mesh: cell occupancy and total triangle count
    struct EdgeInfo { uint32_t count = 0; uint16_t piece_mask = 0; };
    std::unordered_map<uint64_t, EdgeInfo> all_edges;
    all_edges.reserve(mesh.tris.size() * 2);
    std::vector<uint8_t> other_pid(w.pos.size(), 0);
    for (size_t t = 0; t < mesh.tris.size(); ++t) {
        const MeshTri& tr = mesh.tris[t];
        if (tr.i0 >= nv || tr.i1 >= nv || tr.i2 >= nv) continue;
        const uint32_t p[3] = {w.v_pid[tr.i0], w.v_pid[tr.i1], w.v_pid[tr.i2]};
        const unsigned c = cell(t);
        const uint16_t bit = static_cast<uint16_t>(1u << c);
        if (c != index) {
            other_pid[p[0]] = other_pid[p[1]] = other_pid[p[2]] = 1;
        }
        for (int e = 0; e < 3; ++e) {
            if (p[e] == p[(e + 1) % 3]) continue;
            EdgeInfo& ei = all_edges[welded_edge_key(p[e], p[(e + 1) % 3])];
            ei.count++;
            ei.piece_mask |= bit;
        }
    }

    // Piece centroid (to orient cap normals outward)
    double pcx = 0, pcy = 0, pcz = 0;
    size_t pcn = 0;
    uint32_t cap_tex = out->tris[0].tex;
    const uint16_t self_bit = static_cast<uint16_t>(1u << index);
    struct DirectedEdge { uint32_t pa, pb; };
    std::vector<DirectedEdge> cut_edges;
    std::vector<DirectedEdge> open_edges;
    for (const MeshTri& tr : out->tris) {
        if (tr.i0 >= nv || tr.i1 >= nv || tr.i2 >= nv) continue;
        const uint32_t p[3] = {w.v_pid[tr.i0], w.v_pid[tr.i1], w.v_pid[tr.i2]};
        for (int k = 0; k < 3; ++k) {
            pcx += w.pos[p[k]][0]; pcy += w.pos[p[k]][1]; pcz += w.pos[p[k]][2];
            ++pcn;
        }
        for (int e = 0; e < 3; ++e) {
            const uint32_t pa = p[e], pb = p[(e + 1) % 3];
            if (pa == pb) continue;
            const auto it = all_edges.find(welded_edge_key(pa, pb));
            if (it == all_edges.end()) continue;
            if (it->second.piece_mask & ~self_bit) {
                cut_edges.push_back({pa, pb});
                if (tr.tex != kNoTexture) cap_tex = tr.tex;
            } else if (it->second.count == 1) {
                open_edges.push_back({pa, pb});
                if (tr.tex != kNoTexture) cap_tex = tr.tex;
            }
        }
    }
    if (pcn == 0) return out;
    const float piece_ctr[3] = {static_cast<float>(pcx / pcn), static_cast<float>(pcy / pcn), static_cast<float>(pcz / pcn)};

    // Also include genuine closed open-socket boundary rings on volumetric limbs (e.g. Zombie shoulder/neck sockets)
    // that face an adjacent body piece, without capping flat 2D weapon blades or ears.
    if (out->tris.size() >= 6 && open_edges.size() >= 3 && open_edges.size() <= 96) {
        std::vector<uint32_t> other_pids;
        for (uint32_t pid = 0; pid < w.pos.size(); ++pid) if (other_pid[pid]) other_pids.push_back(pid);
        if (!other_pids.empty()) {
            // Partition open_edges into connected components by welded vertex
            std::unordered_map<uint32_t, std::vector<size_t>> vert_to_e;
            for (size_t i = 0; i < open_edges.size(); ++i) {
                vert_to_e[open_edges[i].pa].push_back(i);
                vert_to_e[open_edges[i].pb].push_back(i);
            }
            std::vector<uint8_t> evis(open_edges.size(), 0);
            const float near_thresh2 = (w.diag * 0.28f) * (w.diag * 0.28f);
            for (size_t i = 0; i < open_edges.size(); ++i) {
                if (evis[i]) continue;
                std::vector<size_t> comp_e;
                std::vector<size_t> q = {i};
                evis[i] = 1;
                for (size_t qi = 0; qi < q.size(); ++qi) {
                    const size_t ei = q[qi];
                    comp_e.push_back(ei);
                    for (uint32_t vp : {open_edges[ei].pa, open_edges[ei].pb}) {
                        for (size_t nb : vert_to_e[vp])
                            if (!evis[nb]) { evis[nb] = 1; q.push_back(nb); }
                    }
                }
                if (comp_e.size() < 3 || comp_e.size() > 40 || comp_e.size() >= out->tris.size() * 2) continue;
                // Require closed ring (every vertex has degree == 2 in this loop)
                std::unordered_map<uint32_t, int> deg;
                for (size_t ei : comp_e) { deg[open_edges[ei].pa]++; deg[open_edges[ei].pb]++; }
                bool closed = true;
                for (const auto& [vp, d] : deg) if (d != 2) { closed = false; break; }
                if (!closed) continue;
                // Check proximity to an adjacent body piece (true severed joint socket)
                size_t near_cnt = 0;
                for (const auto& [vp, d] : deg) {
                    const auto& p0 = w.pos[vp];
                    float md2 = std::numeric_limits<float>::infinity();
                    for (uint32_t op : other_pids) {
                        const auto& p1 = w.pos[op];
                        const float dx = p0[0] - p1[0], dy = p0[1] - p1[1], dz = p0[2] - p1[2];
                        const float d2 = dx * dx + dy * dy + dz * dz;
                        if (d2 < md2) md2 = d2;
                    }
                    if (md2 <= near_thresh2) ++near_cnt;
                }
                if (near_cnt * 2 >= deg.size()) {
                    for (size_t ei : comp_e) cut_edges.push_back(open_edges[ei]);
                }
            }
        }
    }

    if (cut_edges.size() < 3 || cut_edges.size() > 512) return out;

    // Group cut_edges into separate connected loops (one cross-section cap per severed joint).
    std::unordered_map<uint32_t, std::vector<size_t>> cut_vmap;
    for (size_t i = 0; i < cut_edges.size(); ++i) {
        cut_vmap[cut_edges[i].pa].push_back(i);
        cut_vmap[cut_edges[i].pb].push_back(i);
    }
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
    const CapRecipe recipe = cap_recipe(style);
    const bool ext = kLimbExtendedCapTextures;
    // interior texture of the cross-section; lip rings show the piece's own exterior (shell / armour plate)
    const uint32_t interior_tex = flesh_cap ? kLimbCapFleshTex : ichor_cap ? kLimbCapIchorTex :
                                  !ext ? cap_tex :
                                  style == CapStyle::kBone ? kLimbCapBoneTex : style == CapStyle::kWood ? kLimbCapWoodTex :
                                  style == CapStyle::kStone ? kLimbCapStoneTex : style == CapStyle::kIce ? kLimbCapIceTex :
                                  style == CapStyle::kMetal ? kLimbCapMetalTex :
                                  style == CapStyle::kSpectral ? kLimbCapSpectralTex : cap_tex;
    const uint32_t lip_tex = cap_tex;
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
    auto add_tri = [&](uint32_t a, uint32_t b, uint32_t c, uint32_t tex) {
        MeshTri cap{};
        cap.i0 = a; cap.i1 = b; cap.i2 = c;
        cap.tex = tex; cap.tex2 = kNoTexture; cap.lightmap = -1;
        cap.cull = 0; cap.sign = 0;
        out->tris.push_back(cap);
    };

    std::vector<uint8_t> cvis(cut_edges.size(), 0);
    uint32_t loop_no = 0;
    for (size_t i = 0; i < cut_edges.size(); ++i) {
        if (cvis[i]) continue;
        std::vector<DirectedEdge> loop;
        std::vector<size_t> q = {i};
        cvis[i] = 1;
        for (size_t qi = 0; qi < q.size(); ++qi) {
            const size_t ei = q[qi];
            loop.push_back(cut_edges[ei]);
            for (uint32_t vp : {cut_edges[ei].pa, cut_edges[ei].pb}) {
                for (size_t nb : cut_vmap[vp])
                    if (!cvis[nb]) { cvis[nb] = 1; q.push_back(nb); }
            }
        }
        if (loop.size() < 3) continue;
        ++loop_no;

        // Loop centroid C
        double lcx = 0, lcy = 0, lcz = 0;
        for (const auto& e : loop) {
            lcx += w.pos[e.pa][0] + w.pos[e.pb][0];
            lcy += w.pos[e.pa][1] + w.pos[e.pb][1];
            lcz += w.pos[e.pa][2] + w.pos[e.pb][2];
        }
        const double denom = static_cast<double>(loop.size() * 2);
        const float C[3] = {static_cast<float>(lcx / denom), static_cast<float>(lcy / denom), static_cast<float>(lcz / denom)};

        // Cut-plane normal via Newell's method, oriented outward from piece centroid
        float N[3] = {0, 0, 0};
        for (const auto& e : loop) {
            const auto& a = w.pos[e.pa];
            const auto& b = w.pos[e.pb];
            const float ax = a[0] - C[0], ay = a[1] - C[1], az = a[2] - C[2];
            const float bx = b[0] - C[0], by = b[1] - C[1], bz = b[2] - C[2];
            N[0] += ay * bz - az * by;
            N[1] += az * bx - ax * bz;
            N[2] += ax * by - ay * bx;
        }
        const float outv[3] = {C[0] - piece_ctr[0], C[1] - piece_ctr[1], C[2] - piece_ctr[2]};
        float nl = len3(N);
        if (nl < 1e-5f) {
            const float ol = len3(outv);
            if (ol > 1e-5f) { N[0] = outv[0] / ol; N[1] = outv[1] / ol; N[2] = outv[2] / ol; }
            else { N[0] = 0.0f; N[1] = 1.0f; N[2] = 0.0f; }
        } else {
            N[0] /= nl; N[1] /= nl; N[2] /= nl;
            if (N[0] * outv[0] + N[1] * outv[1] + N[2] * outv[2] < 0.0f) { N[0] = -N[0]; N[1] = -N[1]; N[2] = -N[2]; }
        }

        // Orthonormal basis (U, V) in the cut plane for radial UVs
        float ref[3] = {std::fabs(N[1]) < 0.9f ? 0.0f : 1.0f, std::fabs(N[1]) < 0.9f ? 1.0f : 0.0f, 0.0f};
        float U[3] = {N[1] * ref[2] - N[2] * ref[1], N[2] * ref[0] - N[0] * ref[2], N[0] * ref[1] - N[1] * ref[0]};
        const float ul = std::max(1e-6f, len3(U));
        U[0] /= ul; U[1] /= ul; U[2] /= ul;
        const float V[3] = {N[1] * U[2] - N[2] * U[1], N[2] * U[0] - N[0] * U[2], N[0] * U[1] - N[1] * U[0]};

        float max_r = 1e-4f;
        for (const auto& e : loop) {
            for (uint32_t vp : {e.pa, e.pb}) {
                const float dx = w.pos[vp][0] - C[0], dy = w.pos[vp][1] - C[1], dz = w.pos[vp][2] - C[2];
                const float pu = dx * U[0] + dy * U[1] + dz * U[2];
                const float pv = dx * V[0] + dy * V[1] + dz * V[2];
                max_r = std::max(max_r, std::hypot(pu, pv));
            }
        }
        // a cut through a thin plate (wing, blade) gets the plain flat fan: no rings sticking out of a sliver
        const bool thin = max_r < 0.02f * w.diag;
        const unsigned rings = thin ? 0u : recipe.count;
        const float centre_off = thin ? 0.0f : (recipe.centre_offset + recipe.centre_jitter * cap_noise(loop_no, 0xC0u)) * max_r;
        const float Cc[3] = {C[0] + N[0] * centre_off, C[1] + N[1] * centre_off, C[2] + N[2] * centre_off};
        const uint32_t center_idx = append_cap_vert(Cc, 128.0f, 128.0f, N, shade_of(thin ? 135 : recipe.centre_shade));
        // ring vertices per rim welded position: level 0 = the rim itself
        std::unordered_map<uint32_t, std::array<uint32_t, 4>> ring_vert;
        ring_vert.reserve(loop.size() * 2);
        auto get_ring = [&](uint32_t pid) -> const std::array<uint32_t, 4>& {
            auto it = ring_vert.find(pid);
            if (it != ring_vert.end()) return it->second;
            std::array<uint32_t, 4> ids{};
            const auto& vp = w.pos[pid];
            const float d[3] = {vp[0] - C[0], vp[1] - C[1], vp[2] - C[2]};
            const float pu = std::clamp((d[0] * U[0] + d[1] * U[1] + d[2] * U[2]) / max_r, -1.0f, 1.0f);
            const float pv = std::clamp((d[0] * V[0] + d[1] * V[1] + d[2] * V[2]) / max_r, -1.0f, 1.0f);
            ids[0] = append_cap_vert(vp.data(), 128.0f + pu * 116.0f, 128.0f + pv * 116.0f, N, rim_shade);
            for (unsigned r = 0; r < rings; ++r) {
                const CapRing& ring = recipe.rings[r];
                const float spike = ring.spike > 0.0f && (cap_noise(pid, 0x51u + r) > 0.0f) ? ring.spike : 0.0f;
                const float off = (ring.offset + ring.jitter * cap_noise(pid, 0xA0u + r) + spike) * max_r;
                float p[3], n[3] = {N[0], N[1], N[2]};
                for (int k = 0; k < 3; ++k) p[k] = C[k] + d[k] * ring.frac + N[k] * off;
                if (style == CapStyle::kIce) {      // facet normals tilt outward so the crystal catches light
                    const float dl = std::max(1e-6f, len3(d));
                    for (int k = 0; k < 3; ++k) n[k] = N[k] + 0.6f * d[k] / dl;
                    const float nl2 = std::max(1e-6f, len3(n));
                    for (float& c : n) c /= nl2;
                }
                ids[r + 1] = append_cap_vert(p, 128.0f + pu * 116.0f * ring.uv, 128.0f + pv * 116.0f * ring.uv, n,
                                             shade_of(ring.shade));
            }
            return ring_vert.emplace(pid, ids).first->second;
        };
        for (const auto& e : loop) {
            const std::array<uint32_t, 4> a = get_ring(e.pa);
            const std::array<uint32_t, 4> b = get_ring(e.pb);
            for (unsigned r = 0; r < rings; ++r) {
                const uint32_t tex = recipe.rings[r].lip ? lip_tex : interior_tex;
                add_tri(a[r], b[r], b[r + 1], tex);
                add_tri(a[r], b[r + 1], a[r + 1], tex);
            }
            add_tri(a[rings], b[rings], center_idx, thin ? interior_tex : interior_tex);
        }
    }
    return out;
}

namespace {
constexpr size_t kMaxLimbsCarnage = 480;   // Carnage keeps more remains (still bounded)
constexpr size_t kMaxEventPieces = 96;     // one death (a boss rig) never spawns more pieces than this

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
    l.obj.key_period = 0;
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
                    boost * vy_scale * (0.90f + 0.20f * rnd(seed));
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

    const std::span<const SceneObject> boss_objects = gore.boss_pose_objects();
    auto find_part = [&](uint64_t id, bool prefer_prev, bool boss) -> const SceneObject* {
        if (boss) {     // a boss finale: its final valid pose was copied by the gore tracker
            for (const SceneObject& o : boss_objects)
                if (((uint64_t(o.generation) << 32) | o.node) == id) return &o;
            const uint32_t target_node = static_cast<uint32_t>(id & 0xFFFFFFFFu);
            for (const SceneObject& o : boss_objects) if (o.node == target_node) return &o;
        }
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
    const std::span<const DismemberEvent> lists[2] = {gore.dismember_events(), gore.boss_dismember_events()};
    for (const std::span<const DismemberEvent>& list : lists) for (const DismemberEvent& ev : list) {
        uint32_t seed = 0x6D2B79F5u ^ (ev.kind * 0x9E3779B9u) ^ (ev.slot * 0x85EBCA6Bu) ^
                        limb_time_bits(now * 1000.0f) ^ serial_;
        if (!seed) seed = 1;
        const float density = limb_material_physics(gore_profile(ev.kind).material).density;
        pend.clear();
        ins.clear();
        for (unsigned j = 0; j < ev.count && j < kMaxPoseParts; ++j) {
            const SceneObject* part = find_part(ev.parts[j], ev.use_prev_pose, ev.boss);
            if (!part) continue;
            const unsigned pieces = ev.splits[j];
            const unsigned n = pieces >= 2 ? pieces : 1u;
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
        // a boss rig cut into very many pieces keeps its heaviest (most recognisable) ones
        std::vector<size_t> order(pend.size());
        std::iota(order.begin(), order.end(), size_t(0));
        if (order.size() > kMaxEventPieces) {
            std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return pend[a].mass > pend[b].mass; });
            order.resize(kMaxEventPieces);
            std::sort(order.begin(), order.end());
        }
        for (size_t i : order) {
            // A boss sheds its extremities ahead of the heavy central mass.
            float delay = ev.separation;
            if (ev.boss && cls.reliable) {
                const auto role = roles[i];
                if (torso_role(role)) delay += 0.38f;
                else if (role == LimbRole::kHead) delay += 0.22f;
                else if (role == LimbRole::kWing || role == LimbRole::kLeg)
                    delay += 0.04f * float(i % 5);
            }
            spawn(ev, *pend[i].part, birth_time + delay, pend[i].seed, pend[i].piece, pend[i].wound, pend[i].code,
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
