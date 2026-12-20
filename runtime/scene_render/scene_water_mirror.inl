    // Replay the opaque meshes already submitted this frame, including morphed vertices
    // and fitted heroes. Their buffers and per-draw constants live through the frame fence.
    bool mirror_culled(const MirrorBounds& box, const ViewState& v) const {
        return outside_mirror(box, v, mirror_y, game_w, water_frame.rtsize[2], water_frame.rtsize[3]);
    }
    struct MirrorDraw {
        uint32_t draw, count, first;
        int32_t base;
        int vb;
        bool cull;
        uint32_t tex, lightmap, room;
        D3D12_VERTEX_BUFFER_VIEW hero_vb;
        D3D12_INDEX_BUFFER_VIEW hero_ib;
        MirrorBounds bounds;
    };
    std::vector<MirrorDraw> mirror_draws;
    struct MirrorView {
        const GuestRam& ram;
        const SceneFrame& frame;
        const ViewState& camera;
    };
    gdl::spfx::SpfxFlatSet mirror_visible, mirror_submitted;
    bool mirror_ready = false, mirror_last_frame = false;
    UINT mirror_width = 0, mirror_height = 0;
    static constexpr float kMirrorPlaneTolerance = 0.05f;
    size_t mirror_drawn = 0;
    float mirror_y = 0;
    Com<ID3D12Resource> mirror_colour, mirror_depth;
    Com<ID3DBlob> vs_mirror, ps_mirror;
    Com<ID3D12PipelineState> pso_mirror, pso_mirror_nocull;

    static float water_plane_y(const Mat34& world, const Batch& batch) {
        float p[3];
        mat_xform(world, batch.center, p);
        return p[1];
    }

    void remember_mirror_draw(uint32_t count, uint32_t first, int32_t base, int vb, bool cull,
                              D3D12_VERTEX_BUFFER_VIEW hero_vb = {}, D3D12_INDEX_BUFFER_VIEW hero_ib = {}) {
        mirror_draws.push_back({draw_count - 1, count, first, base, vb, cull,
                                bound_root_srv[2], bound_root_srv[3], bound_root_srv[4], hero_vb, hero_ib});
    }

    // The main pass cannot supply objects outside its frustum or cutouts
    // sorted after the water. Draw those directly into this plane's targets.
    void draw_mirror_extras(const MirrorView& view, bool fog_on) {
        const auto& [ram, f, v] = view;
        auto* saved = override_pso;
        const bool saved_dirty = soft_depth_dirty;
        unsigned reflected_heroes = 0;
        auto draw = [&](const SceneObject& source, bool hidden) {
            if (!source.lodrec || (hidden ? mirror_visible.count(source.node) : mirror_submitted.count(source.node))) return;
            if (!mirror_intersects(v, source, mirror_y, game_w) || draw_count + 1024 >= kMaxDraws) return;
            const Mesh* g = object_mesh(ram, source);      // this frame's objects resolve once (scene_renderer.cpp frame_mesh)
            if (!g || g->tris.empty() || sky_skips_object(source, *g) || pfx_hides(source, *g)) return;
            SceneObject o = source;
            if (hidden) o.model_view = mat_concat(v.view_matrix, o.world);
            if (o.limb_piece) {
                g = limb_mesh(*g, o.lodrec, o.limb_piece, o.limb_mat);
                if (!g) return;
            }
            bool hide = false;
            const PropLibrary::Icon* icon = nullptr;
            const auto* prop = props_on ? props.match(o, *g, hide, icon) : nullptr;
            if (hide) return;
            if (prop) {
                o.world = prop_world(*prop, o, *g, f.state.game_time, v.cam_matrix, icon);
                o.model_view = mat_concat(v.view_matrix, o.world);
                o.flags = o.lod_flags = o.tex_override = 0;
                o.tex_sel = o.transparency = 0;
                g = &prop->mesh;
            }
            const auto ds = object_state(o, *g, o.model_view[11], f.state.shade);
            DrawCB base{};
            base.tint[0] = base.tint[1] = base.tint[2] = 1;
            base.tint[3] = float(o.bright);
            if (hero_pending(o)) return;
            if (auto* h = hero_instance(o)) {
                const unsigned bit = 1u << (h - heroes.data());
                if (h->drawn || (reflected_heroes & bit)) return;
                override_pso = pso_mirror_nocull.get();
                if (hero_draw(*h, v, v, base, ds, fog_on, true)) {
                    reflected_heroes |= bit;
                    if (hidden) ++stats.water_hidden_models;
                    return;
                }
            }
            if (!ds.zwrite || (o.flags & 0x40800000u) || (g->lightmaps.empty() && backdrop_ring(*g, o.model_view))) return;
            if (!mesh_cache.count(g) && !rt_world_room(*g)) return;
            const GpuMesh& gm = gpu_mesh(ram, *g);
            rows_from(o.model_view, base.mv);
            rows_from(o.model_view, base.pmv);
            const auto vertex = !prop && o.morph_lodrec ? morph_vertices(ram, o, gm) : int32_t(gm.vbase);
            bind_vb(vertex != int32_t(gm.vbase));
            bool drew = false;
            for (const auto& b : gm.batches) {
                if (draw_count + 1024 >= kMaxDraws) break;
                if (g->mesh_type == 7 && vertex == int32_t(gm.vbase) &&
                    mirror_culled(mirror_bounds(b.center, b.mirror_extent, o.model_view), v)) continue;
                DrawCB cb = base;
                BatchTextures batch;
                batch_textures(ram, f.state, o, g, gm, b, false, cb, batch);
                const Tex* tex = batch.t0;
                const auto traits = tex_traits(ram, batch.tid);
                if (traits.water() || (tex && (fluid_hash::is_water(tex->content_hash) || tex->mat.profile == 16))) continue;
                if ((cb.flags & F_ALPHA_MASK1) && (b.tex2_mode == 9 || b.tex2_mode == 10)) continue;
                const bool cull = !opaque_world_two_sided(*g, ds, batch.authored_lightmap, tex && tex->valid && tex->opaque);
                override_pso = cull ? pso_mirror.get() : pso_mirror_nocull.get();
                if (!submit(ds, cb, tex, batch.mask_t1 ? batch.mask_t1 : batch.t1, cull, fog_on)) break;
                cmd->DrawIndexedInstanced(b.count, 1, b.first, vertex, 0);
                drew = true;
            }
            if (drew && hidden) ++stats.water_hidden_models;
            if (drew && audit_on()) audit("M %08X %s plane %.3f\n", o.node, hidden ? "offscreen" : "late", mirror_y);
        };
        for (const auto& o : f.objects) draw(o, false);
        if (f.water_world) for (const auto& o : *f.water_world) draw(o, true);
        override_pso = saved;
        soft_depth_dirty = saved_dirty;
    }

    bool render_water_mirror(const MirrorView& view, float plane_y, bool fog_on) {
        if (!std::isfinite(plane_y)) return false;
        // Sorted lake tiles can span several runs. Keep both colour and depth and
        // only add newly submitted meshes, unless the next pool is at another height.
        if (std::fabs(plane_y - mirror_y) > kMirrorPlaneTolerance) mirror_ready = false;
        if (mirror_ready && mirror_drawn == mirror_draws.size()) return true;
        auto barrier = transition(mirror_colour.get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
        cmd->ResourceBarrier(1, &barrier);
        const auto target = rtv(kRtvWaterMirror), z = dsv_at(4);
        if (!mirror_ready) {
            mirror_drawn = 0;
            mirror_y = plane_y;
            const float clear[4]{};
            cmd->ClearRenderTargetView(target, clear, 0, nullptr);
            cmd->ClearDepthStencilView(z, D3D12_CLEAR_FLAG_DEPTH, 0, 0, 0, nullptr);
        }
        cmd->OMSetRenderTargets(1, &target, FALSE, &z);
        const D3D12_VIEWPORT full{0, 0, float(opt.width), float(opt.height), 0, 1};
        const D3D12_RECT rect{0, 0, LONG(mirror_width), LONG(mirror_height)};
        const D3D12_VIEWPORT mirror{0, 0, float(rect.right), float(rect.bottom), 0, 1};
        cmd->RSSetViewports(1, &mirror);
        cmd->RSSetScissorRects(1, &rect);
        cmd->SetGraphicsRoot32BitConstants(7, 1, &mirror_y, 0);
        const D3D12_INDEX_BUFFER_VIEW scene_ib{ib_static->GetGPUVirtualAddress(), UINT(kStaticIb), DXGI_FORMAT_R32_UINT};
        const auto constants = fx->cb_draw->GetGPUVirtualAddress();
        bool hero = false;
        for (; mirror_drawn < mirror_draws.size(); ++mirror_drawn) {
            const auto& d = mirror_draws[mirror_drawn];
            if (mirror_culled(d.bounds, view.camera)) continue;
            auto* state = d.cull ? pso_mirror.get() : pso_mirror_nocull.get();
            if (bound_pso != state) set_pipeline_state(state);
            cmd->SetGraphicsRootConstantBufferView(0, constants + UINT64(d.draw) * kDrawStride);
            if (bound_root_srv[2] != d.tex) set_graphics_root_descriptor_table(2, d.tex);
            if (bound_root_srv[3] != d.lightmap) set_graphics_root_descriptor_table(3, d.lightmap);
            if (bound_root_srv[4] != d.room) set_graphics_root_descriptor_table(4, d.room);
            if (d.vb < 0) {
                cmd->IASetVertexBuffers(0, 1, &d.hero_vb);
                cmd->IASetIndexBuffer(&d.hero_ib);
                bound_vb = -1;
            } else {
                if (hero) cmd->IASetIndexBuffer(&scene_ib);
                bind_vb(d.vb);
            }
            hero = d.vb < 0;
            cmd->DrawIndexedInstanced(d.count, 1, d.first, d.base, 0);
        }
        if (hero) cmd->IASetIndexBuffer(&scene_ib);
        if (pass_on) gpu_mark("mirror_replay");
        if (!mirror_ready) draw_mirror_extras(view, fog_on);
        mirror_ready = true;
        set_graphics_root_descriptor_table(4, kSrvDst);
        cmd->RSSetViewports(1, &full);
        std::swap(barrier.Transition.StateBefore, barrier.Transition.StateAfter);
        cmd->ResourceBarrier(1, &barrier);
        return true;
    }
