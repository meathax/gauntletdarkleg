// Member definitions of SceneRenderer::Impl (included inside the struct): ray-traced volumetric fog and contact
// shadows (runtime/gpu/rt/rt_volume.h, docs/raytracing.md, "Volumetric fog and contact shadows").
//   rt_volume_apply(): with ray tracing on, right after the lighting of the frame: froxel fog and ray-traced contact term.
//   contact_screen_space(): without ray tracing (or when it is unavailable), the depth-buffer contact term.
// Both create their GPU objects on first use; a failure switches the feature off with one message.

    std::unique_ptr<gdl::rt::RtVolume> rtvol;
    bool rtvol_failed = false;
    gdl::rt::VolumeTimings vol_timings;

    // ---- living fog (GDL_SCENE_LIVING_FOG, docs/NEXTGEN_OPTIONS_fog.md; scene_fog_flow.h, runtime/gpu/rt/rt_fog.hlsl)
    bool living_fog_failed = false;
    float fog_last_time = -1.0f;                                                                            // game time of the last frame the fog ran
    float fog_eye[3] = {}, fog_fwd[3] = {0, 0, 1};                                                          // camera of that frame (world): a jump restarts the fog
    bool fog_eye_known = false;
    float fog_focus = -1.0f;                                                                                // art pass 3: view depth of the scene's focus, smoothed (the median object depth jumps)
    FogLightTracker fog_lights;                                                                            // blasts and projectile wakes from the dynamic lights
    bool fog_cut = true;                                                                                   // smoke pass: this frame starts afresh
    FogSmoke fog_smoke;                                                                                    // smoke pass: puffs left by explosions and burning impacts
    std::unordered_map<uint32_t, std::vector<uint8_t>> fog_names;                                           // per model: FogSourceKind of each texture
    std::unordered_map<const Mesh*, std::vector<std::pair<uint8_t, std::array<float, 3>>>> fog_mesh_sources;  // per mesh: its source batches (object space)
    void living_fog_forget() { fog_names.clear(); fog_mesh_sources.clear(); }                               // level change: texture ids are reused
    int living_fog_level() const { return (living_fog_failed || opt.exact565) ? 0 : std::clamp(opt.living_fog, 0, 2); }
    // gameplay only: menus, the hub and the title keep their authored look
    // art pass: also the level-start frame (0x400B), which the lighting already draws as play: the fog switched on one frame late (a pop)
    bool living_fog_frame(const SceneFrame& f) const { return living_fog_level() > 0 && opt.three_d && relight::lit_as_play(f.state.game_state); }
    // grid of the living fog: volumetric_lighting when it is set, else Low for standard and Medium for high
    int living_fog_tier() const {
        int t = std::max(std::clamp(opt.rt_volumetrics, 0, 3), living_fog_level() >= 2 ? 2 : 1);
        if (opt.adaptive_quality && adaptive_scale_ < 0.5f) t = std::min(t, 1);
        else if (opt.adaptive_quality && adaptive_scale_ < 0.8f) t = std::min(t, 2);
        return t;
    }

    bool ensure_volume() {
        if (rtvol) return true;
        if (rtvol_failed) return false;
        try {
            // (living fog without ray-traced lighting: no ray-query pipelines, so it also runs on a device without ray tracing)
            rtvol = std::make_unique<gdl::rt::RtVolume>(device.get(), srv_heap.get(), kSrvVol, opt.width, opt.height, rt != nullptr || living_fog_level() == 0);
        } catch (const std::exception& e) {
            std::fprintf(stderr, "scene renderer: volumetric fog / contact shadows not available: %s\n", e.what());
            rtvol_failed = true;
            return false;
        }
        return true;
    }

    // tiers actually in use this frame (the adaptive quality mode lowers them like it lowers the lighting)
    int volume_tier() const {
        int t = std::clamp(opt.rt_volumetrics, 0, 3);
        if (opt.adaptive_quality && adaptive_scale_ < 0.5f) t = std::min(t, 1);
        else if (opt.adaptive_quality && adaptive_scale_ < 0.8f) t = std::min(t, 2);
        return t;
    }
    int contact_tier() const {
        int t = std::clamp(opt.contact_shadows, 0, 2);
        if (opt.adaptive_quality && adaptive_scale_ < 0.5f) t = std::min(t, 1);
        return t;
    }

    // inverse of a world->view matrix (3x3 general inverse; rows of (xyz | translation))
    static void inverse_rows(const Mat34& m, float out[3][4]) {
        float a[3][3], t[3] = {m[9], m[10], m[11]};
        for (int r = 0; r < 3; ++r) for (int c = 0; c < 3; ++c) a[r][c] = m[c * 3 + r];
        const float det = a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1]) - a[0][1] * (a[1][0] * a[2][2] - a[1][2] * a[2][0]) +
                          a[0][2] * (a[1][0] * a[2][1] - a[1][1] * a[2][0]);
        const float id = std::fabs(det) > 1e-12f ? 1.0f / det : 0.0f;
        float i3[3][3] = {
            {(a[1][1] * a[2][2] - a[1][2] * a[2][1]) * id, (a[0][2] * a[2][1] - a[0][1] * a[2][2]) * id, (a[0][1] * a[1][2] - a[0][2] * a[1][1]) * id},
            {(a[1][2] * a[2][0] - a[1][0] * a[2][2]) * id, (a[0][0] * a[2][2] - a[0][2] * a[2][0]) * id, (a[0][2] * a[1][0] - a[0][0] * a[1][2]) * id},
            {(a[1][0] * a[2][1] - a[1][1] * a[2][0]) * id, (a[0][1] * a[2][0] - a[0][0] * a[2][1]) * id, (a[0][0] * a[1][1] - a[0][1] * a[1][0]) * id}};
        for (int r = 0; r < 3; ++r) {
            for (int c = 0; c < 3; ++c) out[r][c] = i3[r][c];
            out[r][3] = -(i3[r][0] * t[0] + i3[r][1] * t[1] + i3[r][2] * t[2]);
        }
    }

    // fields that do not come from the ray-tracing parameters: authored fog, realm, floor, time, view matrices
    void volume_extras(gdl::rt::VolumeParams& q, const GuestRam& ram, const SceneFrame& f, const SceneFrame* prev, const ViewState& v) {
        const FrameState& st = f.state;
        const ViewState& pv = prev ? prev->view : f.view;
        float fog[4];
        argb_to_rgba(st.fog_colour, fog);
        for (int k = 0; k < 3; ++k) q.fog_rgb[k] = fog[k];
        q.fog_on = opt.fog && st.fog_on;
        std::memcpy(q.fog_table, st.fog_table, 64);
        if (draw_mode > 0) {                                // draw distance: the same pushed-out table as the surfaces
            float t[64];
            remap_fog_table(st.fog_table, t, draw_mode);
            for (int k = 0; k < 64; ++k) q.fog_table[k] = static_cast<uint8_t>(std::clamp(t[k] + 0.5f, 0.0f, 255.0f));
        }
        // realm and floor come from the gore tracker when it runs; else straight from the game's state (realm id, active players)
        q.realm = f.gore.realm;
        q.has_floor = f.gore.has_floor;
        q.floor_y = f.gore.floor_y;
        if (st.game_state == 0x400fu || (st.game_state == 0x400bu && living_fog_frame(f))) {   // art pass: the fog's level-start frame too
            if (q.realm < 0) { const uint32_t realm = ram.u32(0x8021CE90u); q.realm = realm <= 255 ? static_cast<int>(realm) : -1; }
            if (!q.has_floor) {
                float sum = 0.0f; unsigned n = 0;
                for (unsigned i = 0; i < 4; ++i) {
                    const uint32_t player = 0x8021E3F0u + i * 0x964u;
                    const float y = ram.f32(player + 0x38u);
                    if (ram.u32(player + 0xC8u) == 1 && std::isfinite(y)) { sum += y; ++n; }
                }
                if (n) { q.floor_y = sum / n; q.has_floor = true; }
            }
        }
        {   // reference depth: median view depth of the drawn objects
            std::vector<float> zs;
            for (const SceneObject& o : f.objects) { const float z = o.model_view[11]; if (z > 1.0f && z < 5000.0f) zs.push_back(z); }
            if (!zs.empty()) { std::nth_element(zs.begin(), zs.begin() + zs.size() / 2, zs.end()); q.ref_depth = zs[zs.size() / 2]; }
        }
        q.time = st.game_time;
        q.viewp_prev[0] = pv.xscale; q.viewp_prev[1] = pv.yscale; q.viewp_prev[2] = pv.xcenter + wide_dx; q.viewp_prev[3] = pv.ycenter;
        float inv[3][4], pr[3][4];
        inverse_rows(v.view_matrix, inv);
        rows_from(pv.view_matrix, pr);
        for (int r = 0; r < 3; ++r) {
            for (int c = 0; c < 4; ++c) q.view_to_world[r * 4 + c] = inv[r][c];
            for (int c = 0; c < 3; ++c) q.cur_to_prev[r * 4 + c] = pr[r][0] * inv[0][c] + pr[r][1] * inv[1][c] + pr[r][2] * inv[2][c];
            q.cur_to_prev[r * 4 + 3] = pr[r][0] * inv[0][3] + pr[r][1] * inv[1][3] + pr[r][2] * inv[2][3] + pr[r][3];
        }
    }

    // After RtLighting::execute: the colour target is bound, depth / motion / G-buffer / albedo / material are readable.
    void rt_volume_apply(const GuestRam& ram, const SceneFrame& f, const SceneFrame* prev, const ViewState& v, const gdl::rt::Params& p) {
        const bool living = living_fog_frame(f);                 // living fog takes the place of the volume part
        const int vt = living ? 0 : volume_tier(), ct = contact_tier();
        if (vt <= 0 && ct <= 0 && !living) return;
        if (!ensure_volume()) return;
        gdl::rt::VolumeParams q;
        q.volume = vt; q.contact = ct; q.debug = opt.rt_debug;
        q.width = p.width; q.height = p.height;
        std::memcpy(q.window, p.window, sizeof q.window);
        std::memcpy(q.viewp, p.viewp, sizeof q.viewp);
        std::memcpy(q.screen, p.screen, sizeof q.screen);
        std::memcpy(q.jitter, p.jitter, sizeof q.jitter);
        std::memcpy(q.prev_jitter, p.prev_jitter, sizeof q.prev_jitter);
        std::memcpy(q.light_vec, p.light_vec, sizeof q.light_vec);
        q.light_intensity = p.light_intensity;
        std::memcpy(q.shade, p.shade, sizeof q.shade);
        std::memcpy(q.view_rot, p.view_rot, sizeof q.view_rot);
        std::memcpy(q.cam_y_world, p.cam_y_world, sizeof q.cam_y_world);
        q.scene_scale = p.scene_scale;
        q.light_count = std::min<uint32_t>(p.light_count, 24);
        for (uint32_t i = 0; i < q.light_count; ++i) q.lights[i] = p.lights[i];
        q.history_valid = p.history_valid;
        q.srv_depth = p.srv_depth; q.srv_gbuf = p.srv_gbuf; q.srv_albedo = p.srv_albedo; q.srv_motion = p.srv_motion; q.srv_material = p.srv_material;
        volume_extras(q, ram, f, prev, v);
        gdl::rt::VolumeScene s;
        s.tlas = rt->tlas_address(); s.geos = rt->geo_address(); s.vb = vb_static->GetGPUVirtualAddress(); s.ib = ib_static->GetGPUVirtualAddress();
        rtvol->execute(cmd.get(), q, s, queue.get());
        vol_timings = rtvol->timings();
        if (living) living_fog_run(q, ram, f, prev, v, &s, colour.get(), 1);
    }

    // ---- living fog: what the frame feeds it, then the passes (after the contact term, on the lit picture)
    uint8_t fog_name_kind(const GuestRam& ram, uint32_t tid) {
        if (!tsrc || tid == kNoTexture) return 0;
        auto [it, added] = fog_names.try_emplace(tid >> 16);
        if (added) {
            // diagnostic (tools only): GDL_SCENE_FOG_NAMES=FILE appends "class name" for every texture name seen, to find what smokes and steams
            static const std::string log_path = [] { const char* e = std::getenv("GDL_SCENE_FOG_NAMES"); return e ? std::string(e) : std::string(); }();
            FILE* log = log_path.empty() ? nullptr : std::fopen(log_path.c_str(), "ab");
            for (const auto& name : tsrc->texture_names(ram, tid >> 16)) {
                it->second.push_back(static_cast<uint8_t>(fog_source_kind(name)));
                if (log) std::fprintf(log, "%u %s\n", static_cast<unsigned>(it->second.back()), name.c_str());
            }
            if (log) std::fclose(log);
        }
        const size_t index = tid & 0xffff;
        return index < it->second.size() ? it->second[index] : uint8_t{0};
    }
    // art pass 2: flame cards of the frame (world position, radius): lights that sit on one glow less in the fog (FogLook::glow_card)
    std::vector<std::array<float, 4>> fog_cards;
    void living_fog_card(FogSourceKind kind, const float pos[3], float radius) {
        if (kind == FogSourceKind::Fire && fog_cards.size() < 256) fog_cards.push_back({pos[0], pos[1], pos[2], radius});
    }
    // Lights of the frame that sit on glowing art get a glow scale in direction_kind[0] (rt_fog.hlsl reads it for point lights;
    // 0 = full glow): a flame card (torch, lantern, candle: FogLook::glow_card) or another small drawn object whose own art glows
    // (a pixie, a hand glow, a spell's card: FogLook::glow_art). Their art and the exposure's bloom already draw the halo over the
    // fog. Light positions are view space; the cards are world space.
    std::vector<std::array<float, 4>> fog_art_points;
    std::vector<std::array<float, 4>> fog_clears;     // smoke pass: characters, enemies and pickups of the frame (world position, radius)
    void living_fog_mark_cards(const GuestRam& ram, const SceneFrame& f, gdl::rt::VolumeParams& q, float card_scale, float art_scale) {
        fog_art_points.clear();
        for (auto index : f.draw_order) {                                       // batch centres of small drawn objects (view space)
            const SceneObject& o = f.objects[index];
            if (!(o.radius > 0.0f && o.radius <= 4.0f)) continue;
            const Mesh* mesh = geo.get(ram, o);
            if (!mesh || mesh->tris.empty()) continue;
            for (const Batch& batch : gpu_mesh(ram, *mesh).batches) {
                if (fog_art_points.size() >= 512) break;
                float pv[3];
                mat_xform(o.model_view, batch.center, pv);
                fog_art_points.push_back({pv[0], pv[1], pv[2], o.radius});
            }
        }
        for (uint32_t i = 0; i < q.light_count; ++i) {
            auto& l = q.lights[i];
            if (l.direction_kind[3] > 0.5f) continue;                          // directional
            l.direction_kind[0] = l.direction_kind[1] = l.direction_kind[2] = 0.0f;
            float w[3];
            for (int r = 0; r < 3; ++r)
                w[r] = q.view_to_world[r * 4] * l.position_range[0] + q.view_to_world[r * 4 + 1] * l.position_range[1] +
                       q.view_to_world[r * 4 + 2] * l.position_range[2] + q.view_to_world[r * 4 + 3];
            for (const auto& c : fog_cards) {
                const float dx = w[0] - c[0], dy = w[1] - c[1], dz = w[2] - c[2], tol = std::max(0.7f * c[3], 1.5f);
                if (dx * dx + dy * dy + dz * dz <= tol * tol) { l.direction_kind[0] = std::clamp(card_scale, 0.001f, 1.0f); break; }
            }
            if (l.direction_kind[0] > 0.0f) continue;
            for (const auto& c : fog_art_points) {
                const float dx = l.position_range[0] - c[0], dy = l.position_range[1] - c[1], dz = l.position_range[2] - c[2];
                const float tol = std::max(0.4f * c[3], 0.6f);
                if (dx * dx + dy * dy + dz * dz <= tol * tol) { l.direction_kind[0] = std::clamp(art_scale, 0.001f, 1.0f); break; }
            }
            if (l.direction_kind[0] > 0.0f) continue;
            // smoke pass (transparent-effects audit, dream-j1): a light that sits on a character, an enemy or a pickup (its clear
            // zone) glows at 0.3: its glow in the air laid a beige veil over the booth's vendor and the dark round it
            for (const auto& c : fog_clears) {
                const float dx = w[0] - c[0], dy = w[1] - c[1], dz = w[2] - c[2], tol = std::max(c[3], 1.5f);
                if (dx * dx + dy * dy + dz * dz <= tol * tol) { l.direction_kind[0] = 0.3f; break; }
            }
        }
    }
    void living_fog_sources(const GuestRam& ram, const SceneFrame& f, const float focus[3], float strength, gdl::rt::FogParams& fp) {
        FogSourceList list;
        fog_cards.clear();
        fog_clears.clear();
        if (fog_mesh_sources.size() > 8192) fog_mesh_sources.clear();
        for (auto index : f.draw_order) {
            const SceneObject& o = f.objects[index];
            const Mesh* mesh = geo.get(ram, o);
            if (!mesh || mesh->tris.empty()) continue;
            // smoke pass: characters, enemies and pickups (any object of a model other than the level's world, model 9) keep
            // the ground layer clear round them
            if ((o.obj_id >> 16) != 9u && o.radius > 0.5f && o.radius < 3.5f && !o.in_alpha_subtree && !o.tex_override) {
                const float pos[3] = {o.world[9], o.world[10], o.world[11]};
                list.add_clear(pos, std::clamp(o.radius * 1.3f, 1.2f, 3.5f));
                if (fog_clears.size() < 128) fog_clears.push_back({pos[0], pos[1], pos[2], std::clamp(o.radius * 1.3f, 1.2f, 3.5f)});
            }
            if (o.tex_override)                                  // an animated card (a flame flipbook)
                if (const uint8_t kind = fog_name_kind(ram, o.tex_override)) {
                    const float pos[3] = {o.world[9], o.world[10], o.world[11]};
                    list.add(static_cast<FogSourceKind>(kind), pos, std::clamp(o.radius * 0.7f, 1.5f, 9.0f));
                    living_fog_card(static_cast<FogSourceKind>(kind), pos, o.radius);
                }
            auto it = fog_mesh_sources.find(mesh);
            if (it == fog_mesh_sources.end()) {
                std::vector<std::pair<uint8_t, std::array<float, 3>>> found;
                for (const Batch& batch : gpu_mesh(ram, *mesh).batches)
                    if (const uint8_t kind = fog_name_kind(ram, batch.tex)) found.push_back({kind, {batch.center[0], batch.center[1], batch.center[2]}});
                it = fog_mesh_sources.emplace(mesh, std::move(found)).first;
            }
            for (const auto& src : it->second) {
                float pos[3];
                mat_xform(o.world, src.second.data(), pos);
                list.add(static_cast<FogSourceKind>(src.first), pos, std::clamp(o.radius * 0.7f, 1.5f, 9.0f));
                living_fog_card(static_cast<FogSourceKind>(src.first), pos, std::min(o.radius, 6.0f));
            }
        }
        // flames and steam drawn as sprites, flat polygons or particle systems
        for (const auto& sprite : f.sprites)
            if (sprite.blit.address) {
                const auto kind = static_cast<FogSourceKind>(fog_name_kind(ram, sprite.blit.tex));
                list.add(kind, sprite.world_pos, 2.0f);
                living_fog_card(kind, sprite.world_pos, 2.0f);
            }
        for (const auto& poly : f.polys) {
            if (poly.hidden || poly.count < 3 || poly.first_vertex > f.poly_vertices.size() || size_t(poly.count) > f.poly_vertices.size() - poly.first_vertex) continue;
            const uint8_t kind = fog_name_kind(ram, poly.tex);
            if (!kind) continue;
            float centre[3] = {};
            for (int i = 0; i < poly.count; ++i) for (int k = 0; k < 3; ++k) centre[k] += f.poly_vertices[poly.first_vertex + i].pos[k] / poly.count;
            list.add(static_cast<FogSourceKind>(kind), centre, 2.5f);
        }
        for (const auto& system : f.psys) {
            if (system.evaluator == 255 || !system.particle_count || system.first_particle >= f.particles.size()) continue;
            const uint8_t kind = fog_name_kind(ram, record_tid(ram, system.texture_record, f.state.model_count));
            if (kind) list.add(static_cast<FogSourceKind>(kind), f.particles[system.first_particle].pos, 2.5f);
        }
        for (const auto& gen : f.gore.generators) list.add(FogSourceKind::Grave, gen.position, std::clamp(gen.radius * 1.6f, 1.5f, 5.0f));   // what creatures crawl out of
        list.finish(focus, strength, fp);
        // smoke pass: puffs of smoke from the explosions drawn this frame and the fire-coloured flares of the lights
        fog_smoke.update(fp.time, fp.dt, fog_cut, fp.wind, fp.look.wind_speed, fp.look.plume, list.bursts(), fog_lights.flares(), fp);
    }
    void living_fog_run(gdl::rt::VolumeParams& q, const GuestRam& ram, const SceneFrame& f, const SceneFrame* prev, const ViewState& v,
                        const gdl::rt::VolumeScene* scene, ID3D12Resource* picture, uint32_t samples) {
        (void)v;
        static const int debug_env = std::getenv("GDL_SCENE_FOG_DEBUG") ? std::atoi(std::getenv("GDL_SCENE_FOG_DEBUG")) : 0;
        gdl::rt::FogParams fp;
        fp.level = living_fog_level();
        fp.mood_light = relight_values.fog;       // 1 under the arcade mood; dark: 0.35..0.85 by realm (scene_relight.h)
        fp.debug = (opt.rt_debug >= 20 && opt.rt_debug <= 25) ? opt.rt_debug : debug_env;
        {   // diagnostic launch switch (tools only, art pass 2): GDL_SCENE_FOG_ABLATE=bits switches single terms of the fog off (rt_volume.h FogParams::ablate)
            static const int ablate = std::getenv("GDL_SCENE_FOG_ABLATE") ? std::atoi(std::getenv("GDL_SCENE_FOG_ABLATE")) : 0;
            fp.ablate = ablate;
        }
        q.volume = living_fog_tier(); q.contact = 0; q.debug = 0;
        {   // per-realm look, then per level (art pass): the level id 0x8021CBE8 = realm << 8 | level, during gameplay
            const uint32_t id = ram.u32(0x8021CBE8u);
            fp.look = gdl::rt::fog_look(q.realm, (q.realm >= 0 && (id >> 8) == static_cast<uint32_t>(q.realm)) ? static_cast<int>(id & 255u) : -1);
        }
        {   // diagnostic launch switch for the art pass, read once: GDL_SCENE_FOG_TUNE=ground,height,cap,wisp,air,ambient (factors, 1 = as authored)
            // art pass 2 adds glow_core,glow_gain,glow_hole,pale_dark,glow_air,glow_ground,glow_rel (factors)
            static const std::array<float, 13> tune = [] {
                std::array<float, 13> k{1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1};
                if (const char* e = std::getenv("GDL_SCENE_FOG_TUNE"))
                    std::sscanf(e, "%f,%f,%f,%f,%f,%f,%f,%f,%f,%f,%f,%f,%f", &k[0], &k[1], &k[2], &k[3], &k[4], &k[5], &k[6], &k[7], &k[8], &k[9], &k[10], &k[11], &k[12]);
                return k;
            }();
            fp.look.glow_rel *= tune[12];
            fp.look.ground *= tune[0]; fp.look.ground_height *= tune[1]; fp.look.ground_cap = std::min(fp.look.ground_cap * tune[2], 0.9f);
            fp.look.wisp = std::min(fp.look.wisp * tune[3], 1.0f); fp.look.air *= tune[4]; fp.look.ambient *= tune[5];
            fp.look.glow_core *= tune[6]; fp.look.glow_gain *= tune[7]; fp.look.glow_hole *= tune[8]; fp.look.pale_dark *= tune[9];
            fp.look.glow_air *= tune[10]; fp.look.glow_ground *= tune[11];
        }
        if (const char* e = std::getenv("GDL_SCENE_FOG_SET")) {   // diagnostic launch switch (tools only, art pass 3): name=value,... sets look values
            gdl::rt::FogLook& l = fp.look;
            const std::pair<const char*, float*> keys[] = {
                {"day_pale", &l.day_pale}, {"day_near", &l.day_near}, {"haze", &l.haze}, {"air_floor", &l.air_floor}, {"air_cap", &l.air_cap},
                {"cloud", &l.cloud}, {"cloud_level", &l.cloud_level}, {"cloud_below", &l.cloud_below}, {"cloud_above", &l.cloud_above},
                {"cloud_upper", &l.cloud_upper}, {"cloud_cover", &l.cloud_cover}, {"cloud_size", &l.cloud_size}, {"ambient", &l.ambient}, {"pale_dark", &l.pale_dark}, {"air", &l.air},
                {"air_pale", &l.air_pale}, {"air_max", &l.air_max}, {"air_height", &l.air_height}, {"air_contrast", &l.air_contrast},
                {"cover", &l.cover}, {"ground", &l.ground}, {"cap", &l.ground_cap}, {"height", &l.ground_height}, {"wisp", &l.wisp},
                {"wind", &l.wind_speed}, {"graze", &l.graze}, {"pool_raise", &l.pool_raise}, {"glow_nort", &l.glow_nort}, {"cloud_far", &l.cloud_far}, {"plume", &l.plume}};
            for (const char* p = e; *p;) {
                const char* eq = std::strchr(p, '=');
                if (!eq) break;
                for (const auto& [name, dst] : keys)
                    if (std::strlen(name) == static_cast<size_t>(eq - p) && std::strncmp(p, name, eq - p) == 0) *dst = std::strtof(eq + 1, nullptr);
                const char* comma = std::strchr(eq, ',');
                p = comma ? comma + 1 : eq + std::strlen(eq);
            }
        }
        const float t = f.state.game_time;
        // the fog did not run for a while (a menu, the hub, a pause in another state): what it remembers is from another moment
        if (fog_last_time >= 0.0f && (t < fog_last_time || t - fog_last_time > 0.25f)) q.history_valid = false;
        fog_last_time = t;
        {   // a camera jump the driver did not call a cut (a teleport, a cut inside a level): start afresh, as on a cut
            const float eye[3] = {q.view_to_world[3], q.view_to_world[7], q.view_to_world[11]};
            const float fwd[3] = {q.view_to_world[2], q.view_to_world[6], q.view_to_world[10]};
            const float reach = std::clamp(q.ref_depth > 0.0f ? q.ref_depth : 60.0f, 30.0f, 800.0f);
            const float dx = eye[0] - fog_eye[0], dy = eye[1] - fog_eye[1], dz = eye[2] - fog_eye[2];
            const float turn = fwd[0] * fog_fwd[0] + fwd[1] * fog_fwd[1] + fwd[2] * fog_fwd[2];
            if (fog_eye_known && (dx * dx + dy * dy + dz * dz > 0.25f * reach * reach || turn < 0.85f)) q.history_valid = false;
            std::copy_n(eye, 3, fog_eye); std::copy_n(fwd, 3, fog_fwd);
            fog_eye_known = true;
        }
        fp.time = t;
        fp.dt = prev ? std::clamp(t - prev->state.game_time, 0.0f, 0.1f) : 0.0f;
        SceneWind& wind = scene_wind();                          // the shared wind: this realm's
        wind.dir[0] = std::cos(fp.look.wind_angle); wind.dir[1] = std::sin(fp.look.wind_angle); wind.speed = fp.look.wind_speed;
        fp.wind[0] = wind.dir[0]; fp.wind[1] = wind.dir[1];
        fp.wind_travel = fog_wind_travel(t, wind.speed);
        fog_gather_actors(f, prev, fp.dt, q.floor_y, q.has_floor, fp);
        {   // diagnostic launch switch (tools only): GDL_SCENE_FOG_WAKE=factor scales the wake of the actors (0 = none), for A/B shots
            static const float wake = std::getenv("GDL_SCENE_FOG_WAKE") ? static_cast<float>(std::atof(std::getenv("GDL_SCENE_FOG_WAKE"))) : 1.0f;
            if (wake != 1.0f) for (uint32_t i = 0; i < fp.actor_count; ++i) fp.actors[i].strength *= wake;
        }
        fog_gather_blasts(f, t, fp);
        fog_lights.update(q, t, fp.dt, !q.history_valid || !prev, fp);
        fog_cut = !q.history_valid || !prev;                     // smoke pass
        const float ref = std::clamp(q.ref_depth > 0.0f ? q.ref_depth : q.scene_scale * 20.0f, 30.0f, 800.0f);
        {   // art pass 3: the focus depth the daylight looks grade against (clear floor before it, haze beyond), smoothed over about
            // half a second: the median object depth jumps as objects come and go; a cut starts afresh
            const float k = (q.history_valid && fog_focus > 0.0f) ? 1.0f - std::exp(-fp.dt / 0.5f) : 1.0f;
            fog_focus += (ref - fog_focus) * k;
            fp.focus = fog_focus;
        }
        const float focus[3] = {q.view_to_world[2] * ref + q.view_to_world[3], q.view_to_world[6] * ref + q.view_to_world[7], q.view_to_world[10] * ref + q.view_to_world[11]};
        living_fog_sources(ram, f, focus, fp.look.source, fp);
        living_fog_mark_cards(ram, f, q, fp.look.glow_card, fp.look.glow_art);   // art pass 2: flames and glowing art glow less in the fog
        fp.colour = picture; fp.samples = samples;
        try {
            rtvol->execute_fog(cmd.get(), q, fp, scene, queue.get());
        } catch (const std::exception& e) {
            std::fprintf(stderr, "scene renderer: living fog not available: %s\n", e.what());
            living_fog_failed = true;
            return;
        }
        const gdl::rt::VolumeTimings& ft = rtvol->fog_timings();
        vol_timings.volume_ms += ft.volume_ms; vol_timings.apply_ms += ft.apply_ms;
    }
    // Frame without ray-traced lighting: the same fog, its lights occluded by the depth buffer. Called after the 3D scene and
    // the screen-space contact term, before the bloom and the 2D layer. Works with MSAA (sample 0 of the depth and the picture).
    void living_fog_screen_space(const GuestRam& ram, const SceneFrame& f, const SceneFrame* prev, const ViewState& v, const D3D12_VIEWPORT& vp,
                                 const D3D12_CPU_DESCRIPTOR_HANDLE* targets, const D3D12_CPU_DESCRIPTOR_HANDLE& dsv, float jx, float jy) {
        if (!living_fog_frame(f) || f.objects.empty()) return;
        if (!ensure_volume()) return;
        if (!(contact_tier() > 0 && opt.msaa <= 1)) vol_timings = {};             // the contact pass did not run this frame
        gdl::rt::VolumeParams q;
        q.width = opt.width; q.height = opt.height;
        const float kx = opt.width / game_w, ky = opt.height / 384.0f;
        const float wx0 = std::max(0.0f, v.clip_xmin), wx1 = std::min(512.0f, v.clip_xmax) + 2.0f * wide_dx;
        const float wy0 = win_y0(v), wy1 = std::min(384.0f, v.clip_ymax);
        q.window[0] = static_cast<uint32_t>(std::floor(wx0 * kx + 0.5f)); q.window[2] = std::min(opt.width, static_cast<uint32_t>(std::floor(wx1 * kx + 0.5f)));
        q.window[1] = static_cast<uint32_t>(std::floor((384.0f - wy1) * ky + 0.5f)); q.window[3] = std::min(opt.height, static_cast<uint32_t>(std::floor((384.0f - wy0) * ky + 0.5f)));
        if (q.window[2] <= q.window[0] + 8 || q.window[3] <= q.window[1] + 8) return;
        q.viewp[0] = v.xscale; q.viewp[1] = v.yscale; q.viewp[2] = v.xcenter + wide_dx; q.viewp[3] = v.ycenter;
        q.screen[0] = game_w; q.screen[1] = 384.0f; q.screen[2] = v.near_z > 0 ? v.near_z : 1.0f;
        q.jitter[0] = jx; q.jitter[1] = jy;
        for (int k = 0; k < 3; ++k) q.light_vec[k] = f.state.light_vec[k];
        q.light_intensity = f.state.light_intensity;
        for (int k = 0; k < 4; ++k) q.shade[k] = f.state.shade[k];
        for (int r = 0; r < 3; ++r) for (int c = 0; c < 3; ++c) q.view_rot[r * 3 + c] = v.view_matrix[c * 3 + r];
        for (int k = 0; k < 3; ++k) q.cam_y_world[k] = v.cam_matrix[3 + k];
        std::vector<float> radii;
        for (const SceneObject& o : f.objects) if (o.radius > 0.0f && o.radius < 1e5f) radii.push_back(o.radius);
        if (!radii.empty()) {
            std::nth_element(radii.begin(), radii.begin() + radii.size() / 2, radii.end());
            q.scene_scale = radii[radii.size() / 2];
        }
        {   // the dynamic lights of the frame, as the ray-traced lighting gathers them (its High budget)
            auto lights = std::make_unique<gdl::rt::Params>();
            lights->level = gdl::rt::kHigh;
            lights->scene_scale = q.scene_scale;
            gather_dynamic_lights(ram, f, v, *lights);
            q.light_count = std::min<uint32_t>(lights->light_count, 24);
            for (uint32_t i = 0; i < q.light_count; ++i) q.lights[i] = lights->lights[i];
        }
        q.history_valid = prev != nullptr;
        q.srv_depth = kSrvDepth;
        volume_extras(q, ram, f, prev, v);
        const D3D12_RESOURCE_BARRIER db = transition(depth.get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        cmd->ResourceBarrier(1, &db);
        const D3D12_CPU_DESCRIPTOR_HANDLE c = rtv(0);
        cmd->OMSetRenderTargets(1, &c, FALSE, nullptr);
        cmd->RSSetViewports(1, &vp);
        set_scissor(true, v);
        living_fog_run(q, ram, f, prev, v, nullptr, colour.get(), opt.msaa);
        D3D12_RESOURCE_BARRIER back = db;
        std::swap(back.Transition.StateBefore, back.Transition.StateAfter);
        cmd->ResourceBarrier(1, &back);
        set_graphics_root_signature(root.get());
        cmd->SetGraphicsRootConstantBufferView(1, fx->cb_frame->GetGPUVirtualAddress());
        set_graphics_root_descriptor_table(4, kSrvDst);
        cmd->OMSetRenderTargets(n_targets, targets, FALSE, &dsv);
        cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        D3D12_INDEX_BUFFER_VIEW ibv{ib_static->GetGPUVirtualAddress(), static_cast<UINT>(kStaticIb), DXGI_FORMAT_R32_UINT};
        cmd->IASetIndexBuffer(&ibv);
        bound_vb = -1;
    }

    // Frame without ray-traced lighting: the contact term from the depth buffer. Called after the 3D scene is drawn, before
    // the bloom and the 2D layer. Single-sample depth only.
    void contact_screen_space(const GuestRam& ram, const SceneFrame& f, const SceneFrame* prev, const ViewState& v, const D3D12_VIEWPORT& vp,
                              const D3D12_CPU_DESCRIPTOR_HANDLE* targets, const D3D12_CPU_DESCRIPTOR_HANDLE& dsv, float jx, float jy) {
        const int ct = contact_tier();
        if (ct <= 0 || opt.msaa > 1 || opt.exact565 || f.objects.empty()) return;
        if (!ensure_volume()) return;
        gdl::rt::VolumeParams q;
        q.volume = 0; q.contact = ct; q.debug = 0;
        q.width = opt.width; q.height = opt.height;
        const float kx = opt.width / game_w, ky = opt.height / 384.0f;
        const float wx0 = std::max(0.0f, v.clip_xmin), wx1 = std::min(512.0f, v.clip_xmax) + 2.0f * wide_dx;
        const float wy0 = win_y0(v), wy1 = std::min(384.0f, v.clip_ymax);
        q.window[0] = static_cast<uint32_t>(std::floor(wx0 * kx + 0.5f)); q.window[2] = std::min(opt.width, static_cast<uint32_t>(std::floor(wx1 * kx + 0.5f)));
        q.window[1] = static_cast<uint32_t>(std::floor((384.0f - wy1) * ky + 0.5f)); q.window[3] = std::min(opt.height, static_cast<uint32_t>(std::floor((384.0f - wy0) * ky + 0.5f)));
        q.viewp[0] = v.xscale; q.viewp[1] = v.yscale; q.viewp[2] = v.xcenter + wide_dx; q.viewp[3] = v.ycenter;
        q.screen[0] = game_w; q.screen[1] = 384.0f; q.screen[2] = v.near_z > 0 ? v.near_z : 1.0f;
        q.jitter[0] = jx; q.jitter[1] = jy;
        for (int k = 0; k < 3; ++k) q.light_vec[k] = f.state.light_vec[k];
        q.light_intensity = f.state.light_intensity;
        for (int k = 0; k < 4; ++k) q.shade[k] = f.state.shade[k];
        for (int r = 0; r < 3; ++r) for (int c = 0; c < 3; ++c) q.view_rot[r * 3 + c] = v.view_matrix[c * 3 + r];
        for (int k = 0; k < 3; ++k) q.cam_y_world[k] = v.cam_matrix[3 + k];
        // scene scale: the median object radius of the frame (as the ray-traced lighting)
        std::vector<float> radii;
        for (const SceneObject& o : f.objects) if (o.radius > 0.0f && o.radius < 1e5f) radii.push_back(o.radius);
        if (!radii.empty()) {
            std::nth_element(radii.begin(), radii.begin() + radii.size() / 2, radii.end());
            q.scene_scale = radii[radii.size() / 2];
        }
        q.srv_depth = kSrvDepth;
        volume_extras(q, ram, f, prev, v);
        const D3D12_RESOURCE_BARRIER db = transition(depth.get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        cmd->ResourceBarrier(1, &db);
        const D3D12_CPU_DESCRIPTOR_HANDLE c = rtv(0);
        cmd->OMSetRenderTargets(1, &c, FALSE, nullptr);
        cmd->RSSetViewports(1, &vp);
        set_scissor(true, v);
        rtvol->execute_screen_space(cmd.get(), q, queue.get());
        vol_timings = rtvol->timings();
        D3D12_RESOURCE_BARRIER back = db;
        std::swap(back.Transition.StateBefore, back.Transition.StateAfter);
        cmd->ResourceBarrier(1, &back);
        set_graphics_root_signature(root.get());
        cmd->SetGraphicsRootConstantBufferView(1, fx->cb_frame->GetGPUVirtualAddress());
        set_graphics_root_descriptor_table(4, kSrvDst);
        cmd->OMSetRenderTargets(n_targets, targets, FALSE, &dsv);
        cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        D3D12_INDEX_BUFFER_VIEW ibv{ib_static->GetGPUVirtualAddress(), static_cast<UINT>(kStaticIb), DXGI_FORMAT_R32_UINT};
        cmd->IASetIndexBuffer(&ibv);
        bound_vb = -1;
    }
