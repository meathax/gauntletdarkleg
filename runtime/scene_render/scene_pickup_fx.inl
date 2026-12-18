// Member definitions of SceneRenderer::Impl: effect pickups (scene_pickup_fx.h; docs/NEXTGEN_OPTIONS_props.md "Effect
// pickups"). Included from scene_renderer.cpp after scene_gpu_fx.inl. Everything here runs only with the 3D pickups
// setting on (props_on) and never in the exact arcade mode; otherwise nothing is created and no draw is hidden.

const GuestRam* pfx_ram = nullptr;     // the frame's guest RAM (pfx_scan), to look a draw's mesh up again in pfx_draw
void pfx_init() {
    const char* off = std::getenv("GDL_SCENE_PICKUP_FX");
    if (!props_on || opt.exact565 || (off && *off == '0')) return;
    try {
        pfx.gpu = std::make_unique<PickupFxGpu>(device.get(), opt.msaa, opt.shader_cache_dir);
        pfx.on = true;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "scene renderer: effect pickups not available: %s\n", e.what());
        pfx.gpu.reset();
    }
}

// Once per frame, before the object loop: the effect items and the bounds of their arcade effect draws.
void pfx_scan(const GuestRam& ram, const SceneFrame& f) {
    pfx.scanned = false;
    if (!pfx.on) return;
    pfx_ram = &ram;
    pfx.items.scan(ram);
    if (pfx.items.any())
        for (uint16_t oi : f.draw_order) {
            const SceneObject& o = f.objects[oi];
            if (pfx.items.item_of(o) < 0) continue;
            if (const Mesh* g = geo.get(ram, o)) pfx.items.gather(o, *g, oi);
        }
    pfx.scanned = true;
}
// A draw of an effect item that the procedural effect replaces (everything but its blob shadow).
bool pfx_hides(const SceneObject& o, const Mesh& g) const {
    return pfx.on && pfx.scanned && pfx.items.any() && pfx.items.hides(o, g);
}

// The world matrix of an item's 3D model this frame (scene_props.h / prop_world, exactly the one the model is drawn with), or false
// when the item has no model in the pack or none of its draws carries it. Of several models of one item (chest body and lid) the
// one with most triangles.
bool pfx_model_world(const PickupFxItems::Item& it, const SceneFrame& f, const ViewState& v, Mat34& out) {
    if (!props_on || !pfx_ram) return false;
    size_t best = 0; bool found = false;
    for (uint16_t oi : it.draws) {
        if (oi >= f.objects.size()) continue;
        const SceneObject& o = f.objects[oi];
        const Mesh* g = geo.get(*pfx_ram, o);
        if (!g) continue;
        bool hide = false; const PropLibrary::Icon* icon = nullptr;
        const PropModel* m = props.match(o, *g, hide, icon);
        if (!m || m->mesh.tris.size() <= best) continue;
        best = m->mesh.tris.size(); found = true;
        out = prop_world(*m, o, *g, f.state.game_time, v.cam_matrix, icon);
    }
    return found;
}
// An effect on the item's model: one instance with the model's own axes (view space) for the shader's model-space maths.
// One model-space effect instance: the item's model world matrix (pfx_model_world, exactly the one the model is drawn
// with), the shared per-item seed and the effect's proxy centre / radius in model heights.
void pfx_push_model_inst(const PickupFxItems::Item& it, const SceneFrame& f, const ViewState& v, uint32_t kind,
                         float cy, float rf, float variant, const float* c0, const float* c1, const char* name) {
    if (pfx.list.size() >= PickupFxGpu::kMaxInst) return;
    Mat34 w{};
    if (!pfx_model_world(it, f, v, w)) return;
    const Mat34 mv = mat_concat(v.view_matrix, w);
    const float sx = std::sqrt(w[0] * w[0] + w[1] * w[1] + w[2] * w[2]), sy = std::sqrt(w[3] * w[3] + w[4] * w[4] + w[5] * w[5]), sz = std::sqrt(w[6] * w[6] + w[7] * w[7] + w[8] * w[8]);
    const float size = std::max({sx, sy, sz, 1e-3f});
    PickupFxGpuInst g;
    for (int k = 0; k < 3; ++k) g.pos_rad[k] = w[9 + k] + w[3 + k] * cy;
    g.pos_rad[3] = size * rf;
    g.kind_seed[0] = static_cast<float>(kind);
    g.kind_seed[1] = static_cast<float>((it.node * 2654435761u) >> 8) * (1.0f / 16777216.0f);
    g.kind_seed[2] = bloom_on ? 1.4f : 1.0f;       // 'effect over a kept draw'; > 1 read by the shader as g_bloom
    g.kind_seed[3] = 1.0f;
    for (int k = 0; k < 3; ++k) { g.c0[k] = c0[k]; g.c1[k] = c1[k]; }
    g.c0[3] = variant;
    g.c1[3] = sy;
    for (int k = 0; k < 3; ++k) { g.mx[k] = mv[k]; g.my[k] = mv[3 + k]; g.mz[k] = mv[6 + k]; g.mo[k] = mv[9 + k]; }
    pfx.list.push_back(g);
    if (PickupFxItems::log_level() >= 1)
        std::fprintf(stderr, "pickup fx model: %s kind %u variant %u height %.3f world (%.2f %.2f %.2f)\n", name, kind, static_cast<unsigned>(variant), sy, w[9], w[10], w[11]);
}
void pfx_push_model_fx(const PickupFxItems::Item& it, const SceneFrame& f, const ViewState& v) {
    size_t n = 0;
    const ModelFx* tab = model_fx_table(n);
    if (it.fx < 0 || static_cast<size_t>(it.fx) >= n) return;
    const ModelFx& mf = tab[it.fx];
    pfx_push_model_inst(it, f, v, mf.kind, mf.cy, mf.rf, static_cast<float>(mf.variant), mf.c0, mf.c1, mf.name);
}
// The extra glint of keys and food (sparkle_fx_table): its own instance beside the item's other effect, if any.
void pfx_push_sparkle(const PickupFxItems::Item& it, const SceneFrame& f, const ViewState& v) {
    size_t n = 0;
    const SparkleFx* tab = sparkle_fx_table(n);
    if (it.sparkle < 0 || static_cast<size_t>(it.sparkle) >= n) return;
    const SparkleFx& sf = tab[it.sparkle];
    pfx_push_model_inst(it, f, v, kPfxSparkle, 0.56f, 0.98f, sf.variant, sf.c0, sf.c1, "glint");
}

