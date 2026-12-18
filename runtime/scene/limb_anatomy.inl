// Anatomical destruction engine: analysis cache, piece shapes, secondary-breakage halves, classification, material
// physics and extended wound-cap textures. See limb_anatomy.h. Included once by scene_limbs.cpp (after its partition
// helpers), so no build file lists it.

#include <mutex>
#include <deque>

#include "destruction_profile.h"

namespace gdl::scene {

namespace {

uint64_t mesh_content_hash(const Mesh& mesh) {
    uint64_t h = 0xCBF29CE484222325ull;
    auto mix = [&h](uint32_t v) {
        for (int b = 0; b < 4; ++b) { h ^= (v >> (8 * b)) & 0xFFu; h *= 0x100000001B3ull; }
    };
    mix(static_cast<uint32_t>(mesh.pos.size()));
    mix(static_cast<uint32_t>(mesh.tris.size()));
    for (float f : mesh.pos) { uint32_t u; std::memcpy(&u, &f, 4); mix(u); }
    for (const MeshTri& t : mesh.tris) { mix(t.i0); mix(t.i1); mix(t.i2); mix(t.tex); }
    return h;
}

// Eigen decomposition of a symmetric 3x3 (Jacobi). a = {xx, xy, xz, yy, yz, zz}; vectors are columns of v.
void sym3_eigen(const double a_in[6], double eval[3], double v[3][3]) {
    double a[3][3] = {{a_in[0], a_in[1], a_in[2]}, {a_in[1], a_in[3], a_in[4]}, {a_in[2], a_in[4], a_in[5]}};
    for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j) v[i][j] = i == j ? 1.0 : 0.0;
    for (int sweep = 0; sweep < 24; ++sweep) {
        const double off = a[0][1] * a[0][1] + a[0][2] * a[0][2] + a[1][2] * a[1][2];
        if (off < 1e-24) break;
        for (int p = 0; p < 2; ++p) for (int q = p + 1; q < 3; ++q) {
            if (std::fabs(a[p][q]) < 1e-30) continue;
            const double theta = (a[q][q] - a[p][p]) / (2.0 * a[p][q]);
            const double t = (theta >= 0 ? 1.0 : -1.0) / (std::fabs(theta) + std::sqrt(theta * theta + 1.0));
            const double c = 1.0 / std::sqrt(t * t + 1.0), s = t * c;
            for (int k = 0; k < 3; ++k) {
                const double akp = a[k][p], akq = a[k][q];
                a[k][p] = c * akp - s * akq; a[k][q] = s * akp + c * akq;
            }
            for (int k = 0; k < 3; ++k) {
                const double apk = a[p][k], aqk = a[q][k];
                a[p][k] = c * apk - s * aqk; a[q][k] = s * apk + c * aqk;
            }
            for (int k = 0; k < 3; ++k) {
                const double vkp = v[k][p], vkq = v[k][q];
                v[k][p] = c * vkp - s * vkq; v[k][q] = s * vkp + c * vkq;
            }
        }
    }
    for (int i = 0; i < 3; ++i) eval[i] = a[i][i];
}

float tri_area(const Mesh& mesh, const MeshTri& t) {
    const float* a = &mesh.pos[3 * t.i0];
    const float* b = &mesh.pos[3 * t.i1];
    const float* c = &mesh.pos[3 * t.i2];
    const float u[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, w[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
    const float x[3] = {u[1] * w[2] - u[2] * w[1], u[2] * w[0] - u[0] * w[2], u[0] * w[1] - u[1] * w[0]};
    const float r = 0.5f * len3(x);
    return std::isfinite(r) ? r : 0.0f;
}

// Shape of a triangle set: area-weighted centre, principal axes from the area-weighted spread of its vertices,
// half extents from the projections of its welded vertices.
LimbPieceShape shape_of(const Mesh& mesh, const WeldedMesh& w, const std::vector<uint32_t>& tris) {
    LimbPieceShape s;
    s.tris = static_cast<uint32_t>(tris.size());
    if (tris.empty()) return s;
    double sum[3] = {}, area = 0.0;
    for (uint32_t t : tris) {
        const MeshTri& tr = mesh.tris[t];
        const double a = std::max(1e-9f, tri_area(mesh, tr));
        for (int k = 0; k < 3; ++k)
            sum[k] += a * (mesh.pos[3 * tr.i0 + k] + mesh.pos[3 * tr.i1 + k] + mesh.pos[3 * tr.i2 + k]) / 3.0;
        area += a;
    }
    for (int k = 0; k < 3; ++k) s.com[k] = static_cast<float>(sum[k] / area);
    s.area = static_cast<float>(area);
    std::vector<uint32_t> pids;
    pids.reserve(tris.size() * 3);
    for (uint32_t t : tris) for (uint32_t vi : {mesh.tris[t].i0, mesh.tris[t].i1, mesh.tris[t].i2}) pids.push_back(w.v_pid[vi]);
    std::sort(pids.begin(), pids.end());
    pids.erase(std::unique(pids.begin(), pids.end()), pids.end());
    double cov[6] = {};
    for (uint32_t p : pids) {
        const double d[3] = {w.pos[p][0] - s.com[0], w.pos[p][1] - s.com[1], w.pos[p][2] - s.com[2]};
        cov[0] += d[0] * d[0]; cov[1] += d[0] * d[1]; cov[2] += d[0] * d[2];
        cov[3] += d[1] * d[1]; cov[4] += d[1] * d[2]; cov[5] += d[2] * d[2];
    }
    double ev[3], vec[3][3];
    sym3_eigen(cov, ev, vec);
    int order[3] = {0, 1, 2};
    std::sort(order, order + 3, [&](int a, int b) { return ev[a] != ev[b] ? ev[a] > ev[b] : a < b; });
    for (int r = 0; r < 3; ++r) {
        const int c = order[r];
        float lo = 1e30f, hi = -1e30f;
        for (uint32_t p : pids) {
            const float pr = static_cast<float>((w.pos[p][0] - s.com[0]) * vec[0][c] + (w.pos[p][1] - s.com[1]) * vec[1][c] +
                                                (w.pos[p][2] - s.com[2]) * vec[2][c]);
            lo = std::min(lo, pr); hi = std::max(hi, pr);
        }
        s.ext[r] = pids.empty() ? 0.0f : 0.5f * (hi - lo);
        if (r == 0) {
            // deterministic sign: the axis points to +Y (then +X, +Z)
            float ax[3] = {static_cast<float>(vec[0][c]), static_cast<float>(vec[1][c]), static_cast<float>(vec[2][c])};
            const float sgn = std::fabs(ax[1]) > 1e-3f ? ax[1] : std::fabs(ax[0]) > 1e-3f ? ax[0] : ax[2];
            if (sgn < 0.0f) for (float& v : ax) v = -v;
            std::copy_n(ax, 3, s.axis);
        }
    }
    std::sort(s.ext, s.ext + 3, [](float a, float b) { return a > b; });
    const float e0 = std::max(s.ext[0], 1e-5f), e1 = std::max(s.ext[1], 0.10f * e0), e2 = std::max(s.ext[2], 0.12f * e1);
    s.volume = 4.18879f * e0 * e1 * e2;
    return s;
}

struct AnatomyCache {
    std::mutex mu;
    std::deque<std::shared_ptr<const LimbAnalysis>> entries;    // oldest first
    struct Index { uint32_t lodrec, model; unsigned pieces; std::shared_ptr<const LimbAnalysis> a; };
    std::deque<Index> index;                                    // newest last
    uint64_t hits = 0, misses = 0;
};
AnatomyCache& anatomy_cache() { static AnatomyCache c; return c; }

void note_index(AnatomyCache& c, uint32_t lodrec, uint32_t model, unsigned pieces, std::shared_ptr<const LimbAnalysis> a) {
    if (!lodrec) return;
    for (auto it = c.index.begin(); it != c.index.end(); ++it)
        if (it->lodrec == lodrec && it->model == model && it->pieces == pieces) { c.index.erase(it); break; }
    c.index.push_back({lodrec, model, pieces, std::move(a)});
    while (c.index.size() > kLimbCacheEntries) c.index.pop_front();
}

void limb_partition(const Mesh& mesh, unsigned pieces, std::vector<uint8_t>* assign, float (*centres)[4], float (*wounds)[4]);

std::shared_ptr<LimbAnalysis> analyse_uncached(const Mesh& mesh, unsigned pieces, uint64_t hash) {
    auto a = std::make_shared<LimbAnalysis>();
    a->hash = hash; a->lodrec = mesh.lodrec; a->model = mesh.model; a->pieces = pieces;
    limb_partition(mesh, pieces, &a->assign, a->centres, a->wounds);
    const size_t nt = mesh.tris.size();
    a->half.assign(nt, 0);
    const WeldedMesh w = weld_mesh_positions(mesh);
    for (int k = 0; k < 3; ++k) { a->bmin[k] = w.bmin[k]; a->bmax[k] = w.bmax[k]; }
    const size_t nv = mesh.pos.size() / 3;
    std::vector<float> tri_ctr(nt * 3, 0.0f);
    std::vector<std::vector<uint32_t>> by_piece(kLimbMaxPieces);
    for (size_t t = 0; t < nt; ++t) {
        const MeshTri& tr = mesh.tris[t];
        if (tr.i0 >= nv || tr.i1 >= nv || tr.i2 >= nv) continue;
        bool finite = true;
        for (int k = 0; k < 3; ++k) {
            tri_ctr[3 * t + k] = (mesh.pos[3 * tr.i0 + k] + mesh.pos[3 * tr.i1 + k] + mesh.pos[3 * tr.i2 + k]) / 3.0f;
            finite = finite && std::isfinite(tri_ctr[3 * t + k]);
        }
        if (!finite || a->assign[t] >= kLimbMaxPieces) continue;
        by_piece[a->assign[t]].push_back(static_cast<uint32_t>(t));
    }
    for (unsigned k = 0; k < kLimbMaxPieces; ++k) {
        if (by_piece[k].empty()) continue;
        a->used = k + 1;
        a->shape[k] = shape_of(mesh, w, by_piece[k]);
        a->total_volume += a->shape[k].volume;
        // secondary breakage: the piece's own narrowest pinch along its principal axis (bisect_comp, as limb_split)
        if (by_piece[k].size() < 12) continue;
        PartComp src, ha, hb;
        src.tris = by_piece[k];
        refresh_comp(src, mesh, w, tri_ctr);
        if (!bisect_comp(src, mesh, w, tri_ctr, ha, hb) || ha.tris.size() < 4 || hb.tris.size() < 4) continue;
        for (uint32_t t : hb.tris) a->half[t] = 1;
        const LimbPieceShape sa = shape_of(mesh, w, ha.tris), sb = shape_of(mesh, w, hb.tris);
        std::copy_n(sa.com, 3, a->half_com[k][0]);
        std::copy_n(sb.com, 3, a->half_com[k][1]);
        const float va = std::max(sa.volume, 1e-9f), vb = std::max(sb.volume, 1e-9f);
        a->half_mass[k][0] = va / (va + vb);
        a->half_mass[k][1] = vb / (va + vb);
        a->breakable[k] = true;
    }
    return a;
}

}  // namespace

std::shared_ptr<const LimbAnalysis> limb_analyse(const Mesh& mesh, unsigned pieces) {
    pieces = std::clamp(pieces, 1u, kLimbMaxPieces);
    const uint64_t hash = mesh_content_hash(mesh);
    AnatomyCache& c = anatomy_cache();
    {
        std::lock_guard<std::mutex> lock(c.mu);
        for (auto it = c.entries.rbegin(); it != c.entries.rend(); ++it)
            if ((*it)->hash == hash && (*it)->pieces == pieces) {
                ++c.hits;
                std::shared_ptr<const LimbAnalysis> a = *it;
                note_index(c, mesh.lodrec, mesh.model, pieces, a);
                return a;
            }
        ++c.misses;
    }
    std::shared_ptr<const LimbAnalysis> a = analyse_uncached(mesh, pieces, hash);
    std::lock_guard<std::mutex> lock(c.mu);
    c.entries.push_back(a);
    while (c.entries.size() > kLimbCacheEntries) c.entries.pop_front();
    note_index(c, mesh.lodrec, mesh.model, pieces, a);
    return a;
}

std::shared_ptr<const LimbAnalysis> limb_analysis_lookup(uint32_t lodrec, uint32_t model, unsigned pieces) {
    AnatomyCache& c = anatomy_cache();
    std::lock_guard<std::mutex> lock(c.mu);
    for (auto it = c.index.rbegin(); it != c.index.rend(); ++it)
        if (it->lodrec == lodrec && it->model == model && it->pieces == pieces) return it->a;
    return nullptr;
}

LimbCacheStats limb_cache_stats() {
    AnatomyCache& c = anatomy_cache();
    std::lock_guard<std::mutex> lock(c.mu);
    return {c.entries.size(), c.hits, c.misses};
}

void limb_cache_clear() {
    AnatomyCache& c = anatomy_cache();
    std::lock_guard<std::mutex> lock(c.mu);
    c.entries.clear(); c.index.clear(); c.hits = c.misses = 0;
}

const char* limb_role_name(LimbRole role) {
    static const char* const names[] = {"unknown", "head", "neck", "torso", "upper-torso", "lower-torso", "arm", "leg",
                                        "hand", "foot", "wing", "tail", "horn", "claw", "armour", "accessory",
                                        "appendage", "segment"};
    const unsigned i = static_cast<unsigned>(role);
    return i < sizeof(names) / sizeof(names[0]) ? names[i] : "?";
}

const LimbKindInfo& limb_kind_info(uint32_t kind) {
    using P = LimbBodyPlan;
    //                        plan          tail   wings  horns  claws  armour heavy
    static const LimbKindInfo table[41] = {
        {P::kArachnid,  true,  false, false, true,  false, false},  //  0 scorpion
        {P::kBiped,     false, false, false, false, false, true},   //  1 troll
        {P::kBiped,     false, false, true,  true,  false, false},  //  2 demon
        {P::kQuadruped, true,  false, false, false, false, false},  //  3 rat
        {P::kBiped,     false, false, false, false, false, false},  //  4 grunt
        {P::kBiped,     false, false, false, false, true,  false},  //  5 knight
        {P::kSerpent,   true,  false, false, false, false, false},  //  6 snake
        {P::kBiped,     false, false, false, false, false, false},  //  7 sorcerer
        {P::kBiped,     false, false, false, false, false, false},  //  8 mummy
        {P::kArachnid,  false, false, false, false, false, false},  //  9 spider
        {P::kBiped,     true,  false, false, true,  false, false},  // 10 lizardman
        {P::kTree,      false, false, false, false, false, true},   // 11 treefolk
        {P::kSerpent,   false, false, false, false, false, false},  // 12 maggot
        {P::kBiped,     false, false, false, false, false, false},  // 13 zombie
        {P::kBlob,      false, false, false, false, false, false},  // 14 plague
        {P::kQuadruped, true,  false, false, false, false, false},  // 15 wolf
        {P::kBiped,     false, false, false, false, false, false},  // 16 ice grunt
        {P::kBiped,     false, false, true,  true,  false, true},   // 17 ice demon
        {P::kQuadruped, true,  false, false, false, false, false},  // 18 dog
        {P::kBiped,     false, false, false, false, false, false},  // 19 skeleton
        {P::kFloating,  false, false, false, false, false, false},  // 20 ghost
        {P::kBlob,      false, false, false, false, false, false},  // 21 acid
        {P::kHand,      false, false, false, true,  false, false},  // 22 hand
        {P::kBiped,     true,  true,  true,  true,  false, false},  // 23 imp
        {P::kQuadruped, true,  false, false, false, false, true},   // 24 garm2
        {P::kGeneric,   false, false, false, false, false, true},   // 25 statue (unknown types)
        {P::kBiped,     false, false, false, false, false, true},   // 26 golem
        {P::kFloating,  false, false, false, false, false, false},  // 27 death
        {P::kFloating,  false, false, false, false, false, false},  // 28 IT
        {P::kBiped,     true,  true,  true,  true,  false, true},   // 29 gargoyle
        {P::kQuadruped, true,  true,  true,  true,  false, true},   // 30 dragon
        {P::kQuadruped, true,  true,  true,  true,  false, true},   // 31 chimera
        {P::kFloating,  false, false, false, false, false, true},   // 32 genie
        {P::kArachnid,  false, false, false, false, false, true},   // 33 drider
        {P::kBlob,      false, false, false, false, false, true},   // 34 plague boss
        {P::kBiped,     false, false, false, true,  false, true},   // 35 yeti
        {P::kFloating,  false, false, false, false, false, true},   // 36 wraith
        {P::kBiped,     false, false, false, false, false, true},   // 37 lich
        {P::kBiped,     true,  false, true,  true,  false, true},   // 38 skorne
        {P::kBiped,     true,  true,  true,  true,  false, true},   // 39 skorne (second form)
        {P::kQuadruped, true,  true,  true,  true,  false, true},   // 40 garm1 (granite gargoyle-dog)
    };
    return table[kind < 41 ? kind : 25];
}

LimbKindInfo limb_kind_info(uint32_t kind, uint16_t hint) {
    LimbKindInfo k = limb_kind_info(kind);
    if (!hint) return k;
    k.tail = k.tail || (hint & anatomy::kTail);
    k.wings = k.wings || (hint & anatomy::kWings);
    k.horns = k.horns || (hint & anatomy::kHorns);
    k.claws = k.claws || (hint & anatomy::kClaws);
    k.armoured = k.armoured || (hint & (anatomy::kArmour | anatomy::kHelmet));
    if (hint & anatomy::kFingers) k.plan = LimbBodyPlan::kHand;
    else if (hint & anatomy::kEightLegs) k.plan = LimbBodyPlan::kArachnid;
    else if ((hint & anatomy::kSegments) && !(hint & anatomy::kLegs)) k.plan = LimbBodyPlan::kSerpent;
    else if (hint & anatomy::kBranches) k.plan = LimbBodyPlan::kTree;
    else if (hint & anatomy::kQuadruped) k.plan = LimbBodyPlan::kQuadruped;
    else if ((hint & (anatomy::kArms | anatomy::kLegs)) && k.plan == LimbBodyPlan::kGeneric) k.plan = LimbBodyPlan::kBiped;
    return k;
}

LimbMaterialPhysics limb_material_physics(GoreMaterial m) {
    LimbMaterialPhysics p;
    switch (m) {
        case GoreMaterial::kBone:      p = {0.75f, 1.00f, 0.25f, 0.44f, 0.36f, 0.55f, true}; break;
        case GoreMaterial::kWood:      p = {0.62f, 1.00f, 0.30f, 0.40f, 0.30f, 0.55f, true}; break;
        case GoreMaterial::kStone:     p = {2.20f, 1.08f, 0.10f, 0.30f, 0.20f, 0.42f, true}; break;
        case GoreMaterial::kIce:       p = {0.92f, 1.00f, 0.14f, 0.38f, 0.30f, 0.75f, true}; break;
        case GoreMaterial::kIchor:     p = {0.90f, 1.00f, 0.40f, 0.18f, 0.00f, 0.48f, false}; break;
        case GoreMaterial::kAcid:      p = {0.90f, 1.00f, 0.40f, 0.18f, 0.00f, 0.48f, false}; break;
        case GoreMaterial::kEctoplasm: p = {0.15f, 0.48f, 1.30f, 0.18f, 0.00f, 0.48f, false}; break;
        case GoreMaterial::kGlow:      p = {0.30f, 0.55f, 1.10f, 0.22f, 0.10f, 0.48f, false}; break;
        case GoreMaterial::kCharred:   p = {0.80f, 1.00f, 0.30f, 0.30f, 0.20f, 0.46f, true}; break;
        case GoreMaterial::kFlesh:
        default:                       p = {1.00f, 1.00f, 0.35f, 0.34f, 0.24f, 0.48f, false}; break;
    }
    return p;
}

LimbClassification limb_classify(uint32_t kind, const LimbPieceIn* in, size_t n, float floor_y, float height,
                                 const float centre[3], LimbRole* roles, uint16_t anatomy_hint) {
    LimbClassification out;
    const LimbKindInfo info = limb_kind_info(kind, anatomy_hint);
    out.plan = info.plan;
    for (size_t i = 0; i < n; ++i) roles[i] = LimbRole::kUnknown;
    if (!n) return out;
    const float h = std::max(height, 1e-3f);
    double total = 0.0;
    for (size_t i = 0; i < n; ++i) total += std::max(0.0f, in[i].mass);
    if (!(total > 0.0)) total = 1.0;
    struct F { float rel_y, lat, size, mfrac, elong, vert; bool flat_; bool flat() const { return flat_; } };
    std::vector<F> f(n);
    for (size_t i = 0; i < n; ++i) {
        const LimbPieceIn& p = in[i];
        f[i].rel_y = (p.com[1] - floor_y) / h;
        f[i].lat = std::hypot(p.com[0] - centre[0], p.com[2] - centre[2]) / h;
        f[i].size = p.ext[0] / h;
        f[i].mfrac = static_cast<float>(std::max(0.0f, p.mass) / total);
        f[i].elong = p.ext[0] / std::max(p.ext[1], 1e-5f);
        f[i].vert = std::fabs(p.axis[1]);
        f[i].flat_ = p.ext[2] < 0.28f * p.ext[1];
    }
    // torso: limb_split's own torso pick when it is heavy, else the heaviest central piece
    size_t torso = n;
    float best = -1.0f;
    float max_m = 0.0f;
    for (size_t i = 0; i < n; ++i) max_m = std::max(max_m, f[i].mfrac);
    for (size_t i = 0; i < n; ++i)
        if (in[i].split_torso && f[i].mfrac >= 0.5f * max_m && f[i].mfrac > best) { best = f[i].mfrac; torso = i; }
    if (torso == n)
        for (size_t i = 0; i < n; ++i) {
            const float s = f[i].mfrac / (1.0f + 2.0f * f[i].lat);
            if (s > best) { best = s; torso = i; }
        }
    if (torso == n) torso = 0;   // every score non-finite (a corrupt part matrix): roles[n] / f[n] would be out of bounds
    roles[torso] = LimbRole::kTorso;
    if (n < 2 || info.plan == LimbBodyPlan::kGeneric || info.plan == LimbBodyPlan::kBlob) return out;

    auto free_ = [&](size_t i) { return roles[i] == LimbRole::kUnknown; };
    const F& T = f[torso];
    // a second heavy central piece: upper / lower torso (biped waist cut, arachnid abdomen)
    size_t second = n;
    for (size_t i = 0; i < n; ++i)
        if (free_(i) && f[i].lat < 0.24f && f[i].mfrac >= 0.35f * T.mfrac && f[i].size < 0.75f &&
            (info.plan != LimbBodyPlan::kBiped || f[i].rel_y < 0.8f) &&      // a biped's top piece is its head
            (second == n || f[i].mfrac > f[second].mfrac)) second = i;
    const LimbBodyPlan plan = info.plan;
    if (second != n && (plan == LimbBodyPlan::kBiped || plan == LimbBodyPlan::kTree || plan == LimbBodyPlan::kFloating)) {
        const bool upper = f[second].rel_y > T.rel_y;
        roles[second] = upper ? LimbRole::kUpperTorso : LimbRole::kLowerTorso;
        roles[torso] = upper ? LimbRole::kLowerTorso : LimbRole::kUpperTorso;
    } else if (second != n && plan == LimbBodyPlan::kArachnid) {
        roles[second] = LimbRole::kLowerTorso;      // abdomen
    }

    // head: the highest compact central piece above the torso (biped / tree / floating / arachnid)
    size_t head = n;
    if (plan != LimbBodyPlan::kQuadruped && plan != LimbBodyPlan::kSerpent && plan != LimbBodyPlan::kHand) {
        const float min_y = plan == LimbBodyPlan::kArachnid ? T.rel_y - 0.15f : std::max(0.55f, T.rel_y + 0.05f);
        for (size_t i = 0; i < n; ++i)
            if (free_(i) && f[i].rel_y > min_y && f[i].lat < (plan == LimbBodyPlan::kArachnid ? 0.45f : 0.26f) &&
                f[i].size < 0.42f && f[i].elong < 3.2f && f[i].mfrac < 0.5f &&
                (head == n || f[i].rel_y > f[head].rel_y)) head = i;
        if (head != n) roles[head] = LimbRole::kHead;
    }

    // quadruped / serpent frame: the body's long horizontal axis through the mass-weighted piece centres
    float L[2] = {1.0f, 0.0f};
    if (plan == LimbBodyPlan::kQuadruped || plan == LimbBodyPlan::kSerpent) {
        double cxx = 0, cxz = 0, czz = 0;
        for (size_t i = 0; i < n; ++i) {
            const double dx = in[i].com[0] - centre[0], dz = in[i].com[2] - centre[2], m = f[i].mfrac + 0.02;
            cxx += m * dx * dx; cxz += m * dx * dz; czz += m * dz * dz;
        }
        const double ang = 0.5 * std::atan2(2.0 * cxz, cxx - czz);
        L[0] = static_cast<float>(std::cos(ang)); L[1] = static_cast<float>(std::sin(ang));
        // head end: the end with the higher compact piece
        size_t end_a = n, end_b = n;
        float sa = 0.0f, sb = 0.0f;
        for (size_t i = 0; i < n; ++i) {
            if (!free_(i)) continue;
            const float s = (in[i].com[0] - centre[0]) * L[0] + (in[i].com[2] - centre[2]) * L[1];
            if (plan == LimbBodyPlan::kQuadruped && f[i].rel_y < 0.30f && f[i].vert > 0.45f) continue;   // a leg
            if (end_a == n || s > sa) { sa = s; end_a = i; }
            if (end_b == n || s < sb) { sb = s; end_b = i; }
        }
        if (end_a != n && end_b != n && end_a != end_b) {
            const float score_a = f[end_a].rel_y - 0.5f * (f[end_a].elong > 3.0f ? 1.0f : 0.0f);
            const float score_b = f[end_b].rel_y - 0.5f * (f[end_b].elong > 3.0f ? 1.0f : 0.0f);
            head = score_a >= score_b ? end_a : end_b;
            const size_t rear = head == end_a ? end_b : end_a;
            roles[head] = LimbRole::kHead;
            if (info.tail && f[rear].elong > 1.6f && f[rear].mfrac < 0.35f) roles[rear] = LimbRole::kTail;
        } else if (end_a != n) {
            head = end_a;
            roles[head] = LimbRole::kHead;
        }
    }

    for (size_t i = 0; i < n; ++i) {
        if (!free_(i)) continue;
        const F& p = f[i];
        const float dy_head = head != n ? f[head].rel_y - p.rel_y : 1.0f;
        const float d_head = head != n ? std::hypot(std::hypot(in[i].com[0] - in[head].com[0], in[i].com[2] - in[head].com[2]),
                                                    in[i].com[1] - in[head].com[1]) / h : 9.0f;
        LimbRole r = LimbRole::kAppendage;
        switch (plan) {
            case LimbBodyPlan::kBiped:
            case LimbBodyPlan::kTree:
                if (info.horns && p.mfrac < 0.05f && d_head < 0.30f && dy_head < 0.10f) r = LimbRole::kHorn;
                else if (p.elong > 4.5f && p.rel_y >= 0.28f && p.mfrac < 0.14f) r = LimbRole::kAccessory;   // weapon / staff
                else if (info.wings && p.flat() && p.lat > 0.18f && p.rel_y > 0.42f) r = LimbRole::kWing;
                else if (info.tail && p.rel_y < 0.55f && p.vert < 0.6f && p.elong > 1.8f && p.lat > 0.22f) r = LimbRole::kTail;
                else if (p.rel_y < 0.38f) r = (p.mfrac < 0.05f && p.rel_y < 0.15f) ? LimbRole::kFoot : LimbRole::kLeg;
                else if (p.lat > 0.12f || p.elong > 1.8f)
                    r = (p.mfrac < 0.045f && p.elong < 2.2f) ? (info.claws ? LimbRole::kClaw : LimbRole::kHand) : LimbRole::kArm;
                else if (head != n && dy_head > 0.0f && dy_head < 0.25f) r = LimbRole::kNeck;
                break;
            case LimbBodyPlan::kQuadruped: {
                const float perp = std::fabs(-(in[i].com[0] - centre[0]) * L[1] + (in[i].com[2] - centre[2]) * L[0]) / h;
                if (info.horns && p.mfrac < 0.05f && d_head < 0.30f) r = LimbRole::kHorn;
                else if (info.wings && p.flat() && perp > 0.15f && p.rel_y > 0.40f) r = LimbRole::kWing;
                else if (p.rel_y < 0.42f) r = (p.mfrac < 0.04f && p.rel_y < 0.12f) ? LimbRole::kFoot : LimbRole::kLeg;
                else if (head != n && d_head < 0.35f) r = LimbRole::kNeck;
                break;
            }
            case LimbBodyPlan::kArachnid:
                if (info.tail && p.elong > 1.8f && p.rel_y > T.rel_y + 0.08f) r = LimbRole::kTail;
                else if (info.claws && p.mfrac < 0.12f && p.elong < 2.6f && p.lat > 0.18f) r = LimbRole::kClaw;
                else if (p.elong > 1.7f || p.lat > 0.25f) r = LimbRole::kLeg;
                break;
            case LimbBodyPlan::kSerpent: r = LimbRole::kSegment; break;
            case LimbBodyPlan::kFloating:
                r = (p.lat > 0.2f && p.elong > 1.8f && p.rel_y > 0.35f) ? LimbRole::kArm : LimbRole::kAppendage;
                break;
            case LimbBodyPlan::kHand: r = LimbRole::kClaw; break;          // fingers
            default: break;
        }
        roles[i] = r;
    }
    // reliability: the torso and a majority of the other pieces read as named anatomy (not a catch-all appendage)
    size_t named = 0, others = 0;
    for (size_t i = 0; i < n; ++i) {
        if (i == torso) continue;
        ++others;
        if (roles[i] != LimbRole::kAppendage && roles[i] != LimbRole::kUnknown) ++named;
    }
    const bool shaped_plan = plan == LimbBodyPlan::kSerpent || plan == LimbBodyPlan::kFloating || plan == LimbBodyPlan::kHand ||
                             plan == LimbBodyPlan::kArachnid || plan == LimbBodyPlan::kTree;
    out.reliable = others == 0 ? true : shaped_plan ? n >= 3 : named * 2 >= others;
    return out;
}

bool limb_cap_texture(uint32_t tid, unsigned S, uint8_t* rgba) {
    if (!limb_cap_extended_tex(tid) || !S || !rgba) return false;
    for (unsigned y = 0; y < S; ++y) for (unsigned x = 0; x < S; ++x) {
        const float u = (x + 0.5f) * (2.0f / S) - 1.0f, v = (y + 0.5f) * (2.0f / S) - 1.0f;
        const float r = std::sqrt(u * u + v * v), ang = std::atan2(v, u);
        const uint32_t hsh = (x + 7u) * 0x9E3779B1u ^ (y + 13u) * 0x85EBCA77u ^ tid * 0x27D4EB2Fu;
        const float n = static_cast<float>((hsh ^ (hsh >> 15)) & 255u) / 255.0f;
        float R = 0, G = 0, B = 0, A = 1.0f;
        switch (tid) {
            case kLimbCapBoneTex: {          // ivory fracture, porous darker marrow core
                const float core = std::clamp(1.0f - (r - 0.30f) / 0.16f, 0.0f, 1.0f);
                const float pores = 0.80f + 0.20f * n;
                R = (0.86f - 0.42f * core) * pores; G = (0.80f - 0.44f * core) * pores; B = (0.66f - 0.40f * core) * pores;
                break;
            }
            case kLimbCapWoodTex: {          // growth rings and radial fibres, pale sapwood under dark bark rim
                const float ring = 0.5f + 0.5f * std::sin(r * 38.0f + n * 0.8f);
                const float fibre = 0.5f + 0.5f * std::sin(ang * 23.0f + r * 3.0f);
                const float bark = std::clamp((r - 0.86f) / 0.10f, 0.0f, 1.0f);
                R = (0.62f + 0.14f * ring - 0.06f * fibre) * (1.0f - 0.6f * bark);
                G = (0.44f + 0.10f * ring - 0.05f * fibre) * (1.0f - 0.6f * bark);
                B = (0.24f + 0.05f * ring) * (1.0f - 0.6f * bark);
                break;
            }
            case kLimbCapStoneTex: {         // rough granular fracture
                const float grain = 0.72f + 0.28f * n;
                const float crack = std::fabs(std::sin(ang * 5.0f + r * 9.0f)) < 0.06f ? 0.55f : 1.0f;
                R = 0.50f * grain * crack; G = 0.48f * grain * crack; B = 0.45f * grain * crack;
                break;
            }
            case kLimbCapIceTex: {           // bright crystalline facets
                const float facet = std::fmod(std::fabs(ang * 1.2732395f) + 8.0f, 1.0f);   // 8 radial facets
                const float k = 0.78f + 0.22f * (facet > 0.5f ? 1.0f : 0.6f) - 0.12f * r;
                R = 0.70f * k; G = 0.88f * k; B = 1.00f * k;
                break;
            }
            case kLimbCapMetalTex: {         // torn steel lip around a dark interior
                const float lip = std::clamp((r - 0.78f) / 0.08f, 0.0f, 1.0f);
                const float scratch = 0.85f + 0.15f * std::sin(ang * 41.0f + n * 2.0f);
                R = (0.10f + 0.62f * lip * scratch); G = (0.08f + 0.62f * lip * scratch); B = (0.08f + 0.66f * lip * scratch);
                break;
            }
            case kLimbCapSpectralTex: {      // emissive dissolving energy (meant for additive / emissive shading)
                const float swirl = 0.5f + 0.5f * std::sin(ang * 3.0f + r * 12.0f + n);
                R = 0.30f + 0.30f * swirl; G = 0.75f + 0.25f * swirl * (1.0f - r); B = 0.95f;
                A = std::clamp(1.0f - r * 0.6f, 0.3f, 1.0f);
                break;
            }
            default: break;
        }
        uint8_t* px = rgba + 4 * (y * S + x);
        px[0] = static_cast<uint8_t>(std::clamp(R, 0.0f, 1.0f) * 255.0f + 0.5f);
        px[1] = static_cast<uint8_t>(std::clamp(G, 0.0f, 1.0f) * 255.0f + 0.5f);
        px[2] = static_cast<uint8_t>(std::clamp(B, 0.0f, 1.0f) * 255.0f + 0.5f);
        px[3] = static_cast<uint8_t>(std::clamp(A, 0.0f, 1.0f) * 255.0f + 0.5f);
    }
    return true;
}

}  // namespace gdl::scene
