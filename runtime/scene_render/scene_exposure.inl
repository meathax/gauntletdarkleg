// Member definitions of SceneRenderer::Impl (included inside the struct): auto exposure, filmic tone curve and the bloom
// of real intensities (`auto_exposure`, scene_exposure.h, docs/NEXTGEN_OPTIONS_exposure.md).
//   exposure_init()        construction: RenderOptions::auto_exposure or GDL_SCENE_AUTO_EXPOSURE; nothing exists when off
//   exposure_apply(...)    render(), where the emissive bloom runs (after every 3D pass, before the 2D draws): meter and
//                          adapt, bright pass and blur into the bloom targets, exposure + glow + tone curve into the colour
//                          target. Returns true when it ran; the emissive bloom is then skipped (its glow is in this pass)
//   exposure_read()        a finished frame's meter state to the log (GDL_SCENE_EXPOSURE_LOG=<file>, development only;
//                          with RenderOptions::sync a frame drawn without exposure writes "-", so lines match frames)
// exposure_mood is the hand-over to the lighting mood (W1 `relight`): set it before the bloom site of render().
// exposure_reset: a level load (flush_caches) sets it; the next frame adopts the metered exposure at once.
// Sudden changes that are not cuts (spell blasts, the world dimmed under a magic attack) are held off by the meter itself.
// A failure switches the option off with one message; the frame is then the renderer's own.

    std::unique_ptr<ExposurePass> exposure;
    ExposureMood exposure_mood;                  // set by the lighting mood; the defaults are the arcade look
    ExposureTuning exposure_tuning;
    float exposure_override[6] = {1e9f, 1e9f, 1e9f, 1e9f, 1e9f, 1e9f};   // development: GDL_SCENE_EXPOSURE_EV_MIN / EV_MAX / KEY / STRENGTH / TOE / BLOOM_SCALE
    bool exposure_reset = true;                  // no usable history: the next frame takes the metered exposure outright
    bool exposure_no_cut = false;                // test (GDL_SCENE_EXPOSURE_NO_CUT): cuts and level loads adapt like any other change
    bool exposure_seen = false;                  // exposure_camera / exposure_game_state / exposure_time are of the previous exposed frame
    float exposure_camera[12] = {};
    uint32_t exposure_game_state = 0, exposure_vbl = 0;
    float exposure_time = 0.0f;
    // Split screen: every pane adapts on its own (scene_driver renders the panes one after another in a frame). The
    // history above is the current slot's; the others wait here (slot 0: the whole picture, 1 + k: pane k).
    struct ExposureHistory { bool reset = true, seen = false; float camera[12] = {}; uint32_t game_state = 0, vbl = 0; float time = 0.0f; };
    ExposureHistory exposure_hist[ExposurePass::kSlots];
    unsigned exposure_slot = 0, pane_slot = 0;   // pane_slot: set_pane_window
    unsigned exposure_key = 0;                   // exposure history: 0 whole picture, 1 + player of the pane
    unsigned sky_pane_slot = 0, fog_pane_slot = 0;
    unsigned rt_pane_slot = 0;                   // pane_slot of the last RT frame (its history is that view's)
    void exposure_use_slot(unsigned s) {
        if (s == exposure_slot) return;
        ExposureHistory& a = exposure_hist[exposure_slot];
        a.reset = exposure_reset; a.seen = exposure_seen; std::memcpy(a.camera, exposure_camera, sizeof a.camera);
        a.game_state = exposure_game_state; a.vbl = exposure_vbl; a.time = exposure_time;
        const ExposureHistory& b = exposure_hist[s];
        exposure_reset = b.reset; exposure_seen = b.seen; std::memcpy(exposure_camera, b.camera, sizeof b.camera);
        exposure_game_state = b.game_state; exposure_vbl = b.vbl; exposure_time = b.time;
        exposure_slot = s;
    }
    uint64_t exposure_frames = 0, exposure_resets = 0;
    float exposure_knots[99] = {}, exposure_table[1536] = {};   // the DAC table the shader tables were built from, and they
    bool exposure_tables_valid = false;
    struct ExposureLogFile { FILE* f = nullptr; ~ExposureLogFile() { if (f) std::fclose(f); } } exposure_log;
    struct ExposureSent { uint64_t frame = 0; float time = 0, dt = 0; bool reset = false; } exposure_sent[kFrameContexts];

    void exposure_init() {
        int on = opt.auto_exposure >= 0 ? opt.auto_exposure : auto_exposure_parse(std::getenv("GDL_SCENE_AUTO_EXPOSURE"));
        if (on <= 0 || opt.exact565 || !opt.three_d) return;
        try {
            exposure = std::make_unique<ExposurePass>(device.get(), opt.msaa, opt.shader_cache_dir);
        } catch (const std::exception& e) {
            std::fprintf(stderr, "scene renderer: auto exposure not available: %s\n", e.what());
            exposure.reset();
            return;
        }
        exposure_tuning.from_environment();
        static const char* const names[6] = {"GDL_SCENE_EXPOSURE_EV_MIN", "GDL_SCENE_EXPOSURE_EV_MAX", "GDL_SCENE_EXPOSURE_KEY",
                                             "GDL_SCENE_EXPOSURE_STRENGTH", "GDL_SCENE_EXPOSURE_TOE", "GDL_SCENE_EXPOSURE_BLOOM_SCALE"};
        for (int k = 0; k < 6; ++k) exposure_override[k] = ExposureTuning::number(names[k], 1e9f);
        exposure_no_cut = std::getenv("GDL_SCENE_EXPOSURE_NO_CUT") != nullptr;
        if (const char* path = std::getenv("GDL_SCENE_EXPOSURE_LOG")) if (*path) exposure_log.f = std::fopen(path, "ab");
    }

    // The meter state of the newest finished frame of this context, one line per frame.
    void exposure_read() {
        if (!exposure || !exposure_log.f) return;
        ExposureReading r;
        if (!exposure->read_back(ctx_index, r)) return;
        const ExposureSent& s = exposure_sent[ctx_index];
        std::fprintf(exposure_log.f, "%llu,%.4f,%.4f,%d,%.4f,%.4f,%.4f,%.4f,%.3f,%.3f\n", static_cast<unsigned long long>(s.frame), s.time, s.dt,
                     s.reset ? 1 : 0, r.ev, r.goal, r.target, r.metered, r.lit, r.held);
        std::fflush(exposure_log.f);
    }

    // dac: the 33 x 3 knots of the delivery's DAC table (FrameCB::gam). vp: the full target. The main pass is bound again
    // on return (targets, depth view, root signature, frame constants), as after the emissive bloom.
    bool exposure_apply(const float* dac, const SceneFrame& f, const SceneFrame* prev, const ViewState& v, const D3D12_VIEWPORT& vp,
                        const D3D12_CPU_DESCRIPTOR_HANDLE* targets, const D3D12_CPU_DESCRIPTOR_HANDLE& dsv) {
        if (!exposure) return false;
        exposure_use_slot(exposure_key);
        exposure->set_slot(exposure_slot);
        // development log, offline tools (sync): a "-" line for a frame that is not exposed, so the log has one line per frame
        const auto skipped = [&] { if (exposure_log.f && opt.sync) std::fputs("-\n", exposure_log.f); return false; };
        if (stats.objects + stats.polys + stats.particles == 0) {      // a 2D screen (menu, movie, loading): no 3D picture to expose
            exposure_reset = true;
            return skipped();
        }
        set_scissor(true, v);
        const D3D12_RECT window = scissor_cur;
        if (window.right <= window.left || window.bottom <= window.top) return skipped();
        if (!opt.sync) exposure_read();                                // this context's previous frame has finished (render() start)

        // ---- history: a cut or a level load adopts the metered exposure at once
        const FrameState& st = f.state;
        const Mat34& cam = v.cam_matrix;
        bool cut = exposure_reset || !exposure_seen || st.game_state != exposure_game_state;
        if (!cut && !prev) {
            // The driver reports a break in the sequence (camera cut, time step, a gap in the captures). Only a view that
            // really changed is a cut for the eye: a time step under the same camera keeps the exposure.
            float d2 = 0.0f, ab = 0.0f, aa = 0.0f, bb = 0.0f;
            for (int k = 0; k < 3; ++k) d2 += (cam[9 + k] - exposure_camera[9 + k]) * (cam[9 + k] - exposure_camera[9 + k]);
            for (int k = 0; k < 9; ++k) { ab += cam[k] * exposure_camera[k]; aa += cam[k] * cam[k]; bb += exposure_camera[k] * exposure_camera[k]; }
            const float trace = aa > 0.0f && bb > 0.0f ? 3.0f * ab / std::sqrt(aa * bb) : 0.0f;   // 1 + 2 cos(angle between the two views)
            cut = d2 > 12.0f * 12.0f || trace < 2.956f;                                               // 12 world units, 12 degrees
        }
        if (exposure_no_cut && exposure_frames > 0) cut = false;
        float dt = st.game_time - exposure_time;
        if (!(dt > 0.0f && dt <= 0.25f)) {
            const uint32_t fields = st.vbl_count - exposure_vbl;
            dt = (dt == 0.0f && fields >= 1 && fields <= 15) ? static_cast<float>(fields) / 60.3864734f : 0.0f;
        }
        if (cut) { dt = 0.0f; ++exposure_resets; }

        // ---- constants
        ExposureMood mood = exposure_mood;
        float* const fields_of_mood[6] = {&mood.ev_min, &mood.ev_max, &mood.key, &mood.strength, &mood.toe, &mood.bloom};
        for (int k = 0; k < 6; ++k) if (exposure_override[k] < 1e8f) *fields_of_mood[k] = exposure_override[k];
        const ExposureTuning& t = exposure_tuning;
        const bool glow = bloom_on && mood.bloom > 0.0f && t.bloom > 0.0f;
        ExposureConstants k;
        if (relight_.on() && relight::lit_as_play(st.game_state))
            k.cinema[0] = 0.32f + 0.68f * relight_values.darkness;
        k.window[0] = static_cast<float>(window.left); k.window[1] = static_cast<float>(window.top);
        k.window[2] = static_cast<float>(window.right); k.window[3] = static_cast<float>(window.bottom);
        k.size[0] = static_cast<float>(opt.width); k.size[1] = static_cast<float>(opt.height); k.size[2] = 1.0f / opt.width; k.size[3] = 1.0f / opt.height;
        k.meter[0] = dt; k.meter[1] = cut ? 1.0f : 0.0f;
        k.meter[2] = std::clamp(t.percentile_low, 0.0f, 0.98f); k.meter[3] = std::clamp(t.percentile_high, k.meter[2] + 0.01f, 1.0f);
        k.range[0] = std::min(mood.ev_min, mood.ev_max); k.range[1] = std::max(mood.ev_min, mood.ev_max);
        k.range[2] = std::log2(std::clamp(mood.key, 1e-4f, 1.0f)); k.range[3] = std::clamp(mood.strength, 0.0f, 1.0f);
        if (t.fixed_ev < 1e8f) { k.range[0] = k.range[1] = t.fixed_ev; k.meter[1] = 1.0f; }
        k.adapt[0] = t.tau_up; k.adapt[1] = t.tau_down; k.adapt[2] = t.flash_step; k.adapt[3] = t.flash_hold;
        k.curve[0] = std::clamp(mood.toe, 0.0f, 0.9f); k.curve[1] = t.toe_pivot; k.curve[2] = std::clamp(t.overflow, 0.0f, 1.0f);
        k.curve[3] = std::clamp(t.bloom_halo, 0.0f, 1.0f);   // [art-light2] glow withheld over bright light (painted halos)
        k.bloom[0] = glow ? t.bloom * mood.bloom : 0.0f; k.bloom[1] = t.bloom_threshold; k.bloom[2] = std::max(t.bloom_knee, 1e-3f); k.bloom[3] = t.bloom_white;
        k.misc[0] = t.dither; k.misc[1] = t.headroom; k.misc[2] = t.bias; k.misc[3] = t.corner;
        const bool new_tables = !exposure_tables_valid || std::memcmp(exposure_knots, dac, sizeof exposure_knots) != 0;
        if (new_tables) {                                // 768 pow() and one small buffer copy, only when the DAC table changes
            std::memcpy(exposure_knots, dac, sizeof exposure_knots);
            exposure_tables(exposure_knots, exposure_table, exposure_table + 768);
            exposure_tables_valid = true;
        }

        // ---- passes
        copy_destination_for_read();                     // single-sample copy of the 3D picture so far (resolve with MSAA)
        exposure->meter(cmd.get(), ctx_index, k, srv_gpu(kSrvDst), new_tables ? exposure_table : nullptr);
        exposure->bind(cmd.get(), ctx_index, srv_gpu(kSrvDst), srv_gpu(kSrvWhite));
        if (glow) {
            const D3D12_VIEWPORT q{0, 0, static_cast<float>(bloom_w), static_cast<float>(bloom_h), 0, 1};
            const D3D12_RECT qr{0, 0, static_cast<LONG>(bloom_w), static_cast<LONG>(bloom_h)};
            cmd->RSSetViewports(1, &q);
            cmd->RSSetScissorRects(1, &qr);
            const auto into = [&](ID3D12Resource* target, unsigned rtv_index) {
                const D3D12_RESOURCE_BARRIER b = transition(target, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
                cmd->ResourceBarrier(1, &b);
                const D3D12_CPU_DESCRIPTOR_HANDLE rt = rtv(rtv_index);
                cmd->OMSetRenderTargets(1, &rt, FALSE, nullptr);
            };
            const auto done = [&](ID3D12Resource* target) {
                const D3D12_RESOURCE_BARRIER b = transition(target, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
                cmd->ResourceBarrier(1, &b);
            };
            into(bloom_a.get(), 9); exposure->bright(cmd.get()); done(bloom_a.get());
            // one blur at 720p; wider spacing on top at 1440p and 4K, so the glow keeps its size relative to the picture
            const int rounds = opt.height <= 900 ? 1 : opt.height <= 1800 ? 2 : 3;
            for (int i = 0; i < rounds; ++i) {
                const float step = 1.5f * static_cast<float>(i + 1);
                into(bloom_b.get(), 10); exposure->blur(cmd.get(), srv_gpu(kSrvBloomA), false, step); done(bloom_b.get());
                into(bloom_a.get(), 9); exposure->blur(cmd.get(), srv_gpu(kSrvBloomB), true, step); done(bloom_a.get());
            }
        }
        cmd->RSSetViewports(1, &vp);
        set_scissor(true, v);
        const D3D12_CPU_DESCRIPTOR_HANDLE c = rtv(0);
        cmd->OMSetRenderTargets(1, &c, FALSE, nullptr);
        exposure->tone(cmd.get(), srv_gpu(glow ? kSrvBloomA : kSrvWhite), glow);
        exposure->finish(cmd.get(), ctx_index, exposure_log.f != nullptr);

        // ---- the main pass again, as the 2D draws expect it
        set_graphics_root_signature(root.get());
        cmd->SetGraphicsRootConstantBufferView(1, fx->cb_frame->GetGPUVirtualAddress());
        set_graphics_root_descriptor_table(4, kSrvDst);
        cmd->OMSetRenderTargets(n_targets, targets, FALSE, &dsv);
        cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        const D3D12_INDEX_BUFFER_VIEW ibv{ib_static->GetGPUVirtualAddress(), static_cast<UINT>(kStaticIb), DXGI_FORMAT_R32_UINT};
        cmd->IASetIndexBuffer(&ibv);
        bound_vb = -1;

        exposure_sent[ctx_index] = ExposureSent{exposure_frames, st.game_time, dt, cut};
        ++exposure_frames;
        for (int i = 0; i < 12; ++i) exposure_camera[i] = cam[i];
        exposure_game_state = st.game_state; exposure_vbl = st.vbl_count; exposure_time = st.game_time;
        exposure_seen = true; exposure_reset = false;
        return true;
    }
