// Member definitions of SceneRenderer::Impl (included inside the struct): sky and atmosphere (`sky_quality`, scene_sky.h,
// docs/NEXTGEN_OPTIONS_sky.md).
//   sky_init()              construction: level from RenderOptions::sky_quality or GDL_SCENE_SKY; nothing exists when off
//   sky_environment(rgb)    the sky colour measured two frames ago, blended into the colour that environment lighting and
//                           ray-traced rays leaving the scene use (open-air levels only); returns false when it does not apply
//   sky_background(...)     after the clear: the sky where the level draws nothing
//   sky_aerial_apply(...)   after the opaque scene, before the first translucent draw: aerial perspective, backdrop, clouds
//   sky_end_frame()         before the command list closes
// A failure switches the option off with one message; the frame is then the renderer's own.

    std::unique_ptr<SkyPass> sky;
    int sky_level = 0;
    bool sky_done = false;                // aerial pass recorded this frame
    bool sky_ready = false;               // prepare() ran this frame
    bool sky_env_read = false;
    float sky_table[SkyPass::kLutEntries][4] = {};
    bool sky_table_valid = false;
    double sky_ms = 0.0;
    SkyFrame sky_frame;
    uint32_t sky_key = 0;                 // level id / game state / realm of the last frame (level change detection)
    bool sky_key_valid = false;

    // the level the option asks for (0 off, 1 enhanced, 2 ultra); also read before the shaders are compiled (backdrop upscaling)
    int sky_level_wanted() const {
        int level = opt.sky_quality >= 0 ? opt.sky_quality : sky_quality_parse(std::getenv("GDL_SCENE_SKY"));
        if (level < 0) level = 0;
        // draw distance max is the distance fade of the aerial perspective / height fog (scene_draw_distance.h): with the sky option off the
        // atmosphere pass still runs at its enhanced level instead of the fog table's exponential haze (GDL_SCENE_SKY_NO_MAXFOG keeps the table haze)
        if (level == 0 && draw_mode >= kDrawMax && !std::getenv("GDL_SCENE_SKY_NO_MAXFOG")) level = 1;
        if (opt.exact565 || !opt.three_d) level = 0;
        return std::min(level, 2);
    }
    bool sky_backdrop_on = false;         // the scene shader carries the backdrop upscaling variant (below)

    // The scene shader text for the sky option: with it off the text is returned as it is (the arcade shader is untouched);
    // with it on, a Catmull-Rom backdrop sampler (scene_sky_shaders.h) is spliced in and the two texture fetches of
    // colour_base() call it: the far painted ring's low-res light maps are magnified as much as its colour texture, so both
    // get the upscaling. A missing anchor (the shader changed) leaves the text as it is and disables the upscaling.
    std::string sky_backdrop_source(std::string source) {
        sky_backdrop_on = false;
        const int level = sky_level_wanted();
        if (!level || std::getenv("GDL_SCENE_SKY_NO_UPSCALE")) return source;
        static const char* const anchor = "float fog_factor(float oow) {";
        static const char* const f0 = "t = sample_tex(tex0, uv, gx, gy, (flags & F_CLAMP_S0) != 0, (flags & F_CLAMP_T0) != 0);";
        static const char* const f1 = "float4 l = sample_tex(tex1, i.uv2, ddx(i.uv2), ddy(i.uv2), (flags & F_CLAMP_S1) != 0, (flags & F_CLAMP_T1) != 0);";
        const size_t a = source.find(anchor), p0 = source.find(f0), p1 = source.find(f1);
        if (a == std::string::npos || p0 == std::string::npos || p1 == std::string::npos || p1 < p0) {
            std::fprintf(stderr, "scene renderer: sky backdrop upscaling not available (scene shader anchors moved)\n");
            return source;
        }
        // the later anchor first, so p0 stays valid
        source.replace(p1, std::strlen(f1), "float4 l = sample_tex_far(tex1, i.uv2, ddx(i.uv2), ddy(i.uv2), (flags & F_CLAMP_S1) != 0, (flags & F_CLAMP_T1) != 0, i);");
        source.replace(p0, std::strlen(f0), "t = sample_tex_far(tex0, uv, gx, gy, (flags & F_CLAMP_S0) != 0, (flags & F_CLAMP_T0) != 0, i);");
        source.insert(a, kSkyBackdropHlsl);
        source.insert(0, level > 1 ? "#define SKY_BACKDROP_ULTRA 1\n" : "#define SKY_BACKDROP_ULTRA 0\n");
        sky_backdrop_on = true;
        return source;
    }

    void sky_init() {
        const int level = sky_level_wanted();
        sky_level = level;
        if (!sky_level) return;
        try {
            sky = std::make_unique<SkyPass>(device.get(), opt.msaa, sky_level, opt.width, opt.height, opt.shader_cache_dir, srv_heap.get(), kSrvSky);
            UINT64 freq = 0;
            if (SUCCEEDED(queue->GetTimestampFrequency(&freq))) sky->set_timestamp_frequency(freq);
        } catch (const std::exception& e) {
            std::fprintf(stderr, "scene renderer: sky and atmosphere not available: %s\n", e.what());
            sky.reset();
            sky_level = 0;
        }
    }

    // frame start (context ctx_index has finished its previous frame): read the table that frame measured
    void sky_reset_level() {
        if (sky) sky->reset_history();
        sky_table_valid = sky_key_valid = false;
        sky_ms = 0.0;
    }

    void sky_begin_frame(const GuestRam& ram, const SceneFrame& f) {
        sky_done = false; sky_ready = false; sky_env_read = false;
        if (!sky) return;
        // Reject stale readbacks before environment lighting samples the
        // table, even if the game changed levels without a cache flush.
        if (opt.three_d && !f.objects.empty()) {
            const uint32_t key = ram.u32(0x8021CBE8u) * 31u + f.state.game_state * 7u + static_cast<uint32_t>(sky_realm_of(ram, f) + 1);
            if (sky_key_valid && key != sky_key) sky_reset_level();
            sky_key = key; sky_key_valid = true;
        }
        double ms = 0.0;
        float t[SkyPass::kLutEntries][4];
        if (sky->read_back(ctx_index, t, ms)) {
            sky_ms = ms;
            if (t[16][2] > 0.5f) { std::memcpy(sky_table, t, sizeof t); sky_table_valid = true; }
            static const bool debug = std::getenv("GDL_SCENE_SKY_DEBUG") != nullptr;
            if (debug) {
                std::fprintf(stderr, "sky: %.3f ms, open %.3f far %.3f frames %.0f void %.0f y %.1f, table", ms, t[16][0], t[16][1], t[16][2], t[16][3], t[17][3]);
                for (int k = 0; k < 16; ++k) std::fprintf(stderr, " %02X%02X%02X", static_cast<int>(std::clamp(t[k][0], 0.0f, 1.0f) * 255),
                                                       static_cast<int>(std::clamp(t[k][1], 0.0f, 1.0f) * 255), static_cast<int>(std::clamp(t[k][2], 0.0f, 1.0f) * 255));
                std::fputc('\n', stderr);
            }
        }
    }

    // realm id of the frame: the gore tracker's, else the game's (0x8021CE90) during gameplay
    static int sky_realm_of(const GuestRam& ram, const SceneFrame& f) {
        if (f.gore.realm >= 0) return f.gore.realm;
        if (!relight::lit_as_play(f.state.game_state)) return -1;   // [expofix] the level-start frame knows its realm too
        const uint32_t realm = ram.u32(0x8021CE90u);
        return realm <= 255 ? static_cast<int>(realm) : -1;
    }

    // Hemisphere irradiance of the measured sky (cosine-weighted bins above the horizon), for environment and ray-traced
    // lighting; blended with `rgb` (the clear colour) by how much open sky the level shows. Open-air realms only.
    bool sky_environment(float rgb[3], int realm) {
        if (!sky || !sky_table_valid) return false;
        const SkyRealm art = sky_realm(realm);
        const float open = std::min(1.0f, sky_table[16][0] * 3.0f) * art.openness;
        if (open < 0.02f) return false;
        float sum[3] = {}, wsum = 0.0f;
        for (int k = 8; k < 16; ++k) {
            const float x = k / 7.5f - 1.0f, mu = x * x;
            const float w = std::max(mu, 0.05f);
            for (int c = 0; c < 3; ++c) sum[c] += sky_table[k][c] * w;
            wsum += w;
        }
        for (int c = 0; c < 3; ++c) rgb[c] = rgb[c] + (sum[c] / wsum - rgb[c]) * open;
        return true;
    }

    // The constants of the frame: camera, scene scale and floor (as the volumetric fog takes them), light, window.
    void sky_prepare(const GuestRam& ram, const SceneFrame& f, const SceneFrame* prev, const ViewState& v, float jx, float jy) {
        if (!sky) return;
        stats.sky_ms = sky_ms;
        if (!opt.three_d || f.objects.empty()) return;
        gdl::rt::VolumeParams q;
        volume_extras(q, ram, f, prev, v);
        SkyFrame& s = sky_frame;
        std::memcpy(s.view_to_world, q.view_to_world, sizeof s.view_to_world);
        s.viewp[0] = v.xscale; s.viewp[1] = v.yscale; s.viewp[2] = v.xcenter + wide_dx; s.viewp[3] = v.ycenter;
        s.game_w = game_w; s.near_z = v.near_z > 0 ? v.near_z : 1.0f;
        s.jitter[0] = jx; s.jitter[1] = jy;
        s.time = f.state.game_time;
        const float kx = opt.width / game_w, ky = opt.height / 384.0f;
        const float wx0 = std::max(0.0f, v.clip_xmin), wx1 = std::min(512.0f, v.clip_xmax) + 2.0f * wide_dx;
        const float wy0 = win_y0(v), wy1 = std::min(384.0f, v.clip_ymax);
        s.window[0] = std::floor(wx0 * kx + 0.5f); s.window[2] = std::min(static_cast<float>(opt.width), std::floor(wx1 * kx + 0.5f));
        s.window[1] = std::floor((384.0f - wy1) * ky + 0.5f); s.window[3] = std::min(static_cast<float>(opt.height), std::floor((384.0f - wy0) * ky + 0.5f));
        if (pane_on) {   // split screen: beyond the pane nothing is drawn, and the passes would take it for open sky
            uint32_t w[4];
            for (int k = 0; k < 4; ++k) w[k] = static_cast<uint32_t>(std::max(0.0f, s.window[k]));
            pane_window(w);
            for (int k = 0; k < 4; ++k) s.window[k] = static_cast<float>(w[k]);
        }
        // scale of the scene: view depth of the players (the playfield the camera frames); without players (no active player in the
        // snapshot) the median object depth: conservative, only clearly far art is treated as far (mount-b2: median 26, a near view)
        float focus = 0.0f;
        s.has_focus = false;
        {
            float sum[3] = {};
            unsigned n = 0;
            if (f.state.game_state == 0x400fu)
                for (unsigned i = 0; i < 4; ++i) {
                    const uint32_t player = 0x8021E3F0u + i * 0x964u;
                    const float w[3] = {ram.f32(player + 0x34u), ram.f32(player + 0x38u), ram.f32(player + 0x3Cu)};
                    if (ram.u32(player + 0xC8u) == 1 && std::isfinite(w[0] + w[1] + w[2])) { for (int k = 0; k < 3; ++k) sum[k] += w[k]; ++n; }
                }
            if (n) {
                float c[3];
                for (float& x : sum) x /= n;
                mat_xform(v.view_matrix, sum, c);
                if (c[2] > 1.0f && c[2] < 4000.0f) focus = c[2];
                s.has_focus = true; s.focus_xz[0] = sum[0]; s.focus_xz[1] = sum[2];   // world centroid (raised-camera card test)
            }
        }
        if (focus <= 0.0f) focus = q.ref_depth > 0.0f ? q.ref_depth : 30.0f;
        s.ref_depth = focus;
        s.has_floor = q.has_floor; s.floor_y = q.floor_y;
        for (int k = 0; k < 3; ++k) s.light_view[k] = f.state.light_vec[k];
        s.realm = q.realm;
        s.level = static_cast<int>(ram.u32(0x8021CBE8u) & 255u);
        s.weather_kind = cur_weather.kind;
        s.weather_strength = cur_weather.intensity;
        s.lightning = cur_lightning;
        s.game_fog = opt.fog && f.state.fog_on;
        s.void_known = sky_table_valid && sky_table[16][3] > 0.5f; s.void_y = sky_table[17][3];
        s.distance_max = draw_mode >= kDrawMax;   // draw distance max: the aerial perspective is the distance fade
        s.sky_seen = sky_table_valid && sky_table[18][0] > 0.004f;
        {   // the froxel volume's far plane (rt_volume.h): the ground fog hands over to it
            const float vref = std::clamp(q.ref_depth > 0.0f ? q.ref_depth : focus, 30.0f, 800.0f);
            s.volume_far = (rt_frame && volume_tier() > 0) ? std::clamp(vref * 3.0f, s.near_z * 8.0f, 1500.0f) : 0.0f;
        }
        static const float panorama = std::getenv("GDL_SCENE_SKY_PANORAMA") ? static_cast<float>(std::atof(std::getenv("GDL_SCENE_SKY_PANORAMA"))) : 0.0f;
        s.panorama = panorama;
        {   // conservative upper bound on drawn opaque geometry distance so enclosed scenes within haze/backdrop reach skip the 4K copy
            float max_d = 0.0f;
            bool bounds_ok = f.polys.empty() && !f.objects.empty();
            if (bounds_ok) {
                for (const SceneObject& o : f.objects) {
                    if (!(o.radius > 0.0f) || !std::isfinite(o.radius) || o.has_scale ||
                        !std::isfinite(o.model_view[9] + o.model_view[10] + o.model_view[11])) {
                        bounds_ok = false; break;
                    }
                    const float d = std::sqrt(o.model_view[9] * o.model_view[9] + o.model_view[10] * o.model_view[10] + o.model_view[11] * o.model_view[11]) + o.radius;
                    if (d > max_d) max_d = d;
                }
            }
            s.max_dist = bounds_ok ? max_d : 0.0f;
        }
        static const bool debug = std::getenv("GDL_SCENE_SKY_DEBUG") != nullptr;
        if (debug) std::fprintf(stderr, "sky: realm %d focus %.1f (median %.1f) floor %s %.2f camera y %.2f\n", s.realm, focus, q.ref_depth,
                                s.has_floor ? "yes" : "no", s.floor_y, s.view_to_world[7]);
        sky->prepare(ctx_index, s);
        sky_ready = true;
        if (sky_backdrop_on && fx && fx->cb_frame_p) {          // backdrop upscaling range (FrameCB bloom.yz, scene_sky_shaders.h)
            FrameCB* frame_cb = reinterpret_cast<FrameCB*>(fx->cb_frame_p);
            const float ref = std::clamp(focus, 4.0f, 2000.0f);
            frame_cb->bloom[1] = 3.0f * ref; frame_cb->bloom[2] = 5.0f * ref;
        }
        if (fx && fx->cb_frame_p) reinterpret_cast<FrameCB*>(fx->cb_frame_p)->ocean_z[3] = lake_meets_mountains() ? kLakeEdge : 0.0f;
    }

    // After the clear (targets of the main pass bound): the background sky, then the main pass bindings again.
    void sky_background(const ViewState& v, const D3D12_VIEWPORT& vp, const D3D12_CPU_DESCRIPTOR_HANDLE* targets, const D3D12_CPU_DESCRIPTOR_HANDLE& dsv) {
        return;   // the sky of empty pixels is drawn by the aerial pass (after the opaque scene): see scene_sky_shaders.h
        if (!sky_ready || !sky->wants_background()) return;
        const D3D12_CPU_DESCRIPTOR_HANDLE c = rtv(0);
        cmd->OMSetRenderTargets(1, &c, FALSE, nullptr);
        cmd->RSSetViewports(1, &vp);
        set_scissor(true, v);
        sky->background(cmd.get(), ctx_index, srv_heap.get(), srv_gpu(kSrvWhite), srv_gpu(kSrvWhite));
        sky_restore(targets, dsv);
    }

    // After the opaque scene: colour copy + depth readable, then the aerial pass into the colour target.
    void sky_aerial_apply(const ViewState& v, const D3D12_VIEWPORT& vp, const D3D12_CPU_DESCRIPTOR_HANDLE* targets, const D3D12_CPU_DESCRIPTOR_HANDLE& dsv) {
        if (sky_done) return;
        sky_done = true;
        if (!sky_ready || !sky->wants_aerial()) return;
        const bool need_copy = sky->needs_colour_copy();
        if (need_copy) copy_destination_for_read(1);     // every read is clamped to the window (sky_prepare)
        const bool use_dsv = sky->uses_depth_test();
        const D3D12_RESOURCE_STATES read_st = (use_dsv ? D3D12_RESOURCE_STATE_DEPTH_READ : D3D12_RESOURCE_STATE_COMMON) |
                                              D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        const D3D12_RESOURCE_BARRIER db = transition(depth.get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, read_st);
        cmd->ResourceBarrier(1, &db);
        const D3D12_CPU_DESCRIPTOR_HANDLE c = rtv(0);
        const D3D12_CPU_DESCRIPTOR_HANDLE dsv_ro = dsv_at(3);
        cmd->OMSetRenderTargets(1, &c, FALSE, use_dsv ? &dsv_ro : nullptr);
        cmd->RSSetViewports(1, &vp);
        set_scissor(true, v);
        sky->aerial(cmd.get(), ctx_index, srv_heap.get(), srv_gpu(need_copy ? kSrvDst : kSrvWhite), srv_gpu(kSrvDepth));
        D3D12_RESOURCE_BARRIER back = db;
        std::swap(back.Transition.StateBefore, back.Transition.StateAfter);
        cmd->ResourceBarrier(1, &back);
        sky_restore(targets, dsv);
    }

    void sky_restore(const D3D12_CPU_DESCRIPTOR_HANDLE* targets, const D3D12_CPU_DESCRIPTOR_HANDLE& dsv) {
        set_graphics_root_signature(root.get());
        cmd->SetGraphicsRootConstantBufferView(1, fx->cb_frame->GetGPUVirtualAddress());
        set_graphics_root_descriptor_table(4, kSrvDst);
        cmd->OMSetRenderTargets(n_targets, targets, FALSE, &dsv);
        cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        D3D12_INDEX_BUFFER_VIEW ibv{ib_static->GetGPUVirtualAddress(), static_cast<UINT>(kStaticIb), DXGI_FORMAT_R32_UINT};
        cmd->IASetIndexBuffer(&ibv);
        bound_vb = -1;
    }

    // Sky Dominion K1 / K2: the arcade ends the lake in its black clear colour. A ring of twelve flat cards just over the water (type 12, flags
    // 0x81800, one quad each at y = 0, the water at -2.1) fades it to black from about 150 to 260 units out. Between the port's sky and its sea that was
    // a wide black band. With both on the cards are not drawn: the sea takes the colour of the mountains' foot there (ocean_z.w, ocean_resolve).
    static constexpr float kLakeEdge = 255.0f;      // the painted mountains stand here
    bool lake_meets_mountains() const {
        return sky && sky_ready && water_level > 0 && sky_frame.realm == 11 && sky_frame.level < 2;
    }
    bool lake_fade_card(const SceneObject& o, const Mesh& g) const {
        if (!lake_meets_mountains() || !o.deferred || g.mesh_type != 12 || (o.flags & 0x81800u) != 0x81800u || g.tris.size() != 2) return false;
        float lo = 1e30f, hi = -1e30f, reach = 1e30f;
        const auto& w = o.world;
        for (size_t i = 0; i + 2 < g.pos.size(); i += 3) {
            const float x = g.pos[i], y = g.pos[i + 1], z = g.pos[i + 2];
            const float wy = w[1] * x + w[4] * y + w[7] * z + w[10];
            lo = std::min(lo, wy); hi = std::max(hi, wy);
            reach = std::min(reach, std::hypot(w[0] * x + w[3] * y + w[6] * z + w[9], w[2] * x + w[5] * y + w[8] * z + w[11]));
        }
        return hi - lo < 0.5f && std::abs(hi) < 1.0f && reach > 100.0f;      // level, at the water, all of it far out
    }

    // Sky decks (docs/NEXTGEN_OPTIONS_horizon.md, sixth pass): the cloud bowl round the decks is a translucent type-12 card (alpha-sorted,
    // flags 0x1800) spanning thousands of reference depths: the dark scalloped ring seen from raised and pulled-back cameras. It is
    // drawn after the atmosphere pass, so the card replacement there cannot reach it and it lay over the world below and the cloud
    // sheet. With the world below active and a raised camera it is not drawn (the world below already paints everything it stood for). Decks, hulls,
    // props and the small type-12 cards (lanterns, flags: a few reference depths at most) never match: the card must be wider than
    // 300 floor-to-cloud-sea depths (the bowls span over 1000; K3 and K4 other cards, distant cloud banks included, under 100). GDL_SCENE_SKY_BOWL=0 draws it as before.
    bool sky_skips_object(const SceneObject& o, const Mesh& g) const {
        if (lake_fade_card(o, g)) return true;
        if (!sky || !sky_ready || !o.deferred || g.mesh_type != 12 || (o.flags & 0x1800u) != 0x1800u) return false;
        // K3 and K4 only: K1 / K2 are lakes, K5's green bowl is its acid (the art)
        if (sky_frame.realm != 11 || sky_frame.level < 2 || sky_frame.level > 3 || !sky_frame.void_known || !sky->deck_world_below()) return false;
        static const bool off = std::getenv("GDL_SCENE_SKY_BOWL") && std::atoi(std::getenv("GDL_SCENE_SKY_BOWL")) == 0;
        if (off) return false;
        const float D = sky_frame.floor_y - sky_frame.void_y;
        if (!(D > 1.0f)) return false;
        // only for raised / pulled-back cameras (the players' view depth over 1.4 times the gameplay scale D / 4.4, as the raised card test
        // of the atmosphere pass): in gameplay views the bowl also veils the hull bottoms near the floor horizon, and that look stays
        // the arcade's (gameplay frames are unchanged)
        if (sky_frame.ref_depth < 1.4f * D / 4.4f) return false;
        float x0 = 1e30f, x1 = -1e30f, z0 = 1e30f, z1 = -1e30f;
        const auto& w = o.world;
        for (size_t i = 0; i + 2 < g.pos.size(); i += 3) {
            const float x = g.pos[i], y = g.pos[i + 1], z = g.pos[i + 2];
            const float wx = w[0] * x + w[3] * y + w[6] * z + w[9], wz = w[2] * x + w[5] * y + w[8] * z + w[11];   // Mat34: basis columns, translation at 9..11 (mat_xform)
            x0 = std::min(x0, wx); x1 = std::max(x1, wx); z0 = std::min(z0, wz); z1 = std::max(z1, wz);
        }
        return std::max(x1 - x0, z1 - z0) > 300.0f * D;
    }

    void sky_end_frame() {
        if (sky) sky->end_frame(cmd.get(), ctx_index);
    }
