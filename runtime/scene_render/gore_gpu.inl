// Member definitions of SceneRenderer::Impl: the scene side of the GPU gore pass (gore_gpu.h; docs/NEXTGEN_GORE.md section 12).
//
// Takes the records of the gore tracker (scene/scene_gore.h, scene/gore_fx.h), all closed form in game time, and turns them into
// instances of modelled parts, tubes, drops, splashes and stains. Runs after the opaque scene and before the ray-traced lighting
// (or before the decals without ray tracing), so remains are lit, shadowed and mirrored like the rest of the level.
// scene_gore_draw.inl and gore_fx_draw.inl leave out what this pass has drawn (gore_gpu_on) and keep the glowing accents.

    std::unique_ptr<GoreGpu> gore_gpu;
    bool gore_gpu_failed = false;
    bool gore_gpu_on = false;                 // this picture: the pass draws

    struct GoreCam {
        float v[3][4];
        float xs, ys, cx, cy, near_z;
        float x0, x1, y0, y1;                 // shown part of the picture, game units
        float px;                             // target pixels per game unit
        float eye[3];
    } gore_cam{};
    struct GoreLists {
        std::vector<std::pair<uint32_t, uint32_t>> order;      // kit, part, level of detail -> index in solids
        std::vector<GoreInst> solids, drops, globs, others;    // globs: drops seen from near; others: tubes, splashes, stumps
        std::vector<GoreGpu::KitBatch> batches;
        std::vector<GoreNode> nodes;
        std::vector<GoreSeg> bowels, jets;
        std::vector<GoreSplat> splats;
        std::vector<GoreGpu::SimDraw> sims;
        std::vector<GoreGpu::CapDraw> caps;
        struct CapWant { LimbMesh* limb; float mv[3][4], pm[3][4]; uint32_t seed; uint8_t mat, kind, element; float age; };
        std::vector<CapWant> cap_wants;
        // the body as it is drawn: its uploaded vertices in both keys, and their triangles
        struct BodyWant { const std::vector<Vertex> *a = nullptr, *b = nullptr; const std::vector<MeshTri>* tris = nullptr; float morph = 0.0f; uint64_t topology = 0; uint32_t object = 0; uint8_t slot = 0; Mat34 world; float mv[3][4], pm[3][4]; };
        std::vector<BodyWant> bodies;                          // meshes of struck creatures (gore_wounds.inl)
        std::vector<std::pair<uint32_t, uint8_t>> struck;      // node -> creature
        bool struck_known = false;
        void clear() {
            cap_wants.clear(); bodies.clear(); struck.clear(); struck_known = false;
            order.clear(); solids.clear(); drops.clear(); globs.clear(); others.clear(); batches.clear(); nodes.clear(); bowels.clear(); jets.clear();
            splats.clear(); sims.clear(); caps.clear();
        }
    } gore_lists;
    // A chunk that lies still keeps its rows (view independent)
    struct GoreRest {
        uint64_t key = 0;
        float still = 0.0f, radius = 0.0f, floor_y = 0.0f, ground = 0.0f;
        float rows[3][4] = {};
    };
    std::vector<GoreRest> gore_rest;

    bool gore_gpu_wanted() const {
        return !opt.exact565 && opt.three_d && (opt.gore_level != 0 || (opt.enhancements & (kDismemberment | kDeathSpectacle)) || blast_debris_wanted());
    }
    // GDL_GORE_GPU=0: the older drawing (comparison); 2: wait for the files and shaders (offline pictures)
    static int gore_gpu_mode() {
        static const int mode = [] { const char* e = std::getenv("GDL_GORE_GPU"); return e && *e >= '0' && *e <= '2' ? *e - '0' : 1; }();
        return mode;
    }
    void gore_gpu_start() {
        if (gore_gpu || gore_gpu_failed || !gore_gpu_wanted()) return;
        if (gore_gpu_mode() == 0) { gore_gpu_failed = true; return; }
        GoreGpu::Setup s;
        s.device = device.get(); s.msaa = opt.msaa; s.width = opt.width; s.height = opt.height;
        s.rt = gbuf && albedo && material;
        s.cache_dir = opt.shader_cache_dir;
        if (const char* e = std::getenv("GDL_GORE_ASSETS"); e && *e) s.folders.push_back(e);
        s.folders.push_back(executable_folder() + "/fx/gore");
        s.folders.push_back("assets/fx/gore");
        s.folders.push_back(executable_folder() + "/fx/explosion");      // debris.gkit
        s.folders.push_back("assets/fx/explosion");
        s.depth = depth.get(); s.picture = dst_copy.get(); s.albedo = albedo.get();
        s.cpu = srv_cpu(kSrvGore); s.gpu = srv_gpu(kSrvGore); s.srv_inc = srv_inc;
        gore_gpu = std::make_unique<GoreGpu>(std::move(s));
    }
    // block: wait for the files and shaders (at start); otherwise the older drawing goes on until they are there.
    bool gore_gpu_ready(bool block) {
        if (!gore_gpu) return false;
        try {
            return gore_gpu->ready(block);
        } catch (const std::exception& e) {
            std::fprintf(stderr, "scene renderer: modelled gore not available: %s\n", e.what());
            gore_gpu.reset();
            gore_gpu_failed = true;
            return false;
        }
    }
    void gore_gpu_begin(const SceneFrame& f) {
        gore_gpu_on = false;
        gore_lists.clear();
        if (!gore_gpu_wanted() || f.state.game_state != 0x400fu) return;
        gore_gpu_start();
        gore_gpu_on = gore_gpu_ready(gore_gpu_mode() == 2);
    }

    // Radius of a ball in target pixels; 0 when it is outside the shown picture.
    float gore_px(const float w[3], float r) const {
        const GoreCam& c = gore_cam;
        const auto row = [&](int k) { return c.v[k][0] * w[0] + c.v[k][1] * w[1] + c.v[k][2] * w[2] + c.v[k][3]; };
        const float z = row(2);
        if (!(z + r > c.near_z)) return 0.0f;
        const float k = 1.0f / std::max(z, c.near_z), sx = row(0) * k * c.xs + c.cx, sy = row(1) * k * c.ys + c.cy;
        const float rx = r * k * c.xs * 1.1f, ry = r * k * std::fabs(c.ys) * 1.1f;
        if (sx + rx < c.x0 || sx - rx > c.x1 || sy + ry < c.y0 || sy - ry > c.y1) return 0.0f;
        return r * k * c.xs * c.px;
    }
    static float gore_unit(uint32_t seed, uint32_t salt) {     // 0..1, fixed per record
        uint32_t h = seed * 0x9E3779B1u ^ salt * 0x85EBCA77u;
        h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12; h *= 0x297A2D39u; h ^= h >> 15;
        return static_cast<float>(h & 0xFFFFFFu) / 16777216.0f;
    }

    // ---- solids
    struct GorePick { uint8_t kit = 0; uint16_t part = 0; float scale = 1.0f; bool mirror = false; };
    bool gore_pick(const GoreFragment& g, GorePick& out) const {
        const GoreGpu& gg = *gore_gpu;
        if (g.organ != Organ::None && g.organ != Organ::Bowel) {
            const int p = gg.organ_part(g.organ, g.seed);
            if (p < 0) return false;
            out = {kKitOrgans, static_cast<uint16_t>(p), std::fabs(g.cm), g.cm < 0.0f};
            return true;
        }
        using K = GoreGpu::PartKind;
        const float a = gore_unit(g.seed, 1u);
        K kind = K::kMeat;
        switch (g.material) {
            case GoreMaterial::kBone: kind = a < 0.52f ? K::kBone : a < 0.84f ? K::kRib : K::kJoint; break;
            case GoreMaterial::kWood: kind = K::kWood; break;
            case GoreMaterial::kStone: kind = K::kStone; break;
            case GoreMaterial::kIce: kind = K::kIce; break;
            case GoreMaterial::kEctoplasm:
            case GoreMaterial::kAcid:
            case GoreMaterial::kGlow: kind = gg.parts(K::kClot).empty() ? K::kMeat : K::kClot; break;
            default:
                kind = g.shape == 5 ? K::kChitin : g.shape == 7 ? (a < 0.55f ? K::kStrip : K::kSinew) : g.shape == 1 ? K::kBone :
                       a < 0.72f ? K::kMeat : a < 0.90f ? K::kStrip : K::kSinew;
                if (g.material == GoreMaterial::kIchor && g.shape != 5 && a > 0.62f) kind = K::kChitin;
        }
        const std::vector<uint16_t>* list = &gg.parts(kind);
        if (list->empty()) { kind = K::kMeat; list = &gg.parts(kind); }
        if (list->empty()) return false;
        out.kit = kind == K::kClot ? kKitClot : kKitMeat;
        out.part = (*list)[static_cast<size_t>(gore_unit(g.seed, 2u) * static_cast<float>(list->size())) % list->size()];
        const KitPart& p = gg.kit(out.kit).parts[out.part];
        out.scale = g.radius * gore_shape_dims(g.shape).length * 1.04f / std::max(p.radius, 0.1f);
        out.mirror = gore_unit(g.seed, 3u) < 0.5f;
        return true;
    }

    // Object -> world rows of a chunk at time t. `down`: how far its lowest point lies under the centre.
    void gore_chunk_rows(const GoreFragment& g, const GoreFragmentPath& path, const GorePick& pick, const KitRest& rest,
                         const GoreFragmentPose& pose, float t, float rows[3][4], float& down) const {
        float m[9];
        gore_rotation_matrix(pose.settle > 0.0f ? pose.tumble : pose.rotation, m);
        if (t <= path.contact) gore_rotation_matrix(pose.tumble, m);
        const float side = pick.mirror ? -1.0f : 1.0f;
        if (pose.settle > 0.0f && !rest.stands.empty()) {
            // it rolls over onto the face it will come to lie on: the one nearest to where the spin leaves it
            float e[9];
            gore_rotation_matrix(pose.settled, e);
            if (const KitRest::Stand* s = rest.nearest(-e[3] * side, -e[4], -e[5])) {
                const float n[3] = {s->down[0] * side, s->down[1], s->down[2]}, d[3] = {-m[3], -m[4], -m[5]};
                float a[3] = {n[1] * d[2] - n[2] * d[1], n[2] * d[0] - n[0] * d[2], n[0] * d[1] - n[1] * d[0]};
                const float al = std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
                const float c = n[0] * d[0] + n[1] * d[1] + n[2] * d[2];
                if (al > 1.0e-4f || c < 0.0f) {
                    if (al > 1.0e-4f) for (float& x : a) x /= al;
                    else { const float h = std::hypot(n[0], n[1]); if (h > 1e-3f) { a[0] = -n[1] / h; a[1] = n[0] / h; a[2] = 0.0f; } else { a[0] = 1.0f; a[1] = a[2] = 0.0f; } }
                    const float ang = std::atan2(al, c) * pose.settle, cs = std::cos(ang), sn = std::sin(ang), k = 1.0f - cs;
                    const float q[9] = {cs + k * a[0] * a[0], k * a[0] * a[1] - sn * a[2], k * a[0] * a[2] + sn * a[1],
                                        k * a[1] * a[0] + sn * a[2], cs + k * a[1] * a[1], k * a[1] * a[2] - sn * a[0],
                                        k * a[2] * a[0] - sn * a[1], k * a[2] * a[1] + sn * a[0], cs + k * a[2] * a[2]};
                    float r[9];
                    for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j) r[i * 3 + j] = m[i * 3] * q[j] + m[i * 3 + 1] * q[3 + j] + m[i * 3 + 2] * q[6 + j];
                    std::memcpy(m, r, sizeof m);
                }
            }
        }
        const float size = pick.scale * (1.0f - pose.shrink), flat = 1.0f - pose.flatten * 0.8f;
        down = rest.hull.empty() ? g.radius : rest.height(-m[3] * side, -m[4], -m[5]) * size * flat;
        // near the ground the real lowest point counts, not the ball the path was made with
        const float lift = gore_rest_lift(g);
        const float w = t >= path.contact ? 1.0f : std::clamp(1.0f - (path.contact - t) * 8.0f, 0.0f, 1.0f);
        float y = pose.position[1] + (down * 0.93f - lift) * w + pose.rise;
        if (!g.fall && t < path.contact) y = std::max(y, g.floor_y + down * 0.93f);
        for (int a = 0; a < 3; ++a) {
            const float f = a == 1 ? size * flat : size;
            rows[a][0] = m[a * 3] * f * side; rows[a][1] = m[a * 3 + 1] * f; rows[a][2] = m[a * 3 + 2] * f;
            rows[a][3] = a == 1 ? y : pose.position[a];
        }
    }

    // What the chunk is made of and what has happened to it
    void gore_chunk_look(const GoreFragment& g, float age, GoreInst& i) const {
        const float peak = std::max({g.colour[0], g.colour[1], g.colour[2], 1.0e-3f});
        const auto tint = [&](float level, float amount) { for (int k = 0; k < 3; ++k) i.tint[k] = g.colour[k] / peak * level; i.tint[3] = amount; };
        const float dry = gore_dryness(age), r = gore_unit(g.seed, 7u);
        for (int k = 0; k < 3; ++k) i.hide[k] = g.colour[k];
        i.hide[3] = 1.0f;
        i.fx[3] = gore_unit(g.seed, 9u);
        switch (g.material) {
            case GoreMaterial::kFlesh:
                i.look[0] = g.organ != Organ::None ? 0.92f : 0.98f; i.look[1] = dry;
                if (g.colour[1] > 0.32f * g.colour[0]) tint(0.55f, 0.30f);      // rotten or reptile flesh
                break;
            case GoreMaterial::kIchor: i.look[0] = 0.9f; i.look[1] = dry * 0.7f; tint(0.62f, 0.86f); break;
            case GoreMaterial::kAcid:
                if (g.element == 4) { i.look[0] = 0.97f; i.look[1] = dry * 0.6f; tint(0.46f, 0.40f); break; }      // flesh that acid has eaten into
                i.look[0] = 0.9f; i.look[1] = dry * 0.5f; tint(0.80f, 0.90f); i.env[2] = 0.10f * (1.0f - dry); break;
            case GoreMaterial::kBone: i.look[0] = g.colour[0] > 1.25f * g.colour[1] ? 0.62f + 0.3f * r : 0.10f; i.look[1] = dry; break;
            case GoreMaterial::kStone: tint(0.70f, 0.55f); i.look[1] = 0.6f; break;
            case GoreMaterial::kIce: i.look[3] = 2.0f; break;
            case GoreMaterial::kEctoplasm: tint(0.85f, 0.95f); i.env[2] = 0.35f; break;
            case GoreMaterial::kCharred: i.look[1] = 0.8f; i.look[2] = 1.0f; break;
            case GoreMaterial::kGlow: tint(1.0f, 1.0f); i.env[2] = 0.8f; break;
            default: i.look[1] = 0.5f; break;
        }
        if (g.element == 4 && g.material == GoreMaterial::kFlesh) { i.look[0] = 0.97f; i.look[1] *= 0.6f; const float acid[3] = {0.36f, 0.42f, 0.10f}; std::copy_n(acid, 3, i.tint); i.tint[3] = 0.164f; }   // etched
        const bool tissue = g.material == GoreMaterial::kFlesh || g.material == GoreMaterial::kIchor || g.material == GoreMaterial::kBone;
        if (g.element == 1 && tissue) {
            i.look[2] = std::max(i.look[2], 0.42f + 0.40f * r); i.look[1] = std::max(i.look[1], 0.55f);
            if (age < 3.4f) { const float h = 1.0f - age / 3.4f; i.fx[0] = h * h * (0.85f + 0.15f * std::sin(age * 13.0f + r * 6.0f)); }
        } else if (g.element == 2) {
            if (tissue) i.look[2] = std::max(i.look[2], 0.25f + 0.25f * r);
            if (age < 1.4f) i.fx[1] = 1.0f - age / 1.4f;
        } else if (g.element == 3 && tissue) i.look[3] = std::max(i.look[3], 0.55f + 0.35f * r);
    }

    // ---- stumps: the modelled ends of the severed pieces drawn in this picture (object loop of render)
    void gore_want_cap(const GuestRam& ram, const SceneObject& o, const Mesh& piece, const Mat34& mv, const Mat34& pm) {
        if (piece.cut_loops.empty() || !limb_last || limb_last->mesh.get() != &piece || limb_last->cap.none || !gore_gpu->has_stumps()) return;
        GoreCap& c = limb_last->cap;
        if (c.skin[0] < 0.0f) {                      // the colour of its hide, for the torn rim
            float sum[3] = {}, n = 0.0f;
            for (const MeshTri& t : piece.tris) {
                if (t.tex == kNoTexture || limb_cap_extended_tex(t.tex) || t.tex == kLimbCapFleshTex || t.tex == kLimbCapIchorTex) continue;
                const Tex x = texture(ram, t.tex);
                if (!x.valid) continue;
                for (int k = 0; k < 3; ++k) sum[k] += x.avg[k];
                n += 1.0f;
            }
            for (int k = 0; k < 3; ++k) c.skin[k] = n > 0.0f ? std::clamp(sum[k] / n, 0.02f, 1.0f) : 0.3f;
        }
        auto& w = gore_lists.cap_wants.emplace_back();
        w.limb = limb_last;
        rows_from(mv, w.mv); rows_from(pm, w.pm);
        // limb pieces carry their creature and age in the key-frame bytes (scene_limbs.cpp)
        w.seed = o.lodrec * 31u + o.limb_piece; w.mat = o.limb_mat; w.kind = o.key_period ? static_cast<uint8_t>(o.key_period - 1u) : 255; w.element = o.fracture_element;
        // acid and fire lie on the flesh: the cut itself stays flesh
        const GoreMaterial m = scene::limb_material(w.mat);
        if (w.kind != 255 && scene::gore_profile(w.kind).material == GoreMaterial::kFlesh && (m == GoreMaterial::kAcid || m == GoreMaterial::kCharred)) {
            w.mat = static_cast<uint8_t>((w.mat & 0xF0u) | static_cast<uint8_t>(GoreMaterial::kFlesh));
            w.element = m == GoreMaterial::kAcid ? 4 : 1;
        }
        w.age = static_cast<float>(o.key_age) * 0.125f;
    }
    static bool gore_log() { static const bool on = std::getenv("GDL_GORE_LOG") != nullptr; return on; }
    void gore_collect_caps() {
        // models built per picture: at most three, and no new one after 0.8 ms. No hitch when a crowd comes apart; until then the plain cut shows
        unsigned budget = 3;
        const auto began = std::chrono::steady_clock::now();
        const auto room = [&] { return budget == 3 || (budget && std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - began).count() < 0.8f); };
        for (const auto& w : gore_lists.cap_wants) {
            GoreCap& c = w.limb->cap;
            const Mesh& piece = *w.limb->mesh;
            float at[3] = {}, reach = 0.0f, size = 0.0f;
            for (const auto& l : piece.cut_loops) if (l.radius > reach) { reach = l.radius; std::copy_n(l.centre, 3, at); }
            for (int k = 0; k < 3; ++k) size = std::max(size, std::sqrt(w.mv[0][k] * w.mv[0][k] + w.mv[1][k] * w.mv[1][k] + w.mv[2][k] * w.mv[2][k]));
            const float z = w.mv[2][0] * at[0] + w.mv[2][1] * at[1] + w.mv[2][2] * at[2] + w.mv[2][3];
            const float px = reach * size / std::max(z, gore_cam.near_z) * gore_cam.xs * gore_cam.px;
            if (px < 0.8f) continue;
            const uint8_t lod = px > 46.0f ? 0 : px > 8.0f ? 1 : 2;
            if (lod < c.lod && room()) {
                --budget;
                CapMesh m;
                if (build_caps(piece, w.mat, gore_gpu->kit(kKitStumps), w.seed, lod, m)) { c.mesh = std::move(m); c.total = 0; }
                else if (c.lod == 255) {
                    c.none = true;
                    if (gore_log()) {
                        std::fprintf(stderr, "stump: none for a piece of %zu triangles, material %02X, loops", piece.tris.size(), w.mat);
                        for (const auto& l : piece.cut_loops) std::fprintf(stderr, " [kind %d site %d r %.2f n %zu]", static_cast<int>(l.kind), static_cast<int>(l.site), l.radius, l.ring.size() / 3);
                        std::fputc('\n', stderr);
                    }
                    continue;
                }
                c.lod = lod;
                if (gore_log()) {
                    std::fprintf(stderr, "stump: piece %02X mat %02X -> %02X lod %u px %.0f vertices %zu loops", w.seed & 255u, scene::limb_material(w.mat) == GoreMaterial::kFlesh ? 0 : 1, w.mat, lod, px, c.mesh.vertices.size());
                    for (const auto& l : piece.cut_loops) std::fprintf(stderr, " [kind %d site %d r %.2f n %zu]", static_cast<int>(l.kind), static_cast<int>(l.site), l.radius, l.ring.size() / 3);
                    std::fputc('\n', stderr);
                }
            }
            if (c.mesh.indices.empty()) continue;
            if (!gore_gpu->cap_alive(c.at, c.total)) c.at = gore_gpu->write_cap(c.mesh.vertices, c.mesh.indices, c.vertex_bytes, c.total);
            const scene::GoreProfile& prof = scene::gore_profile(w.kind == 255 ? 4u : w.kind);
            GoreFragment g;                          // the same looks as the chunks
            g.material = scene::limb_material(w.mat); g.element = w.element; g.seed = w.seed;
            if (g.material == GoreMaterial::kCharred) { g.material = GoreMaterial::kFlesh; g.element = w.element ? w.element : 1; }
            std::copy(prof.debris.begin(), prof.debris.end(), g.colour);
            GoreInst i;
            gore_chunk_look(g, w.age, i);
            if (g.material == GoreMaterial::kFlesh) i.look[0] = 0.95f;
            std::copy_n(c.skin, 3, i.hide); i.hide[3] = 1.0f;
            std::memcpy(i.w, w.mv, sizeof i.w); std::memcpy(i.p, w.pm, sizeof i.p);
            i.env[3] = 1.0f;
            gore_lists.caps.push_back({c.at, c.vertex_bytes, static_cast<uint32_t>(c.mesh.indices.size()), gore_other(i)});
        }
    }

    void gore_collect_solids(const SceneFrame& f, float now, float step) {
        GoreLists& l = gore_lists;
        const GoreGpu& gg = *gore_gpu;
        constexpr size_t kSlots_ = 4096;
        if (gore_rest.empty()) gore_rest.resize(kSlots_);
        DebrisWaves waves;
        if (opt.gore_level >= 3) for (const auto& d : f.gore.deaths) waves.consider(d, now);
        GoreFragment plain;
        for (const GoreFragment& told : f.gore.fragments) {
            const float age = now - told.born;
            if (age < 0.0f || age >= kGoreChunkLife) continue;
            const bool bloodless = opt.gore_level == 0;           // gore Off, death effects on: lumps in the creature's colour, no flesh
            if (told.bowel) { if (gg.has_bowel() && !bloodless) gore_add_bowel(told, age, step); continue; }
            if (bloodless) {
                plain = told;
                plain.organ = Organ::None;
                if (plain.material != GoreMaterial::kWood && plain.material != GoreMaterial::kIce) plain.material = GoreMaterial::kStone;
            }
            const GoreFragment& g = bloodless ? plain : told;
            GorePick pick;
            if (!gore_pick(g, pick)) continue;
            const KitPart& part = gg.kit(pick.kit).parts[pick.part];
            const KitRest& rest = gg.rest(pick.kit)[pick.part];
            const float radius = part.radius * pick.scale;
            GoreInst i;
            uint32_t b, ox, oz;
            std::memcpy(&b, &g.born, 4); std::memcpy(&ox, &g.origin[0], 4); std::memcpy(&oz, &g.origin[2], 4);
            const uint64_t key = (uint64_t(g.seed ^ ox * 0x9E3779B1u) << 32 | (b ^ oz * 0x85EBCA77u)) | 1u;
            GoreRest& slot = gore_rest[static_cast<size_t>((key * 0x9E3779B97F4A7C15ull) >> 52)];
            const bool keep = !g.carrier && !g.fall && g.element != 4 && g.material != GoreMaterial::kEctoplasm;
            float down = 0.0f, px = 0.0f, settle = 1.0f, since = 1.0e6f;
            float vel[3] = {};
            if (keep && slot.key == key && slot.radius == g.radius && slot.floor_y == g.floor_y && age > slot.still) {
                const float c[3] = {slot.rows[0][3], slot.rows[1][3], slot.rows[2][3]};
                px = gore_px(c, radius);
                if (px < 0.7f) continue;
                std::memcpy(i.w, slot.rows, sizeof i.w); std::memcpy(i.p, slot.rows, sizeof i.p);
                down = slot.ground;
            } else {
                const GoreFragmentPath path = gore_fragment_path(g);
                if (g.fall && age >= path.contact) {          // over the edge: it goes on falling
                    if (age > path.contact + 2.5f) continue;
                }
                GoreFragmentPose pose = gore_fragment_pose(g, path, age);
                if (pose.shrink >= 0.99f) continue;
                if (g.fall && age >= path.contact) for (int k = 0; k < 3; ++k) pose.position[k] = g.origin[k] + g.velocity[k] * age - (k == 1 ? 0.5f * g.gravity * age * age : 0.0f);
                px = gore_px(pose.position.data(), radius);
                if (px < 0.7f) continue;
                gore_chunk_rows(g, path, pick, rest, pose, age, i.w, down);
                settle = pose.settle; since = age - path.contact;
                const bool still = pose.resting && pose.shrink <= 0.0f && since > 0.4f;
                if (still) {
                    std::memcpy(i.p, i.w, sizeof i.p);
                    if (keep) { slot = GoreRest{key, std::max(path.total, path.contact + 0.4f), g.radius, g.floor_y, down, {}}; std::memcpy(slot.rows, i.w, sizeof slot.rows); }
                } else {
                    const float before = std::max(0.0f, age - step);
                    GoreFragmentPose old = gore_fragment_pose(g, path, before);
                    if (g.fall && before >= path.contact) for (int k = 0; k < 3; ++k) old.position[k] = g.origin[k] + g.velocity[k] * before - (k == 1 ? 0.5f * g.gravity * before * before : 0.0f);
                    float d;
                    gore_chunk_rows(g, path, pick, rest, old, before, i.p, d);
                    if (step > 1.0e-4f) for (int k = 0; k < 3; ++k) vel[k] = std::clamp((i.w[k][3] - i.p[k][3]) / step, -30.0f, 30.0f);
                }
            }
            const float fade = gore_life_fade(age, kGoreChunkLife, kGoreChunkFade);
            if (fade <= 0.0f) continue;
            const float sink = g.fall ? 0.0f : (1.0f - fade) * down * 0.7f;
            float up = 0.0f, last = 0.0f;
            if (waves.count && settle >= 1.0f && !g.carrier && !g.fall) {
                up = 0.64f * waves.lift(now, i.w[0][3], g.floor_y, i.w[2][3], g.born + g.flight);
                last = 0.64f * waves.lift(now - step, i.w[0][3], g.floor_y, i.w[2][3], g.born + g.flight);
            }
            i.w[1][3] += up - sink; i.p[1][3] += last - sink;
            gore_chunk_look(g, age, i);
            i.fx[2] = std::min(1.0f, fade * 1.6f);
            i.env[0] = g.fall ? -1.0e9f : g.floor_y;
            i.env[1] = opt.gore_level && i.look[0] > 0.3f ? std::clamp(since * 2.0f, 0.0f, 1.0f) * fade : 0.0f;
            // what hangs free trails behind the flight and sags onto the floor
            const float reach = radius * 0.55f, speed = std::sqrt(vel[0] * vel[0] + vel[1] * vel[1] + vel[2] * vel[2]);
            const float trail = speed > 1.0e-3f ? std::min(speed * 0.020f, reach) / speed * (1.0f - settle) : 0.0f;
            for (int k = 0; k < 3; ++k) i.drag[k] = -vel[k] * trail;
            i.drag[1] -= down * 0.8f * settle;
            i.drag[3] = g.fall ? 0.0f : 1.0f;
            const unsigned lod = px > 46.0f ? 0u : px > 13.0f ? 1u : 2u;
            l.order.emplace_back(static_cast<uint32_t>(pick.kit) << 20 | static_cast<uint32_t>(pick.part) << 4 | lod, static_cast<uint32_t>(l.solids.size()));
            l.solids.push_back(i);
            ++stats.gore_fragments;
            // the dark under it
            if (!g.fall && px > 2.0f && i.env[0] > -1.0e8f) {
                const float above = std::max(0.0f, i.w[1][3] - down - g.floor_y), k = std::clamp(1.0f - above / 1.6f, 0.0f, 1.0f) * fade;
                if (k > 0.03f) gore_add_shade(i.w[0][3], g.floor_y, i.w[2][3], radius * (0.92f + 0.35f * above), k * k * 1.5f);
            }
        }
    }

    // ---- tubes
    uint32_t gore_other(const GoreInst& i) { gore_lists.others.push_back(i); return static_cast<uint32_t>(gore_lists.others.size() - 1); }
    // p, q: points now and in the previous picture; v: texture coordinate along; thick: depth of liquid (jets)
    void gore_add_tube(std::vector<GoreSeg>& list, uint32_t inst, const std::array<float, 3>* p, const std::array<float, 3>* q, const float* radius,
                       const float* v, const float* thick, unsigned n) {
        auto& nodes = gore_lists.nodes;
        const uint32_t base = static_cast<uint32_t>(nodes.size());
        float u[3] = {0.0f, 1.0f, 0.0f};
        for (unsigned i = 0; i < n; ++i) {
            const auto &a = p[i ? i - 1 : 0], &b = p[std::min(i + 1, n - 1)];
            float t[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
            const float tl = std::sqrt(t[0] * t[0] + t[1] * t[1] + t[2] * t[2]);
            if (tl > 1.0e-6f) for (float& c : t) c /= tl; else { t[0] = 1.0f; t[1] = t[2] = 0.0f; }
            float d = u[0] * t[0] + u[1] * t[1] + u[2] * t[2];
            if (std::fabs(d) > 0.97f) { u[0] = std::fabs(t[0]) < 0.8f ? 1.0f : 0.0f; u[1] = 0.0f; u[2] = u[0] > 0.0f ? 0.0f : 1.0f; d = u[0] * t[0] + u[2] * t[2]; }
            for (int k = 0; k < 3; ++k) u[k] -= t[k] * d;
            const float ul = 1.0f / std::sqrt(std::max(u[0] * u[0] + u[1] * u[1] + u[2] * u[2], 1.0e-12f));
            for (float& c : u) c *= ul;
            GoreNode nd;
            for (int k = 0; k < 3; ++k) { nd.p[k] = p[i][k]; nd.q[k] = q[i][k]; nd.n[k] = u[k]; }
            nd.p[3] = radius[i]; nd.q[3] = v ? v[i] : 0.0f; nd.n[3] = thick ? thick[i] : 1.0f;
            nd.b[0] = t[1] * u[2] - t[2] * u[1]; nd.b[1] = t[2] * u[0] - t[0] * u[2]; nd.b[2] = t[0] * u[1] - t[1] * u[0];
            nodes.push_back(nd);
        }
        for (unsigned i = 0; i + 1 < n; ++i) if (radius[i] > 0.0f || radius[i + 1] > 0.0f) list.push_back({base + i, inst});
    }
    void gore_add_bowel(const GoreFragment& g, float age, float step) {
        constexpr unsigned N = BowelTrack::nodes;
        const auto frames = g.bowel->frames();
        if (frames.empty()) return;
        const float fade = gore_life_fade(age, kGoreChunkLife, kGoreChunkFade);
        if (fade <= 0.0f) return;
        const float cm = std::fabs(g.cm);
        std::array<std::array<float, 3>, N> now, old;
        const auto at = [&](float t, auto& out) {
            const float s = std::clamp(t * BowelTrack::hz, 0.0f, static_cast<float>(frames.size() - 1));
            const size_t lo = static_cast<size_t>(s), hi = std::min(lo + 1, frames.size() - 1);
            for (unsigned i = 0; i < N; ++i) for (int k = 0; k < 3; ++k) out[i][k] = g.origin[k] + std::lerp(frames[lo][i][k], frames[hi][i][k], s - static_cast<float>(lo));
        };
        at(age, now);
        const float centre[3] = {now[N / 2][0], now[N / 2][1], now[N / 2][2]};
        if (gore_px(centre, 60.0f * cm) < 2.0f) return;
        at(std::max(0.0f, age - step), old);
        float radius[N], v[N], along = 0.0f;
        const float sink = (1.0f - fade) * cm * 1.6f;
        for (unsigned i = 0; i < N; ++i) {
            if (i) along += std::sqrt((now[i][0] - now[i-1][0]) * (now[i][0] - now[i-1][0]) + (now[i][1] - now[i-1][1]) * (now[i][1] - now[i-1][1]) + (now[i][2] - now[i-1][2]) * (now[i][2] - now[i-1][2]));
            v[i] = along / (9.0f * cm);
            const float x = static_cast<float>(i);
            radius[i] = cm * (1.45f + 0.22f * std::sin(x * 0.61f + gore_unit(g.seed, 4u) * 6.0f) + 0.10f * std::sin(x * 1.68f)) * (i == 0 || i == N - 1 ? 0.35f : 1.0f);
            now[i][1] -= sink; old[i][1] -= sink;
        }
        GoreInst i;
        gore_chunk_look(g, age, i);
        i.look[0] = 1.25f;                                  // it has just come out of a belly
        i.hide[3] = 0.0f;
        i.fx[2] = std::min(1.0f, fade * 1.6f);
        i.env[0] = g.floor_y; i.env[1] = opt.gore_level ? std::clamp(age - 0.6f, 0.0f, 1.0f) * fade : 0.0f;
        gore_add_tube(gore_lists.bowels, gore_other(i), now.data(), old.data(), radius, v, nullptr, N);
        ++stats.gore_fragments;
        for (unsigned k = 4; k < N; k += 9) {
            const float above = std::max(0.0f, now[k][1] - g.floor_y - cm * 1.5f), s = std::clamp(1.0f - above / 1.2f, 0.0f, 1.0f) * fade;
            if (s > 0.05f) gore_add_shade(now[k][0], g.floor_y, now[k][2], cm * 7.5f, s * s * 0.8f);
        }
    }

    // ---- stains
    static constexpr float kGorePowder = 2.0f;       // GoreStain::dry of what was never wet (film_at in gore_gpu_shaders.h)
    struct GoreStain { float rgb[3] = {0.36f, 0.016f, 0.014f}; float dry = 0.0f, fade = 1.0f, glow = 0.0f, depth = 1.0f; };
    // Pigments of the liquids as they lie in light (fluid_look holds the vertex colours of the old, unlit drawing)
    static const float* gore_pigment(GoreFluid fluid) {
        static constexpr float table[][3] = {{0.340f, 0.012f, 0.010f}, {0.200f, 0.006f, 0.022f}, {0.230f, 0.026f, 0.017f}, {0.290f, 0.350f, 0.050f},
                                             {0.330f, 0.440f, 0.045f}, {0.460f, 0.220f, 0.030f}, {0.220f, 0.820f, 1.000f}, {0.620f, 0.280f, 1.000f}};
        static_assert(sizeof(table) / sizeof(table[0]) == static_cast<size_t>(GoreFluid::kCount));
        return table[std::min(static_cast<size_t>(fluid), sizeof(table) / sizeof(table[0]) - 1)];
    }
    // What lies there stays wet for as long as a fight lasts and sets only then (the older drawing dries it within 15 s).
    static float gore_set_age(float age) { return std::max(0.0f, age - 4.0f) * 0.45f; }
    static GoreStain gore_stain_of(GoreFluid fluid, float age, float dry_time) {
        const FluidLook& look = fluid_look(fluid);
        GoreStain s;
        s.dry = fluid_dryness(gore_set_age(age), dry_time);
        std::copy_n(gore_pigment(fluid), 3, s.rgb);
        s.glow = look.glow * (1.0f - s.dry) * 0.22f;
        s.depth = 0.62f + 0.42f * look.opacity;
        if (look.additive) { s.fade = 1.0f - s.dry; s.dry = 0.0f; s.depth = 0.30f; s.glow = 0.75f; }
        return s;
    }
    static GoreStain gore_stain_of(GoreMaterial material, const float colour[3], float age) {
        GoreStain s;
        s.dry = gore_dryness(gore_set_age(age));
        if (material == GoreMaterial::kFlesh) { const float k = 0.38f / std::max(colour[0], 0.1f); for (int c = 0; c < 3; ++c) s.rgb[c] = colour[c] * k * (c ? 0.85f : 1.0f); }
        else { std::copy_n(colour, 3, s.rgb); s.depth = material == GoreMaterial::kIchor || material == GoreMaterial::kAcid ? 0.85f : 0.45f; }
        if (material == GoreMaterial::kBone || material == GoreMaterial::kStone || material == GoreMaterial::kIce) { s.dry = kGorePowder; s.depth = 0.80f; }      // meal, grit, rime: never a liquid
        if (material == GoreMaterial::kEctoplasm || material == GoreMaterial::kGlow) { s.glow = 0.6f; s.depth = 0.3f; }
        return s;
    }
    // at: where the liquid struck or welled up; n: surface; u: direction of travel along the surface
    void gore_add_splat(const SplatCell& c, const float at[3], const float n[3], const float u[3], float half_u, float half_v, bool flip, float progress,
                        const GoreStain& s, float above = 0.22f, float below = 0.45f, float front = 9.0f, bool body = false) {
        if (s.fade <= 0.003f || progress <= 0.0f || gore_lists.splats.size() >= 12000) return;
        GoreSplat o;
        const float sg = flip ? -1.0f : 1.0f;
        const float w[3] = {(n[1] * u[2] - n[2] * u[1]) * sg, (n[2] * u[0] - n[0] * u[2]) * sg, (n[0] * u[1] - n[1] * u[0]) * sg};
        for (int k = 0; k < 3; ++k) {
            o.c[k] = at[k] - u[k] * c.centre[0] * half_u - w[k] * c.centre[1] * half_v;
            o.ax[k] = u[k]; o.ay[k] = n[k]; o.az[k] = w[k];
        }
        const float px = gore_px(o.c, std::max(half_u, half_v));
        if (px < 0.9f) return;
        o.c[3] = above; o.ax[3] = half_u; o.ay[3] = below; o.az[3] = half_v;
        std::copy_n(c.uv, 4, o.cell);
        o.grow[0] = progress; o.grow[1] = s.depth; o.grow[2] = s.fade; o.grow[3] = s.dry;
        std::copy_n(s.rgb, 3, o.col); o.col[3] = s.glow;
        o.misc[1] = front; o.misc[2] = body ? 1.0f : 0.0f; o.misc[3] = c.texels;
        gore_lists.splats.push_back(o);
    }
    void gore_add_shade(float x, float y, float z, float radius, float strength) {
        GoreSplat o;
        o.c[0] = x; o.c[1] = y; o.c[2] = z; o.c[3] = 0.5f;
        o.ax[0] = 1.0f; o.ay[1] = 1.0f; o.az[2] = 1.0f;
        o.ax[3] = o.az[3] = radius; o.ay[3] = 0.35f;
        o.grow[1] = strength; o.misc[0] = 1.0f; o.misc[3] = 1.0f;
        gore_lists.splats.push_back(o);
    }
    const SplatCell& gore_cell(SplatKind k, uint32_t seed) const {
        const auto& list = gore_gpu->atlas().of(k);
        return list[static_cast<size_t>(gore_unit(seed, 21u) * static_cast<float>(list.size())) % list.size()];
    }
    // half size of a cell whose stain covers the area of a disc of radius r
    static float gore_cell_half(const SplatCell& c, float r) { return r * 0.5f * std::sqrt(3.14159265f / std::max(c.coverage, 0.004f)); }

    // What a killing blow throws over the floor: fans of drops and strings out of the body, the longest along the blow
    void gore_thrown_blood(const GorePool& p, float age, const GoreStain& s) {
        static constexpr float up[3] = {0.0f, 1.0f, 0.0f};
        static constexpr uint8_t fans[] = {0, 2, 3, 4, 6, 8};
        const unsigned n = fans[std::clamp(static_cast<int>(opt.gore_level), 0, 5)];
        const bool round = p.fan > 2.2f;
        for (unsigned i = 0; i < n; ++i) {
            const uint32_t seed = p.seed * 2654435761u ^ (i + 1u) * 0x9E3779B9u;
            const float k = (static_cast<float>(i) + 0.2f + 0.6f * gore_unit(seed, 1u)) / static_cast<float>(n) * 2.0f - 1.0f, a = p.angle + p.fan * k;
            const float reach = p.spray * (0.58f + 0.52f * gore_unit(seed, 2u)) * (round ? 0.88f : 1.10f - 0.45f * std::fabs(k));
            const float u[3] = {std::cos(a), 0.0f, std::sin(a)};
            const float at[3] = {p.center[0] + u[0] * p.spray * 0.08f, p.center[1], p.center[2] + u[2] * p.spray * 0.08f};
            GoreStain t = s;
            t.depth *= 0.70f;
            const SplatCell& c = gore_cell(i % 3u == 1u ? SplatKind::kGush : SplatKind::kSpatter, seed);
            const float half = reach / std::max(1.0f - c.centre[0], 0.5f);          // the fan's root is off the middle of its picture
            gore_add_splat(c, at, up, u, half, half * (0.62f + 0.38f * gore_unit(seed, 3u)), seed & 1u,
                           1.12f * std::clamp((age - 0.10f * gore_unit(seed, 4u)) / 0.16f, 0.0f, 1.0f), t, 0.25f, 0.50f);
        }
    }

    void gore_collect_stains(const GuestRam& ram, const SceneFrame& f, const GoreFx* fx, float now) {
        static constexpr float up[3] = {0.0f, 1.0f, 0.0f};
        const auto blood_fade = [](float age) { return gore_life_fade(age, kGoreBloodLife, kGoreBloodFade); };
        const auto stain_fade = [](float age) { return gore_life_fade(age, kGoreFxStainLife, kGoreFxStainFade); };
        const auto pools = [&](const std::vector<GorePool>& list) {
            for (const GorePool& p : list) {
                const float age = now - p.born;
                if (p.grow > 0.0f && age <= 0.0f) continue;
                const float fade = blood_fade(age);
                if (fade <= 0.0f) continue;
                const GoreFxStainAge* a = gore_fx_stain_age(p.seed);
                // (the records know no fluid for bone, stone and ice and say blood: their own colour is right)
                const bool solid = p.material == GoreMaterial::kBone || p.material == GoreMaterial::kStone || p.material == GoreMaterial::kIce;
                GoreStain s = a && !solid ? gore_stain_of(a->fluid, age, a->dry_time) : gore_stain_of(p.material, p.colour, age);
                s.fade *= fade;
                const float ca = std::cos(p.angle), sa = std::sin(p.angle);
                const bool flip = p.seed & 1u;
                if (p.radius_x > 2.0f * p.radius_z) {          // drawn out by a sliding piece
                    const SplatCell& c = gore_cell(SplatKind::kSmear, p.seed);
                    const float u[3] = {ca, 0.0f, sa}, hu = p.radius_x * 1.18f, hv = std::clamp(p.radius_z * 2.3f, hu * 0.14f, hu * 0.5f);
                    const float at[3] = {p.center[0] - ca * p.radius_x * 0.92f, p.center[1], p.center[2] - sa * p.radius_x * 0.92f};
                    s.depth *= 0.55f;
                    gore_add_splat(c, at, up, u, hu, hv, flip, p.grow > 0.0f ? 1.12f * std::min(1.0f, age / p.grow) : 1.12f, s);
                    ++stats.gore_pools;
                    continue;
                }
                if (p.spray > 0.0f) gore_thrown_blood(p, age, s);
                else if (s.dry >= kGorePowder && p.radius_x > 0.55f) {      // what falls to dust strews it round about
                    GorePool strewn = p;
                    strewn.spray = 2.3f * std::sqrt(p.radius_x * p.radius_z); strewn.fan = 3.1415927f;
                    gore_thrown_blood(strewn, age, s);
                }
                const SplatCell& c = gore_cell(SplatKind::kPool, p.seed);
                const float turn = gore_unit(p.seed, 5u) * 6.2831853f, u[3] = {std::cos(turn), 0.0f, std::sin(turn)};
                const float half = gore_cell_half(c, std::sqrt(p.radius_x * p.radius_z) * 0.86f);
                // quick at first, then it creeps on for several seconds
                const float g = p.grow > 0.0f ? std::min(1.0f, age / p.grow) : 1.0f;
                const float progress = p.grow > 0.0f ? 0.58f * (1.0f - (1.0f - g) * (1.0f - g)) + 0.54f * (1.0f - std::exp(-age / 3.2f)) : 1.12f;
                gore_add_splat(c, p.center, up, u, half, half, flip, progress, s);
                ++stats.gore_pools;
            }
        };
        pools(f.gore.pools);
        pools(gore_fx_demo_pools_);
        for (const GoreDrop& d : f.gore.drops) {
            const float landed = now - d.born - d.flight;
            if (landed < 0.0f || d.fall) continue;
            const float fade = blood_fade(landed);
            if (fade <= 0.0f) continue;
            const auto p = gore_drop_at(d, d.flight);
            const float speed = std::hypot(d.velocity[0], d.velocity[2]);
            const bool flesh = d.material == GoreMaterial::kFlesh;
            const float big = gore_unit(d.seed, 2u), r = d.radius * (0.60f + 1.15f * big * big);      // (a drop spreads to a few times its size)
            // steep drops leave round spines, flat ones long tails
            const bool long_ = speed > 1.6f;
            const auto& cells = gore_gpu->atlas().of(long_ ? SplatKind::kCast : SplatKind::kDrip);
            const float slant = std::clamp((speed - 1.6f) / 7.0f, 0.0f, 0.999f);
            const SplatCell& c = long_ ? cells[static_cast<size_t>(slant * static_cast<float>(cells.size()))] : gore_cell(SplatKind::kDrip, d.seed);
            const float turn = gore_unit(d.seed, 5u) * 6.2831853f;
            const float u[3] = {long_ ? d.velocity[0] / speed : std::cos(turn), 0.0f, long_ ? d.velocity[2] / speed : std::sin(turn)};
            const float half = gore_cell_half(c, r) * (c.half_cm[0] > c.half_cm[1] ? 1.4142f : 1.0f);
            GoreStain s = gore_stain_of(d.material, d.colour, flesh ? landed * 2.0f : landed);
            s.fade *= fade; s.depth *= 0.95f;
            gore_add_splat(c, p.data(), up, u, half, half * c.half_cm[1] / c.half_cm[0], d.seed & 1u, 1.12f * std::min(1.0f, 0.25f + landed / 0.07f), s, 0.2f, 0.4f, 6.0f);
        }
        if (!fx) return;
        // walls: the splash, and what runs down from it
        unsigned resolves = 0;
        gore_fx_run_drips_.clear();
        for (const GoreFxDecal& d : fx->decals) {
            const float age = now - d.born;
            if (age < 0.0f || age > kGoreFxStainLife + kGoreFxStainFade || !d.id) continue;
            GoreFxHit hit;
            if (d.resolved) { std::copy_n(d.position, 3, hit.pos); std::copy_n(d.normal, 3, hit.nrm); hit.radius = d.radius; hit.ok = true; }
            else {
                auto it = gore_fx_hits_.find(d.id);
                if (it == gore_fx_hits_.end()) {
                    if (resolves >= 4) continue;                               // bounded surface queries per picture
                    ++resolves;
                    GoreFxHit h;
                    gore_fx_resolve(ram, f, d, h);
                    it = gore_fx_hits_.emplace(d.id, h).first;
                }
                hit = it->second;
            }
            if (!hit.ok) continue;
            const float* n = hit.nrm;
            if ((gore_cam.eye[0] - hit.pos[0]) * n[0] + (gore_cam.eye[1] - hit.pos[1]) * n[1] + (gore_cam.eye[2] - hit.pos[2]) * n[2] <= 0.0f) continue;
            float u[3];
            const float un = d.dir[0] * n[0] + d.dir[1] * n[1] + d.dir[2] * n[2];
            for (int k = 0; k < 3; ++k) u[k] = d.dir[k] - n[k] * un;
            float ul = std::sqrt(u[0] * u[0] + u[1] * u[1] + u[2] * u[2]);
            if (ul < 1.0e-3f) { u[0] = -n[2]; u[1] = 0.0f; u[2] = n[0]; ul = std::hypot(u[0], u[2]); if (ul < 1.0e-3f) { u[0] = 1.0f; u[2] = 0.0f; ul = 1.0f; } }
            for (float& c : u) c /= ul;
            const FluidLook& look = fluid_look(d.fluid);
            GoreStain s = gore_stain_of(d.fluid, age, look.dry_time * 1.4f);
            s.fade *= stain_fade(age) * std::min(1.0f, d.alpha * 1.1f);
            const float r = hit.radius, st = std::max(1.0f, d.stretch);
            const bool fine = d.kind == GoreFxDecal::kSplatter;
            const SplatCell& c = gore_cell(fine ? SplatKind::kSpatter : SplatKind::kGush, d.seed);
            const float half = fine ? r * 1.5f : gore_cell_half(c, r * 0.72f);
            GoreStain main = s;
            main.depth *= 0.72f;
            gore_add_splat(c, hit.pos, n, u, half * std::sqrt(st), half / std::sqrt(st), d.seed & 1u, 1.12f * std::min(1.0f, age / 0.16f), main, 0.20f, 0.30f);
            if (!fine) {      // the fine spray that came with it
                GoreStain spray = s;
                spray.depth *= 0.6f;
                gore_add_splat(gore_cell(SplatKind::kSpatter, d.seed ^ 0x51u), hit.pos, n, u, r * 1.9f, r * 1.9f, d.seed & 2u, 1.12f * std::min(1.0f, age / 0.2f), spray, 0.20f, 0.30f);
            }
            if (std::fabs(n[1]) >= 0.6f || look.additive || fine) continue;
            float g[3] = {-n[0] * n[1], -1.0f + n[1] * n[1], -n[2] * n[1]};     // straight down along the wall
            const float gl = std::sqrt(g[0] * g[0] + g[1] * g[1] + g[2] * g[2]);
            if (gl < 1.0e-3f) continue;
            for (float& k : g) k /= gl;
            const float side[3] = {n[1] * g[2] - n[2] * g[1], n[2] * g[0] - n[0] * g[2], n[0] * g[1] - n[1] * g[0]};
            const unsigned runs = d.kind == GoreFxDecal::kRun ? 3u : opt.gore_level >= 3 ? 2u : 1u;
            const float slow = d.fluid == GoreFluid::kZombie || d.fluid == GoreFluid::kSap ? 0.45f : 1.0f;
            float low = 1.0e30f, tip[3] = {};
            for (unsigned k = 0; k < runs; ++k) {
                const SplatCell& rc = gore_cell(SplatKind::kRun, d.seed + 77u * k);
                const float off = (gore_unit(d.seed, 30u + k) - 0.5f) * r * 1.2f, hu = r * (0.75f + 0.85f * gore_unit(d.seed, 40u + k)) * (d.kind == GoreFxDecal::kRun ? 1.5f : 1.0f);
                float at[3];
                for (int q = 0; q < 3; ++q) at[q] = hit.pos[q] + side[q] * off + g[q] * r * (0.10f + 0.2f * gore_unit(d.seed, 50u + k));
                const float p = 1.12f * (1.0f - std::exp(-age * 0.55f * slow * (0.7f + 0.6f * gore_unit(d.seed, 60u + k))));
                gore_add_splat(rc, at, n, g, hu, std::clamp(hu * 0.25f, 0.10f, 0.34f), (d.seed >> k) & 1u, p, s, 0.15f, 0.25f, 14.0f);
                const float y = at[1] + g[1] * hu * 1.75f * std::min(1.0f, p);
                if (y < low) { low = y; for (int q = 0; q < 3; ++q) tip[q] = at[q] + g[q] * hu * 1.75f * std::min(1.0f, p); }
            }
            if (d.kind == GoreFxDecal::kRun && d.floor_known && low < 1.0e29f && low - d.floor_y > 0.25f && gore_fx_run_drips_.size() < 32) {
                GoreFxDrip dp;
                for (int q = 0; q < 3; ++q) dp.anchor[q] = tip[q] + n[q] * 0.03f;
                dp.floor_y = d.floor_y; dp.born = d.born + 1.2f; dp.life = 3.5f * viscosity_life(d.fluid); dp.period = 0.75f;
                dp.radius = std::clamp(r * 0.06f, 0.025f, 0.06f);
                dp.seed = d.seed ^ 0x5bd1e995u; dp.fluid = d.fluid;
                gore_fx_run_drips_.push_back(dp);
            }
        }
        for (const GoreFxSmear& m : fx->smears) {
            const float age = now - m.born;
            if (age < 0.0f || age > kGoreFxStainLife + kGoreFxStainFade) continue;
            float u[3] = {m.end[0] - m.start[0], 0.0f, m.end[2] - m.start[2]};
            const float len = std::hypot(u[0], u[2]);
            if (len < 0.05f) continue;
            u[0] /= len; u[2] /= len;
            GoreStain s = gore_stain_of(m.fluid, age, fluid_look(m.fluid).dry_time);
            s.fade *= stain_fade(age) * std::min(1.0f, m.alpha * 1.15f); s.depth *= 0.5f;
            const float hu = len * 0.5f * 1.2f, hv = std::clamp(m.width * 2.2f, hu * 0.12f, std::max(hu * 0.6f, m.width));
            gore_add_splat(gore_cell(SplatKind::kSmear, m.seed), m.start, up, u, hu, hv, m.seed & 1u, m.grow > 0.0f ? 1.12f * std::min(1.0f, age / m.grow) : 1.12f, s);
        }
        for (const GoreFxFootprint& p : fx->footprints) {
            const float age = now - p.born;
            if (age < 0.0f || age > p.life) continue;
            GoreStain s = gore_stain_of(p.fluid, age + 3.0f, fluid_look(p.fluid).dry_time);
            s.fade *= std::clamp(p.alpha * 1.25f, 0.0f, 1.0f) * (1.0f - age / p.life); s.depth *= 0.22f;
            const float u[3] = {std::sin(p.yaw), 0.0f, std::cos(p.yaw)}, lat = (p.side ? 1.0f : -1.0f) * p.size * 0.18f;
            const float at[3] = {p.position[0] + u[2] * lat, p.position[1], p.position[2] - u[0] * lat};
            const auto& prints = gore_gpu->atlas().of(SplatKind::kPrint);
            const SplatCell& c = prints[p.actor % prints.size()];
            const float half = p.size * 0.78f;
            gore_add_splat(c, at, up, u, half, half, p.side != 0, 1.12f, s, 0.15f, 0.30f);
        }
        const auto drips = [&](const auto& list) {
            for (const GoreFxDrip& d : list) {
                const float age = now - d.born, h = d.anchor[1] - d.floor_y;
                if (age < 0.0f || age > d.life + kGoreFxStainLife + kGoreFxStainFade || !(d.period > 0.0f) || !(h > 0.05f)) continue;
                const float fall = std::sqrt(h * 0.1f), t = std::min(age, d.life + fall) - fall;
                if (t <= 0.0f) continue;
                const float n = std::floor(t / d.period) + 1.0f, part = std::min(1.0f, std::fmod(t, d.period) / 0.12f);
                const float r = std::min(d.radius * 2.6f * std::sqrt(n - 1.0f + part), d.radius * 14.0f);
                GoreStain s = gore_stain_of(d.fluid, std::max(0.0f, age - d.life), fluid_look(d.fluid).dry_time);
                s.fade *= stain_fade(std::max(0.0f, age - d.life)); s.depth *= 0.85f;
                const SplatCell& c = gore_cell(n < 3.0f ? SplatKind::kDrip : SplatKind::kPool, d.seed);
                const float turn = gore_unit(d.seed, 5u) * 6.2831853f, u[3] = {std::cos(turn), 0.0f, std::sin(turn)}, at[3] = {d.anchor[0], d.floor_y, d.anchor[2]};
                const float half = gore_cell_half(c, r);
                gore_add_splat(c, at, up, u, half, half, d.seed & 1u, 1.12f, s);
            }
        };
        drips(fx->drips);
        drips(gore_fx_run_drips_);
        for (const GoreFxDroplet& d : fx->droplets) {
            const float a = now - d.born - d.flight;
            if (a < 0.0f || a > kGoreFxStainLife + kGoreFxStainFade) continue;
            const float at[3] = {d.origin[0] + d.velocity[0] * d.flight, d.floor_y, d.origin[2] + d.velocity[2] * d.flight};
            const float speed = std::hypot(d.velocity[0], d.velocity[2]);
            const bool long_ = speed > 1.8f;
            const auto& cells = gore_gpu->atlas().of(long_ ? SplatKind::kCast : SplatKind::kDrip);
            const SplatCell& c = long_ ? cells[static_cast<size_t>(std::clamp((speed - 1.8f) / 8.0f, 0.0f, 0.999f) * static_cast<float>(cells.size()))] : gore_cell(SplatKind::kDrip, d.seed);
            const float turn = gore_unit(d.seed, 5u) * 6.2831853f;
            const float u[3] = {long_ ? d.velocity[0] / speed : std::cos(turn), 0.0f, long_ ? d.velocity[2] / speed : std::sin(turn)};
            GoreStain s = gore_stain_of(d.fluid, a, fluid_look(d.fluid).dry_time);
            s.fade *= stain_fade(a);
            const float half = gore_cell_half(c, d.radius * 1.9f) * (c.half_cm[0] > c.half_cm[1] ? 1.4142f : 1.0f);
            gore_add_splat(c, at, up, u, half, half * c.half_cm[1] / c.half_cm[0], d.seed & 1u, 1.12f * std::min(1.0f, 0.2f + a / 0.09f), s, 0.2f, 0.4f, 6.0f);
        }
        for (const GoreFxSplash& p : fx->splashes) {
            const float a = now - p.born;
            if (a < 0.0f || a > kGoreFxStainLife + kGoreFxStainFade) continue;
            GoreStain s = gore_stain_of(p.fluid, a, fluid_look(p.fluid).dry_time);
            s.fade *= stain_fade(a); s.depth *= 0.8f;
            float u[3] = {std::cos(gore_unit(p.seed, 5u) * 6.2831853f), 0.0f, std::sin(gore_unit(p.seed, 5u) * 6.2831853f)};
            const float un = u[0] * p.normal[0] + u[2] * p.normal[2];
            for (int k = 0; k < 3; ++k) u[k] -= p.normal[k] * un;
            const float ul = std::sqrt(u[0] * u[0] + u[1] * u[1] + u[2] * u[2]);
            if (ul < 1.0e-3f) continue;
            for (float& c : u) c /= ul;
            const SplatCell& c = gore_cell(SplatKind::kDrip, p.seed);
            const float half = gore_cell_half(c, p.radius * 0.8f);
            gore_add_splat(c, p.position, p.normal, u, half, half, p.seed & 1u, 1.12f * std::min(1.0f, 0.15f + a / 0.12f), s, 0.2f, 0.4f, 6.0f);
        }
    }

    // ---- liquid in the air
    static void gore_liquid_tint(const GoreMaterial material, const float colour[3], GoreInst& i) {
        if (material == GoreMaterial::kFlesh) { const float k = 0.34f / std::max(colour[0], 0.1f); for (int c = 0; c < 3; ++c) i.tint[c] = c ? std::min(colour[c] * k * 0.8f, 0.040f) : 0.34f; }     // (a zombie's too: blood, not rust)
        else for (int c = 0; c < 3; ++c) i.tint[c] = std::min(1.0f, colour[c] * (material == GoreMaterial::kAcid ? 0.85f : 1.15f));
        i.env[2] = material == GoreMaterial::kAcid ? 0.05f : material == GoreMaterial::kEctoplasm || material == GoreMaterial::kGlow ? 0.5f : 0.0f;
    }
    static void gore_liquid_tint(GoreFluid fluid, GoreInst& i) {
        const FluidLook& l = fluid_look(fluid);
        std::copy_n(gore_pigment(fluid), 3, i.tint);
        i.env[2] = l.additive ? 0.55f : l.glow * 0.25f;
    }
    // p, q: centre now and before; v: velocity; r: radius
    // Drops and strings are drawn larger than life so that they show from the game's camera; close to the eye they are not.
    float gore_life_size(const float p[3]) const {
        const float d[3] = {p[0] - gore_cam.eye[0], p[1] - gore_cam.eye[1], p[2] - gore_cam.eye[2]};
        return std::clamp(std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]) / 15.0f, 0.42f, 1.0f);
    }
    void gore_add_drop(GoreInst i, const float p[3], const float q[3], const float v[3], float r, float seed) {
        r *= gore_life_size(p);
        const float px = gore_px(p, r);
        if (px < 0.10f) return;
        if (px < 0.62f) {                                                      // under a pixel: a pixel that covers less
            r *= 0.62f / px;
            i.fx[2] *= std::clamp(px * px * 2.6f, 0.06f, 1.0f);
        }
        const float speed = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
        float z[3] = {0.0f, -1.0f, 0.0f};
        if (speed > 1.0e-3f) for (int k = 0; k < 3; ++k) z[k] = v[k] / speed;
        float x[3] = {z[2], 0.0f, -z[0]};
        const float xl = std::hypot(x[0], x[2]);
        if (xl > 1.0e-3f) { x[0] /= xl; x[2] /= xl; } else { x[0] = 1.0f; x[2] = 0.0f; }
        const float y[3] = {z[1] * x[2] - z[2] * x[1], z[2] * x[0] - z[0] * x[2], z[0] * x[1] - z[1] * x[0]};
        // surface tension keeps drops round; only what is small and fast is drawn out a little
        const float tail = std::clamp(speed * 0.0024f / r * (0.35f + seed), 0.0f, 1.5f), thin = r / std::sqrt(1.0f + 0.35f * tail);
        for (int k = 0; k < 3; ++k) {
            i.w[k][0] = x[k] * thin; i.w[k][1] = y[k] * thin; i.w[k][2] = z[k] * thin;
            i.w[k][3] = p[k];
            i.p[k][0] = i.w[k][0]; i.p[k][1] = i.w[k][1]; i.p[k][2] = i.w[k][2]; i.p[k][3] = q[k];
        }
        i.fx[3] = seed;
        i.drag[0] = std::clamp((r - 0.010f) * 6.0f, 0.04f, 0.17f); i.drag[1] = tail; i.drag[3] = std::clamp(tail * 0.45f, 0.0f, 0.62f);
        (px > 2.4f ? gore_lists.globs : gore_lists.drops).push_back(i);
        ++stats.gore_drops;
    }
    // A string of liquid: with age (tear 0..1, along the string) it thins out to a thread while its liquid gathers into round drops
    void gore_add_string(const GoreInst& inst, uint32_t id, const std::array<float, 3>* p, const std::array<float, 3>* q, const float* rad, const float* tear,
                         unsigned n, float step, uint32_t seed) {
        const auto ease = [](float a, float b, float x) { const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); };
        std::array<float, 32> r, thick;
        const float phase = gore_unit(seed, 1u) * 6.2831853f, life = gore_life_size(p[n / 2].data());
        float length = 0.0f, most = 1.0e-4f, left = 0.0f;
        for (unsigned j = 0; j < n; ++j) {
            if (j) length += std::sqrt((p[j][0] - p[j-1][0]) * (p[j][0] - p[j-1][0]) + (p[j][1] - p[j-1][1]) * (p[j][1] - p[j-1][1]) + (p[j][2] - p[j-1][2]) * (p[j][2] - p[j-1][2]));
            most = std::max(most, rad[j]);
        }
        for (unsigned j = 0; j < n; ++j) {
            const float u = static_cast<float>(j) / static_cast<float>(n - 1);
            const float swell = 0.86f + 0.20f * std::sin(u * 17.0f + phase) + 0.12f * std::sin(u * 41.0f + phase * 2.7f);
            r[j] = rad[j] * swell * life * (1.0f - ease(0.05f, 0.80f, tear[j]));
            if (r[j] < most * life * 0.035f) r[j] = 0.0f;
            left = std::max(left, r[j]);
            thick[j] = std::min(1.0f, 0.30f + 0.6f * r[j] / (most * life));
        }
        if (left > 0.0f) gore_add_tube(gore_lists.jets, id, p, q, r.data(), nullptr, thick.data(), n);
        const unsigned beads = std::clamp(static_cast<unsigned>(length / (most * 7.0f)), 2u, opt.gore_level >= 3 ? 14u : 7u);
        for (unsigned b = 0; b < beads; ++b) {
            const float at = (static_cast<float>(b) + 0.15f + 0.70f * gore_unit(seed, 200u + b)) / static_cast<float>(beads) * static_cast<float>(n - 1);
            const unsigned k = std::min(static_cast<unsigned>(at), n - 2);
            const float s = at - static_cast<float>(k), grown = ease(0.12f, 0.70f, std::lerp(tear[k], tear[k + 1], s)), size = gore_unit(seed, 230u + b);
            const float radius = std::lerp(rad[k], rad[k + 1], s) * (0.55f + 1.15f * size * size) * grown;
            if (radius <= 0.0f) continue;
            float a[3], c[3], v[3];
            for (int x = 0; x < 3; ++x) { a[x] = std::lerp(p[k][x], p[k + 1][x], s); c[x] = std::lerp(q[k][x], q[k + 1][x], s); v[x] = step > 1.0e-4f ? (a[x] - c[x]) / step : 0.0f; }
            gore_add_drop(inst, a, c, v, radius, size);
        }
    }
    void gore_collect_air(const SceneFrame& f, const GoreFx* fx, float now, float step) {
        using P3 = std::array<float, 3>;
        const bool rich = opt.gore_level >= 3;
        unsigned fine = 900;                                                    // extra beads that split off the larger drops
        const SimClip* const crown = gore_gpu->clip("drop_hit");
        unsigned crowns = opt.gore_level >= 4 ? 7u : opt.gore_level >= 2 ? 4u : 0u;
        for (const GoreDrop& d : f.gore.drops) {
            const float age = now - d.born;
            if (crown && crowns && !d.fall && age >= d.flight && age < d.flight + 0.34f && gore_unit(d.seed, 2u) > 0.80f) {      // a heavy one strikes the floor
                const auto at = gore_drop_at(d, d.flight), v = gore_drop_velocity(d, d.flight);
                const float flat = std::hypot(v[0], v[2]), z[2] = {flat > 1.0e-3f ? v[0] / flat : 1.0f, flat > 1.0e-3f ? v[2] / flat : 0.0f}, size = (0.20f + d.radius * 1.4f) * (0.75f + 0.5f * gore_unit(d.seed, 11u));
                if (gore_px(at.data(), size * 0.3f) > 2.0f) {
                    GoreInst i;
                    gore_liquid_tint(d.material, d.colour, i);
                    crowns -= gore_add_sim(i, *crown, at.data(), z, size, d.floor_y, age - d.flight, step, d.seed & 1u);
                }
            }
            if (age < 0.0f || age >= d.flight) continue;
            const auto p = gore_drop_at(d, age), q = gore_drop_at(d, std::max(0.0f, age - step)), v = gore_drop_velocity(d, age);
            const float s = gore_unit(d.seed, 2u), r = d.radius * (0.07f + 0.20f * s * s * s);      // mostly fine, a few heavy ones
            GoreInst i;
            gore_liquid_tint(d.material, d.colour, i);
            const float px = gore_px(p.data(), r);
            if (px <= 0.0f) continue;
            gore_add_drop(i, p.data(), q.data(), v.data(), r, s);
            if (px < 1.2f || !fine || !rich) continue;
            const unsigned n = 2u + (d.seed >> 5) % 3u;
            for (unsigned k = 0; k < n && fine; ++k, --fine) {
                // each lags a little behind on nearly the same path
                const float lag = 0.006f + 0.045f * gore_unit(d.seed, 70u + k), t = age - lag;
                if (t <= 0.0f) continue;
                const float drift[3] = {(gore_unit(d.seed, 80u + k) - 0.5f) * 0.9f, (gore_unit(d.seed, 90u + k) - 0.5f) * 0.7f, (gore_unit(d.seed, 100u + k) - 0.5f) * 0.9f};
                auto a = gore_drop_at(d, t), b = gore_drop_at(d, std::max(0.0f, t - step));
                for (int c = 0; c < 3; ++c) { a[c] += drift[c] * t; b[c] += drift[c] * std::max(0.0f, t - step); }
                gore_add_drop(i, a.data(), b.data(), v.data(), r * (0.30f + 0.45f * gore_unit(d.seed, 110u + k)), gore_unit(d.seed, 120u + k));
            }
        }
        for (const GoreRibbon& r : f.gore.ribbons) {
            const float age = now - r.born;
            if (age <= 0.0f || age >= r.flight + r.duration) continue;
            const float head = std::min(age, r.flight), tail = std::max(0.0f, age - r.duration);
            if (head - tail < 0.012f) continue;
            constexpr unsigned N = 26;
            P3 p[N], q[N];
            float rad[N], torn[N];
            const float phase = gore_unit(r.seed, 1u) * 6.28f, tear = std::clamp((age - 0.05f) / 0.30f, 0.0f, 1.0f);
            const float base = r.width * (0.17f + 0.10f * gore_unit(r.seed, 3u));
            const auto at = [&](float t, float u, P3& o) {
                // each part of the string left the wound with a slightly different speed: it whips
                const float sway = std::sin(u * 5.0f + phase) * 0.30f, lift = std::sin(u * 3.1f + phase * 1.7f) * 0.35f;
                o[0] = r.origin[0] + (r.velocity[0] + sway) * t; o[2] = r.origin[2] + (r.velocity[2] - sway) * t;
                o[1] = std::max(r.floor_y, r.origin[1] + (r.velocity[1] + lift) * t - 0.5f * r.gravity * t * t);
            };
            for (unsigned k = 0; k < N; ++k) {
                const float u = static_cast<float>(k) / (N - 1), t = tail + (head - tail) * u;
                at(t, u, p[k]); at(std::max(0.0f, t - step), u, q[k]);
                rad[k] = base * std::pow(std::sin(3.14159f * (0.04f + 0.92f * u)), 0.6f) * (0.45f + 0.75f * u);
                torn[k] = tear;
            }
            const float mid[3] = {p[N / 2][0], p[N / 2][1], p[N / 2][2]};
            if (gore_px(mid, r.width * 4.0f + 1.5f) < 2.0f) continue;
            GoreInst i;
            gore_liquid_tint(r.material, r.colour, i);
            gore_add_string(i, gore_other(i), p, q, rad, torn, N, step, r.seed);
        }
        if (!fx) return;
        for (const GoreFxTrail& t : fx->trails) {
            const float age = now - t.born;
            if (age <= 0.0f || age > t.flight + t.length) continue;
            const float head = std::min(age, t.flight), tail = std::max(0.0f, age - t.length);
            if (head - tail < 0.01f) continue;
            constexpr unsigned N = 18;
            P3 p[N], q[N];
            float rad[N], torn[N];
            const float base = t.width * 0.19f;
            const auto at = [&](float s, P3& o) {
                for (int k = 0; k < 3; ++k) o[k] = t.origin[k] + t.velocity[k] * s;
                o[1] = std::max(t.floor_y + 0.02f, o[1] - 0.5f * t.gravity * s * s);
            };
            for (unsigned k = 0; k < N; ++k) {
                const float u = static_cast<float>(k) / (N - 1), s = tail + (head - tail) * u;
                at(s, p[k]); at(std::max(0.0f, s - step), q[k]);
                rad[k] = base * (0.25f + 0.75f * u);
                torn[k] = std::clamp(1.30f - u * 0.90f, 0.0f, 1.0f);            // a thread at the piece, drops behind it
            }
            if (gore_px(p[N - 1].data(), 1.0f) < 1.5f) continue;
            GoreInst i;
            gore_liquid_tint(t.fluid, i);
            gore_add_string(i, gore_other(i), p, q, rad, torn, N, step, t.seed);
        }
        for (const GoreFxPulse& u : fx->pulses) {
            const float age = now - u.born;
            constexpr float kEmit = 0.13f, kLife = 0.60f, kG = 20.0f;
            if (age < 0.0f || u.period <= 0.0f || age > u.period * u.pulses + kEmit + kLife) continue;
            const auto wound = [&](float t, float o[3]) {
                if (u.settle > 0.0f && t >= u.settle) { std::copy_n(u.rest, 3, o); return; }
                for (int k = 0; k < 3; ++k) o[k] = u.wound[k] + u.wound_vel[k] * t;
                o[1] = std::max(u.floor_y, o[1] - 0.5f * u.gravity * t * t);
            };
            float w0[3];
            wound(age, w0);
            if (gore_px(w0, u.speed * 0.6f) < 2.0f) continue;
            GoreInst inst;
            gore_liquid_tint(u.fluid, inst);
            const uint32_t id = gore_other(inst);
            const SimClip* const spurt = gore_gpu->clip("spurt");
            for (unsigned k = 0; k < u.pulses; ++k) {
                const float tb = static_cast<float>(k) * u.period, a = age - tb;
                if (a <= 0.0f) break;
                if (spurt && u.settle > 0.0f && tb >= u.settle) {               // the piece lies still: a simulated spurt out of it
                    const float flat = std::hypot(u.dir[0], u.dir[2]), z[2] = {flat > 1.0e-3f ? u.dir[0] / flat : 1.0f, flat > 1.0e-3f ? u.dir[2] / flat : 0.0f};
                    gore_add_sim(inst, *spurt, u.rest, z, std::clamp(u.speed * 0.085f, 0.28f, 0.75f) * std::pow(0.85f, static_cast<float>(k)), u.floor_y, a, step, (u.seed + k) & 1u);
                    continue;
                }
                if (a > kEmit + kLife) continue;
                const float s = std::pow(0.80f, static_cast<float>(k)), hi = std::min(a, kEmit), lo = std::max(0.0f, a - kLife);
                if (hi - lo < 0.004f) continue;
                constexpr unsigned N = 20;
                P3 p[N], q[N];
                float rad[N], torn[N];
                const float phase = gore_unit(u.seed, k) * 6.28f, base = u.width * 0.22f * s;
                for (unsigned j = 0; j < N; ++j) {
                    // j = 0 is what left first: the heartbeat pushes hardest at its start
                    const float e = static_cast<float>(j) / (N - 1), tau = lo + (hi - lo) * e, fl = a - tau, pf = std::max(0.0f, fl - step);
                    const float push = s * (1.0f - 0.45f * tau / kEmit), sway = std::sin(tau * 60.0f + phase) * 0.07f + std::sin(tau * 143.0f + phase * 2.3f) * 0.05f;
                    float wp[3], wq[3];
                    wound(tb + tau, wp); std::copy_n(wp, 3, wq);
                    for (int c = 0; c < 3; ++c) {
                        const float vel = (u.dir[c] + (c == 1 ? 0.0f : sway * (c ? -1.0f : 1.0f))) * u.speed * push;
                        p[j][c] = wp[c] + vel * fl; q[j][c] = wq[c] + vel * pf;
                    }
                    p[j][1] = std::max(u.floor_y + 0.01f, p[j][1] - 0.5f * kG * fl * fl);
                    q[j][1] = std::max(u.floor_y + 0.01f, q[j][1] - 0.5f * kG * pf * pf);
                    torn[j] = std::clamp((fl - 0.05f) / 0.22f, 0.0f, 1.0f);
                    rad[j] = base * std::pow(std::sin(3.14159f * std::clamp(0.05f + 0.93f * e, 0.0f, 1.0f)), 0.5f) * (1.0f - std::clamp((fl - 0.48f) / 0.12f, 0.0f, 1.0f));
                }
                gore_add_string(inst, id, p, q, rad, torn, N, step, u.seed + 131u * k);
            }
        }
        for (const GoreFxDroplet& d : fx->droplets) {
            const float a = now - d.born;
            if (a < 0.0f || a > d.flight + 0.3f) continue;
            const auto at = [&](float t, float o[3]) {
                for (int k = 0; k < 3; ++k) o[k] = d.origin[k] + d.velocity[k] * t;
                o[1] = std::max(d.floor_y, o[1] - 0.5f * d.gravity * t * t);
            };
            GoreInst i;
            gore_liquid_tint(d.fluid, i);
            float p[3], q[3];
            if (a < d.flight) {
                at(a, p); at(std::max(0.0f, a - step), q);
                const float v[3] = {d.velocity[0], d.velocity[1] - d.gravity * a, d.velocity[2]};
                const float s = gore_unit(d.seed, 2u);
                gore_add_drop(i, p, q, v, d.radius * (0.20f + 0.50f * s * s * s), s);
            } else if (d.splash && rich) gore_add_crown(i, [&] { at(d.flight, p); return p; }(), nullptr, d.radius * 2.0f, a - d.flight, step, 5u, d.seed);
        }
        for (const GoreFxSplash& s : fx->splashes) {
            const float a = now - s.born;
            if (a < 0.0f || a > 0.6f) continue;
            GoreInst i;
            gore_liquid_tint(s.fluid, i);
            gore_add_crown(i, s.position, s.normal, s.radius, a, step, std::min<unsigned>(s.droplets + 2u, rich ? 14u : 7u), s.seed);
        }
        for (const GoreFxSheet& s : fx->sheets) gore_add_sheet(s, now, step, rich);
        unsigned specks = rich ? 2600u : 900u;
        for (size_t k = f.gore.bursts.size(); k-- > 0 && specks;) gore_add_spray(f.gore.bursts[k], now, step, rich, specks);
        const auto drips = [&](const auto& list) {
            for (const GoreFxDrip& d : list) {
                const float age = now - d.born, h = d.anchor[1] - d.floor_y;
                if (age < 0.0f || !(d.period > 0.0f) || !(h > 0.05f)) continue;
                const float fall = std::sqrt(h * 0.1f);
                if (age > d.life + fall || gore_px(d.anchor, h) < 1.0f) continue;
                GoreInst i;
                gore_liquid_tint(d.fluid, i);
                const unsigned first = static_cast<unsigned>(std::max(0.0f, age - fall) / d.period);
                for (unsigned k = first; static_cast<float>(k) * d.period <= std::min(age, d.life); ++k) {
                    const float a = age - static_cast<float>(k) * d.period;
                    if (a >= fall) continue;
                    const float b = std::max(0.0f, a - step), v[3] = {0.0f, -20.0f * a, 0.0f};
                    const float p[3] = {d.anchor[0], d.anchor[1] - 10.0f * a * a, d.anchor[2]}, q[3] = {d.anchor[0], d.anchor[1] - 10.0f * b * b, d.anchor[2]};
                    gore_add_drop(i, p, q, v, d.radius * 0.62f, gore_unit(d.seed, k));
                }
                if (age < d.life) {                                              // the next one swells at the tip
                    const float r = d.radius * (0.30f + 0.45f * std::fmod(age, d.period) / d.period), v[3] = {0.0f, -1.5f, 0.0f};
                    const float p[3] = {d.anchor[0], d.anchor[1] - r * 0.5f, d.anchor[2]};
                    gore_add_drop(i, p, p, v, r, 0.5f);
                }
            }
        };
        drips(fx->drips);
        drips(gore_fx_run_drips_);
    }
    // Liquid driven to a spray by the blow (bone, stone and wood: to grit): specks that shoot out, are stopped by the air and
    // sink. In place of the soft puffs, which read as coloured fog.
    static bool gore_sprays(const GoreBurst& b) {
        return (b.kind == kGoreMistBurst || b.kind == kGoreHitPuff) && b.material != GoreMaterial::kEctoplasm && b.material != GoreMaterial::kGlow && b.material != GoreMaterial::kCharred;
    }
    void gore_add_spray(const GoreBurst& b, float now, float step, bool rich, unsigned& budget) {
        const float t = now - b.born, life = std::clamp(b.life > 0.0f ? b.life : 0.45f, 0.30f, 0.95f);
        if (t < 0.0f || t >= life || !gore_sprays(b) || gore_px(b.origin, b.radius) < 2.0f) return;
        const bool aimed = b.dir[0] != 0.0f || b.dir[2] != 0.0f, liquid = b.material == GoreMaterial::kFlesh || b.material == GoreMaterial::kIchor || b.material == GoreMaterial::kAcid;
        GoreInst i;
        gore_liquid_tint(b.material, b.colour, i);
        // fire and lightning kills: the spray is sparks
        const bool hot = b.material != GoreMaterial::kIce && (b.colour[2] > 0.85f || (b.colour[0] > 0.8f && b.colour[1] > 0.2f && b.colour[2] < 0.1f));
        if (hot) { std::copy_n(b.colour, 3, i.tint); i.env[2] = 0.85f; }
        else if (!liquid) { std::copy_n(b.colour, 3, i.tint); i.look[1] = b.material == GoreMaterial::kIce ? 0.0f : 1.0f; }
        const uint32_t seed = static_cast<uint32_t>(b.born * 977.0f) ^ static_cast<uint32_t>(static_cast<int32_t>(b.origin[0] * 131.0f)) * 2654435761u;
        const unsigned n = std::min(budget, static_cast<unsigned>(std::clamp(b.radius * (rich ? 130.0f : 60.0f), 24.0f, rich ? 260.0f : 110.0f)));
        budget -= n;
        constexpr float kStop = 8.5f;                                            // 1/s: air drag of fine drops
        const auto at = [&](unsigned j, float a, float o[3], float* vel) {
            const float s0 = gore_unit(seed, j * 4u), s1 = gore_unit(seed, j * 4u + 1u), s2 = gore_unit(seed, j * 4u + 2u), s3 = gore_unit(seed, j * 4u + 3u);
            const float ang = s0 * 6.2831853f, y = s1 * 2.0f - 1.0f, h = std::sqrt(std::max(0.0f, 1.0f - y * y)), reach = b.radius * (0.15f + 1.05f * s2 * std::sqrt(s2)), stop = kStop * (0.55f + 0.9f * s3);
            const float wide = aimed ? 0.52f : 0.85f, dir[3] = {b.dir[0] * (0.35f + 0.9f * s3) + std::cos(ang) * h * wide, y * 0.55f * wide + 0.10f, b.dir[2] * (0.35f + 0.9f * s3) + std::sin(ang) * h * wide};
            const float e = std::exp(-stop * a), g = 1.0f - e, sink = hot ? -0.5f : 1.5f;
            for (int c = 0; c < 3; ++c) o[c] = b.origin[c] + dir[c] * reach * g;
            o[1] += b.rise * 0.5f * g - sink * a * a;
            if (vel) { for (int c = 0; c < 3; ++c) vel[c] = dir[c] * reach * stop * e; vel[1] -= 2.0f * sink * a; }
        };
        const float left = 1.0f - t / life;
        for (unsigned j = 0; j < n; ++j) {
            const float s = gore_unit(seed, j * 4u + 3u) * 0.5f + gore_unit(seed, j * 4u + 2u) * 0.5f, mine = std::clamp(left * 3.2f - 1.2f * s, 0.0f, 1.0f);
            if (mine <= 0.02f) continue;
            float p[3], q[3], v[3];
            at(j, t, p, v); at(j, std::max(0.0f, t - step), q, nullptr);
            GoreInst d = i;
            d.fx[2] = mine;
            gore_add_drop(d, p, q, v, 0.0045f + 0.0125f * s * s * s, s);
        }
    }
    // Drops thrown up in a ring by an impact
    void gore_add_crown(const GoreInst& i, const float at[3], const float* normal, float radius, float a, float step, unsigned n, uint32_t seed) {
        if (gore_px(at, radius * 2.5f) < 2.0f) return;
        const float up[3] = {0.0f, 1.0f, 0.0f};
        const float* m = normal ? normal : up;
        float t[3] = {-m[2], 0.0f, m[0]};
        const float tl = std::hypot(t[0], t[2]);
        if (tl < 1.0e-3f) { t[0] = 1.0f; t[2] = 0.0f; } else { t[0] /= tl; t[2] /= tl; }
        const float b[3] = {m[1] * t[2] - m[2] * t[1], m[2] * t[0] - m[0] * t[2], m[0] * t[1] - m[1] * t[0]};
        const float k = std::sqrt(radius / 0.35f);
        for (unsigned j = 0; j < n; ++j) {
            const float ang = (static_cast<float>(j) + gore_unit(seed, j)) * 6.2831853f / static_cast<float>(n);
            const float out = (0.9f + 1.9f * gore_unit(seed, 200u + j)) * k, rise = (1.3f + 2.3f * gore_unit(seed, 300u + j)) * k;
            const float h = rise * a - 10.0f * a * a;
            if (h < 0.0f) continue;
            const float pa = std::max(0.0f, a - step), ph = std::max(0.0f, rise * pa - 10.0f * pa * pa), c = std::cos(ang), s = std::sin(ang);
            float p[3], q[3], v[3];
            for (int x = 0; x < 3; ++x) {
                const float side = t[x] * c + b[x] * s;
                p[x] = at[x] + side * (radius * 0.25f + out * a) + m[x] * h; q[x] = at[x] + side * (radius * 0.25f + out * pa) + m[x] * ph;
                v[x] = side * out + m[x] * (rise - 20.0f * a);
            }
            gore_add_drop(i, p, q, v, radius * (0.045f + 0.075f * gore_unit(seed, 400u + j)), gore_unit(seed, 500u + j));
        }
    }
    // One simulated splash (blood.gsim): z = direction of the blow on the ground plane, size = world units of one clip unit
    bool gore_add_sim(GoreInst i, const SimClip& c, const float at[3], const float z[2], float size, float floor_y, float age, float step, bool flip) {
        // a larger splash falls as fast as a small one, so it plays slower
        const float rate = 1.0f / std::sqrt(size), t = age * rate, n = static_cast<float>(c.frame_count);
        const float at_frame = t * c.fps;
        if (at_frame < 0.0f || at_frame >= n) return false;
        const uint32_t frame = static_cast<uint32_t>(at_frame);
        const float m = flip ? -size : size;
        const float rows[3][3] = {{z[1] * m, 0.0f, z[0] * size}, {0.0f, size, 0.0f}, {-z[0] * m, 0.0f, z[1] * size}};
        for (int a = 0; a < 3; ++a) {
            for (int b = 0; b < 3; ++b) i.w[a][b] = i.p[a][b] = rows[a][b];
            i.w[a][3] = i.p[a][3] = at[a];
        }
        std::copy_n(c.extent, 3, i.hide);
        i.hide[3] = (at_frame - static_cast<float>(frame)) / c.fps;
        i.drag[0] = std::min(step * rate, t); i.drag[1] = std::clamp(size, 0.7f, 1.6f);
        const float px = gore_px(at, 1.0f) * 1080.0f / static_cast<float>(std::max(opt.height, 1u));      // of a screen 1080 lines high
        i.drag[2] = px > 1.0f ? std::min(0.70f / px, 0.028f) : 0.0f;
        const float round_ = std::clamp((t - 0.12f) / 0.22f, 0.0f, 1.0f);       // torn loose, a drop draws itself round again
        i.drag[3] = 0.020f * rate * (1.0f - 0.80f * round_ * (2.0f - round_));  // the shutter, and the tail of what is still being thrown
        i.env[0] = floor_y; i.env[1] = c.gravity * t; i.env[3] = flip ? 0.37f : 0.0f;
        i.fx[0] = std::clamp((t - 0.02f) / 0.17f, 0.0f, 1.0f);                  // how far films and threads have torn
        i.fx[2] = std::clamp((n - at_frame) / (n * 0.22f), 0.0f, 1.0f);
        gore_lists.sims.push_back({c.first_frame + frame, gore_other(i)});
        return true;
    }
    // The arcade's own blood is a card (BSPLAT: a flip-book of 64 pixels on a square up to nine units wide that turns to the camera); beside
    // modelled gore it reads as a red cloud. While this pass draws, a splash stands for every one of them: that of the blow itself, or, when
    // the tracker has none there (a hero who bleeds), one thrown from the middle of the card.
    struct GoreCard { uint32_t node = 0; float born = 0.0f, seen = 0.0f, floor_y = 0.0f; bool known = false; };
    std::vector<GoreCard> gore_cards;
    bool gore_is_card(const GuestRam& ram, const SceneObject& o, const Mesh& m) {
        return o.billboard_applied && !m.tris.empty() && m.tris[0].tex != kNoTexture && tex_traits(ram, m.tris[0].tex).fx_kind == kFxBlood;
    }
    bool gore_hides_card(const GuestRam& ram, const SceneObject& o, const Mesh& m) { return gore_gpu_on && opt.gore_level && o.billboard_applied && gore_gpu->clip("burst") && gore_is_card(ram, o, m); }
    void gore_collect_cards(const GuestRam& ram, const SceneFrame& f, const GoreFx* fx, float now, float step) {
        const SimClip* const big = gore_gpu->clip("burst"), * const small_ = gore_gpu->clip("slash");
        if (!big) return;
        std::erase_if(gore_cards, [&](const GoreCard& c) { return now < c.seen - 0.05f || now - c.seen > 0.25f; });
        for (const SceneObject& o : f.objects) {
            if (!o.billboard_applied) continue;
            const Mesh* m = geo.get(ram, o);
            if (!m || !gore_is_card(ram, o, *m)) continue;
            const float at[3] = {o.world[9], o.world[10], o.world[11]};
            auto it = std::find_if(gore_cards.begin(), gore_cards.end(), [&](const GoreCard& c) { return c.node == o.node; });
            if (it == gore_cards.end()) {
                it = gore_cards.insert(gore_cards.end(), GoreCard{o.node, now, now, at[1] - 3.0f});
                const auto here = [&](const float p[3], float born) { return std::fabs(now - born) < 0.35f && std::hypot(p[0] - at[0], p[2] - at[2]) < 3.0f && std::fabs(p[1] - at[1]) < 7.0f; };
                for (const SceneHit& h : f.gore.hits) if (h.node && here(h.pivot, h.born)) { it->known = true; it->floor_y = h.pivot[1]; }
                for (const GoreBurst& b : f.gore.bursts) it->known |= here(b.origin, b.born);
                if (fx) for (const GoreFxSheet& s : fx->sheets) it->known |= here(s.origin, s.born);
            }
            it->seen = now;
            if (it->known) continue;
            const uint32_t seed = o.node * 2654435761u ^ static_cast<uint32_t>(it->born * 60.0f);
            const float turn = gore_unit(seed, 1u) * 6.2831853f, z[2] = {std::cos(turn), std::sin(turn)};
            GoreInst i;
            gore_liquid_tint(GoreFluid::kBlood, i);
            const SimClip& c = small_ && o.radius < 3.0f ? *small_ : *big;
            gore_add_sim(i, c, at, z, std::clamp(o.radius * 0.16f, 0.40f, 0.80f), it->floor_y, now - it->born + 0.02f, step, seed & 1u);
        }
    }
    // The fan of liquid a blow throws: strands along it, tearing into drops. Simulated splashes take its place when they are there.
    void gore_add_sheet(const GoreFxSheet& s, float now, float step, bool rich) {
        const float a = now - s.born, life = s.life * 1.35f;
        if (a <= 0.0f) return;
        const float speed = std::sqrt(s.velocity[0] * s.velocity[0] + s.velocity[1] * s.velocity[1] + s.velocity[2] * s.velocity[2]);
        if (speed < 1.0e-3f || gore_px(s.origin, speed * a + s.width) < 2.0f) return;
        GoreInst inst;
        gore_liquid_tint(s.fluid, inst);
        const float flat = std::hypot(s.velocity[0], s.velocity[2]);
        const char* const names[6] = {"burst", "burst2", "slash", "through", "gush", "drop_heavy"};
        const bool thick = s.fluid == GoreFluid::kZombie || s.fluid == GoreFluid::kInsect || s.fluid == GoreFluid::kSap;       // comes in lumps and strings
        const unsigned pick = thick && (s.seed >> 5) % 3u ? 4u + (s.seed >> 7) % 2u
                            : s.spread < 0.36f ? 3u : s.velocity[1] > flat * 0.7f ? (s.seed >> 3) % 2u : (s.seed >> 3) % 3u;
        const SimClip* clip = gore_gpu->clip(names[pick]);
        if (!clip) clip = gore_gpu->clip("burst");
        if (clip) {
            const float z[2] = {flat > 1.0e-3f ? s.velocity[0] / flat : 1.0f, flat > 1.0e-3f ? s.velocity[2] / flat : 0.0f};
            gore_add_sim(inst, *clip, s.origin, z, std::clamp(s.width / 0.52f, 0.55f, 2.2f), s.floor_y, now - s.born, step, s.seed & 1u);     // (it ends by itself)
            return;
        }
        if (a >= life) return;
        const uint32_t id = gore_other(inst);
        const unsigned strands = rich ? 7u : 4u;
        constexpr unsigned N = 16;
        for (unsigned k = 0; k < strands; ++k) {
            const float side = (static_cast<float>(k) + gore_unit(s.seed, k)) / static_cast<float>(strands) * 2.0f - 1.0f, th = side * s.spread;
            const float c = std::cos(th), e = std::sin(th), gain = 0.65f + 0.6f * gore_unit(s.seed, 20u + k);
            const float vel[3] = {(s.velocity[0] * c - s.velocity[2] * e) * gain, s.velocity[1] * gain + (gore_unit(s.seed, 40u + k) - 0.4f) * speed * 0.28f, (s.velocity[0] * e + s.velocity[2] * c) * gain};
            std::array<float, 3> p[N], q[N];
            float rad[N], torn[N];
            const float phase = gore_unit(s.seed, 60u + k) * 6.28f, tear = std::clamp(a / (life * 0.55f), 0.0f, 1.0f), base = s.width * (0.030f + 0.035f * gore_unit(s.seed, 80u + k));
            for (unsigned j = 0; j < N; ++j) {
                const float u = static_cast<float>(j) / (N - 1), g = 0.35f + 0.65f * u;     // the front of the strand is the fastest
                const float pa = std::max(0.0f, a - step);
                for (int x = 0; x < 3; ++x) { p[j][x] = s.origin[x] + vel[x] * g * a; q[j][x] = s.origin[x] + vel[x] * g * pa; }
                p[j][1] = std::max(s.floor_y + 0.01f, p[j][1] - 0.5f * s.gravity * a * a); q[j][1] = std::max(s.floor_y + 0.01f, q[j][1] - 0.5f * s.gravity * pa * pa);
                const float wave = std::sin(u * 7.0f + phase) * 0.05f * s.width * tear;
                p[j][0] += wave; q[j][0] += wave;
                rad[j] = base * std::pow(std::sin(3.14159f * (0.05f + 0.90f * u)), 0.6f) * (1.0f - std::pow(a / life, 3.0f));
                torn[j] = tear;
            }
            gore_add_string(inst, id, p, q, rad, torn, N, step, s.seed + 57u * k);
        }
    }

    // ---- the pass
    void gore_gpu_draw(const GuestRam& ram, const SceneFrame& f, const SceneFrame* prev, const ViewState& v, const ViewState& pv, float xs, float ys, float cx, float cy,
                       bool fog_on, const D3D12_CPU_DESCRIPTOR_HANDLE* targets, const D3D12_CPU_DESCRIPTOR_HANDLE& dsv) {
        if (!gore_gpu_on) return;
        const auto t0 = std::chrono::steady_clock::now();
        const float now = f.state.game_time;
        const float step = prev ? std::clamp(now - prev->state.game_time, 0.0f, 0.1f) : 0.0f;
        GoreCam& c = gore_cam;
        rows_from(v.view_matrix, c.v);
        c.xs = xs; c.ys = ys; c.cx = cx; c.cy = cy; c.near_z = v.near_z > 0.0f ? v.near_z : 1.0f;
        c.x0 = pane_on ? pane_win[0] * game_w : 0.0f; c.x1 = pane_on ? pane_win[2] * game_w : game_w;
        c.y0 = pane_on ? (1.0f - pane_win[3]) * 384.0f : 0.0f; c.y1 = pane_on ? (1.0f - pane_win[1]) * 384.0f : 384.0f;
        c.px = static_cast<float>(opt.width) / game_w;
        for (int k = 0; k < 3; ++k) c.eye[k] = v.cam_matrix[9 + k];
        const bool liquid = opt.gore_level != 0;
        const GoreFx* gfx = liquid ? gore_fx_begin(f, v) : nullptr;
        gore_collect_solids(f, now, step);
        blast_collect_debris(now, step);
        gore_collect_caps();
        gore_collect_wounds(ram, f, now);
        if (liquid && gore_gpu->has_splats()) gore_collect_stains(ram, f, gfx, now);
        if (liquid) { gore_collect_air(f, gfx, now, step); gore_collect_hit_sprays(f, now, step); gore_collect_cards(ram, f, gfx, now, step); }
        GoreLists& l = gore_lists;
        if (l.solids.empty() && l.drops.empty() && l.globs.empty() && l.others.empty() && l.splats.empty()) return;

        GoreConstants k;
        rows_from(v.view_matrix, k.wv); rows_from(pv.view_matrix, k.pwv); rows_from(v.cam_matrix, k.vw);
        const bool own_mirror = !rt_frame || opt.rt_reflections <= 0;
        k.time[0] = now; k.time[1] = step; k.time[2] = fog_on ? 1.0f : 0.0f; k.time[3] = relight_.on() && relight::lit_as_play(f.state.game_state) ? 1.0f : 0.0f;
        k.px[0] = xs * c.px; k.px[1] = std::fabs(ys) * static_cast<float>(opt.height) / 384.0f; k.px[2] = static_cast<float>(opt.height) / 1080.0f; k.px[3] = own_mirror ? 1.0f : 0.0f;
        k.liquid[0] = 0.018f; k.liquid[1] = 1.0f; k.liquid[2] = rt_frame ? 0.0f : 1.0f;
        gore_gpu->begin(cmd.get(), ctx_index, k, fx->cb_frame->GetGPUVirtualAddress());
        gore_gpu->record_uploads(cmd.get(), [&](ID3D12Resource* r) { Com<ID3D12Resource> keep; *keep.put() = r; fx->pending_uploads.push_back(std::move(keep)); });

        // instances: the solids sorted by part, then the drops, then what tubes, splashes and stumps refer to
        std::sort(l.order.begin(), l.order.end());
        const uint32_t n_solid = static_cast<uint32_t>(l.solids.size()), n_drop = static_cast<uint32_t>(l.drops.size()), n_glob = static_cast<uint32_t>(l.globs.size());
        const uint32_t base_other = n_solid + n_drop + n_glob;
        D3D12_GPU_VIRTUAL_ADDRESS insts = 0;
        const uint32_t total = base_other + static_cast<uint32_t>(l.others.size());
        if (GoreInst* dst = total ? static_cast<GoreInst*>(gore_gpu->alloc(total * sizeof(GoreInst), insts)) : nullptr) {
            for (uint32_t i = 0; i < n_solid; ++i) dst[i] = l.solids[l.order[i].second];
            if (n_drop) std::memcpy(dst + n_solid, l.drops.data(), n_drop * sizeof(GoreInst));
            if (n_glob) std::memcpy(dst + n_solid + n_drop, l.globs.data(), n_glob * sizeof(GoreInst));
            if (!l.others.empty()) std::memcpy(dst + base_other, l.others.data(), l.others.size() * sizeof(GoreInst));
        } else if (total) return;
        for (uint32_t i = 0; i < n_solid;) {
            uint32_t j = i + 1;
            while (j < n_solid && l.order[j].first == l.order[i].first) ++j;
            const uint32_t id = l.order[i].first;
            l.batches.push_back({static_cast<uint8_t>(id >> 20), static_cast<uint8_t>(id & 15u), static_cast<uint16_t>(id >> 4 & 0xFFFFu), i, j - i});
            i = j;
        }
        for (GoreSeg& s : l.bowels) s.inst += base_other;
        for (GoreSeg& s : l.jets) s.inst += base_other;
        for (auto& s : l.sims) s.inst += base_other;
        for (auto& s : l.caps) s.inst += base_other;
        const uint32_t n_bowel = static_cast<uint32_t>(l.bowels.size()), n_jet = static_cast<uint32_t>(l.jets.size());
        l.bowels.insert(l.bowels.end(), l.jets.begin(), l.jets.end());
        const D3D12_GPU_VIRTUAL_ADDRESS nodes = gore_gpu->write(l.nodes.data(), l.nodes.size() * sizeof(GoreNode));
        const D3D12_GPU_VIRTUAL_ADDRESS segs = nodes ? gore_gpu->write(l.bowels.data(), l.bowels.size() * sizeof(GoreSeg)) : 0;
        const D3D12_GPU_VIRTUAL_ADDRESS splats = gore_gpu->write(l.splats.data(), l.splats.size() * sizeof(GoreSplat));

        // liquid on the level first: what lies in it is drawn over it
        D3D12_RECT rect;
        if (splats && gore_splat_rect(rect)) {
            const D3D12_RESOURCE_STATES sr = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, rtv_ = D3D12_RESOURCE_STATE_RENDER_TARGET;
            copy_destination_for_read(32);
            D3D12_RESOURCE_BARRIER b[2] = {transition(depth.get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, sr), {}};
            if (rt_frame) b[1] = transition(albedo.get(), rtv_, sr);
            cmd->OMSetRenderTargets(0, nullptr, FALSE, nullptr);
            cmd->ResourceBarrier(rt_frame ? 2 : 1, b);
            gore_gpu->bind(insts, nodes, segs, splats);
            cmd->RSSetScissorRects(1, &rect);
            gore_gpu->accumulate(0, static_cast<uint32_t>(l.splats.size()), rect);
            const D3D12_CPU_DESCRIPTOR_HANDLE out[3] = {rtv(0), rtv(6), rtv(8)};
            cmd->OMSetRenderTargets(rt_frame ? 3 : 1, out, FALSE, nullptr);
            gore_gpu->resolve(rt_frame);
            if (rt_frame) {
                b[1] = transition(albedo.get(), sr, rtv_);
                cmd->ResourceBarrier(1, &b[1]);
                const D3D12_CPU_DESCRIPTOR_HANDLE a = rtv(7);
                cmd->OMSetRenderTargets(1, &a, FALSE, nullptr);
                gore_gpu->resolve_albedo();
            }
            b[0] = transition(depth.get(), sr, D3D12_RESOURCE_STATE_DEPTH_WRITE);
            cmd->ResourceBarrier(1, b);
        } else gore_gpu->bind(insts, nodes, segs, splats);
        set_scissor(true, v);
        cmd->OMSetRenderTargets(n_targets, targets, FALSE, &dsv);
        gore_gpu->draw_kits(l.batches, rt_frame);
        gore_gpu->draw_caps(l.caps, rt_frame);
        if (segs) { gore_gpu->draw_bowels(0, n_bowel, rt_frame); gore_gpu->draw_jets(n_bowel, n_jet, rt_frame); }
        gore_gpu->draw_drops(n_solid, n_drop, false, rt_frame);
        gore_gpu->draw_drops(n_solid + n_drop, n_glob, true, rt_frame);
        gore_gpu->draw_sims(l.sims, rt_frame);
        fx_restore_main(targets, dsv);
        soft_depth_dirty = true;
        static const bool perf = std::getenv("GDL_GORE_PERF") != nullptr;
        if (perf) {
            static uint32_t n = 0;
            if ((++n % 30u) == 0u)
                std::fprintf(stderr, "GORE GPU: %.3f ms | solids %u in %zu batches | drops %u | bowel %u jet %u segments | stains %zu | ring %u KB\n",
                             std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(), n_solid, l.batches.size(), n_drop + n_glob, n_bowel, n_jet,
                             l.splats.size(), gore_gpu->ring_used() >> 10);
        }
    }
    // Screen rectangle of all stains, inside the shown window; false when there is none.
    bool gore_splat_rect(D3D12_RECT& r) const {
        const GoreCam& c = gore_cam;
        float x0 = 1.0e9f, x1 = -1.0e9f, y0 = 1.0e9f, y1 = -1.0e9f;
        for (const GoreSplat& s : gore_lists.splats) {
            const float reach = std::sqrt(s.ax[3] * s.ax[3] + s.az[3] * s.az[3]) + std::max(s.c[3], s.ay[3]);
            const auto row = [&](int k) { return c.v[k][0] * s.c[0] + c.v[k][1] * s.c[1] + c.v[k][2] * s.c[2] + c.v[k][3]; };
            const float z = row(2);
            if (z - reach < c.near_z) { x0 = y0 = -1.0e9f; x1 = y1 = 1.0e9f; break; }
            const float k = 1.0f / (z - reach), sx = row(0) / z * c.xs + c.cx, sy = row(1) / z * c.ys + c.cy, rx = reach * k * c.xs, ry = reach * k * std::fabs(c.ys);
            x0 = std::min(x0, sx - rx); x1 = std::max(x1, sx + rx); y0 = std::min(y0, sy - ry); y1 = std::max(y1, sy + ry);
        }
        x0 = std::max(x0, c.x0); x1 = std::min(x1, c.x1); y0 = std::max(y0, c.y0); y1 = std::min(y1, c.y1);
        if (!(x1 > x0) || !(y1 > y0)) return false;
        const float ky = static_cast<float>(opt.height) / 384.0f;
        r.left = std::max<LONG>(0, static_cast<LONG>(x0 * c.px) - 2); r.right = std::min<LONG>(static_cast<LONG>(opt.width), static_cast<LONG>(x1 * c.px) + 3);
        r.top = std::max<LONG>(0, static_cast<LONG>((384.0f - y1) * ky) - 2); r.bottom = std::min<LONG>(static_cast<LONG>(opt.height), static_cast<LONG>((384.0f - y0) * ky) + 3);
        return r.right > r.left && r.bottom > r.top;
    }