// After the scene and the GPU particles, before bloom: the effects and their light pools.
void pfx_draw(const SceneFrame& f, const ViewState& v, float jx, float jy, const D3D12_CPU_DESCRIPTOR_HANDLE* targets, const D3D12_CPU_DESCRIPTOR_HANDLE& dsv) {
    pfx.ran[ctx_index] = 0;
    const bool ready = pfx.scanned;
    pfx.scanned = false;                 // hiding applies only to the frame that was scanned
    if (!pfx.on || !ready) return;
    pfx.list.clear();
    // Submit replacements first. Optional glints and model effects may
    // only consume the slots left over after every hidden icon is covered.
    for (bool extras : {false, true}) for (const PickupFxItems::Item& it : pfx.items.items()) {
        if (!it.seen || pfx.list.size() >= PickupFxGpu::kMaxInst) continue;
        if (extras) {
            if (it.fx >= 0) pfx_push_model_fx(it, f, v);
            if (it.sparkle >= 0) pfx_push_sparkle(it, f, v);
        }
        if (it.kind >= kPfxSparkle || pfx.list.size() >= PickupFxGpu::kMaxInst) continue;
        const PickupFxStyle& s = pickup_fx_style(it.kind);
        if (s.keep != extras) continue;
        const float h = std::max(it.hi[1] - it.lo[1], 0.2f);
        const float size = std::max({h, it.hi[0] - it.lo[0], it.hi[2] - it.lo[2]});      // flat icon meshes: their width
        PickupFxGpuInst g;
        g.pos_rad[0] = 0.5f * (it.lo[0] + it.hi[0]);
        g.pos_rad[1] = it.lo[1] + h * s.centre;
        g.pos_rad[2] = 0.5f * (it.lo[2] + it.hi[2]);
        g.pos_rad[3] = size * s.radius;
        g.kind_seed[0] = static_cast<float>(it.kind);
        g.kind_seed[1] = static_cast<float>((it.node * 2654435761u) >> 8) * (1.0f / 16777216.0f);
        g.kind_seed[2] = s.keep ? 1.0f : 0.0f;
        if (s.keep && it.kind == kPfxTreasure && bloom_on) g.kind_seed[2] = 1.4f;   // the shader reads this as 'bloom follows' (g_bloom)
        g.kind_seed[3] = 1.0f;
        for (int k = 0; k < 3; ++k) { g.c0[k] = s.c0[k]; g.c1[k] = s.c1[k]; }
        g.c0[3] = 1.0f;          // intensity
        g.c1[3] = s.pool;         // light pool strength
        if (it.kind == kPfxTreasure) {   // the heap's own size for the glints (see fx_treasure): 1 + height, floor offset, in proxy radii
            g.c0[3] = 1.0f + h / g.pos_rad[3] + 4.0f * static_cast<float>(it.band) + 40.0f * static_cast<float>(it.gem) + 400.0f * static_cast<float>(it.gleam);
            g.c1[3] = (it.lo[1] - g.pos_rad[1]) / g.pos_rad[3];
        }
        pfx.list.push_back(g);
        if (PickupFxItems::log_level() >= 2)
            std::fprintf(stderr, "pickup fx bounds: %s node %08X lo %.2f %.2f %.2f hi %.2f %.2f %.2f\n", s.name, it.node, it.lo[0], it.lo[1], it.lo[2], it.hi[0], it.hi[1], it.hi[2]);
    }
    pfx_push_hub_keys(v);
    pfx_draw_list(f, v, jx, jy, targets, dsv);
}
// The stage-select boss keys (scene_realm_hub_fx.h, filled by the object loop only while they replace their cards): the
// boss key's sparkle in its subtle form (variant 5, fx_bosskey subtle), on the matrix each key model was drawn with.
void pfx_push_hub_keys(const ViewState& v) {
    size_t n = 0;
    const SparkleFx* tab = sparkle_fx_table(n);
    const SparkleFx* boss = nullptr;
    for (size_t k = 0; k < n; ++k) if (std::strcmp(tab[k].name, "BOSSKEY") == 0) boss = &tab[k];
    for (const auto& [w, letter] : hub_key_fx_) {
        if (!boss || pfx.list.size() >= PickupFxGpu::kMaxInst) break;
        const Mat34 mv = mat_concat(v.view_matrix, w);
        const float sy = std::sqrt(w[3] * w[3] + w[4] * w[4] + w[5] * w[5]);
        PickupFxGpuInst g;
        for (int k = 0; k < 3; ++k) g.pos_rad[k] = w[9 + k] + w[3 + k] * 0.56f;
        g.pos_rad[3] = sy * 0.75f;                     // x 1.75 in the shader (variant > 3.5): the stars stay close to the key
        g.kind_seed[0] = static_cast<float>(kPfxSparkle);
        g.kind_seed[1] = static_cast<float>(letter - 'A') * 0.0909f + 0.05f;
        g.kind_seed[2] = bloom_on ? 1.4f : 1.0f;
        g.kind_seed[3] = 1.0f;
        for (int k = 0; k < 3; ++k) { g.c0[k] = boss->c0[k]; g.c1[k] = boss->c1[k]; }
        g.c0[3] = 5.0f;
        g.c1[3] = sy;
        for (int k = 0; k < 3; ++k) { g.mx[k] = mv[k]; g.my[k] = mv[3 + k]; g.mz[k] = mv[6 + k]; g.mo[k] = mv[9 + k]; }
        pfx.list.push_back(g);
    }
}
void pfx_draw_list(const SceneFrame& f, const ViewState& v, float jx, float jy, const D3D12_CPU_DESCRIPTOR_HANDLE* targets, const D3D12_CPU_DESCRIPTOR_HANDLE& dsv) {
    if (const char* only = std::getenv("GDL_SCENE_PICKUP_FX_ONLY"))       // test only: keep the effects of one style name (FX_GEM, TREAS_*, ...)
        pfx.list.erase(std::remove_if(pfx.list.begin(), pfx.list.end(), [&](const PickupFxGpuInst& g) { return std::strcmp(pickup_fx_style(static_cast<uint32_t>(g.kind_seed[0])).name, only) != 0; }), pfx.list.end());
    if (pfx.list.empty()) return;
    std::stable_sort(pfx.list.begin(), pfx.list.end(), [](const PickupFxGpuInst& a, const PickupFxGpuInst& b) { return a.kind_seed[0] < b.kind_seed[0]; });
    const FxConstants cb = fx_constants(f, v, jx, jy);
    if (PickupFxItems::log_level() >= 1) {
        // where each effect lands on the target (the shader's fx_project): game time, name, pixel centre and radius
        for (const PickupFxGpuInst& g : pfx.list) {
            float vp[3];
            for (int r = 0; r < 3; ++r) vp[r] = cb.vrow[r][0] * g.pos_rad[0] + cb.vrow[r][1] * g.pos_rad[1] + cb.vrow[r][2] * g.pos_rad[2] + cb.vrow[r][3];
            if (vp[2] <= 0.0f) continue;
            const float nx = (vp[0] * cb.vproj[0] + cb.vproj[2] * vp[2]) * 2.0f / (cb.scr[0] * vp[2]) - 1.0f;
            const float ny = (vp[1] * cb.vproj[1] + cb.vproj[3] * vp[2]) * 2.0f / (cb.scr[1] * vp[2]) - 1.0f;
            const float rp = g.pos_rad[3] * cb.vproj[1] / (cb.scr[1] * vp[2]) * cb.tgt[1];
            std::fprintf(stderr, "pickup fx at: t %.4f %s px %.1f %.1f r %.1f\n", f.state.game_time, pickup_fx_style(static_cast<uint32_t>(g.kind_seed[0])).name,
                         (nx + 1.0f) * 0.5f * cb.tgt[0], (1.0f - ny) * 0.5f * cb.tgt[1], rp);
        }
    }
    const D3D12_RESOURCE_STATES sr = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    D3D12_RESOURCE_BARRIER b = transition(depth.get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, sr);
    const D3D12_CPU_DESCRIPTOR_HANDLE colour_rtv = rtv(0);
    cmd->OMSetRenderTargets(1, &colour_rtv, FALSE, nullptr);
    cmd->ResourceBarrier(1, &b);
    pfx.gpu->stamp(cmd.get(), 0);
    pfx.gpu->draw(cmd.get(), ctx_index, cb, pfx.list, srv_gpu_const(kSrvDepth), fx->cb_frame->GetGPUVirtualAddress());
    pfx.gpu->stamp(cmd.get(), 1);
    std::swap(b.Transition.StateBefore, b.Transition.StateAfter);
    cmd->ResourceBarrier(1, &b);
    pfx.ran[ctx_index] = static_cast<uint32_t>(pfx.list.size());
    fx_restore_main(targets, dsv);
}
// The effect quads into the reactive mask of a temporal upscaler (no motion vectors of their own).
void pfx_mask(const D3D12_CPU_DESCRIPTOR_HANDLE& mask_rtv) {
    if (!pfx.on || !pfx.ran[ctx_index]) return;
    const D3D12_RESOURCE_STATES sr = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    D3D12_RESOURCE_BARRIER b = transition(depth.get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, sr);
    cmd->OMSetRenderTargets(1, &mask_rtv, FALSE, nullptr);
    cmd->ResourceBarrier(1, &b);
    pfx.gpu->draw(cmd.get(), ctx_index, FxConstants{}, pfx.list, srv_gpu_const(kSrvDepth), fx->cb_frame->GetGPUVirtualAddress(), true);
    std::swap(b.Transition.StateBefore, b.Transition.StateAfter);
    cmd->ResourceBarrier(1, &b);
}
void pfx_resolve() {
    if (!pfx.on) return;
    if (!pfx.ran[ctx_index]) { pfx.gpu->stamp(cmd.get(), 0); pfx.gpu->stamp(cmd.get(), 1); }
    pfx.gpu->resolve(cmd.get(), ctx_index);
}
void pfx_read() {
    if (!pfx.on || !pfx.ran[ctx_index]) return;
    pfx.ms_sum += pfx.gpu->read_ms(queue.get(), ctx_index);
    if (++pfx.ms_count == 60 && PickupFxItems::log_level() >= 1) {
        std::fprintf(stderr, "pickup fx: %u effects, GPU %.4f ms per frame (mean of %u)\n", pfx.ran[ctx_index], pfx.ms_sum / pfx.ms_count, pfx.ms_count);
        pfx.ms_sum = 0.0; pfx.ms_count = 0;
    }
}
