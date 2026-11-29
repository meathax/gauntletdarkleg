// Member definitions of SceneRenderer::Impl (included inside the struct): ray-traced volumetric fog and contact
// shadows (runtime/gpu/rt/rt_volume.h, docs/raytracing.md, "Volumetric fog and contact shadows").
//   rt_volume_apply(): with ray tracing on, right after the lighting of the frame: froxel fog and ray-traced contact term.
//   contact_screen_space(): without ray tracing (or when it is unavailable), the depth-buffer contact term.
// Both create their GPU objects on first use; a failure switches the feature off with one message.

    std::unique_ptr<gdl::rt::RtVolume> rtvol;
    bool rtvol_failed = false;
    gdl::rt::VolumeTimings vol_timings;

    bool ensure_volume() {
        if (rtvol) return true;
        if (rtvol_failed) return false;
        try {
            rtvol = std::make_unique<gdl::rt::RtVolume>(device.get(), srv_heap.get(), kSrvVol, opt.width, opt.height);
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
        if (st.game_state == 0x400fu) {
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
        const int vt = volume_tier(), ct = contact_tier();
        if (vt <= 0 && ct <= 0) return;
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
