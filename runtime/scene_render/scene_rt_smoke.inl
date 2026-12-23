    // ---- ray-traced world geometry (RenderOptions::rt_world; docs/raytracing.md section 11)
    std::unordered_map<uint64_t, uint64_t> world_skip;    // objects that cannot join the scene (no mesh, not opaque): not retried before
    // Room left in the static vertex / index buffers for a mesh that only the ray-traced scene needs.
    bool rt_world_room(const Mesh& g) const {
        const size_t nv = g.vertex_count();
        const bool subdivide = opt.geometry_detail != 0 && !opt.snap;
        const uint64_t vb = (subdivide ? nv + g.tris.size() * 6 : nv) * sizeof(Vertex), ib = g.tris.size() * (subdivide ? 96u : 24u);
        return vb_static_used + vb <= kStaticVb * 6 / 10 && ib_static_used + ib <= kStaticIb * 6 / 10;
    }
    // Before the object loop of a frame whose capture carries the culled objects of the node tree: objects with fresh cached
    // records join the acceleration structure now; the others (new, texture slots changed, scrolling textures, a missing
    // texture) are queued in rt_extra_objs and go through the object loop, which builds their records without drawing them.
    void rt_world_prepass(const SceneFrame& f, const ViewState& v) {
        rt_extra_objs.clear();
        world_emitted = world_built = 0;
        rt_drawn_keys.clear();
        // The flat set reserves zero for empty slots. Keep that identity
        // separate so every possible (node, object id) pair remains distinct.
        bool drawn_zero = false;
        for (const SceneObject& o : f.objects) {
            if (const uint64_t key = world_node_key(o)) rt_drawn_keys.insert(key);
            else drawn_zero = true;
        }
        const uint32_t room = gdl::rt::RtLighting::kMaxInstances > f.objects.size() + 600 ?
            gdl::rt::RtLighting::kMaxInstances - static_cast<uint32_t>(f.objects.size()) - 600u : 0u;
        const uint32_t cap = std::min(world_cap, room);
        uint32_t builds = 0;
        // Admission (rt_world_policy.h): the sphere around the camera united with the displayed view volume (widescreen side
        // strips), and an object that was part of the structure last frame is judged against a relaxed region (hysteresis), so
        // nothing is added and dropped every frame while the camera crawls along the boundary. Pass 0 takes the resident
        // objects, pass 1 the new ones: when the instance cap bites it cuts new arrivals, never objects that were already
        // there (a cap that cuts by distance rank would swap the same two objects every frame).
        float key_ld[3];
        rtw::key_light_view(f.state.light_vec, v.view_matrix, &v.cam_matrix[3], key_ld);       // casters toward the key light matter beyond the view volume
        const rtw::Region strict = rtw::make_region(v, opt.aspect, world_radius, 1.0f, key_ld), relaxed = rtw::make_region(v, opt.aspect, world_radius, rtw::kRelaxed, key_ld);
        const uint32_t budget = world_deferred > kWorldColdBacklog ? kWorldColdBudget : kWorldBuildBudget;   // the backlog of the previous frame
        world_hyst_kept = world_dropped_cap = world_deferred = 0;
        auto emit = [&](const SceneObject& e, uint64_t key, WorldRes* w, bool resident) {
            float view_pos[3];
            mat_xform(v.view_matrix, &e.world[9], view_pos);
            if (world_mode == 1) {
                if (!rtw::admit(strict, relaxed, resident, view_pos, e.radius)) return;
                if (resident && !rtw::relevant(strict, view_pos, e.radius)) ++world_hyst_kept;
            }
            if (world_emitted + rt_extra_objs.size() >= cap) { ++world_dropped_cap; return; }
            const Mat34 mv = mat_concat(v.view_matrix, e.world);
            const bool usable = w && w->tex_gen == tex_gen && w->sig == world_sig(e) && rt->has_mesh(w->mesh);
            const bool fresh = usable && !(w->incomplete && rt_frame_no - w->built > 15) && !(w->animated && rt_frame_no - w->built > 8);
            if (fresh || (usable && builds >= budget)) {
                float rows[3][4];
                rows_from(mv, rows);
                rt->add_instance(w->mesh, rows, w->recs.data(), static_cast<uint32_t>(w->recs.size()), w->mask, w->cut);
                if (rt_churn_on) rt_keys.push_back(e.node);
                w->used = rt_frame_no; ++world_emitted;
                return;
            }
            if (builds >= budget) { ++world_deferred; return; }
            if (const auto sk = world_skip.find(key); sk != world_skip.end() && sk->second > rt_frame_no) return;
            world_skip[key] = rt_frame_no + 30;            // cleared when the records are built
            rt_extra_objs.push_back(e);
            rt_extra_objs.back().model_view = mv;
            ++builds;
        };
        // Keep pass order without searching the drawn and residency tables twice.
        // Neither the capture nor the world_res entries are replaced until after this prepass.
        rt_world_pending.clear();
        for (const SceneObject& e : *f.rt_world) {
            const uint64_t node = world_node_key(e);
            if (node ? rt_drawn_keys.count(node) : drawn_zero) continue;
            const uint64_t key = world_key(e);
            const auto it = world_res.find(key);
            WorldRes* w = it == world_res.end() ? nullptr : &it->second;
            if (w && w->used + 1 >= rt_frame_no) emit(e, key, w, true);
            else rt_world_pending.push_back({&e, w, key});
        }
        for (const auto& candidate : rt_world_pending) {
            // An earlier duplicate may just have become resident.
            if (candidate.entry && candidate.entry->used + 1 >= rt_frame_no) continue;
            emit(*candidate.object, candidate.key, candidate.entry, false);
        }
        rt_world_pending.clear();
    }
    // Painted sky backdrop: a mesh that surrounds the camera at a distance (the sky ring of the realm-select hub, object type
    // 12 with 18 panorama panels MOUNT_SKYC01, SKY_SKY02, TOWN_SKY04 ...; the sky domes of outdoor levels such as the castle
    // courtyard, desert ruins and battle trenches match too). Its texels are the light of the sky, not a surface:
    // under ray-traced lighting it was relit as a pre-lit wall (washed-out white columns, one per panel) and, as an instance
    // of the acceleration structure, closed the scene off from the sky. Test: every vertex is far from the eye (nearest at
    // least a quarter of the farthest) and the vertices lie all around it (mean direction short). Rooms and terrain fail the
    // first test (their floor is at the player's feet), distant objects the second.
    static bool backdrop_ring(const Mesh& g, const Mat34& mv, float* ratio_out = nullptr, float* mean_out = nullptr, const GpuMesh* bounds = nullptr) {
        const size_t n = g.vertex_count();
        if (n < 8 || n > 4096 || g.pos.size() < n * 3) return false;
        if (bounds && bounds->bounds_of_source) {
            // Exact early-out: when the bounding sphere of the vertices (centre q, radius r after the transform) has r < 0.6 |q|,
            // every vertex direction is within asin(0.6) of the direction to q, so the mean direction has length >= 0.8 > 0.6
            // and the test below cannot pass (nor can a degenerate vertex change the answer: that returns false as well).
            const float c[3] = {0.5f * (bounds->bmin[0] + bounds->bmax[0]), 0.5f * (bounds->bmin[1] + bounds->bmax[1]), 0.5f * (bounds->bmin[2] + bounds->bmax[2])};
            const float h[3] = {0.5f * (bounds->bmax[0] - bounds->bmin[0]), 0.5f * (bounds->bmax[1] - bounds->bmin[1]), 0.5f * (bounds->bmax[2] - bounds->bmin[2])};
            float q[3];
            mat_xform(mv, c, q);
            float fro = 0.0f;
            for (int k = 0; k < 9; ++k) fro += mv[k] * mv[k];
            const float r = std::sqrt(fro) * std::sqrt(h[0] * h[0] + h[1] * h[1] + h[2] * h[2]) * 1.001f;
            const float dq = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2]);
            if (r < 0.59f * dq) return false;
        }
        float dmin = 1e30f, dmax = 0.0f, sx = 0.0f, sy = 0.0f, sz = 0.0f;
        for (size_t k = 0; k < n; ++k) {
            float p[3];
            mat_xform(mv, &g.pos[k * 3], p);
            const float d = std::sqrt(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]);
            if (!(d > 1e-6f)) return false;
            dmin = std::min(dmin, d); dmax = std::max(dmax, d);
            sx += p[0] / d; sy += p[1] / d; sz += p[2] / d;
        }
        const float ratio = dmin / dmax, mean = std::sqrt(sx * sx + sy * sy + sz * sz) / static_cast<float>(n);
        if (ratio_out) *ratio_out = ratio;
        if (mean_out) *mean_out = mean;
        return ratio > 0.25f && mean < 0.6f;
    }
    // The records of an object that joined the acceleration structure this frame (drawn or world-only) are kept for later frames.
    void rt_world_remember(const SceneObject& o, const Mesh* g, bool cut, bool rt_only) {
        const uint64_t key = world_key(o);
        WorldRes& w = world_res[key];
        const uint32_t sig = world_sig(o);
        const bool refresh = rt_only || w.recs.empty() || w.mesh != g || w.tex_gen != tex_gen || w.sig != sig ||
                             ((w.incomplete || w.animated) && rt_frame_no - w.built > 8) || rt_frame_no - w.built > 30;
        if (refresh) {
            world_bytes -= std::min<uint64_t>(world_bytes, w.recs.size() * sizeof(gdl::rt::GeoRecord));
            w.mesh = g; w.recs = rt_recs; w.mask = cb_class_mask(rt_recs); w.cut = cut;
            w.incomplete = rt_incomplete; w.animated = rt_animated; w.tex_gen = tex_gen; w.sig = sig; w.built = rt_frame_no;
            world_bytes += w.recs.size() * sizeof(gdl::rt::GeoRecord);
        }
        w.used = rt_frame_no;
        if (rt_only) { ++world_emitted; ++world_built; world_skip.erase(key); }
    }
    // Memory bound of the residency: entries unused for a while go (an object that stays in the tree is refreshed every
    // frame it is near), and the table never holds more than kWorldEntries.
    void rt_world_sweep() {
        if ((rt_frame_no & 63u) != 0) return;
        const uint64_t keep = world_mode == 2 ? 3600 : 1200;              // frames
        const size_t max_entries = world_mode == 2 ? 16384 : 6144;
        for (auto it = world_res.begin(); it != world_res.end();) {
            if (rt_frame_no - it->second.used > keep) { world_bytes -= std::min<uint64_t>(world_bytes, it->second.recs.size() * sizeof(gdl::rt::GeoRecord)); it = world_res.erase(it); }
            else ++it;
        }
        if (world_res.size() > max_entries) {
            std::vector<uint64_t> used;
            used.reserve(world_res.size());
            for (const auto& kv : world_res) used.push_back(kv.second.used);
            std::nth_element(used.begin(), used.begin() + static_cast<std::ptrdiff_t>(used.size() - max_entries), used.end());
            const uint64_t cut = used[used.size() - max_entries];
            for (auto it = world_res.begin(); it != world_res.end();) {
                if (it->second.used < cut) { world_bytes -= std::min<uint64_t>(world_bytes, it->second.recs.size() * sizeof(gdl::rt::GeoRecord)); it = world_res.erase(it); }
                else ++it;
            }
        }
        for (auto it = world_skip.begin(); it != world_skip.end();) it = it->second < rt_frame_no ? world_skip.erase(it) : std::next(it);
    }

    // Ray-traced lighting of the opaque picture drawn so far (runtime/gpu/rt). Restores the main-pass bindings.
    void rt_apply(const GuestRam& ram, const SceneFrame& f, const SceneFrame* prev, const D3D12_VIEWPORT& vp, const ViewState& v,
                  const D3D12_CPU_DESCRIPTOR_HANDLE* targets, const D3D12_CPU_DESCRIPTOR_HANDLE& dsv, float jx, float jy) {
        rt_applied = true;
        gpu_mark("rt_begin");
        if (rt->instances() == 0) { rt->reset_history(); if (rtvol) rtvol->reset_history(); return; }      // nothing opaque in 3D (2D screens)
        const auto host_apply_t0 = std::chrono::steady_clock::now();      // GDL_SCENE_RT_PROFILE: host time up to the recording
        rt_ghosts_added = 0;
        if (world_mode > 0) rt_world_sweep();
        // With the world residency a capture that carries the node tree (f.rt_world) replaces the remembered casters; a
        // capture without it (drawn objects only) keeps them longer and within the radius of the world setting
        const bool tree = world_mode > 0 && f.rt_world;
        const uint64_t ghost_life = world_mode == 0 ? kGhostFrames : world_mode == 1 ? 1800 : 7200;
        for (auto it = rt_ghosts.begin(); it != rt_ghosts.end();) {
            RtGhost& gh = it->second;
            if (rt_frame_no - gh.last_seen > ghost_life) { it = rt_ghosts.erase(it); continue; }
            if (gh.last_seen != rt_frame_no) {
                // The game leaves out what lies outside its view. What should be in view and was not drawn is gone (a broken barrel, a
                // dead creature, a taken key): its shadow goes with it.
                float c[3];
                mat_xform(v.view_matrix, gh.world.data() + 9, c);
                if (c[2] > 1.0f) {
                    const float sx = c[0] / c[2] * v.xscale + v.xcenter, sy = c[1] / c[2] * v.yscale + v.ycenter;
                    if (sx > 60.0f && sx < 452.0f && sy > 45.0f && sy < 339.0f) { it = rt_ghosts.erase(it); continue; }
                }
            }
            bool in_range = true;
            if (world_mode == 1) {
                const float dx = gh.world[9] - v.cam_matrix[9], dy = gh.world[10] - v.cam_matrix[10], dz = gh.world[11] - v.cam_matrix[11];
                in_range = std::sqrt(dx * dx + dy * dy + dz * dz) <= world_radius + 30.0f;
            }
            if (!tree && in_range && gh.last_seen != rt_frame_no && gh.still >= 2 && rt->has_mesh(gh.mesh)) {
                float rows[3][4];
                rows_from(mat_concat(v.view_matrix, gh.world), rows);
                rt->add_instance(gh.mesh, rows, gh.recs.data(), static_cast<uint32_t>(gh.recs.size()), gh.mask, gh.cut);
                if (rt_churn_on) rt_keys.push_back(static_cast<uint32_t>(it->first >> 32));
                ++rt_ghosts_added;
            }
            ++it;
        }
        if (rt_churn_on) {
            std::sort(rt_keys.begin(), rt_keys.end());
            rt_churn_tmp.clear();
            std::set_symmetric_difference(rt_keys.begin(), rt_keys.end(), rt_prev_keys.begin(), rt_prev_keys.end(), std::back_inserter(rt_churn_tmp));
            rt_churn = static_cast<uint32_t>(rt_churn_tmp.size());
            rt_prev_keys.swap(rt_keys);
            rt_keys.clear();
        }
        const FrameState& st = f.state;
        gdl::rt::Params p;
        p.level = rt_level; p.gi_level = rt_gi_level;
        p.pt_level = rt_pt_level; p.pt_adaptive = pt_adaptive;
        p.rt_reflections = std::clamp(opt.rt_reflections, 0, 2);
        if (rt_pt_level > 0) p.gi_level = rt_pt_level;
        for (int k = 0; k < 12; ++k) { p.cam_to_world[k] = v.cam_matrix[k]; p.world_to_view[k] = v.view_matrix[k]; }
        if (opt.adaptive_quality && adaptive_scale_ < 0.5f) {
            p.level = std::min(p.level, 1);
            p.gi_level = std::min(p.gi_level, 1);
            p.rt_reflections = std::min(p.rt_reflections, 1);
        } else if (opt.adaptive_quality && adaptive_scale_ < 0.8f) {
            p.level = std::min(p.level, 2);
            p.gi_level = std::min(p.gi_level, 2);
        }
        p.debug_view = opt.rt_debug; p.external_denoiser = rt_ext;
        relight_.fill_rt(p.relight, relight_values, relight::lit_as_play(st.game_state));   // [expofix] lighting mood, specular of the traced lights (scene_relight.h)
        p.shadow_lights = opt.rt_shadow_lights;
        {
            // Bounce / translucent options: the source resolves them into RenderOptions; the offline tools and a
            // direct construction read the environment once (unset = high / 2 / off).
            static const auto env_i = [](const char* name, int dflt) { const char* v = std::getenv(name); return v && *v ? std::atoi(v) : dflt; };
            static const int env_bq = env_i("GDL_SCENE_BOUNCE_QUALITY", 3);
            static const int env_bd = env_i("GDL_SCENE_BOUNCE_DEPTH", 2);
            static const int env_ts = env_i("GDL_SCENE_TRANSLUCENT_SHADOWS", 0);
            p.bounce_quality = opt.bounce_quality >= 0 ? opt.bounce_quality : env_bq;
            p.bounce_depth = opt.bounce_depth >= 0 ? opt.bounce_depth : env_bd;
            p.translucent_shadows = opt.translucent_shadows >= 0 ? opt.translucent_shadows : env_ts;
            static const int env_ao = env_i("GDL_SCENE_RT_ENHANCED_AO", -1);
            p.enhanced_ao_shadows = env_ao >= 0 ? (env_ao != 0) : (rt_level >= gdl::rt::kHigh || rt_pt_level > 0);
            static const int env_rgbt = env_i("GDL_SCENE_RGB_TRANSLUCENT_SHADOWS", -1);
            p.rgb_translucent_shadows = p.translucent_shadows > 0 && (env_rgbt >= 0 ? (env_rgbt != 0) : (relight_.mood > 0 || rt_level >= gdl::rt::kHigh || rt_pt_level > 0));
        }
        p.atmosphere = 0.0f;       // the per-pixel scatter of the composite is retired: rt_volume.h does the volume
        p.width = opt.width; p.height = opt.height;
        const float kx = opt.width / game_w, ky = opt.height / 384.0f;
        const float wx0 = std::max(0.0f, v.clip_xmin), wx1 = std::min(512.0f, v.clip_xmax) + 2.0f * wide_dx;
        const float wy0 = win_y0(v), wy1 = std::min(384.0f, v.clip_ymax);
        p.window[0] = static_cast<uint32_t>(std::floor(wx0 * kx + 0.5f)); p.window[2] = std::min(opt.width, static_cast<uint32_t>(std::floor(wx1 * kx + 0.5f)));
        p.window[1] = static_cast<uint32_t>(std::floor((384.0f - wy1) * ky + 0.5f)); p.window[3] = std::min(opt.height, static_cast<uint32_t>(std::floor((384.0f - wy0) * ky + 0.5f)));
        pane_window(p.window);   // split screen: only this pane's rectangle (its history stays its own)
        p.viewp[0] = v.xscale; p.viewp[1] = v.yscale; p.viewp[2] = v.xcenter + wide_dx; p.viewp[3] = v.ycenter;
        if (prev) {
            const ViewState& pv = prev->view;
            p.viewp_prev[0] = pv.xscale; p.viewp_prev[1] = pv.yscale;
            p.viewp_prev[2] = pv.xcenter + wide_dx; p.viewp_prev[3] = pv.ycenter;
            float c2p[3][4];
            rows_from(mat_concat(pv.view_matrix, v.cam_matrix), c2p);
            std::memcpy(p.cur_to_prev, c2p, sizeof c2p);
        } else {
            std::memcpy(p.viewp_prev, p.viewp, sizeof p.viewp);
            const float id[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
            std::memcpy(p.cur_to_prev, id, sizeof id);
        }
        p.screen[0] = game_w; p.screen[1] = 384.0f; p.screen[2] = v.near_z > 0 ? v.near_z : 1.0f;
        p.jitter[0] = jx; p.jitter[1] = jy; p.prev_jitter[0] = rt_last_jit[0]; p.prev_jitter[1] = rt_last_jit[1];
        for (int k = 0; k < 3; ++k) p.light_vec[k] = st.light_vec[k];
        p.light_intensity = st.light_intensity;
        for (int k = 0; k < 4; ++k) p.shade[k] = st.shade[k];
        for (int r = 0; r < 3; ++r) for (int c = 0; c < 3; ++c) p.view_rot[r * 3 + c] = v.view_matrix[c * 3 + r];
        for (int k = 0; k < 3; ++k) p.cam_y_world[k] = v.cam_matrix[3 + k];
        float clear[4];
        argb_to_rgba(st.clear_colour, clear);
        for (int k = 0; k < 3; ++k) p.clear_rgb[k] = clear[k];
        if (sky_level) sky_environment(p.clear_rgb, sky_realm_of(ram, f));   // sky option: rays that leave the scene see the measured sky
        if (!rt_radii.empty()) {
            std::nth_element(rt_radii.begin(), rt_radii.begin() + rt_radii.size() / 2, rt_radii.end());
            p.scene_scale = rt_radii[rt_radii.size() / 2];
        }
        { gdl::rt::RtLighting::HostTimer ht(rt.get(), "host_lights"); gather_dynamic_lights(ram, f, v, p); spfx_rt_lights(p); gore_fx_lights(f, v, p, std::min<unsigned>(gdl::rt::kMaxLights, 24u));
          // [lights] baked light sources, hero light, living flames: the same list, after the frame's own lights
          if (light_sources.any()) light_sources.apply(ram, f, v, geo, tsrc, p, opt.sync, [&](uint32_t tid, const SceneObject* o) -> int {
              if (finish_for(ram, tid).second) return 1;
              // [lightfix] a lamp glow without a luminous name: additive (as gather_dynamic_lights lights it), compact, bright and warm
              if (!o || o->radius > 6.0f) return 0;
              const Mesh* m = geo.get(ram, *o);
              if (!m || gpu_mesh(ram, *m).shade == 1 || gpu_mesh(ram, *m).shade == 3) return 0;      // never a game-lit actor's glow
              const DrawState ds = object_state(*o, *m, o->model_view[11], f.state.shade);
              const bool additive = (ds.blend_src == 1 && ds.blend_dst == 4) || (ds.blend_src == 4 && ds.blend_dst == 1);
              return light_sources_lamp_glow(additive, o->radius, texture(ram, tid).emitter_rgb) ? 2 : 0; }); }
        p.history_valid = prev != nullptr && rt_last_frame && rt_pane_kept;
        p.srv_depth = kSrvDepth; p.srv_gbuf = kSrvGbuf; p.srv_albedo = kSrvAlbedo;
        p.srv_motion = kSrvPostMv; p.srv_colour = kSrvDst; p.srv_material = kSrvMaterial;
        stats.pt_lights = rt_pt_level > 0 ? p.light_count : 0;
        if (rt_water) {
            water_frame.relight_on = p.relight.on;
            water_frame.relight[0] = p.relight.curve[0]; water_frame.relight[1] = p.relight.curve[1];
            water_frame.relight[2] = p.relight.curve[2]; water_frame.relight[3] = p.relight.pre_scale;
            water_frame.relight_emit = relight_values.rt_emit;
            uint32_t wl = 0;
            for (uint32_t li = 0; li < p.light_count && wl < 16u; ++li) {
                const auto& l = p.lights[li];
                if (l.direction_kind[3] > 0.5f || !(l.color_intensity[3] > 0.0f) || !(l.position_range[3] > 0.0f)) continue;
                std::memcpy(water_frame.light_pos[wl], l.position_range, 16);
                std::memcpy(water_frame.light_col[wl], l.color_intensity, 16);
                ++wl;
            }
            water_frame.light_count = wl;
        }
        // PSComposite only reads kSrvDst (u4.z) in its screen-space fallback (p.rt_reflections == 0, quality.z >= 3) on pixels
        // whose G-buffer material is 7 (metal) or 8 (opaque non-water-pass water). Skip the 4K copy + barriers otherwise.
        if (p.rt_reflections == 0 && (rt_level >= gdl::rt::kHigh || rt_pt_level > 0) && rt_has_ssr_surface) copy_destination(p.window);
        if (rt_debug_log)
            std::fprintf(stderr, "rt: light %.3f %.3f %.3f I %.1f shade %.1f %.1f %.1f %.1f scale %.2f instances %u blas %u lights %u window %u %u %u %u camY %.2f %.2f %.2f\n",
                         st.light_vec[0], st.light_vec[1], st.light_vec[2], st.light_intensity, st.shade[0], st.shade[1], st.shade[2], st.shade[3],
                         p.scene_scale, rt->instances(), rt->blas_count(), p.light_count, p.window[0], p.window[1], p.window[2], p.window[3],
                         p.cam_y_world[0], p.cam_y_world[1], p.cam_y_world[2]);
        const D3D12_RESOURCE_STATES sr = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        D3D12_RESOURCE_BARRIER b[5] = {transition(depth.get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, sr),
                                       transition(motion.get(), D3D12_RESOURCE_STATE_RENDER_TARGET, sr),
                                       transition(gbuf.get(), D3D12_RESOURCE_STATE_RENDER_TARGET, sr),
                                       transition(albedo.get(), D3D12_RESOURCE_STATE_RENDER_TARGET, sr),
                                       transition(material.get(), D3D12_RESOURCE_STATE_RENDER_TARGET, sr)};
        cmd->ResourceBarrier(5, b);
        const D3D12_CPU_DESCRIPTOR_HANDLE c = rtv(0);
        cmd->OMSetRenderTargets(1, &c, FALSE, nullptr);
        cmd->RSSetViewports(1, &vp);
        set_scissor(true, v);
        if (gdl::rt::RtLighting::profiling())
            rt->host_ms("host_apply", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - host_apply_t0).count());
        // A throw in execute (a target or pipeline that could not be made) happens on the CPU while recording; the rt textures'
        // states are tracked as recorded, so the list stays valid. The G-buffer / motion barriers below and the main-pass rebind
        // are still emitted, the frame completes without the lighting, and ray tracing is off from the next frame (one message).
        // (set_rt_level / set_pt_level can turn it on again deliberately.)
        bool rt_failed_now = false;
        try { rt->execute(cmd.get(), p); }
        catch (const std::exception& e) { rt_failed_now = true; std::fprintf(stderr, "scene: ray-traced lighting failed (%s): ray tracing is off for this session\n", e.what()); }
        catch (...) { rt_failed_now = true; std::fprintf(stderr, "scene: ray-traced lighting failed (unknown error): ray tracing is off for this session\n"); }
        if (rt_failed_now) {
            rt_level = 0; rt_gi_level = 0; rt_pt_level = 0;
        } else {
            gpu_mark("rt_lighting");
            rt_traced = true;
            rt_volume_apply(ram, f, prev, v, p);
            gpu_mark("rt_volume");
        }
        for (auto& x : b) std::swap(x.Transition.StateBefore, x.Transition.StateAfter);
        cmd->ResourceBarrier(5, b);
        // the main pass again
        set_graphics_root_signature(root.get());
        cmd->SetGraphicsRootConstantBufferView(1, fx->cb_frame->GetGPUVirtualAddress());
        set_graphics_root_descriptor_table(4, kSrvDst);
        cmd->OMSetRenderTargets(n_targets, targets, FALSE, &dsv);
        cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        D3D12_INDEX_BUFFER_VIEW ibv{ib_static->GetGPUVirtualAddress(), static_cast<UINT>(kStaticIb), DXGI_FORMAT_R32_UINT};
        cmd->IASetIndexBuffer(&ibv);
        bound_vb = -1;
        refraction_copy_at = ~0u;
    }

    // GPU time of the frame recorded in a context; only when that frame has finished
    void read_gpu_time(FrameCtx& c) {
        if (!c.submitted || fence->GetCompletedValue() < c.fence) return;
        uint64_t* ticks = nullptr;
        UINT64 freq = 0;
        D3D12_RANGE rr{0, pass_n[&c - ctx] ? 8 * (static_cast<SIZE_T>(kPassPre) + 1) : 16};
        if (SUCCEEDED(queue->GetTimestampFrequency(&freq)) && freq && SUCCEEDED(c.query_buf->Map(0, &rr, reinterpret_cast<void**>(&ticks)))) {
            last_gpu_ms = static_cast<double>(ticks[1] - ticks[0]) * 1000.0 / static_cast<double>(freq);
            if (c.fence != c.timing_fence) pass_profiler_frame(c, ticks, static_cast<double>(freq));
            c.query_buf->Unmap(0, nullptr);
            const bool new_adaptive_sample = c.fence != c.timing_fence;
            if (new_adaptive_sample) c.timing_fence = c.fence;
            if (opt.adaptive_quality && new_adaptive_sample) {
                const double target = opt.adaptive_quality == 1 ? 8.0 : 11.0;
                const float minimum = opt.adaptive_quality == 1 ? 0.35f : 0.5f;
                if (last_gpu_ms > target * 1.08) adaptive_scale_ = std::max(minimum, adaptive_scale_ - 0.07f);
                else if (last_gpu_ms < target * 0.72) adaptive_scale_ = std::min(1.0f, adaptive_scale_ + 0.025f);
            } else if (!opt.adaptive_quality) {
                adaptive_scale_ = 1.0f;
            }
        }
        stats.gpu_ms = last_gpu_ms;
        stats.quality_scale = adaptive_scale_;
    }
    void read_gpu_time() {
        uint64_t newest = 0;
        for (const FrameCtx& c : ctx) newest = std::max(newest, c.fence);
        for (FrameCtx& c : ctx) if (c.fence == newest) { read_gpu_time(c); break; }
    }
    double last_gpu_ms = 0;
    float adaptive_scale_ = 1.0f;

    // ---- smoke on the arcade grid (SmokeMode::kArcadeRatio)
    D3D12_RECT lo_window(const ViewState& v) const {
        const float x0 = std::max(0.0f, v.clip_xmin), x1 = std::min(512.0f, v.clip_xmax) + 2.0f * wide_dx;
        const float y0 = win_y0(v), y1 = std::min(384.0f, v.clip_ymax);
        D3D12_RECT r;
        r.left = static_cast<LONG>(std::floor(x0 + 0.5f)); r.right = std::min(static_cast<LONG>(lo_w), static_cast<LONG>(std::floor(x1 + 0.5f)));
        r.top = static_cast<LONG>(std::floor(384.0f - y1 + 0.5f)); r.bottom = static_cast<LONG>(std::floor(384.0f - y0 + 0.5f));
        return r;
    }

    // The scene so far, brought to the arcade grid: colour box-filtered and stored as dithered 5-6-5
    // (lo_colour, with a copy in lo_base), depth at the arcade pixel centres (lo_depth). Leaves the
    // arcade targets bound for the particle draws.
    void smoke_lo_begin(const ViewState& v) {
        if (opt.msaa > 1) {
            D3D12_RESOURCE_BARRIER b[2] = {transition(colour.get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_RESOLVE_SOURCE),
                                           transition(dst_copy.get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RESOLVE_DEST)};
            cmd->ResourceBarrier(2, b);
            cmd->ResolveSubresource(dst_copy.get(), 0, colour.get(), 0, kColour);
            for (auto& x : b) std::swap(x.Transition.StateBefore, x.Transition.StateAfter);
            cmd->ResourceBarrier(2, b);
        } else {
            copy_destination();
        }
        D3D12_RESOURCE_BARRIER db = transition(depth.get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        cmd->ResourceBarrier(1, &db);
        const D3D12_VIEWPORT lvp{0, 0, static_cast<float>(lo_w), static_cast<float>(lo_h), 0, 1};
        const D3D12_RECT full{0, 0, static_cast<LONG>(lo_w), static_cast<LONG>(lo_h)};
        cmd->RSSetViewports(1, &lvp);
        cmd->RSSetScissorRects(1, &full);
        const D3D12_CPU_DESCRIPTOR_HANDLE lc = rtv(3), ld = dsv_at(1);
        cmd->OMSetRenderTargets(1, &lc, FALSE, nullptr);
        set_graphics_root_descriptor_table(2, kSrvDst);
        set_pipeline_state(pso_down.get());
        cmd->DrawInstanced(3, 1, 0, 0);
        cmd->OMSetRenderTargets(0, nullptr, FALSE, &ld);
        set_graphics_root_descriptor_table(4, kSrvDepth);
        set_pipeline_state(pso_down_depth.get());
        cmd->DrawInstanced(3, 1, 0, 0);
        std::swap(db.Transition.StateBefore, db.Transition.StateAfter);
        cmd->ResourceBarrier(1, &db);
        // keep the starting picture: the ratio is result / start
        D3D12_RESOURCE_BARRIER b[2] = {transition(lo_colour.get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE),
                                       transition(lo_base.get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST)};
        cmd->ResourceBarrier(2, b);
        cmd->CopyResource(lo_base.get(), lo_colour.get());
        for (auto& x : b) std::swap(x.Transition.StateBefore, x.Transition.StateAfter);
        cmd->ResourceBarrier(2, b);
        ++stats.copies;
        // particle draws: the projection maps the game width onto the viewport, one arcade pixel per pixel
        const D3D12_VIEWPORT pvp{0, 0, game_w, 384.0f, 0, 1};
        const D3D12_RECT win = lo_window(v);
        lo_particle_vp = pvp; lo_particle_win = win;
        cmd->RSSetViewports(1, &pvp);
        cmd->RSSetScissorRects(1, &win);
        cmd->OMSetRenderTargets(1, &lc, FALSE, &ld);
        set_graphics_root_descriptor_table(4, kSrvLoCopy);
        gpu_mark("smoke_begin");
    }
    D3D12_VIEWPORT lo_particle_vp{};          // the particle-draw state of the open arcade-grid pass (smoke_lo_copy restores it)
    D3D12_RECT lo_particle_win{};

    // The destination-copy box under one particle (arcade pixels, y down; one pixel of margin). False: nothing on the grid.
    bool smoke_lo_box(float x0, float y0, float x1, float y1, D3D12_BOX& box) const {
        box.left = static_cast<UINT>(std::max(0.0f, std::floor(x0) - 1.0f)); box.top = static_cast<UINT>(std::max(0.0f, std::floor(y0) - 1.0f));
        const float r = std::min(static_cast<float>(lo_w), std::ceil(x1) + 1.0f), bt = std::min(static_cast<float>(lo_h), std::ceil(y1) + 1.0f);
        if (!(r > box.left && bt > box.top) || x1 < 0.0f || y1 < 0.0f) return false;
        box.right = static_cast<UINT>(r); box.bottom = static_cast<UINT>(bt); box.front = 0; box.back = 1;
        return true;
    }
    // Refreshes the destination copy under a set of particles. A texel-for-texel draw per box (PSLoRefresh, scissored),
    // with one pair of transitions for the set: the copy command it replaces cost about 7 us of GPU time per particle (the
    // particle-by-particle chain of a smoke cloud is 40-60 long in the sky levels), the draw a fraction of that. Leaves
    // the particle-draw targets, viewport and scissor bound again; the next submit() rebinds pipeline and tables.
    void smoke_lo_copy(const std::vector<D3D12_BOX>& boxes) {
        D3D12_RESOURCE_BARRIER b[2] = {transition(lo_colour.get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
                                       transition(lo_copy.get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET)};
        cmd->ResourceBarrier(2, b);
        const D3D12_CPU_DESCRIPTOR_HANDLE target = rtv(kRtvLoCopy), lc = rtv(3), ld = dsv_at(1);
        const D3D12_VIEWPORT lvp{0, 0, static_cast<float>(lo_w), static_cast<float>(lo_h), 0, 1};
        cmd->OMSetRenderTargets(1, &target, FALSE, nullptr);
        cmd->RSSetViewports(1, &lvp);
        set_pipeline_state(pso_lo_refresh.get());
        set_graphics_root_descriptor_table(2, kSrvLoColour);
        for (const D3D12_BOX& box : boxes) {
            const D3D12_RECT r{static_cast<LONG>(box.left), static_cast<LONG>(box.top), static_cast<LONG>(box.right), static_cast<LONG>(box.bottom)};
            cmd->RSSetScissorRects(1, &r);
            cmd->DrawInstanced(3, 1, 0, 0);
        }
        for (auto& x : b) std::swap(x.Transition.StateBefore, x.Transition.StateAfter);
        cmd->ResourceBarrier(2, b);
        cmd->OMSetRenderTargets(1, &lc, FALSE, &ld);
        cmd->RSSetViewports(1, &lo_particle_vp);
        cmd->RSSetScissorRects(1, &lo_particle_win);
        stats.copies += static_cast<uint32_t>(boxes.size());
    }
    // The particles of one multiply system on the arcade grid, exact 5-6-5 path. Each particle reads the destination copy
    // only at its own pixels, all inside its box, and writes only there (no depth writes). So consecutive particles whose
    // boxes overlap none of the others of their batch share one refresh of the copy and one draw, and every pixel gets the
    // value of the particle-by-particle form (sparse sparkles and debris: up to 10 ms of serialised copies per frame
    // before). A batch ends at the first particle whose box meets one of the batch.
    std::vector<D3D12_BOX> lo_boxes;
    std::vector<std::pair<uint32_t, uint32_t>> lo_runs;    // first vertex, vertex count
    std::vector<uint64_t> lo_tiles;                        // 8 x 8 pixel tiles touched by the batch (a quick pre-test)
    bool smoke_lo_draw(const Vertex* vv, uint32_t n, uint32_t first, const DrawState& ds, DrawCB& cb, const Tex& t0) {
        const uint32_t tw = (lo_w + 7) / 8, th = (lo_h + 7) / 8, words = (tw * th + 63) / 64;
        lo_tiles.assign(words, 0);
        lo_boxes.clear(); lo_runs.clear();
        auto flush = [&]() -> bool {
            if (lo_boxes.empty()) return true;
            smoke_lo_copy(lo_boxes);
            if (!submit(ds, cb, &t0, nullptr, false, false)) return false;
            for (const auto& r : lo_runs) cmd->DrawInstanced(r.second, 1, r.first, 0);
            lo_boxes.clear(); lo_runs.clear();
            std::fill(lo_tiles.begin(), lo_tiles.end(), 0);
            return true;
        };
        for (uint32_t k = 0; k < n; k += 3) {
            const Vertex* tv = vv + k;
            const float bx0 = std::min({tv[0].pos[0], tv[1].pos[0], tv[2].pos[0]}), bx1 = std::max({tv[0].pos[0], tv[1].pos[0], tv[2].pos[0]});
            const float by0 = std::min({tv[0].pos[1], tv[1].pos[1], tv[2].pos[1]}), by1 = std::max({tv[0].pos[1], tv[1].pos[1], tv[2].pos[1]});
            D3D12_BOX box;
            if (!smoke_lo_box(bx0, 384.0f - by1, bx1, 384.0f - by0, box)) continue;      // off the grid
            const uint32_t tx0 = box.left / 8, ty0 = box.top / 8;
            const uint32_t tx1 = std::min(tw - 1, (box.right - 1) / 8), ty1 = std::min(th - 1, (box.bottom - 1) / 8);
            bool hit = false;
            for (uint32_t ty = ty0; ty <= ty1 && !hit; ++ty)
                for (uint32_t tx = tx0; tx <= tx1; ++tx) { const uint32_t i = ty * tw + tx; if (lo_tiles[i >> 6] >> (i & 63) & 1u) { hit = true; break; } }
            if (hit)      // a shared tile: exact test against the boxes of the batch
                for (const D3D12_BOX& b : lo_boxes)
                    if (box.left < b.right && b.left < box.right && box.top < b.bottom && b.top < box.bottom) { if (!flush()) return false; break; }
            for (uint32_t ty = ty0; ty <= ty1; ++ty)
                for (uint32_t tx = tx0; tx <= tx1; ++tx) { const uint32_t i = ty * tw + tx; lo_tiles[i >> 6] |= uint64_t(1) << (i & 63); }
            lo_boxes.push_back(box);
            if (!lo_runs.empty() && lo_runs.back().first + lo_runs.back().second == first + k) lo_runs.back().second += 3;
            else lo_runs.emplace_back(first + k, 3u);
        }
        return flush();
    }

    // Ratio = result / start on the arcade grid, its dither-free envelope, and the multiply onto the picture.
    void smoke_lo_end(const D3D12_CPU_DESCRIPTOR_HANDLE* targets, const D3D12_CPU_DESCRIPTOR_HANDLE& dsv, const D3D12_VIEWPORT& vp, const ViewState& v) {
        gpu_mark("smoke_draw");
        const D3D12_VIEWPORT lvp{0, 0, static_cast<float>(lo_w), static_cast<float>(lo_h), 0, 1};
        const D3D12_RECT full{0, 0, static_cast<LONG>(lo_w), static_cast<LONG>(lo_h)};
        cmd->RSSetViewports(1, &lvp);
        cmd->RSSetScissorRects(1, &full);
        D3D12_RESOURCE_BARRIER b[2] = {transition(lo_colour.get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
                                       transition(lo_ratio.get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET)};
        cmd->ResourceBarrier(2, b);
        const D3D12_CPU_DESCRIPTOR_HANDLE rr = rtv(4), rs = rtv(5), c = rtv(0);
        cmd->OMSetRenderTargets(1, &rr, FALSE, nullptr);
        set_graphics_root_descriptor_table(2, kSrvLoColour);
        set_graphics_root_descriptor_table(3, kSrvLoBase);
        set_pipeline_state(pso_ratio.get());
        cmd->DrawInstanced(3, 1, 0, 0);
        for (auto& x : b) std::swap(x.Transition.StateBefore, x.Transition.StateAfter);
        b[0] = transition(lo_smooth.get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
        cmd->ResourceBarrier(2, b);          // ratio readable, smooth writable
        cmd->OMSetRenderTargets(1, &rs, FALSE, nullptr);
        set_graphics_root_descriptor_table(2, kSrvLoRatio);
        set_pipeline_state(pso_smooth.get());
        cmd->DrawInstanced(3, 1, 0, 0);
        b[0] = transition(lo_smooth.get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        b[1] = transition(lo_colour.get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
        cmd->ResourceBarrier(2, b);
        // onto the picture, inside the 3D window
        cmd->RSSetViewports(1, &vp);
        set_scissor(true, v);
        cmd->OMSetRenderTargets(1, &c, FALSE, nullptr);
        set_graphics_root_descriptor_table(2, kSrvLoRatio);
        set_graphics_root_descriptor_table(3, kSrvLoSmooth);
        set_pipeline_state(pso_apply.get());
        cmd->DrawInstanced(3, 1, 0, 0);
        cmd->OMSetRenderTargets(n_targets, targets, FALSE, &dsv);
        set_graphics_root_descriptor_table(4, kSrvDst);
        ++stats.smoke_passes;
        gpu_mark("smoke_end");
    }

    // Emissive bloom: the 3D picture (no HUD or text yet) through a bright pass that keeps saturated light only
    // (lava, fire, torches, magic, coloured glows; white stone, snow and UI white stay out), at a quarter of the size,
    // blurred both ways and added to the colour target inside the 3D window.
    void bloom_pass(const ViewState& v, const D3D12_VIEWPORT& full) {
        copy_destination_for_read();                     // single-sample copy of the scene so far (resolve with MSAA)
        const D3D12_VIEWPORT q{0, 0, static_cast<float>(bloom_w), static_cast<float>(bloom_h), 0, 1};
        const D3D12_RECT qr{0, 0, static_cast<LONG>(bloom_w), static_cast<LONG>(bloom_h)};
        cmd->RSSetViewports(1, &q);
        cmd->RSSetScissorRects(1, &qr);
        auto pass = [&](ID3D12Resource* target, unsigned rtv_index, uint32_t source, ID3D12PipelineState* state) {
            D3D12_RESOURCE_BARRIER b = transition(target, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
            cmd->ResourceBarrier(1, &b);
            const D3D12_CPU_DESCRIPTOR_HANDLE t = rtv(rtv_index);
            cmd->OMSetRenderTargets(1, &t, FALSE, nullptr);
            set_graphics_root_descriptor_table(2, source);
            set_pipeline_state(state);
            cmd->DrawInstanced(3, 1, 0, 0);
            std::swap(b.Transition.StateBefore, b.Transition.StateAfter);
            cmd->ResourceBarrier(1, &b);
        };
        pass(bloom_a.get(), 9, kSrvDst, pso_bloom_down.get());
        pass(bloom_b.get(), 10, kSrvBloomA, pso_bloom_h.get());
        pass(bloom_a.get(), 9, kSrvBloomB, pso_bloom_v.get());
        cmd->RSSetViewports(1, &full);
        set_scissor(true, v);
        const D3D12_CPU_DESCRIPTOR_HANDLE c = rtv(0);
        cmd->OMSetRenderTargets(1, &c, FALSE, nullptr);
        set_graphics_root_descriptor_table(2, kSrvBloomA);
        set_pipeline_state(pso_bloom_add.get());
        cmd->DrawInstanced(3, 1, 0, 0);
        set_graphics_root_descriptor_table(4, kSrvDst);
    }

    void smoke_resolve() {
        if (opt.msaa > 1) {
            D3D12_RESOURCE_BARRIER b[4] = {transition(colour.get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_RESOLVE_SOURCE),
                                           transition(accum.get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_RESOLVE_SOURCE),
                                           transition(dst_copy.get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RESOLVE_DEST),
                                           transition(accum_res.get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RESOLVE_DEST)};
            cmd->ResourceBarrier(4, b);
            cmd->ResolveSubresource(dst_copy.get(), 0, colour.get(), 0, kColour);
            cmd->ResolveSubresource(accum_res.get(), 0, accum.get(), 0, kAccum);
            for (auto& x : b) std::swap(x.Transition.StateBefore, x.Transition.StateAfter);
            cmd->ResourceBarrier(4, b);
        } else {
            copy_destination();
            const D3D12_RESOURCE_BARRIER b = transition(accum.get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            cmd->ResourceBarrier(1, &b);
        }
        const D3D12_CPU_DESCRIPTOR_HANDLE c = rtv(0);
        cmd->OMSetRenderTargets(1, &c, FALSE, nullptr);
        set_graphics_root_descriptor_table(2, kSrvAccum);
        set_graphics_root_descriptor_table(4, kSrvDst);
        set_pipeline_state(pso_smoke.get());
        cmd->DrawInstanced(3, 1, 0, 0);
        if (opt.msaa == 1) {
            const D3D12_RESOURCE_BARRIER b = transition(accum.get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
            cmd->ResourceBarrier(1, &b);
        }
    }

    uint32_t refresh_texture_state(const GuestRam& ram) {
        uint32_t changed = 0;
        if (!tsrc) return 0;
        for(auto* cache:{&tex_cache,&hud_tex_cache,&hud_hd_tex_cache})for (auto& kv : *cache) {
            if (!kv.second.valid || kv.first == kNoTexture) continue;
            TextureDesc d;
            if (!tsrc->describe(ram, kv.first, d)) continue;
            const int16_t slot = ((d.flags & 0x20) && d.uv_slot < 20) ? static_cast<int16_t>(d.uv_slot) : static_cast<int16_t>(-1);
            if (slot != kv.second.uv_slot) { kv.second.uv_slot = slot; ++changed; }
        }
        return changed;
    }
