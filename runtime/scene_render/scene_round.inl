// Members of SceneRenderer (included by scene_renderer.cpp before scene_assets.inl): which meshes are drawn round
// (scene/mesh_round.h) and as what. Geometry detail "enhanced" and "ultra"; GDL_SCENE_ROUND=0 draws the arcade's plates.
//
// The level is planned as one, at the first of its meshes that is drawn after a flush: pillars, floors and walls share their
// edges, and a bent edge has to bend on both sides. Creatures get one plan per flipbook connectivity, so the keys can be
// blended (blend_keys). Everything else is planned alone when it is uploaded.

    bool round_enabled = true;
    struct RoundPlan { RoundShape shape; std::shared_ptr<const std::vector<MeshTri>> tris; };
    std::unordered_map<uint64_t, std::unique_ptr<RoundPlan>> round_plans;      // creatures, by mesh_connectivity
    std::unordered_map<uint32_t, uint8_t> round_models;                       // model index -> RoundKind
    RoundShape round_level;
    std::unordered_map<const Mesh*, uint32_t> round_parts;                    // meshes of round_level
    bool round_planned = false;
    unsigned round_strangers = 0;    // level meshes that came after the plan
    Mesh round_mesh_;                // the last refined mesh, on its way to the GPU
    std::shared_ptr<const std::vector<MeshTri>> round_tris_;
    std::unordered_set<const Mesh*> round_clear;     // props that let light through: ice, glass and crystal are cut in facets

    bool round_on() const { return round_enabled && opt.geometry_detail >= 2 && !opt.snap && !opt.exact565; }
    void round_forget() {
        round_plans.clear(); round_models.clear(); round_parts.clear(); round_clear.clear(); round_level = {};
        round_planned = false; round_strangers = 0;
    }

    // What the node of an object says about its mesh; before the mesh is uploaded.
    static bool round_translucent(const SceneObject& o) { return (o.flags & 0x1800u) == 0x1800u && o.mesh_type != 7; }
    void round_see(const SceneObject& o, const Mesh* m) { if (m && round_translucent(o)) round_clear.insert(m); }

    // A mesh decoded a second time (adopt_mesh): the plan goes on with the new copy.
    void round_moved(const Mesh* from, const Mesh* to) {
        if (round_clear.erase(from) && to) round_clear.insert(to);
        const auto it = round_parts.find(from);
        if (it == round_parts.end()) return;
        const uint32_t part = it->second;
        round_parts.erase(it);
        if (to && round_level.fits(part, *to)) round_parts[to] = part;
    }
    // Render thread, before anything is drawn: a level that was still being built when it was planned is planned again.
    void round_begin_frame() {
        if (round_strangers < 24) return;
        std::vector<const Mesh*> level;
        for (const auto& [m, gm] : mesh_cache) if (m->mesh_type == 7) level.push_back(m);
        for (const Mesh* m : level) forget_mesh(m);
        round_planned = false; round_strangers = 0;
    }

    RoundKind round_kind(const GuestRam& ram, const Mesh& m) {
        if (m.mesh_type == 7) return RoundKind::kWorld;
        auto [it, fresh] = round_models.try_emplace(m.model, static_cast<uint8_t>(RoundKind::kProp));
        if (fresh && tsrc) {
            const std::string dir = tsrc->model_dir(ram, m.model);
            for (const char* alive : {"/monsters", "/players", "/bosses"}) if (dir.rfind(alive, 0) == 0) it->second = static_cast<uint8_t>(RoundKind::kCreature);
        }
        return static_cast<RoundKind>(it->second);
    }

    // Meshes with normals of their own are round already (upload_mesh, GPU tessellation), and where the arcade derives texture
    // coordinates from the normal a smoother one would move the picture on the surface.
    static bool round_fits(const Mesh& m) {
        if (!m.complete || m.tris.empty() || m.mesh_type == 0xE || m.mesh_type == 0xF) return false;
        for (const uint8_t f : m.vflags) if (f & kVertexHasNormal) return false;
        for (const MeshTri& t : m.tris) if (t.tex2_env) return false;
        return true;
    }

    // Crystal, gems, glass and ice keep their facets.
    void round_hard(const GuestRam& ram, const Mesh& m, std::vector<uint8_t>& out, std::unordered_map<uint32_t, bool>& known) {
        out.assign(m.tris.size(), 0);
        if (!tsrc) return;
        for (size_t i = 0; i < m.tris.size(); ++i) {
            const uint32_t tid = m.tris[i].tex;
            if (tid == kNoTexture) continue;
            auto [it, fresh] = known.try_emplace(tid, false);
            if (fresh) {
                const std::vector<std::string> names = tsrc->texture_names(ram, tid >> 16);
                if ((tid & 0xFFFFu) < names.size()) {
                    std::string n = names[tid & 0xFFFFu];
                    for (char& c : n) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
                    for (const char* hard : {"CRYST", "GEM", "JEWEL", "DIAMOND", "RUBY", "GLASS", "SHARD", "ICICLE"}) it->second |= n.find(hard) != std::string::npos;
                }
            }
            out[i] = it->second;
        }
    }

    // The baked light at the corners of each triangle (RoundPart::light): the mean of a few places in the corner.
    void round_light(const GuestRam& ram, const Mesh& m, std::vector<float>& out) {
        out.assign(m.tris.size() * 9, -1.0f);
        std::vector<Image> maps(m.lightmaps.size());
        std::vector<uint8_t> state(maps.size(), 0);                 // 0 not read, 1 read, 2 missing
        for (size_t i = 0; i < m.tris.size(); ++i) {
            const MeshTri& t = m.tris[i];
            if (t.lightmap < 0 || static_cast<size_t>(t.lightmap) >= maps.size()) continue;
            Image& img = maps[t.lightmap];
            uint8_t& got = state[t.lightmap];
            if (!got) got = tsrc->load_lightmap(ram, m.lightmaps[t.lightmap], img) && img.width && img.height && img.rgba.size() >= size_t(img.width) * img.height * 4 ? 1 : 2;
            if (got != 1) continue;
            const float s = static_cast<float>(std::max(img.width, img.height)) / 256.0f;
            const uint32_t v[3] = {t.i0, t.i1, t.i2};
            float uv[3][2];
            bool sane = true;
            for (int k = 0; k < 3; ++k) for (int j = 0; j < 2; ++j) { uv[k][j] = m.uv2[2 * v[k] + j] * s - 0.5f; sane &= std::fabs(uv[k][j]) < 1e6f; }
            if (!sane) continue;
            for (int k = 0; k < 3; ++k) {
                float rgb[3] = {};
                for (const auto& [a, b] : {std::pair{0.06f, 0.06f}, {0.24f, 0.06f}, {0.06f, 0.24f}}) {
                    float p[2];
                    for (int j = 0; j < 2; ++j) p[j] = uv[k][j] * (1.0f - a - b) + uv[(k + 1) % 3][j] * a + uv[(k + 2) % 3][j] * b;
                    const int x = static_cast<int>(std::floor(p[0])), y = static_cast<int>(std::floor(p[1]));
                    const float fx = p[0] - static_cast<float>(x), fy = p[1] - static_cast<float>(y);
                    for (int c = 0; c < 4; ++c) {
                        const int tx = std::clamp(x + (c & 1), 0, img.width - 1), ty = std::clamp(y + (c >> 1), 0, img.height - 1);
                        const float w = ((c & 1) ? fx : 1.0f - fx) * ((c >> 1) ? fy : 1.0f - fy) / (3.0f * 255.0f);
                        const uint8_t* q = &img.rgba[(static_cast<size_t>(ty) * img.width + static_cast<size_t>(tx)) * 4];
                        for (int j = 0; j < 3; ++j) rgb[j] += q[j] * w;
                    }
                }
                std::copy_n(rgb, 3, &out[9 * i + 3 * k]);
            }
        }
    }

    void round_plan_level(const GuestRam& ram) {
        const auto t0 = std::chrono::steady_clock::now();
        round_planned = true; round_strangers = 0;
        round_parts.clear();
        auto tree = std::make_unique<SceneCapture>();
        auto all = std::make_unique<SceneFrame>();
        tree->capture(ram.ptr(kGuestBase), *all, true);
        std::vector<RoundPart> parts;
        std::vector<std::vector<uint8_t>> hard;
        std::vector<std::vector<float>> light;
        std::unordered_map<uint32_t, bool> known;
        parts.reserve(1024); hard.reserve(1024); light.reserve(1024);
        for (const SceneObject& o : all->objects) {
            if (o.mesh_type != 7 || !o.lodrec) continue;
            const Mesh* m = geo.get(ram, o);
            if (!m || !round_fits(*m)) continue;
            const auto [it, fresh] = round_parts.try_emplace(m, static_cast<uint32_t>(parts.size()));
            if (!fresh) {                    // the same piece again: one shape for all its places
                const Mat34& w = o.world;
                if (!std::equal(w.begin(), w.end(), parts[it->second].world)) parts[it->second].shared = true;
                continue;
            }
            RoundPart p;
            p.mesh = m; p.world = o.world.data();
            p.shared = filled_mesh(ram, *m) != Filled::kNo;
            hard.emplace_back();
            round_hard(ram, *m, hard.back(), known);
            light.emplace_back();
            if (tsrc && opt.lightmaps) round_light(ram, *m, light.back());
            parts.push_back(p);
        }
        for (size_t i = 0; i < parts.size(); ++i) { parts[i].hard = hard[i].data(); if (!light[i].empty() && !parts[i].shared) parts[i].light = light[i].data(); }
        const auto t1 = std::chrono::steady_clock::now();
        if (!parts.empty()) round_level.plan(parts, RoundKind::kWorld);
        if (std::getenv("GDL_SCENE_ROUND_LOG")) {
            const RoundShape::Stats& s = round_level.stats();
            std::fprintf(stderr, "ROUND level: %zu pieces, %u triangles, %u folds, %u smooth, %u edges bent, reading %.1f ms, %.1f ms in all\n", parts.size(), s.triangles, s.folds, s.smooth, s.curved, std::chrono::duration<double, std::milli>(t1 - t0).count(),
                         std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
        }
    }

    // A key of a creature (in round_mesh_), or null: draw it as it is. All keys with the same connectivity share a plan and
    // its triangles, so they can be blended.
    const Mesh* round_creature(const Mesh& source) {
        if (!round_on() || !round_fits(source)) return nullptr;
        round_tris_.reset();
        RoundPart p;
        p.mesh = &source;
        std::unique_ptr<RoundPlan>& plan = round_plans[mesh_connectivity(source)];
        const bool fresh = !plan;
        if (fresh) { plan = std::make_unique<RoundPlan>(); plan->shape.plan({&p, 1}, RoundKind::kCreature); }
        if (!plan->shape.changes(0)) return nullptr;
        if (!fresh) plan->shape.pose({&p, 1});
        plan->shape.emit(0, source, round_mesh_);
        if (fresh) plan->tris = std::make_shared<const std::vector<MeshTri>>(round_mesh_.tris);
        round_tris_ = plan->tris;
        return &round_mesh_;
    }

    // The round version of a mesh (in round_mesh_), or null: draw it as it is.
    const Mesh* round_mesh(const GuestRam& ram, const Mesh& source) {
        if (!round_on() || !round_fits(source)) return nullptr;
        const RoundKind kind = round_kind(ram, source);
        if (kind == RoundKind::kProp && round_clear.count(&source)) return nullptr;
        const bool piece = !source.cut_loops.empty();
        if (kind == RoundKind::kCreature && !piece) return round_creature(source);
        round_tris_.reset();
        RoundPart p;
        p.mesh = &source;
        if (kind == RoundKind::kWorld) {
            if (!round_planned) round_plan_level(ram);
            const auto it = round_parts.find(&source);
            if (it != round_parts.end()) {
                if (!round_level.changes(it->second)) return nullptr;
                round_level.emit(it->second, source, round_mesh_);
                return &round_mesh_;
            }
            ++round_strangers;               // came later: alone, with the outline its neighbours expect
            p.shared = true;
        }
        std::vector<uint8_t> hard;
        std::unordered_map<uint32_t, bool> known;
        if (kind != RoundKind::kCreature) { round_hard(ram, source, hard, known); p.hard = hard.data(); }
        p.shared |= piece;                   // the stump sits on the arcade's own corners
        RoundShape shape;
        shape.plan({&p, 1}, kind);
        if (!shape.changes(0)) return nullptr;
        shape.emit(0, source, round_mesh_);
        return &round_mesh_;
    }
