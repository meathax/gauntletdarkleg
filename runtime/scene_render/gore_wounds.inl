// Members of SceneRenderer (included by scene_renderer.cpp after gore_gpu.inl): wounds that stay on living enemies. Where a blow
// lands the skin opens: a model of the stumps kit ("wound_*", centimetres, z out of the skin) is laid over the body triangle by
// triangle, so it bends with every key frame, and blood runs down from there. The renderer keeps them; nothing here reaches the game.

    struct GoreWound {
        struct Point { uint16_t slot; int8_t bitangent; float p[3], n[3], t[3]; };      // in the frame of triangle `slot`
        uint32_t object = 0, seed = 0, tri = 0;         // the mesh node it sits on; the triangle that was struck
        uint64_t topology = 0;                          // the key frames of one model share it, its other levels of detail do not
        int part = -1;
        float weight[3] = {}, out = 1.0f;               // place in the triangle; which side of it is the skin
        float along[3] = {}, down[3] = {};              // way of the cut and of the blood, frame of the triangle
        float struck[3] = {};                           // where the blow landed, world
        float born = 0.0f, fresh = 0.0f, cm = 0.0f, world_radius = 0.0f, off = 0.0f, hide[3] = {}, fluid[3] = {};     // off: share of it that hung over the edge of the limb
        GoreMaterial material = GoreMaterial::kFlesh;
        uint8_t element = 0, lod = 255;
        std::vector<uint32_t> tris;
        std::vector<Point> points;
        std::vector<KitVertex> vertices;
        std::vector<uint16_t> indices;
    };
    struct GoreBody { uint32_t node = 0; float hit = -1.0f; std::vector<GoreWound> wounds; };
    std::array<GoreBody, 25> gore_bodies{};

    // rows[k]: unit axes of a triangle: its first edge, across, normal
    struct GoreTriFrame { float o[3], ax[3][3]; };
    struct GorePose {
        const std::vector<Vertex> *a, *b; const std::vector<MeshTri>* tris; float w;
        explicit GorePose(const GoreLists::BodyWant& body) : a(body.a), b(body.b), tris(body.tris), w(body.morph) {}
        void at(uint32_t i, float p[3]) const {
            for (int k = 0; k < 3; ++k) { p[k] = (*a)[i].pos[k]; if (b) p[k] += ((*b)[i].pos[k] - p[k]) * w; }
        }
        bool frame(uint32_t tri, GoreTriFrame& f, float corner[3][3] = nullptr) const {
            const MeshTri& t = (*tris)[tri];
            float c[3][3];
            at(t.i0, c[0]); at(t.i1, c[1]); at(t.i2, c[2]);
            float e[3], g[3];
            for (int k = 0; k < 3; ++k) { f.o[k] = c[0][k]; e[k] = c[1][k] - c[0][k]; g[k] = c[2][k] - c[0][k]; }
            if (corner) std::memcpy(corner, c, sizeof c);
            float n[3] = {e[1] * g[2] - e[2] * g[1], e[2] * g[0] - e[0] * g[2], e[0] * g[1] - e[1] * g[0]};
            const float el = std::sqrt(e[0] * e[0] + e[1] * e[1] + e[2] * e[2]), nl = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
            if (!(el > 1.0e-7f) || !(nl > 1.0e-12f)) return false;
            for (int k = 0; k < 3; ++k) { f.ax[0][k] = e[k] / el; f.ax[2][k] = n[k] / nl; }
            f.ax[1][0] = f.ax[2][1] * f.ax[0][2] - f.ax[2][2] * f.ax[0][1];
            f.ax[1][1] = f.ax[2][2] * f.ax[0][0] - f.ax[2][0] * f.ax[0][2];
            f.ax[1][2] = f.ax[2][0] * f.ax[0][1] - f.ax[2][1] * f.ax[0][0];
            return true;
        }
    };
    static float gore_dot(const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
    static bool gore_unit3(float* v) {
        const float l = std::sqrt(gore_dot(v, v));
        if (!(l > 1.0e-7f)) return false;
        for (int k = 0; k < 3; ++k) v[k] /= l;
        return true;
    }
    static void gore_into(const GoreTriFrame& f, const float v[3], float o[3]) { for (int k = 0; k < 3; ++k) o[k] = gore_dot(f.ax[k], v); }
    static void gore_out_of(const GoreTriFrame& f, const float v[3], float o[3]) { for (int k = 0; k < 3; ++k) o[k] = f.ax[0][k] * v[0] + f.ax[1][k] * v[1] + f.ax[2][k] * v[2]; }
    // line o + d * t against a triangle: weights of the corners
    static bool gore_line_hits(const float c[3][3], const float o[3], const float d[3], float& t, float w[3]) {
        float e[3], g[3], q[3];
        for (int k = 0; k < 3; ++k) { e[k] = c[1][k] - c[0][k]; g[k] = c[2][k] - c[0][k]; q[k] = o[k] - c[0][k]; }
        const float p[3] = {d[1] * g[2] - d[2] * g[1], d[2] * g[0] - d[0] * g[2], d[0] * g[1] - d[1] * g[0]};
        const float det = gore_dot(e, p);
        if (std::fabs(det) < 1.0e-12f) return false;
        const float u = gore_dot(q, p) / det;
        if (u < -1.0e-4f || u > 1.0001f) return false;
        const float r[3] = {q[1] * e[2] - q[2] * e[1], q[2] * e[0] - q[0] * e[2], q[0] * e[1] - q[1] * e[0]};
        const float v = gore_dot(d, r) / det;
        if (v < -1.0e-4f || u + v > 1.0001f) return false;
        t = gore_dot(g, r) / det;
        w[0] = 1.0f - u - v; w[1] = u; w[2] = v;
        return true;
    }

    // An opaque mesh of the object loop: remembered when it belongs to a creature that has been struck
    void gore_want_body(const GuestRam& ram, const SceneFrame& f, const SceneObject& o, const Mesh& mesh, const GpuMesh& gm, const Mat34& mv, const Mat34& pm) {
        GoreLists& l = gore_lists;
        if (!l.struck_known) {
            l.struck_known = true;
            for (size_t s = 0; s < f.gore.hits.size() && s < gore_bodies.size(); ++s) if (f.gore.hits[s].node) l.struck.emplace_back(f.gore.hits[s].node, static_cast<uint8_t>(s));
        }
        if (l.struck.empty() || mesh.tris.empty() || gm.cpu.empty()) return;
        uint32_t node = o.node;
        for (unsigned depth = 0; node && depth < 12; ++depth) {
            for (const auto& [n, slot] : l.struck) if (n == node) {
                auto& w = l.bodies.emplace_back();
                w.slot = slot; w.object = o.node; w.topology = gm.topology; w.world = o.world;
                w.a = &gm.cpu; w.tris = gm.tris ? gm.tris.get() : &mesh.tris;
                if (o.morph_lodrec && o.morph_w > 0.0f && smooth_keys)
                    if (const Mesh* other = geo.get(ram, o.obj_id >> 16, o.morph_lodrec))
                        if (const GpuMesh& om = gpu_mesh(ram, *other); om.topology == gm.topology && om.cpu.size() == gm.cpu.size()) { w.b = &om.cpu; w.morph = std::min(o.morph_w, 1.0f); }
                rows_from(mv, w.mv); rows_from(pm, w.pm);
                return;
            }
            if (!ram.ok(node, 0x1Cu)) return;
            node = depth == 0 ? o.parent : ram.u32(node + 0x18u);
        }
    }

    // Where the blow lands: false when the body is not in this picture
    bool gore_open_wound(const GuestRam& ram, const SceneHit& hit, uint8_t slot, GoreBody& body, float now) {
        static constexpr uint8_t most[6] = {0, 2, 3, 5, 7, 9};
        using WoundKind = GoreGpu::WoundKind;
        const GoreMaterial m = hit.material;
        if (m == GoreMaterial::kEctoplasm || m == GoreMaterial::kGlow) return true;
        bool here = false;
        for (const auto& w : gore_lists.bodies) here |= w.slot == slot;
        if (!here) return false;
        uint32_t seed = 0;
        std::memcpy(&seed, &hit.born, 4);
        seed = seed * 2654435761u ^ (slot + 1u) * 0x9E3779B9u;
        if (body.wounds.size() >= most[std::min<unsigned>(opt.gore_level, 5u)]) {      // another blow opens an old wound again
            if (!body.wounds.empty()) body.wounds[seed % body.wounds.size()].fresh = now;
            return true;
        }
        const bool hard = m == GoreMaterial::kBone || m == GoreMaterial::kStone || m == GoreMaterial::kWood || m == GoreMaterial::kIce;
        const float chance = gore_unit(seed, 1u);
        WoundKind kind = hard ? (chance < 0.6f ? WoundKind::kChip : WoundKind::kCrack)
                       : hit.source == BlowSource::kProjectile ? (chance < 0.45f ? WoundKind::kHole : WoundKind::kGash)
                       : hit.strength > 0.55f && chance < 0.5f ? WoundKind::kTear : chance < 0.82f ? WoundKind::kGash : WoundKind::kTear;
        const auto& parts = gore_gpu->wounds(kind).empty() ? gore_gpu->wounds(hard ? WoundKind::kChip : WoundKind::kGash) : gore_gpu->wounds(kind);
        if (parts.empty()) return true;
        const float turn = gore_unit(seed, 2u) * 6.2831853f, len = std::hypot(hit.dir[0], hit.dir[1]);
        const float dir[2] = {len > 0.1f ? hit.dir[0] / len : std::cos(turn), len > 0.1f ? hit.dir[1] / len : std::sin(turn)};
        // the body as it stands there: the height the game keeps is only that of its collision
        float low = 1.0e30f, high = -1.0e30f, across[2] = {1.0e30f, -1.0e30f}, mid = 0.0f;
        for (const auto& b : gore_lists.bodies) if (b.slot == slot)
            for (const Vertex& corner : *b.a) {
                const float* q = corner.pos;
                const float x = b.world[0] * q[0] + b.world[3] * q[1] + b.world[6] * q[2] + b.world[9] - hit.pivot[0], y = b.world[1] * q[0] + b.world[4] * q[1] + b.world[7] * q[2] + b.world[10];
                const float z = b.world[2] * q[0] + b.world[5] * q[1] + b.world[8] * q[2] + b.world[11] - hit.pivot[2], s = -dir[1] * x + dir[0] * z;
                low = std::min(low, y); high = std::max(high, y); across[0] = std::min(across[0], s); across[1] = std::max(across[1], s);
            }
        const float height = std::clamp(high - low, 0.6f, 16.0f), half = std::clamp(0.5f * (across[1] - across[0]), 0.1f, height * 0.6f);
        mid = 0.5f * (across[0] + across[1]);
        const float radius = std::clamp(height * 0.055f * (0.80f + 0.60f * hit.strength + 0.35f * gore_unit(seed, 3u)), 0.10f, 0.62f);
        for (unsigned attempt = 0; attempt < 5; ++attempt) {
            const float up = height * (0.40f + 0.48f * gore_unit(seed, 10u + attempt)), side = mid + half * (attempt < 3 ? 0.55f : 0.25f) * (gore_unit(seed, 20u + attempt) * 2.0f - 1.0f);
            const float from[3] = {hit.pivot[0] - dir[1] * side - dir[0] * height * 2.0f, low + up, hit.pivot[2] + dir[0] * side - dir[1] * height * 2.0f};
            const float aim[3] = {dir[0], (gore_unit(seed, 30u + attempt) - 0.5f) * 0.16f, dir[1]};
            float best = height * 4.0f;
            GoreWound w;
            const GoreLists::BodyWant* on = nullptr;
            float local_up[3] = {}, local_dir[3] = {}, scale = 1.0f;
            for (const auto& b : gore_lists.bodies) {
                if (b.slot != slot) continue;
                const Mat34& q = b.world;                    // columns: the axes of the model
                const float *x = &q[0], *y = &q[3], *z = &q[6];
                const float yz[3] = {y[1] * z[2] - y[2] * z[1], y[2] * z[0] - y[0] * z[2], y[0] * z[1] - y[1] * z[0]};
                const float det = gore_dot(x, yz);
                if (std::fabs(det) < 1.0e-9f) continue;
                const float zx[3] = {z[1] * x[2] - z[2] * x[1], z[2] * x[0] - z[0] * x[2], z[0] * x[1] - z[1] * x[0]}, xy[3] = {x[1] * y[2] - x[2] * y[1], x[2] * y[0] - x[0] * y[2], x[0] * y[1] - x[1] * y[0]};
                const auto into = [&](const float v[3], float o[3]) { o[0] = gore_dot(yz, v) / det; o[1] = gore_dot(zx, v) / det; o[2] = gore_dot(xy, v) / det; };
                const float rel[3] = {from[0] - q[9], from[1] - q[10], from[2] - q[11]}, vertical[3] = {0.0f, 1.0f, 0.0f};
                float o[3], d[3];
                into(rel, o); into(aim, d);
                const GorePose pose(b);
                for (uint32_t i = 0; i < b.tris->size(); ++i) {
                    const MeshTri& t = (*b.tris)[i];
                    float c[3][3], s, k[3];
                    pose.at(t.i0, c[0]); pose.at(t.i1, c[1]); pose.at(t.i2, c[2]);
                    if (!gore_line_hits(c, o, d, s, k) || s <= 0.0f || s >= best) continue;
                    best = s; on = &b; w.tri = i;
                    std::copy_n(k, 3, w.weight);
                    into(vertical, local_up); std::copy_n(d, 3, local_dir);
                    scale = std::cbrt(std::fabs(det));
                }
            }
            GoreTriFrame tf;
            float corner[3][3];
            if (!on || !GorePose(*on).frame(w.tri, tf, corner)) continue;
            w.world_radius = radius;
            bool crowded = false;
            const float at[3] = {from[0] + aim[0] * best, from[1] + aim[1] * best, from[2] + aim[2] * best};
            for (const auto& other : body.wounds) {          // not on top of another
                for (const auto& b : gore_lists.bodies) if (b.object == other.object && b.topology == other.topology) {
                    float p[3], o[3] = {};
                    const MeshTri& t = (*b.tris)[other.tri];
                    const uint32_t v[3] = {t.i0, t.i1, t.i2};
                    for (int c = 0; c < 3; ++c) { GorePose(b).at(v[c], p); for (int k = 0; k < 3; ++k) o[k] += p[k] * other.weight[c]; }
                    float d2 = 0.0f;
                    for (int k = 0; k < 3; ++k) { const float d = b.world[k] * o[0] + b.world[3 + k] * o[1] + b.world[6 + k] * o[2] + b.world[9 + k] - at[k]; d2 += d * d; }
                    crowded |= d2 < (radius + other.world_radius) * (radius + other.world_radius) * 0.55f;
                }
            }
            if (crowded && attempt < 4) continue;
            if (crowded) { body.wounds[seed % body.wounds.size()].fresh = now; return true; }
            w.object = on->object; w.topology = on->topology; w.seed = seed;
            w.part = parts[seed / 7u % parts.size()];
            w.out = gore_dot(tf.ax[2], local_dir) > 0.0f ? -1.0f : 1.0f;
            w.born = w.fresh = hit.born; w.material = m; w.element = hit.element;
            std::copy_n(at, 3, w.struck);
            w.cm = radius / std::max(scale, 1.0e-6f) / std::max(gore_gpu->kit(kKitStumps).parts[static_cast<size_t>(w.part)].radius, 1.0e-3f);
            // up and across on the skin; a cut lies aslant, the rest anyhow
            float n[3], u[3], v[3];
            for (int k = 0; k < 3; ++k) n[k] = tf.ax[2][k] * w.out;
            const float un = gore_dot(local_up, n);
            for (int k = 0; k < 3; ++k) u[k] = local_up[k] - n[k] * un;
            if (!gore_unit3(u)) std::copy_n(tf.ax[0], 3, u);
            v[0] = u[1] * n[2] - u[2] * n[1]; v[1] = u[2] * n[0] - u[0] * n[2]; v[2] = u[0] * n[1] - u[1] * n[0];
            const float a = kind == WoundKind::kGash ? (0.25f + 0.95f * gore_unit(seed, 5u)) * (seed & 1u ? 1.0f : -1.0f) : gore_unit(seed, 5u) * 6.2831853f;
            float along[3], down[3];
            for (int k = 0; k < 3; ++k) { along[k] = v[k] * std::cos(a) + u[k] * std::sin(a); down[k] = -u[k]; }
            gore_into(tf, along, w.along); gore_into(tf, down, w.down);
            const uint32_t tex = (*on->tris)[w.tri].tex;
            const Tex skin = tex == kNoTexture ? Tex{} : texture(ram, tex);
            for (int k = 0; k < 3; ++k) w.hide[k] = tex != kNoTexture && skin.valid ? std::clamp(skin.avg[k], 0.02f, 1.0f) : 0.3f;
            std::copy_n(scene::gore_profile(hit.kind).fluid.begin(), 3, w.fluid);
            if (gore_log()) std::fprintf(stderr, "wound: slot %u born %.3f part %s radius %.2f body %.2f..%.2f up %.2f at %.2f %.2f %.2f node %08X tri %u attempt %u bodies %zu\n", slot, hit.born,
                                         gore_gpu->kit(kKitStumps).parts[static_cast<size_t>(w.part)].name, radius, low, high, (at[1] - low) / height, at[0], at[1], at[2], w.object, w.tri, attempt, gore_lists.bodies.size());
            body.wounds.push_back(std::move(w));
            return true;
        }
        if (gore_log()) std::fprintf(stderr, "wound: slot %u born %.3f missed the body %.2f..%.2f wide %.2f\n", slot, hit.born, low, high, half);
        return true;
    }

    // Lays the model over the body in its present pose
    bool gore_bind_wound(const GorePose& pose, GoreWound& w, uint8_t lod) {
        const GoreKit& kit = gore_gpu->kit(kKitStumps);
        const KitPart& part = kit.parts[static_cast<size_t>(w.part)];
        GoreTriFrame f;
        float corner[3][3];
        if (!pose.frame(w.tri, f, corner)) return false;
        float c[3] = {}, n[3], t[3], b[3];
        for (int i = 0; i < 3; ++i) for (int k = 0; k < 3; ++k) c[k] += corner[i][k] * w.weight[i];
        for (int k = 0; k < 3; ++k) n[k] = f.ax[2][k] * w.out;
        gore_out_of(f, w.along, t);
        b[0] = n[1] * t[2] - n[2] * t[1]; b[1] = n[2] * t[0] - n[0] * t[2]; b[2] = n[0] * t[1] - n[1] * t[0];
        const float reach = part.radius * w.cm;
        // the skin round it: triangles that face the same way and come near
        struct SkinTri { uint32_t tri; float c[3][3]; GoreTriFrame f; float out; float n[3][3]; };
        std::vector<SkinTri> skin_;
        for (uint32_t i = 0; i < pose.tris->size() && skin_.size() < 160; ++i) {
            SkinTri q;
            if (!pose.frame(i, q.f, q.c)) continue;
            const float facing = gore_dot(q.f.ax[2], n);
            if (std::fabs(facing) < 0.05f && i != w.tri) continue;
            float lo = 1.0e30f, hi = -1.0e30f, box[2][2] = {{1.0e30f, -1.0e30f}, {1.0e30f, -1.0e30f}};
            for (int j = 0; j < 3; ++j) {
                const float r[3] = {q.c[j][0] - c[0], q.c[j][1] - c[1], q.c[j][2] - c[2]};
                const float h = gore_dot(r, n), x = gore_dot(r, t), y = gore_dot(r, b);
                lo = std::min(lo, h); hi = std::max(hi, h);
                box[0][0] = std::min(box[0][0], x); box[0][1] = std::max(box[0][1], x);
                box[1][0] = std::min(box[1][0], y); box[1][1] = std::max(box[1][1], y);
            }
            if (box[0][0] > reach || box[0][1] < -reach || box[1][0] > reach || box[1][1] < -reach || lo > reach * 1.2f || hi < -reach * 1.2f) continue;
            q.tri = i; q.out = facing >= 0.0f ? 1.0f : -1.0f;
            const MeshTri& m = (*pose.tris)[i];
            const uint32_t v[3] = {m.i0, m.i1, m.i2};
            for (int j = 0; j < 3; ++j) {
                float s[3];
                std::copy_n((*pose.a)[v[j]].nrm, 3, s);
                if (gore_unit3(s) && gore_dot(s, q.f.ax[2]) * q.out < 0.0f) for (float& k : s) k = -k;      // normals of a round body point out of it, whichever way the triangle runs
                if (gore_dot(s, q.f.ax[2]) * q.out < 0.2f) for (int k = 0; k < 3; ++k) s[k] = q.f.ax[2][k] * q.out;
                std::copy_n(s, 3, q.n[j]);
            }
            skin_.push_back(q);
        }
        if (skin_.empty()) return false;
        w.tris.clear(); w.points.clear(); w.vertices.clear(); w.indices.clear();
        std::vector<uint16_t> slot(skin_.size(), 0xFFFFu);
        std::vector<int> map(part.vertex_count, -1);
        unsigned over = 0;
        const unsigned level = std::min<unsigned>(lod, kKitLods - 1);
        w.indices.reserve(part.index_count[level]);
        for (uint32_t i = 0; i < part.index_count[level]; ++i) {
            const uint16_t id = kit.indices[part.first_index[level] + i];
            if (id >= part.vertex_count) return false;
            if (map[id] < 0) {
                const KitVertex& kv = kit.vertices[part.first_vertex + id];
                float o[3];
                for (int k = 0; k < 3; ++k) o[k] = c[k] + (t[k] * kv.pos[0] + b[k] * kv.pos[1]) * w.cm;
                int best = -1;
                float top = -reach * 1.3f, bw[3] = {};
                for (size_t j = 0; j < skin_.size(); ++j) {
                    float s, k[3];
                    if (gore_line_hits(skin_[j].c, o, n, s, k) && s > top && s < reach * 1.3f) { top = s; best = static_cast<int>(j); std::copy_n(k, 3, bw); }
                }
                if (best < 0) {                              // beyond the edge of the limb: the nearest point of the skin
                    float least = 1.0e30f;
                    ++over;
                    for (size_t j = 0; j < skin_.size(); ++j) for (int e = 0; e < 3; ++e) {
                        const float *p = skin_[j].c[e], *q = skin_[j].c[(e + 1) % 3];
                        float pq[3], po[3];
                        for (int k = 0; k < 3; ++k) { pq[k] = q[k] - p[k]; po[k] = o[k] - p[k]; }
                        const float s = std::clamp(gore_dot(po, pq) / std::max(gore_dot(pq, pq), 1.0e-12f), 0.0f, 1.0f);
                        float d2 = 0.0f;
                        for (int k = 0; k < 3; ++k) { const float d = po[k] - pq[k] * s; d2 += d * d; }
                        if (d2 < least) { least = d2; best = static_cast<int>(j); bw[0] = bw[1] = bw[2] = 0.0f; bw[e] = 1.0f - s; bw[(e + 1) % 3] = s; }
                    }
                }
                const SkinTri& q = skin_[static_cast<size_t>(best)];
                float at[3] = {}, up[3] = {};
                for (int j = 0; j < 3; ++j) for (int k = 0; k < 3; ++k) { at[k] += q.c[j][k] * bw[j]; up[k] += q.n[j][k] * bw[j]; }
                if (!gore_unit3(up)) std::copy_n(n, 3, up);
                // the frame of the model turned onto the skin here
                float tt[3], bb[3];
                const float td = gore_dot(t, up);
                for (int k = 0; k < 3; ++k) tt[k] = t[k] - up[k] * td;
                if (!gore_unit3(tt)) std::copy_n(t, 3, tt);
                bb[0] = up[1] * tt[2] - up[2] * tt[1]; bb[1] = up[2] * tt[0] - up[0] * tt[2]; bb[2] = up[0] * tt[1] - up[1] * tt[0];
                GoreWound::Point pt;
                float rel[3], nn[3], ta[3];
                for (int k = 0; k < 3; ++k) {
                    rel[k] = at[k] + up[k] * kv.pos[2] * w.cm - q.f.o[k];
                    nn[k] = (tt[k] * kv.normal[0] + bb[k] * kv.normal[1] + up[k] * kv.normal[2]) / 127.0f;
                    ta[k] = (tt[k] * kv.tangent[0] + bb[k] * kv.tangent[1] + up[k] * kv.tangent[2]) / 127.0f;
                }
                gore_into(q.f, rel, pt.p); gore_into(q.f, nn, pt.n); gore_into(q.f, ta, pt.t);
                pt.bitangent = kv.tangent[3];
                if (slot[static_cast<size_t>(best)] == 0xFFFFu) { slot[static_cast<size_t>(best)] = static_cast<uint16_t>(w.tris.size()); w.tris.push_back(q.tri); }
                pt.slot = slot[static_cast<size_t>(best)];
                map[id] = static_cast<int>(w.points.size());
                w.points.push_back(pt); w.vertices.push_back(kv);
            }
            w.indices.push_back(static_cast<uint16_t>(map[id]));
        }
        w.lod = lod;
        w.off = static_cast<float>(over) / static_cast<float>(std::max<size_t>(w.points.size(), 1));
        return !w.indices.empty();
    }

    void gore_draw_wound(const GoreLists::BodyWant& b, GoreWound& w, float now, unsigned& binds) {
        if (w.tri >= b.tris->size()) return;
        const GorePose pose(b);
        GoreTriFrame f;
        float corner[3][3], at[3] = {}, view[3], n[3], nv[3], size = 0.0f;
        if (!pose.frame(w.tri, f, corner)) return;
        for (int i = 0; i < 3; ++i) for (int k = 0; k < 3; ++k) at[k] += corner[i][k] * w.weight[i];
        for (int k = 0; k < 3; ++k) n[k] = f.ax[2][k] * w.out;
        for (int k = 0; k < 3; ++k) {
            view[k] = b.mv[k][0] * at[0] + b.mv[k][1] * at[1] + b.mv[k][2] * at[2] + b.mv[k][3];
            nv[k] = b.mv[k][0] * n[0] + b.mv[k][1] * n[1] + b.mv[k][2] * n[2];
            size += b.mv[k][0] * b.mv[k][0];
        }
        const float dist = std::sqrt(gore_dot(view, view));
        if (view[2] < gore_cam.near_z || gore_dot(nv, view) > 0.45f * std::sqrt(size) * dist) return;     // on the far side of the body
        const float age = now - w.born, since = now - w.fresh;
        const float reach = gore_gpu->kit(kKitStumps).parts[static_cast<size_t>(w.part)].radius * w.cm * std::sqrt(size);
        const float px = reach / view[2] * gore_cam.xs * gore_cam.px;
        if (px < 1.2f || age < 0.0f) return;
        gore_wound_blood(b, w, f, at, n, age, since, px);
        if (px < 2.2f) return;
        const uint8_t lod = px > 44.0f ? 0 : px > 11.0f ? 1 : 2;
        if (lod < w.lod && binds) {
            --binds;
            bool laid = gore_bind_wound(pose, w, lod);
            const float hung = w.off;
            for (int smaller = 0; laid && w.off > 0.36f && smaller < 3; ++smaller) {        // wider than the limb it struck
                w.cm *= 0.68f; w.world_radius *= 0.74f;
                laid = gore_bind_wound(pose, w, lod);
            }
            if (gore_log()) std::fprintf(stderr, "wound: %s lod %u px %.0f on %zu triangles, %zu vertices, over the edge %.2f -> %.2f\n", laid ? "laid" : "not laid", lod, px, w.tris.size(), w.vertices.size(), hung, w.off);
            if (!laid) return;
        }
        if (w.indices.empty()) return;
        // the pose of this picture
        std::array<GoreTriFrame, 160> frames;
        for (size_t i = 0; i < w.tris.size(); ++i) if (!pose.frame(w.tris[i], frames[i])) return;
        const float open = std::min(1.0f, 0.35f + age * 9.0f);                                        // it opens in a few pictures
        for (size_t i = 0; i < w.points.size(); ++i) {
            const GoreWound::Point& p = w.points[i];
            const GoreTriFrame& q = frames[p.slot];
            KitVertex& v = w.vertices[i];
            float r[3], m[3], t[3];
            gore_out_of(q, p.p, r); gore_out_of(q, p.n, m); gore_out_of(q, p.t, t);
            for (int k = 0; k < 3; ++k) {
                v.pos[k] = at[k] + (q.o[k] + r[k] - at[k]) * open;
                v.normal[k] = static_cast<int8_t>(std::clamp(m[k], -1.0f, 1.0f) * 127.0f); v.tangent[k] = static_cast<int8_t>(std::clamp(t[k], -1.0f, 1.0f) * 127.0f);
            }
            v.tangent[3] = p.bitangent;
        }
        GoreFragment g;
        g.material = w.material; g.element = w.element; g.seed = w.seed;
        if (g.material == GoreMaterial::kCharred) { g.material = GoreMaterial::kFlesh; g.element = g.element ? g.element : 1; }
        std::copy_n(w.fluid, 3, g.colour);
        GoreInst i;
        gore_chunk_look(g, since, i);
        if (g.material == GoreMaterial::kFlesh || g.material == GoreMaterial::kIchor || g.material == GoreMaterial::kAcid) i.look[0] = 0.95f;
        std::copy_n(w.hide, 3, i.hide); i.hide[3] = 1.0f;
        std::memcpy(i.w, b.mv, sizeof i.w); std::memcpy(i.p, b.pm, sizeof i.p);
        i.env[3] = 1.0f;
        uint32_t vertex_bytes = 0, total = 0;
        const uint64_t place = gore_gpu->write_cap(w.vertices, w.indices, vertex_bytes, total);
        gore_lists.caps.push_back({place, vertex_bytes, static_cast<uint32_t>(w.indices.size()), gore_other(i)});
        ++stats.gore_fragments;
    }

    // What has run out of it: spray round the wound, then strings of blood down the skin
    void gore_wound_blood(const GoreLists::BodyWant& b, const GoreWound& w, const GoreTriFrame& f, const float at[3], const float n[3], float age, float since, float px) {
        const GoreMaterial m = w.material;
        if (!gore_gpu->has_splats() || w.element == 3 || !(m == GoreMaterial::kFlesh || m == GoreMaterial::kIchor || m == GoreMaterial::kAcid || m == GoreMaterial::kCharred)) return;
        const auto world = [&](const float v[3], float o[3]) { for (int k = 0; k < 3; ++k) o[k] = b.world[k] * v[0] + b.world[3 + k] * v[1] + b.world[6 + k] * v[2]; };
        float c[3], nw[3], down[3], dl[3];
        world(at, c); world(n, nw);
        for (int k = 0; k < 3; ++k) c[k] += b.world[9 + k];
        gore_out_of(f, w.down, dl); world(dl, down);
        if (!gore_unit3(nw) || !gore_unit3(down)) return;
        const float side[3] = {nw[1] * down[2] - nw[2] * down[1], nw[2] * down[0] - nw[0] * down[2], nw[0] * down[1] - nw[1] * down[0]};
        GoreStain s = gore_stain_of(m == GoreMaterial::kCharred ? GoreMaterial::kFlesh : m, w.fluid, since * 0.8f);
        const float r = w.world_radius, dose = w.element == 1 || w.element == 2 ? 0.45f : 1.0f;      // burnt flesh hardly bleeds
        s.depth *= 1.10f * dose;
        // the hide or cloth round it soaks through, and what the blow threw lies beside it
        const SplatCell& soak = gore_cell(SplatKind::kDrip, w.seed + 5u);
        const float wide = gore_cell_half(soak, r * 0.92f);
        GoreStain wet = s;
        wet.depth *= 0.34f;
        gore_add_splat(soak, c, nw, side, wide, wide, w.seed & 2u, 1.12f * (1.0f - std::exp(-age * 1.6f)), wet, r, r * 1.2f, 5.0f, true);
        gore_add_splat(gore_cell(SplatKind::kSpatter, w.seed), c, nw, side, r * 3.4f, r * 3.4f, w.seed & 1u, 1.12f * std::min(1.0f, age / 0.12f), s, r, r * 1.2f, 9.0f, true);
        const unsigned runs = px > 9.0f ? (opt.gore_level >= 4 ? 4u : 2u) : 1u;
        for (unsigned k = 0; k < runs; ++k) {
            const float off = (gore_unit(w.seed, 40u + k) - 0.5f) * r * 1.1f, len = r * (1.7f + 2.3f * gore_unit(w.seed, 50u + k));
            float q[3];
            for (int j = 0; j < 3; ++j) q[j] = c[j] + side[j] * off + down[j] * r * 0.12f;
            const float p = 1.12f * (1.0f - std::exp(-age * 0.75f * (0.7f + 0.6f * gore_unit(w.seed, 60u + k))));
            gore_add_splat(gore_cell(SplatKind::kRun, w.seed + 91u * k), q, nw, down, len, std::clamp(len * 0.55f, 0.18f, 0.80f), (w.seed >> k) & 1u, p, s, r * 1.1f, r * 1.3f, 14.0f, true);
        }
    }

    // What a blow that does not kill throws out of the wound: a small simulated splash, along the cut or out behind a shot
    struct GoreHitSpray { float at[3], z[2], size, floor_y, born, colour[3]; uint32_t seed; GoreMaterial material; const char* clip; };
    std::vector<GoreHitSpray> gore_hit_sprays;
    std::array<std::pair<uint32_t, float>, 25> gore_hit_seen{};
    void gore_collect_hit_sprays(const SceneFrame& f, float now, float step) {
        std::erase_if(gore_hit_sprays, [&](const GoreHitSpray& s) { return now < s.born - 0.05f || now - s.born > 1.0f; });
        for (size_t s = 0; s < gore_hit_seen.size() && s < f.gore.hits.size(); ++s) {
            const SceneHit& hit = f.gore.hits[s];
            if (!hit.node || now < hit.born || gore_hit_seen[s] == std::pair(hit.node, hit.born)) continue;
            gore_hit_seen[s] = {hit.node, hit.born};
            const GoreMaterial m = hit.material == GoreMaterial::kCharred ? GoreMaterial::kFlesh : hit.material;
            if (now - hit.born > 0.25f || hit.element == 3 || !(m == GoreMaterial::kFlesh || m == GoreMaterial::kIchor || m == GoreMaterial::kAcid)) continue;
            GoreHitSpray p{};
            std::memcpy(&p.seed, &hit.born, 4);
            p.seed = p.seed * 2654435761u ^ static_cast<uint32_t>(s + 1u) * 0x9E3779B9u;
            const float len = std::hypot(hit.dir[0], hit.dir[1]), turn = gore_unit(p.seed, 1u) * 6.2831853f;
            const float d[2] = {len > 0.1f ? hit.dir[0] / len : std::cos(turn), len > 0.1f ? hit.dir[1] / len : std::sin(turn)};
            const bool shot = hit.source == BlowSource::kProjectile;
            p.at[0] = hit.pivot[0] - d[0] * hit.height * 0.22f; p.at[1] = hit.pivot[1] + hit.height * 1.05f; p.at[2] = hit.pivot[2] - d[1] * hit.height * 0.22f;
            for (const GoreWound& w : gore_bodies[s].wounds) if (w.born == hit.born || w.fresh == now) std::copy_n(w.struck, 3, p.at);
            if (shot) for (int k = 0; k < 2; ++k) p.at[2 * k] += d[k] * hit.height * 0.40f;            // out on the other side
            const float side = p.seed & 1u ? 1.0f : -1.0f, a = shot ? 0.0f : side * (1.15f + 0.55f * gore_unit(p.seed, 2u));      // a blade throws it sideways
            p.z[0] = d[0] * std::cos(a) - d[1] * std::sin(a); p.z[1] = d[0] * std::sin(a) + d[1] * std::cos(a);
            p.size = std::clamp(hit.height * 0.60f * (0.85f + 0.85f * hit.strength), 1.05f, 2.7f) * (hit.element == 1 || hit.element == 2 ? 0.60f : 1.0f)
                   * (opt.gore_level <= 1 ? 0.70f : opt.gore_level >= 5 ? 1.15f : 1.0f);
            p.floor_y = hit.pivot[1]; p.born = hit.born; p.material = m;
            std::copy_n(scene::gore_profile(hit.kind).fluid.begin(), 3, p.colour);
            p.clip = shot ? "through" : hit.strength > 0.25f ? "burst2" : "slash";
            gore_hit_sprays.push_back(p);
        }
        for (const GoreHitSpray& p : gore_hit_sprays) {
            const SimClip* const c = gore_gpu->clip(p.clip);
            if (!c || gore_px(p.at, p.size * 2.0f) < 2.0f) continue;
            GoreInst i;
            gore_liquid_tint(p.material, p.colour, i);
            gore_add_sim(i, *c, p.at, p.z, p.size, p.floor_y, now - p.born + 0.012f, step, p.seed & 2u);
        }
    }

    void gore_collect_wounds(const GuestRam& ram, const SceneFrame& f, float now) {
        if (!opt.gore_level) return;
        for (size_t s = 0; s < gore_bodies.size() && s < f.gore.hits.size(); ++s) {
            const SceneHit& hit = f.gore.hits[s];
            GoreBody& body = gore_bodies[s];
            if (body.node && (body.node != hit.node || now < body.hit - 0.05f)) body = {};
            if (!hit.node) continue;
            if (!body.node) { body.node = hit.node; body.hit = -1.0f; }
            if (hit.born == body.hit || now < hit.born) continue;
            if (now - hit.born > 0.6f || gore_open_wound(ram, hit, static_cast<uint8_t>(s), body, now)) body.hit = hit.born;
        }
        unsigned binds = 2;                                  // models fitted per picture
        for (const auto& b : gore_lists.bodies)
            for (GoreWound& w : gore_bodies[b.slot].wounds) if (w.object == b.object && w.topology == b.topology) gore_draw_wound(b, w, now, binds);
    }
