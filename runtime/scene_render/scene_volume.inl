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
    // split screen: the living fog is run once per pane within a frame. What it remembers from frame to frame (smoke puffs, light
    // tracker, focus, camera) belongs to one pane's view: it is kept per pane slot (0 = no panes) and swapped in when the pane changes.
    struct FogPaneSim {
        FogLightTracker lights; FogSmoke smoke;
        float last_time = -1.0f, eye[3] = {}, fwd[3] = {0, 0, 1}, focus = -1.0f; bool eye_known = false;
    };
    FogPaneSim fog_pane_sim[5];
    void fog_pane_switch(unsigned from, unsigned to) {
        if (from > 4u || to > 4u) return;
        FogPaneSim& s = fog_pane_sim[from];
        s.lights = std::move(fog_lights); s.smoke = std::move(fog_smoke);
        s.last_time = fog_last_time; s.focus = fog_focus; s.eye_known = fog_eye_known;
        std::copy_n(fog_eye, 3, s.eye); std::copy_n(fog_fwd, 3, s.fwd);
        FogPaneSim& n = fog_pane_sim[to];
        fog_lights = std::move(n.lights); fog_smoke = std::move(n.smoke);
        n.lights = FogLightTracker(); n.smoke = FogSmoke();
        fog_last_time = n.last_time; fog_focus = n.focus; fog_eye_known = n.eye_known;
        std::copy_n(n.eye, 3, fog_eye); std::copy_n(n.fwd, 3, fog_fwd);
    }
    std::unordered_map<const Mesh*, std::vector<std::pair<uint8_t, std::array<float, 3>>>> fog_mesh_sources;  // per mesh: its source batches (object space)
    std::vector<float> fog_scratch_floats;                                                                  // reusable scratch for ref_depth / scene_scale medians
    std::unique_ptr<gdl::rt::Params> fog_ss_lights;                                                         // reusable dynamic-light gather buffer (non-RT path)
    void living_fog_forget() { fog_mesh_sources.clear(); fog_swamp_probe.clear(); }                         // level change: texture ids are reused
    int living_fog_level() const { return (living_fog_failed || opt.exact565) ? 0 : std::clamp(opt.living_fog, 0, 2); }
    // gameplay only: menus, the hub and the title keep their authored look
    // art pass: also the level-start frame (0x400B), which the lighting already draws as play: the fog switched on one frame late (a pop)
    // front end (agent frontend-fog, 2026-12-04): the attract fly-over (0x8008, the camera flying over a real level behind the
    // title) gets a slow ground mist and soft light shafts too, with its own gentle look (living_fog_front_look). Only when the
    // living fog option is on; GDL_SCENE_FRONT_FOG=0 keeps the old authored look there (A/B).
    static bool living_fog_front_state(uint32_t game_state) {
        static const bool on = [] { const char* e = std::getenv("GDL_SCENE_FRONT_FOG"); return !(e && e[0] == '0'); }();
        return on && game_state == 0x8008u;
    }
    bool living_fog_frame(const SceneFrame& f) const {
        return living_fog_level() > 0 && opt.three_d && (relight::lit_as_play(f.state.game_state) || living_fog_front_state(f.state.game_state));
    }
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
        } else if (living_fog_front_state(st.game_state) && living_fog_frame(f) && q.realm < 0) {   // front end: the fly-over's level
            const uint32_t realm = ram.u32(0x8021CE90u);
            q.realm = realm <= 255 ? static_cast<int>(realm) : -1;
        }
        {   // reference depth: median view depth of the drawn objects
            fog_scratch_floats.clear();
            for (const SceneObject& o : f.objects) { const float z = o.model_view[11]; if (z > 1.0f && z < 5000.0f) fog_scratch_floats.push_back(z); }
            if (!fog_scratch_floats.empty()) { std::nth_element(fog_scratch_floats.begin(), fog_scratch_floats.begin() + fog_scratch_floats.size() / 2, fog_scratch_floats.end()); q.ref_depth = fog_scratch_floats[fog_scratch_floats.size() / 2]; }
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
        // Volumetric sun / moon god rays (option god_rays = standard | high)
        const int gr = opt.exact565 ? 0 : std::clamp(opt.god_rays, 0, 2);
        q.god_rays = gr;
        if (gr > 0 && (st.game_state == 0x400fu || st.game_state == 0x400bu || living_fog_front_state(st.game_state))) {
            const SkyRealm art = sky_realm(q.realm);
            const float ld[3] = {st.light_vec[0], st.light_vec[1], -st.light_vec[2]};
            float sw[3];
            for (int r = 0; r < 3; ++r) sw[r] = inv[r][0] * ld[0] + inv[r][1] * ld[1] + inv[r][2] * ld[2];
            float n = std::sqrt(sw[0] * sw[0] + sw[1] * sw[1] + sw[2] * sw[2]);
            if (n < 0.4f) { sw[0] = 0.45f; sw[1] = 0.72f; sw[2] = 0.52f; n = std::sqrt(sw[0] * sw[0] + sw[1] * sw[1] + sw[2] * sw[2]); }
            for (float& x : sw) x /= n;
            if (sw[1] < 0.0f) for (float& x : sw) x = -x;
            const float deg = 3.14159265f / 180.0f;
            const float hz = std::sqrt(sw[0] * sw[0] + sw[2] * sw[2]);
            const float ax = hz > 1e-4f ? sw[0] / hz : 0.62f, az = hz > 1e-4f ? sw[2] / hz : 0.78f;
            // Slightly slanted elevation (26..52 deg) so arches, pillars, trees and towers carve visible diagonal beams
            const float elev = std::clamp(std::asin(std::clamp(sw[1], 0.0f, 1.0f)), std::max(art.elev_lo, 22.0f) * deg, std::min(art.elev_hi, 52.0f) * deg);
            const float gw[3] = {ax * std::cos(elev), std::sin(elev), az * std::cos(elev)};
            for (int r = 0; r < 3; ++r)
                q.god_ray_dir[r] = v.view_matrix[r] * gw[0] + v.view_matrix[3 + r] * gw[1] + v.view_matrix[6 + r] * gw[2];
            // Curated dark gothic fantasy shaft color & strength per realm
            static const float kGrTable[13][4] = {
                {0.88f, 0.90f, 0.94f, 0.35f}, // 0 test
                {0.70f, 0.84f, 1.00f, 0.58f}, // 1 castle: cold silver-blue moonlight beams
                {1.00f, 0.90f, 0.72f, 0.52f}, // 2 mountain: crisp highland dusk/sun shafts
                {1.00f, 0.86f, 0.58f, 0.68f}, // 3 desert: golden temple sun shafts
                {0.82f, 1.00f, 0.68f, 0.64f}, // 4 forest: dappled misty canopy shafts
                {1.00f, 0.84f, 0.52f, 0.66f}, // 5 temple: warm cathedral amber beams
                {1.00f, 0.42f, 0.18f, 0.40f}, // 6 hell: deep volcanic ember shafts
                {0.72f, 0.84f, 1.00f, 0.62f}, // 7 town: gothic twilight moonlight
                {1.00f, 0.66f, 0.42f, 0.54f}, // 8 battlefield: burning siege haze rays
                {0.78f, 0.94f, 1.00f, 0.62f}, // 9 ice: glacial arctic shafts
                {0.86f, 0.70f, 1.00f, 0.58f}, // 10 dream: eerie violet moonbeams
                {1.00f, 0.94f, 0.78f, 0.72f}, // 11 sky: dramatic cloud-deck sunbeams
                {0.80f, 0.86f, 1.00f, 0.20f}, // 12 secret
            };
            const float* row = kGrTable[(q.realm >= 0 && q.realm < 13) ? q.realm : 0];
            q.god_ray_rgb[0] = row[0]; q.god_ray_rgb[1] = row[1]; q.god_ray_rgb[2] = row[2];
            q.god_ray_strength = row[3];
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
        prof_mark("volume_setup"); volume_extras(q, ram, f, prev, v); prof_mark("volume_extras");
        gdl::rt::VolumeScene s;
        s.tlas = rt->tlas_address(); s.geos = rt->geo_address(); s.vb = vb_static->GetGPUVirtualAddress(); s.ib = ib_static->GetGPUVirtualAddress();
        rtvol->execute(cmd.get(), q, s, queue.get());
        vol_timings = rtvol->timings();
        prof_mark("volume_execute");
        if (living) living_fog_run(q, ram, f, prev, v, &s, colour.get(), 1);
    }

    // ---- living fog: what the frame feeds it, then the passes (after the contact term, on the lit picture)
    uint8_t fog_name_kind(const GuestRam& ram, uint32_t tid) {
        return tex_traits(ram, tid).fog_kind;
    }
    // fog layer pass: the forest's swamp water mostly has no name; the renderer knows it by its texels (fluid_hash::is_water,
    // the water list that includes the green swamp). World water whose mean colour is green is a swamp: a thick green mist
    uint8_t fog_swamp_or_name_kind(const GuestRam& ram, uint32_t tid) {
        if (const uint8_t kind = fog_name_kind(ram, tid)) return kind;
        if (tid == kNoTexture) return 0;
        auto [it, added] = fog_swamp_probe.try_emplace(tid, uint8_t{0});   // once per texture (flat polygons ask every frame)
        if (added) {
            const Tex t = texture(ram, tid);
            const bool green = t.avg[1] > t.avg[0] * 1.10f && t.avg[1] > t.avg[2] * 1.05f;
            if (t.valid && fluid_hash::is_water(t.content_hash) && green) it->second = static_cast<uint8_t>(FogSourceKind::Swamp);
        }
        return it->second;
    }
    std::unordered_map<uint32_t, uint8_t> fog_swamp_probe;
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
        if (q.light_count == 0) return;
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
            // a filmed explosion lights the haze only a little: the fog keeps its light longer than the blast burns, and an orange veil
            // stayed on the floor after it
            if (blast_covers(w)) { l.direction_kind[0] = 0.10f; continue; }
            // Check heroes first (before fog_art_points) so carried weapon/hand glows and class-tinted hero_light never paint
            // a neon green/blue/yellow circle onto the mist around the player's boots (unless a magic potion is erupting there!)
            if (f.heroes_valid) {
                bool near_magic = false;
                for (const MagicSite& ms : magic_fx.sites()) {
                    const float mdx = w[0] - ms.pos[0], mdz = w[2] - ms.pos[2];
                    if (mdx * mdx + mdz * mdz <= 28.0f * 28.0f) { near_magic = true; break; }
                }
                if (!near_magic) {
                    for (const TurboSite& ts : turbo_fx.sites()) {
                        if (ts.kind == TurboKind::RageAura) continue;
                        if (ts.kind == TurboKind::ReflectArmor || ts.kind == TurboKind::SpeedBoost || ts.kind == TurboKind::Phoenix) continue;
                        const float tdx = w[0] - ts.pos[0], tdz = w[2] - ts.pos[2];
                        if (tdx * tdx + tdz * tdz <= 24.0f * 24.0f) { near_magic = true; break; }
                    }
                }
                if (!near_magic) {
                    for (int p = 0; p < 4; ++p) {
                        if (!f.heroes[p].present) continue;
                        const float dx = w[0] - f.heroes[p].feet[0], dy = w[1] - f.heroes[p].feet[1], dz = w[2] - f.heroes[p].feet[2];
                        if (dx * dx + dz * dz <= 12.25f && dy >= -2.5f && dy <= 9.5f) { l.direction_kind[0] = 0.05f; break; }
                    }
                } else {
                    l.direction_kind[0] = 0.85f;
                }
            }
            if (l.direction_kind[0] > 0.0f) continue;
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
            // zone) glows softly so it never lays a harsh veil over an NPC or vendor
            for (const auto& c : fog_clears) {
                const float dx = w[0] - c[0], dy = w[1] - c[1], dz = w[2] - c[2], tol = std::max(c[3], 1.5f);
                if (dx * dx + dz * dz <= tol * tol && std::fabs(dy) <= 6.5f) { l.direction_kind[0] = 0.16f; break; }
            }
        }
    }
    std::vector<GoreBurst> fog_bursts;          // scratch
    std::vector<FogEvent> fog_flares;
    void living_fog_sources(const GuestRam& ram, const SceneFrame& f, const float focus[3], float strength, gdl::rt::FogParams& fp) {
        FogSourceList list;
        fog_cards.clear();
        fog_clears.clear();
        if (fog_mesh_sources.size() > 8192) fog_mesh_sources.clear();
        for (auto index : f.draw_order) {
            const SceneObject& o = f.objects[index];
            const Mesh* mesh = geo.get(ram, o);
            if (!mesh || mesh->tris.empty()) continue;
            // smoke pass: characters, enemies and pickups record light-dimming zones in fog_clears (living_fog_mark_cards),
            // while only the heroes add stable, gentle ground-mist clear zones so enemy crowds never pop holes in the mist
            if ((o.obj_id >> 16) != 9u && o.radius > 0.5f && o.radius < 3.5f && !o.in_alpha_subtree && !o.tex_override && !death_fx.is_death_node(o.node)) {
                const float pos[3] = {o.world[9], o.world[10], o.world[11]};
                if (fog_clears.size() < 128) fog_clears.push_back({pos[0], pos[1], pos[2], std::clamp(o.radius * 1.3f, 1.2f, 3.5f)});
            }
            // the filmed explosions (explosion_draw.inl) bring their own smoke: no puffs of fog for them
            auto filmed = [&](FogSourceKind k, const float p[3]) {
                return blast_on && (k == FogSourceKind::Burst || k == FogSourceKind::BigBurst || k == FogSourceKind::AcidBurst || (k == FogSourceKind::Fire && blast_covers(p, 2.0f)));
            };
            if (o.tex_override) {                                // an animated card (a flame flipbook)
                const float pos[3] = {o.world[9], o.world[10], o.world[11]};
                if (const uint8_t kind = fog_name_kind(ram, o.tex_override); kind && !filmed(static_cast<FogSourceKind>(kind), pos)) {
                    list.add(static_cast<FogSourceKind>(kind), pos, std::clamp(o.radius * 0.7f, 1.5f, 9.0f));
                    living_fog_card(static_cast<FogSourceKind>(kind), pos, o.radius);
                }
            }
            // Green-barrel poison explosion (item BARPOI, object 0xA2 of /weapons): massive toxic living-fog burst + lingering green swamp mist!
            if ((o.obj_id & 0xFFFFu) == kOozeObject && mesh->mesh_type == 9 && ooze_model(ram, *mesh)) {
                const float pos[3] = {o.world[9], o.world[10], o.world[11]};
                const float rad = std::clamp(o.radius, 5.5f, 12.0f);
                if (!blast_on) list.add(FogSourceKind::AcidBurst, pos, rad);
                list.add(FogSourceKind::Swamp, pos, rad * 1.15f);
            }
            auto it = fog_mesh_sources.find(mesh);
            if (it == fog_mesh_sources.end()) {
                std::vector<std::pair<uint8_t, std::array<float, 3>>> found;
                for (const Batch& batch : gpu_mesh(ram, *mesh).batches)
                    if (const uint8_t kind = fog_swamp_or_name_kind(ram, batch.tex)) {
                        if (static_cast<FogSourceKind>(kind) != FogSourceKind::Swamp) { found.push_back({kind, {batch.center[0], batch.center[1], batch.center[2]}}); continue; }
                        // fog layer pass: a marsh or a slime pool is one wide batch of the level's mesh; its centre can lie far from
                        // where the heroes stand, so the swamp breathes from its surface instead: one source per 12-unit cell of it
                        std::vector<std::array<int, 3>> cells;
                        for (const MeshTri& tri : mesh->tris) {
                            if (tri.tex != batch.tex || cells.size() >= 64) continue;
                            float c[3] = {};
                            bool ok = true;
                            for (uint32_t vi : {tri.i0, tri.i1, tri.i2}) {
                                if (static_cast<size_t>(vi) * 3 + 2 >= mesh->pos.size()) { ok = false; break; }
                                for (int k = 0; k < 3; ++k) c[k] += mesh->pos[static_cast<size_t>(vi) * 3 + k] / 3.0f;
                            }
                            if (!ok) continue;
                            const std::array<int, 3> cell = {static_cast<int>(std::floor(c[0] / 12.0f)), static_cast<int>(std::floor(c[1] / 12.0f)), static_cast<int>(std::floor(c[2] / 12.0f))};
                            if (std::find(cells.begin(), cells.end(), cell) != cells.end()) continue;
                            cells.push_back(cell);
                            found.push_back({kind, {c[0], c[1], c[2]}});
                        }
                    }
                it = fog_mesh_sources.emplace(mesh, std::move(found)).first;
            }
            const bool weapons_pack = ooze_model(ram, *mesh);
            const uint32_t obj_idx = o.obj_id & 0xFFFFu;
            for (const auto& src : it->second) {
                float pos[3];
                mat_xform(o.world, src.second.data(), pos);
                auto kind = static_cast<FogSourceKind>(src.first);
                if (weapons_pack) {
                    if (obj_idx == 0x51u && kind == FogSourceKind::Burst) kind = FogSourceKind::BigBurst;
                    else if ((obj_idx == 0x58u || obj_idx == 0x9Eu || obj_idx == 0x00u) && kind == FogSourceKind::BigBurst) kind = FogSourceKind::Fire;
                    else if (obj_idx == 0x9Cu && kind == FogSourceKind::AcidBurst) kind = FogSourceKind::Acid;
                }
                if (filmed(kind, pos)) continue;
                const bool swamp = kind == FogSourceKind::Swamp;
                list.add(kind, pos, swamp ? 8.0f : std::clamp(o.radius * 0.7f, 1.5f, 9.0f));
                if (!swamp) living_fog_card(kind, pos, std::min(o.radius, 6.0f));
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
            const uint8_t kind = fog_swamp_or_name_kind(ram, poly.tex);
            if (!kind) continue;
            float centre[3] = {};
            for (int i = 0; i < poly.count; ++i) for (int k = 0; k < 3; ++k) centre[k] += f.poly_vertices[poly.first_vertex + i].pos[k] / poly.count;
            list.add(static_cast<FogSourceKind>(kind), centre, static_cast<FogSourceKind>(kind) == FogSourceKind::Swamp ? 8.0f : 2.5f);
        }
        for (const auto& system : f.psys) {
            if (system.evaluator == 255 || !system.particle_count || system.first_particle >= f.particles.size()) continue;
            const uint8_t kind = fog_name_kind(ram, record_tid(ram, system.texture_record, f.state.model_count));
            if (kind) list.add(static_cast<FogSourceKind>(kind), f.particles[system.first_particle].pos, 2.5f);
        }
        if (f.heroes_valid) {
            for (int p = 0; p < 4; ++p)
                if (f.heroes[p].present && std::isfinite(f.heroes[p].feet[1]) && !teleport_fx.is_hero_teleporting(p))
                    list.add_clear(f.heroes[p].feet, 1.85f);
        }
        for (const auto& gen : f.gore.generators) list.add(FogSourceKind::Grave, gen.position, std::clamp(gen.radius * 1.6f, 1.5f, 5.0f));   // what creatures crawl out of
        // Active & idle teleporters + level-exit portals: seamless volumetric Living Fog mist + white burst puff
        for (const TeleportSite& ts : teleport_fx.sites()) {
            if (ts.kind == TeleportKind::IdlePad) {
                list.add(FogSourceKind::Warp, ts.pos, std::clamp(ts.radius * 0.85f, 1.5f, 3.2f));
                continue;
            }
            const float r_scale = ts.kind == TeleportKind::LevelExit ? 1.40f
                                : ts.kind == TeleportKind::PreCharge ? (0.75f + 0.35f * ts.phase)
                                : (1.15f + 0.35f * ts.intensity);
            list.add(FogSourceKind::Water, ts.pos, std::clamp(ts.radius * r_scale, 2.2f, 5.2f));
            if (ts.transit || (ts.onset && (ts.kind == TeleportKind::Departure || ts.kind == TeleportKind::LevelExit)))
                list.add(FogSourceKind::Cold, ts.pos, ts.radius * 2.15f);
        }
        // Active floor/wall danger emitters: timed volumetric haze / toxic fog spray during real damage phase
        for (const TrapEmitter& te : trap_fx.emitters()) {
            if (te.phase != TrapPhase::Damaging) continue;
            const FogSourceKind fk = (te.element == TrapElement::Toxic) ? FogSourceKind::Acid
                                   : (te.element == TrapElement::FrostSteam) ? FogSourceKind::Cold
                                   : FogSourceKind::Trap;
            list.add(fk, te.pos, std::clamp(te.radius * 1.25f, 1.8f, 4.5f));
        }
        // Death character: active swirling pitch-black volumetric shroud + long-lingering black smoke trail clouds
        FogDeathInput death_in[8];
        uint32_t death_n = 0;
        for (const DeathActor& d : death_fx.actors()) {
            list.add(FogSourceKind::DeathShroud, d.feet, d.radius * (d.sleeping ? 0.85f : 1.15f));
            if (death_n < 8u && (!d.sleeping || d.dying_onset)) {
                FogDeathInput& di = death_in[death_n++];
                di.key = d.key;
                for (int k = 0; k < 3; ++k) di.pos[k] = d.feet[k];
                di.radius = d.radius;
                di.speed = d.speed;
                di.intensity = d.intensity;
                di.dying_onset = d.dying_onset;
            }
        }
        // Magic potion attacks: swirling elemental volumetric shield collars, explosive froxel clouds, shockwave tori & flashes
        FogMagicInput magic_in[12];
        uint32_t magic_n = 0;
        static constexpr uint32_t kMagicTint[4] = {gdl::rt::kTintFire, gdl::rt::kTintWarp, gdl::rt::kTintFire, gdl::rt::kTintSwamp};
        for (const MagicSite& ms : magic_fx.sites()) {
            const uint8_t el = static_cast<uint8_t>(ms.element) & 3u;
            const MagicElementStyle& es = kMagicElementStyle[el];
            const MagicCharStyle& cs = magic_char_style(ms.char_kind);
            if (ms.mode == MagicMode::Shield) {
                list.add_magic_shield(ms.feet, std::max(ms.radius, 3.8f), es.primary_rgb, kMagicTint[el], ms.intensity);
            } else if (ms.mode == MagicMode::Blast && ms.age < 1.2f) {
                // Element-tinted ground mist around the magic impact
                if (ms.element == MagicElement::Acid) list.add(FogSourceKind::Swamp, ms.feet, std::clamp(ms.area_radius * 0.45f, 5.0f, 10.0f));
            }
            if (magic_n < 12u && ms.mode != MagicMode::Orbit) {
                FogMagicInput& mi = magic_in[magic_n++];
                mi.key = ms.key;
                mi.element = el;
                mi.mode = static_cast<uint8_t>(ms.mode);
                mi.onset = ms.onset;
                for (int k = 0; k < 3; ++k) { mi.pos[k] = ms.pos[k]; mi.feet[k] = ms.feet[k]; }
                mi.radius = ms.radius;
                mi.area_radius = ms.area_radius;
                mi.age = ms.age;
                mi.intensity = ms.intensity;
                mi.lift = cs.blast_lift;
            }
        }
        // Turbo, Team Combo, Rage Aura & Power-Up attacks: class-elemental Froxel plumes, shockwave rings, breath cones & aura collars
        FogTurboInput turbo_in[16];
        uint32_t turbo_n = 0;
        for (const TurboSite& ts : turbo_fx.sites()) {
            const TurboCharStyle& cs = turbo_char_style(ts.char_kind);
            if (ts.kind == TurboKind::FireShield || ts.kind == TurboKind::LightShield ||
                ts.kind == TurboKind::ComboSetup) {
                const float aura_rgb[3] = {
                    ts.kind == TurboKind::FireShield ? 1.00f : (ts.kind == TurboKind::LightShield ? 0.34f : cs.primary_rgb[0]),
                    ts.kind == TurboKind::FireShield ? 0.42f : (ts.kind == TurboKind::LightShield ? 0.78f : cs.primary_rgb[1]),
                    ts.kind == TurboKind::FireShield ? 0.08f : (ts.kind == TurboKind::LightShield ? 1.00f : cs.primary_rgb[2]),
                };
                const uint32_t tint = ts.kind == TurboKind::FireShield ? gdl::rt::kTintFire
                                    : ts.kind == TurboKind::LightShield ? gdl::rt::kTintWarp
                                    : (cs.base_class == 6 ? gdl::rt::kTintSwamp : (cs.base_class == 1 || cs.base_class == 5 ? gdl::rt::kTintWarp : gdl::rt::kTintFire));
                list.add_turbo_aura(ts.feet, std::max(ts.radius, 3.4f), aura_rgb, tint, ts.intensity * 0.90f);
            }
            if (turbo_n < 16u) {
                FogTurboInput& ti = turbo_in[turbo_n++];
                ti.key = ts.key;
                ti.kind = static_cast<uint8_t>(ts.kind);
                ti.tier = ts.tier;
                ti.char_kind = ts.char_kind;
                ti.is_cartoon = cs.is_cartoon;
                ti.onset = ts.onset;
                for (int k = 0; k < 3; ++k) {
                    ti.pos[k] = ts.pos[k];
                    ti.feet[k] = ts.feet[k];
                    ti.vel[k] = ts.vel[k];
                    ti.primary_rgb[k] = cs.primary_rgb[k];
                    ti.smoke_rgb[k] = cs.smoke_rgb[k];
                }
                ti.heading = ts.heading;
                ti.radius = ts.radius;
                ti.age = ts.age;
                ti.intensity = ts.intensity;
                ti.lift = cs.plume_lift;
            }
        }
        list.finish(focus, strength, fp);
        fog_smoke.update_magic(fp.time, fp.dt, fog_cut, fp.look.wind_speed, magic_in, magic_n);
        fog_smoke.update_turbo(fp.time, fp.dt, fog_cut, fp.look.wind_speed, turbo_in, turbo_n);
        fog_smoke.update_death(fp.time, fp.dt, fog_cut, fp.look.wind_speed, death_in, death_n);
        // a kamikaze's explosion has its smoke in its film: only the blood stays in the air
        const std::vector<GoreBurst>* bursts = &f.gore.bursts;
        if (blast_on && std::any_of(bursts->begin(), bursts->end(), [](const GoreBurst& b) { return b.kind == kGoreKamikazeBlast; })) {
            fog_bursts = f.gore.bursts;
            for (GoreBurst& b : fog_bursts) if (b.kind == kGoreKamikazeBlast) b.kind = kGoreMistBurst;
            bursts = &fog_bursts;
        }
        fog_smoke.update_blood_mist(fp.time, fp.dt, fog_cut, fp.look.wind_speed, *bursts, opt.gore_level, gore_gpu_on ? 0.40f : 1.0f);   // less where the spray itself is drawn
        // smoke pass: puffs of smoke from the explosions drawn this frame and the fire-coloured flares of the lights
        fog_flares = fog_lights.flares();
        std::erase_if(fog_flares, [&](const FogEvent& e) { return blast_covers(e.pos, 2.0f); });      // the light of a filmed explosion
        fog_smoke.update(fp.time, fp.dt, fog_cut, fp.wind, fp.look.wind_speed, fp.look.plume, list.bursts(), fog_flares, fp);
    }
    // front-end look over the realm's own (attract fly-over behind the title): the camera flies high over a whole level, so the
    // ground layer is taller and lies everywhere (no heroes' floor to keep clear), the air carries a little more of the key
    // light (soft shafts where the depth / ray-traced scene shadows it) with aerial depth, the wind is slow, and the caps stay
    // low: the menu text lies over this picture
    static void living_fog_front_look(gdl::rt::FogLook& l) {
        // (judged on the temple, Underworld and province fly-overs at RT High + living fog high: a 3x taller, denser layer read as
        // a flat milky veil over the whole level. Air x2.4 lifted the temple's mean luma by
        // 30 levels against 18 for the in-game look: the menu text lies on this picture, so the air stays near the in-game level)
        // (the ground layer keeps the realm's height: x1.5 cost +0.07 ms in the apply pass's ground march at 1440p over the
        // Underworld fly-over, 0.54 ms against 0.45 for the in-game look; menu frames must not cost more than play)
        const float prev_cap = std::max(l.ground_cap, 0.05f);
        l.ground_cap = std::min(l.ground_cap, 0.32f);
        l.ground *= (l.ground_cap / prev_cap) * 0.88f;
        l.cover = std::min(std::max(l.cover, 0.54f), 0.62f);
        l.day_near = 1.0f; l.graze = std::max(l.graze, 0.5f);
        l.air *= 1.18f; l.air_height *= 1.8f; l.air_max = std::min(l.air_max, 0.16f); l.haze = std::max(l.haze, 0.42f);
        l.wind_speed *= 0.5f; l.plume *= 0.65f; l.dark_floor *= 0.6f;
    }
    void living_fog_run(gdl::rt::VolumeParams& q, const GuestRam& ram, const SceneFrame& f, const SceneFrame* prev, const ViewState& v,
                        const gdl::rt::VolumeScene* scene, ID3D12Resource* picture, uint32_t samples) {
        static const int debug_env = std::getenv("GDL_SCENE_FOG_DEBUG") ? std::atoi(std::getenv("GDL_SCENE_FOG_DEBUG")) : 0;
        gdl::rt::FogParams fp;
        fp.level = living_fog_level();
        fp.mood_light = relight_values.fog;       // 1 under the arcade mood; dark: 0.35..0.85 by realm (scene_relight.h)
        fp.debug = (opt.rt_debug >= 20 && opt.rt_debug <= 26) ? opt.rt_debug : debug_env;
        {   // diagnostic launch switch (tools only, art pass 2): GDL_SCENE_FOG_ABLATE=bits switches single terms of the fog off (rt_volume.h FogParams::ablate)
            static const int ablate = std::getenv("GDL_SCENE_FOG_ABLATE") ? std::atoi(std::getenv("GDL_SCENE_FOG_ABLATE")) : 0;
            fp.ablate = ablate;
        }
        q.volume = living_fog_tier(); q.contact = 0; q.debug = 0;
        {   // per-realm look, then per level (art pass): the level id 0x8021CBE8 = realm << 8 | level, during gameplay
            const uint32_t id = ram.u32(0x8021CBE8u);
            fp.look = gdl::rt::fog_look(q.realm, (q.realm >= 0 && (id >> 8) == static_cast<uint32_t>(q.realm)) ? static_cast<int>(id & 255u) : -1);
            static const bool front_realm_only = [] { const char* e = std::getenv("GDL_SCENE_FRONT_FOG"); return e && e[0] == '2'; }();   // tools: 2 = the realm's in-game look
            if (living_fog_front_state(f.state.game_state) && !front_realm_only) living_fog_front_look(fp.look);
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
        if (relight_.on() && relight::lit_as_play(f.state.game_state)) {
            // [dark-world] the mist in a dark world. What made it a grey veil over every room was not its ambient but the lights
            // in it: their scatter reaches its soft limit almost everywhere (castle-a3: +13 of 255 on the mean from the air, +15
            // from the ground layer, the 5th percentile of the picture lifted from 0 to 11). The limits fall with the level's
            // darkness, so the fog still glows round a torch, a fire or a spell and is dark between them; the ambient paleness
            // and the unlit floor follow. Development: GDL_SCENE_LIGHTING_MOOD_FOG="limits,cap,ambient,floor" (factors at
            // darkness 1; darkness 0 is half way to them)
            static const std::array<float, 4> k = [] {
                std::array<float, 4> a{0.40f, 0.85f, 0.75f, 0.50f};
                if (const char* e = std::getenv("GDL_SCENE_LIGHTING_MOOD_FOG")) std::sscanf(e, "%f,%f,%f,%f", &a[0], &a[1], &a[2], &a[3]);
                return a;
            }();
            const float w = 0.5f + 0.5f * std::clamp(relight_values.darkness, 0.0f, 1.0f);
            const auto m = [w](float factor) { return 1.0f + (factor - 1.0f) * w; };
            fp.look.glow_air *= m(k[0]); fp.look.glow_ground *= m(k[0]); fp.look.glow_rel *= m(k[0]);
            fp.look.ground_cap *= m(k[1]); fp.look.ambient *= m(k[2]); fp.look.dark_floor *= m(k[3]);
        }
        static const char* const fog_set_env = std::getenv("GDL_SCENE_FOG_SET");
        if (const char* e = fog_set_env) {   // diagnostic launch switch (tools only, art pass 3): name=value,... sets look values
            gdl::rt::FogLook& l = fp.look;
            const std::pair<const char*, float*> keys[] = {
                {"day_pale", &l.day_pale}, {"day_near", &l.day_near}, {"haze", &l.haze}, {"air_floor", &l.air_floor}, {"air_cap", &l.air_cap},
                {"cloud", &l.cloud}, {"cloud_level", &l.cloud_level}, {"cloud_below", &l.cloud_below}, {"cloud_above", &l.cloud_above},
                {"cloud_upper", &l.cloud_upper}, {"cloud_cover", &l.cloud_cover}, {"cloud_size", &l.cloud_size}, {"ambient", &l.ambient}, {"pale_dark", &l.pale_dark}, {"air", &l.air},
                {"air_pale", &l.air_pale}, {"air_max", &l.air_max}, {"air_height", &l.air_height}, {"air_contrast", &l.air_contrast},
                {"cover", &l.cover}, {"ground", &l.ground}, {"cap", &l.ground_cap}, {"height", &l.ground_height}, {"wisp", &l.wisp},
                {"wind", &l.wind_speed}, {"graze", &l.graze}, {"pool_raise", &l.pool_raise}, {"glow_nort", &l.glow_nort}, {"cloud_far", &l.cloud_far}, {"plume", &l.plume}, {"swamp", &l.swamp}, {"dark_floor", &l.dark_floor},
                {"rise", &l.rise}, {"even", &l.even}, {"shelter", &l.shelter}, {"stir", &l.stir}};
            for (const char* p = e; *p;) {
                const char* eq = std::strchr(p, '=');
                if (!eq) break;
                for (const auto& [name, dst] : keys)
                    if (std::strlen(name) == static_cast<size_t>(eq - p) && std::strncmp(p, name, eq - p) == 0) *dst = std::strtof(eq + 1, nullptr);
                const char* comma = std::strchr(eq, ',');
                p = comma ? comma + 1 : eq + std::strlen(eq);
            }
        }
        const float t = f.state.game_time + fxr.test_dt * static_cast<float>(fxr.frame);
        // split screen: this pane's own fog memory (smoke, lights, focus, camera) comes back; the froxel history covers the whole
        // target and is another camera's, so it starts afresh (sim_hist: the continuity of this pane's own simulation)
        const bool pane_changed = (pane_slot != 0 || fog_pane_slot != 0) && pane_slot != fog_pane_slot;
        if (pane_changed) fog_pane_switch(fog_pane_slot, pane_slot);
        // the fog did not run for a while (a menu, the hub, a pause in another state): what it remembers is from another moment
        if (fog_last_time >= 0.0f && (t < fog_last_time || t - fog_last_time > 0.25f)) q.history_valid = false;
        bool sim_hist = q.history_valid;
        if (pane_changed) q.history_valid = false;
        fog_pane_slot = pane_slot;
        fog_last_time = t;
        {   // a camera jump the driver did not call a cut (a teleport, a cut inside a level): start afresh, as on a cut
            const float eye[3] = {q.view_to_world[3], q.view_to_world[7], q.view_to_world[11]};
            const float fwd[3] = {q.view_to_world[2], q.view_to_world[6], q.view_to_world[10]};
            const float reach = std::clamp(q.ref_depth > 0.0f ? q.ref_depth : 60.0f, 30.0f, 800.0f);
            const float dx = eye[0] - fog_eye[0], dy = eye[1] - fog_eye[1], dz = eye[2] - fog_eye[2];
            const float turn = fwd[0] * fog_fwd[0] + fwd[1] * fog_fwd[1] + fwd[2] * fog_fwd[2];
            if (fog_eye_known && (dx * dx + dy * dy + dz * dz > 0.25f * reach * reach || turn < 0.85f)) { q.history_valid = false; sim_hist = false; }
            std::copy_n(eye, 3, fog_eye); std::copy_n(fwd, 3, fog_fwd);
            fog_eye_known = true;
        }
        fp.time = t;
        fp.dt = (prev && t > prev->state.game_time + 1e-6f && fxr.test_dt <= 0.0f) ? std::clamp(t - prev->state.game_time, 0.0f, 0.1f)
              : (fxr.test_dt > 0.0f ? fxr.test_dt : 0.0f);
        SceneWind& wind = scene_wind();                          // the shared wind: this realm's
        wind.dir[0] = std::cos(fp.look.wind_angle); wind.dir[1] = std::sin(fp.look.wind_angle); wind.speed = fp.look.wind_speed;
        scene_wind_gust_live().store(scene_wind_gust(t, q.view_to_world[3], q.view_to_world[11]), std::memory_order_relaxed);
        scene_wind_speed_live().store(wind.speed, std::memory_order_relaxed);
        fp.wind[0] = wind.dir[0]; fp.wind[1] = wind.dir[1];
        fp.wind_travel = fog_wind_travel(t, wind.speed);
        fog_gather_actors(f, prev, fp.dt, q.floor_y, q.has_floor, fp);
        // Moving Death characters part a soft, gentle path through the ground mist
        for (const DeathActor& d : death_fx.actors()) {
            if (d.speed < 1.2f || fp.actor_count >= 8u) continue;
            bool dup = false;
            for (uint32_t i = 0; i < fp.actor_count && !dup; ++i) {
                const float dx = fp.actors[i].pos[0] - d.feet[0], dz = fp.actors[i].pos[2] - d.feet[2];
                dup = dx * dx + dz * dz < 4.0f;
            }
            if (dup) continue;
            gdl::rt::FogActor a;
            const float v_cap = std::min(1.0f, 6.5f / d.speed);
            for (int k = 0; k < 3; ++k) { a.pos[k] = d.feet[k]; a.vel[k] = d.vel[k] * v_cap; }
            a.radius = std::clamp(d.radius * 0.75f, 1.0f, 1.9f);
            a.strength = 0.45f;
            fp.actors[fp.actor_count++] = a;
        }
        {   // diagnostic launch switch (tools only): GDL_SCENE_FOG_WAKE=factor scales the wake of the actors (0 = none), for A/B shots
            static const float wake = std::getenv("GDL_SCENE_FOG_WAKE") ? static_cast<float>(std::atof(std::getenv("GDL_SCENE_FOG_WAKE"))) : 1.0f;
            if (wake != 1.0f) for (uint32_t i = 0; i < fp.actor_count; ++i) fp.actors[i].strength *= wake;
        }
        fog_gather_blasts(f, t, fp);
        // Active teleport vortices ripple the surrounding Living Fog outward / inward
        for (const TeleportSite& ts : teleport_fx.sites()) {
            if (fp.blast_count >= 4u) break;
            if (ts.kind == TeleportKind::PreCharge || ts.kind == TeleportKind::IdlePad) continue;
            gdl::rt::FogBlast b;
            for (int k = 0; k < 3; ++k) b.pos[k] = ts.pos[k];
            b.radius = std::clamp(ts.radius * (ts.kind == TeleportKind::LevelExit ? 3.2f : 3.4f), 2.8f, 11.5f);
            b.strength = std::clamp((ts.onset || ts.transit ? 0.65f : 0.45f) * ts.intensity, 0.10f, 0.72f);
            b.age = ts.kind == TeleportKind::Arrival ? (0.12f + 0.68f * ts.phase)
                  : ts.kind == TeleportKind::Departure ? (0.10f + 0.62f * ts.phase)
                  : std::clamp(0.20f + 0.72f * ts.phase, 0.05f, 0.92f);
            fp.blasts[fp.blast_count++] = b;
        }
        fog_lights.update(q, t, fp.dt, !sim_hist || !prev, fp);
        fog_cut = !sim_hist || !prev;                            // smoke pass
        // Distant scenery can dominate the median (forest D2 and the sky decks), moving the map centre,
        // the mist fade and even the lighting grid far behind the fight. Bound it by the party in this view.
        float ref = q.ref_depth > 0.0f ? q.ref_depth : q.scene_scale * 20.0f;
        if (!fp.look.sky_lake && f.heroes_valid && f.state.game_state == 0x400fu) {
            float depth = 0.0f, weight = 0.0f;
            for (const auto& hero : f.heroes) {
                if (!hero.present || hero.state != 1) continue;
                float p[3];
                mat_xform(v.view_matrix, hero.feet, p);
                if (!(p[2] > 1.0f && p[2] < 4000.0f) || !std::isfinite(p[0] + p[1])) continue;
                const float w = std::clamp(2.0f - std::hypot(p[0], p[1]) / p[2] * 2.0f, 0.0f, 1.0f);
                depth += w * p[2]; weight += w;
            }
            if (weight > 0.0f) {
                const float play = depth / weight;
                ref += (std::clamp(ref, play * 0.90f, play * 1.35f) - ref) * std::min(weight, 1.0f);
            }
        }
        ref = std::clamp(ref, 30.0f, 800.0f);
        {   // art pass 3: the focus depth the daylight looks grade against (clear floor before it, haze beyond), smoothed over about
            // 1.2 s so median-object-depth jitter never shifts froxel slices, air density, far fade or map cell scale as the camera moves
            const float k = (sim_hist && fog_focus > 0.0f) ? 1.0f - std::exp(-fp.dt / 1.2f) : 1.0f;
            fog_focus += (ref - fog_focus) * k;
            fp.focus = fog_focus;
            q.ref_depth = fog_focus;
        }
        const float focus[3] = {q.view_to_world[2] * fog_focus + q.view_to_world[3], q.view_to_world[6] * fog_focus + q.view_to_world[7], q.view_to_world[10] * fog_focus + q.view_to_world[11]};
        living_fog_sources(ram, f, focus, fp.look.source, fp);
        if (cur_lightning > 0.02f && cur_lightning > fp.flash_rgb[3]) {
            // Dynamic weather distant storm lightning illuminates Living Fog & high storm clouds
            fp.flash[0] = focus[0] + fp.wind[0] * 18.0f;
            fp.flash[1] = (q.has_floor ? q.floor_y : focus[1]) + 28.0f;
            fp.flash[2] = focus[2] + fp.wind[1] * 18.0f;
            fp.flash[3] = std::max(ref * 1.8f, 90.0f);
            fp.flash_rgb[0] = 0.72f; fp.flash_rgb[1] = 0.84f; fp.flash_rgb[2] = 1.00f;
            fp.flash_rgb[3] = cur_lightning * 0.85f;
        }
        living_fog_mark_cards(ram, f, q, fp.look.glow_card, fp.look.glow_art);   // art pass 2: flames and glowing art glow less in the fog
        fp.water_count = std::min(wa_box_n, 8u);
        for (unsigned k = 0; k < fp.water_count; ++k) {
            fp.water_box[k][0] = wa_boxes[k].lo[0]; fp.water_box[k][1] = wa_boxes[k].lo[2];
            fp.water_box[k][2] = wa_boxes[k].hi[0]; fp.water_box[k][3] = wa_boxes[k].hi[2];
            fp.water_top[k >> 2][k & 3] = wa_boxes[k].hi[1];
        }
        fp.colour = picture; fp.samples = samples;
        try {
            fp.srv_spilt = gore_gpu_on && opt.gore_level ? q.srv_material : 0u;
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
        pane_window(q.window);   // split screen: only this pane's rectangle
        if (q.window[2] <= q.window[0] + 8 || q.window[3] <= q.window[1] + 8) return;
        q.viewp[0] = v.xscale; q.viewp[1] = v.yscale; q.viewp[2] = v.xcenter + wide_dx; q.viewp[3] = v.ycenter;
        q.screen[0] = game_w; q.screen[1] = 384.0f; q.screen[2] = v.near_z > 0 ? v.near_z : 1.0f;
        q.jitter[0] = jx; q.jitter[1] = jy;
        for (int k = 0; k < 3; ++k) q.light_vec[k] = f.state.light_vec[k];
        q.light_intensity = f.state.light_intensity;
        for (int k = 0; k < 4; ++k) q.shade[k] = f.state.shade[k];
        for (int r = 0; r < 3; ++r) for (int c = 0; c < 3; ++c) q.view_rot[r * 3 + c] = v.view_matrix[c * 3 + r];
        for (int k = 0; k < 3; ++k) q.cam_y_world[k] = v.cam_matrix[3 + k];
        fog_scratch_floats.clear();
        for (const SceneObject& o : f.objects) if (o.radius > 0.0f && o.radius < 1e5f) fog_scratch_floats.push_back(o.radius);
        if (!fog_scratch_floats.empty()) {
            std::nth_element(fog_scratch_floats.begin(), fog_scratch_floats.begin() + fog_scratch_floats.size() / 2, fog_scratch_floats.end());
            q.scene_scale = fog_scratch_floats[fog_scratch_floats.size() / 2];
        }
        {   // the dynamic lights of the frame, as the ray-traced lighting gathers them (its High budget)
            if (!fog_ss_lights) fog_ss_lights = std::make_unique<gdl::rt::Params>();
            *fog_ss_lights = {};
            fog_ss_lights->level = gdl::rt::kHigh;
            fog_ss_lights->scene_scale = q.scene_scale;
            gather_dynamic_lights(ram, f, v, *fog_ss_lights);
            q.light_count = std::min<uint32_t>(fog_ss_lights->light_count, 24);
            for (uint32_t i = 0; i < q.light_count; ++i) q.lights[i] = fog_ss_lights->lights[i];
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
        pane_window(q.window);   // split screen: only this pane's rectangle (the neighbour's depth is another camera's)
        if (q.window[2] <= q.window[0] + 8 || q.window[3] <= q.window[1] + 8) return;
        q.viewp[0] = v.xscale; q.viewp[1] = v.yscale; q.viewp[2] = v.xcenter + wide_dx; q.viewp[3] = v.ycenter;
        q.screen[0] = game_w; q.screen[1] = 384.0f; q.screen[2] = v.near_z > 0 ? v.near_z : 1.0f;
        q.jitter[0] = jx; q.jitter[1] = jy;
        for (int k = 0; k < 3; ++k) q.light_vec[k] = f.state.light_vec[k];
        q.light_intensity = f.state.light_intensity;
        for (int k = 0; k < 4; ++k) q.shade[k] = f.state.shade[k];
        for (int r = 0; r < 3; ++r) for (int c = 0; c < 3; ++c) q.view_rot[r * 3 + c] = v.view_matrix[c * 3 + r];
        for (int k = 0; k < 3; ++k) q.cam_y_world[k] = v.cam_matrix[3 + k];
        // scene scale: the median object radius of the frame (as the ray-traced lighting)
        std::vector<float>& radii = fog_scratch_floats;      // member scratch, capacity kept across frames
        radii.clear();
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
