// Member definitions of SceneRenderer::Impl: special_fx glue (special_fx/spfx_core.h, docs/EFFECTS_OVERHAUL_PLAN.md).
// Included from scene_renderer.cpp after scene_pickup_fx.inl. With special_fx off (the default) spfx.on stays false:
// nothing is created, no emitter is built, no draw constant changes and the picture is the one without the option.

// Level and switches: RenderOptions, else the environment (offline tools): GDL_SCENE_SPECIAL_FX off|standard|high|0|1|2,
// GDL_SCENE_SPFX_FLASH 0|1, GDL_SCENE_SPFX_DISTORTION 0|1, GDL_SCENE_REDUCED_MOTION 0|1 (forces flash and distortion off).
void spfx_resolve_options() {
    auto env_level = [](const char* name) -> int {
        const char* e = std::getenv(name);
        if (!e || !*e) return 0;
        const std::string v = gdl::spfx::lower(e);
        if (v == "high" || v == "2") return 2;
        if (v == "standard" || v == "std" || v == "on" || v == "1") return 1;
        return 0;
    };
    auto env_flag = [](const char* name, bool dflt) -> bool {
        const char* e = std::getenv(name);
        if (!e || !*e) return dflt;
        const std::string v = gdl::spfx::lower(e);
        return !(v == "0" || v == "off" || v == "false");
    };
    int level = opt.special_fx >= 0 ? opt.special_fx : env_level("GDL_SCENE_SPECIAL_FX");
    if (opt.exact565 || !opt.three_d) level = 0;
    spfx.level = static_cast<uint8_t>(std::clamp(level, 0, 2));
    spfx.flash = opt.special_fx_flash >= 0 ? opt.special_fx_flash != 0 : env_flag("GDL_SCENE_SPFX_FLASH", true);
    spfx.distortion = opt.special_fx_distortion >= 0 ? opt.special_fx_distortion != 0 : env_flag("GDL_SCENE_SPFX_DISTORTION", true);
    const bool reduced = opt.reduced_motion >= 0 ? opt.reduced_motion != 0 : env_flag("GDL_SCENE_REDUCED_MOTION", false);
    spfx.reduced_motion = reduced;
    if (reduced) spfx.flash = spfx.distortion = false;
}

void spfx_init() {
    if (!spfx.level) return;
    const auto t0 = std::chrono::steady_clock::now();
    spfx.core = std::make_unique<gdl::spfx::SpfxCore>();
    gdl::spfx::SpfxCore& core = *spfx.core;
    core.configure(spfx.level >= 2 ? 1 : 0, spfx.flash, spfx.distortion);
    std::vector<std::string> maps;
    if (const char* p = std::getenv("GDL_SPFX_MAP")) if (*p) maps.push_back(p);
    maps.push_back(executable_folder() + "/fx/effect_map.json");     // package
    maps.push_back("assets/fx/effect_map.json");                     // repository
    std::string status;
    core.map().load(maps, &status);
    // recipes: GDL_SPFX_TUNE, else the tune folder beside the effect map, else <exe>/fx/tune, else assets/fx/tune
    {
        std::vector<std::filesystem::path> tunes;
        if (const char* t = std::getenv("GDL_SPFX_TUNE")) if (*t) tunes.emplace_back(t);
        if (!core.map().source().empty()) tunes.push_back(std::filesystem::path(core.map().source()).parent_path() / "tune");
        tunes.emplace_back(executable_folder() + "/fx/tune");
        tunes.emplace_back("assets/fx/tune");
        for (const auto& d : tunes) {
            std::error_code ec;
            if (!std::filesystem::is_directory(d, ec)) continue;
            const size_t n = core.load_tune(d);
            status += ", tune " + d.string() + " (" + std::to_string(n) + " recipes)";
            break;
        }
    }
    try {
        if (core.layer_on(gdl::spfx::kLayerLights)) spfx.lights = std::make_unique<gdl::spfx::SpfxLightPass>(device.get(), opt.msaa, opt.shader_cache_dir);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "scene renderer: special_fx lights not available: %s\n", e.what());
        spfx.lights.reset();
    }
    gdl::spfx::SpfxInitContext ic;
    ic.device = device.get(); ic.msaa = opt.msaa; ic.quality = spfx.level >= 2 ? 1 : 0;
    ic.shader_cache_dir = opt.shader_cache_dir.c_str();
    ic.gpu_fx = fxr.gpu.get();
    ic.ray_tracing = rt != nullptr;
    for (auto& layer : gdl::spfx::make_spfx_layers()) {
        if (!core.layer_on(layer->id())) continue;
        try {
            if (!layer->init(ic)) continue;
        } catch (const std::exception& e) {
            std::fprintf(stderr, "scene renderer: special_fx layer %s not available: %s\n", layer->name(), e.what());
            continue;
        }
        spfx.layer_stages |= layer->stages();
        spfx.layers.push_back(std::move(layer));
    }
    if (!spfx.layers.empty())
        for (unsigned k = 0; k < kFrameContexts; ++k) {
            spfx.ring[k] = committed(buffer_desc(1u << 20), D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, "special fx upload ring");
            void* p = nullptr;
            check(spfx.ring[k]->Map(0, nullptr, &p), "Map special fx ring");
            spfx.ring_p[k] = static_cast<uint8_t*>(p);
        }
    spfx.on = true;
    if (core.log_level() >= 1 || debug_log)
        std::fprintf(stderr, "scene renderer: special_fx %s (flash %d, distortion %d), %s, lights %s, %zu layers, layer mask %08X, created in %.1f ms\n",
                     spfx.level >= 2 ? "high" : "standard", spfx.flash ? 1 : 0, spfx.distortion ? 1 : 0, status.c_str(), spfx.lights ? "on" : "off",
                     spfx.layers.size(), core.layer_mask(), std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
}

// Vertex indices of the triangles of `g` drawn with texture `tex`: at most kMaxSamples, spread over the mesh.
const std::vector<uint32_t>& spfx_sample_indices(const Mesh& g, uint32_t tex) {
    const uint64_t key = (static_cast<uint64_t>(reinterpret_cast<uintptr_t>(&g)) << 8) ^ (static_cast<uint64_t>(tex) * 0x9E3779B97F4A7C15ull);
    auto it = spfx.samples.find(key);
    if (it != spfx.samples.end()) return it->second;
    std::vector<uint32_t> all;
    for (const MeshTri& t : g.tris)
        if (t.tex == tex) for (uint32_t i : {t.i0, t.i1, t.i2}) if (std::find(all.begin(), all.end(), i) == all.end()) { all.push_back(i); if (all.size() >= 256) break; }
    std::vector<uint32_t> pick;
    const size_t n = std::min<size_t>(all.size(), gdl::spfx::kMaxSamples);
    for (size_t k = 0; k < n; ++k) pick.push_back(all[k * all.size() / n]);
    if (spfx.samples.size() > 4096) spfx.samples.clear();
    return spfx.samples.emplace(key, std::move(pick)).first->second;
}

// Once per frame before the object loop: every recognised draw becomes an emitter; the core classifies, owns, culls and
// scales them and builds the lights (§3, §6.1-6.3).
void spfx_scan(const GuestRam& ram, const SceneFrame& f, const ViewState& v, float jx, float jy) {
    spfx.scanned = false;
    if (!spfx.on) return;
    const auto t0 = std::chrono::steady_clock::now();
    static const bool prof = std::getenv("GDL_SPFX_PROF") != nullptr;   // PROFILING (fxperf): section cycle counts
    uint64_t pc[10] = {}; uint32_t pn[6] = {};
    uint64_t pt = prof ? __rdtsc() : 0, ps0 = pt;
    auto lap = [&](int k) { if (prof) { const uint64_t n = __rdtsc(); pc[k] += n - pt; pt = n; } };
    gdl::spfx::SpfxCore& core = *spfx.core;
    gdl::spfx::SpfxView& sv = spfx.view;
    float rows[3][4];
    rows_from(v.view_matrix, rows);
    std::memcpy(sv.view, rows, sizeof rows);
    std::copy(v.cam_matrix.begin(), v.cam_matrix.end(), sv.cam_to_world);
    for (int k = 0; k < 3; ++k) sv.camera_pos[k] = v.cam_matrix[9 + k];
    sv.vproj[0] = v.xscale; sv.vproj[1] = v.yscale; sv.vproj[2] = v.xcenter + wide_dx; sv.vproj[3] = v.ycenter;
    sv.game_w = game_w; sv.game_h = 384.0f;
    sv.near_z = v.near_z > 0 ? v.near_z : 1.0f;
    sv.far_z = v.far_z > sv.near_z ? v.far_z : 0.0f;
    sv.jitter[0] = 2.0f * jx / opt.width; sv.jitter[1] = -2.0f * jy / opt.height;
    sv.width = opt.width; sv.height = opt.height;
    {
        const float kx = opt.width / game_w, ky = opt.height / 384.0f;
        const float wx0 = std::max(0.0f, v.clip_xmin), wx1 = std::min(512.0f, v.clip_xmax) + 2.0f * wide_dx;
        const float wy0 = win_y0(v), wy1 = std::min(384.0f, v.clip_ymax);
        sv.window[0] = static_cast<uint32_t>(std::max(0.0f, std::floor(wx0 * kx + 0.5f)));
        sv.window[2] = static_cast<uint32_t>(std::max(0.0f, std::floor(wx1 * kx + 0.5f)));
        sv.window[1] = static_cast<uint32_t>(std::max(0.0f, std::floor((384.0f - wy1) * ky + 0.5f)));
        sv.window[3] = static_cast<uint32_t>(std::max(0.0f, std::floor((384.0f - wy0) * ky + 0.5f)));
    }
    sv.game_time = f.state.game_time + fxr.test_dt * static_cast<float>(fxr.frame);
    gdl::spfx::SpfxHero heroes[4];
    if (f.heroes_valid)
        for (int p = 0; p < 4; ++p) {
            const SceneHero& s = f.heroes[p];
            gdl::spfx::SpfxHero& h = heroes[p];
            h.present = s.present != 0;
            h.kind = s.kind; h.cls = s.kind >= 0 ? static_cast<int8_t>(s.kind & 7) : gdl::spfx::kClassNone;
            // colour set of the player slot (G_COLOUR_NAMES 0x80152DEC, measured by fxtrace): P1 yellow, P2 blue, P3 red, P4 green
            static constexpr int8_t kSlotColour[4] = {2, 1, 0, 3};
            h.slot = kSlotColour[s.slot & 3];
            std::memcpy(h.slot_rgb, gdl::spfx::slot_colour(h.slot), 12);
            h.state = s.state; h.action = s.action; h.request = s.request; h.action_class = s.action_class;
            h.rage = s.rage; h.anim_frame = s.anim_frame; h.heading = s.heading;
            std::memcpy(h.centre, s.centre, 12);
            std::memcpy(h.feet, s.feet, 12);
            h.height = s.height; h.node = s.node; h.power_flags = s.power_flags; h.weapon_flags = s.weapon_flags;
            std::memcpy(h.power_kinds, s.power_kind, sizeof h.power_kinds);
            std::memcpy(h.power_time, s.power_time, sizeof h.power_time);
            h.potions = s.potions;
            std::memcpy(h.potion_kinds, s.potion_kinds, sizeof h.potion_kinds);
            h.magic_flags = s.magic_flags;
            h.flags_f8 = s.flags_f8; h.health = s.health; h.gold = s.gold; h.hit_damage = s.hit_damage;
            // partner: +0x610 (else +0x614 at the start of a grab) resolved to a player index (G_PLAYERS 0x8021E3F0 + i * 0x964)
            for (const uint32_t link : {s.partner, s.partner_new}) {
                if (h.partner >= 0 || link < 0x8021E3F0u || link >= 0x8021E3F0u + 4u * 0x964u || (link - 0x8021E3F0u) % 0x964u) continue;
                h.partner = static_cast<int8_t>((link - 0x8021E3F0u) / 0x964u);
            }
        }
    core.begin(sv, heroes, fxr.frame ? fxr.frame : static_cast<uint64_t>(++spfx_frames));
    auto names = [&](uint32_t model, std::vector<std::string>& list, std::string& dir) {
        if (!tsrc) return false;
        dir = tsrc->model_dir(ram, model);
        list = tsrc->texture_names(ram, model);
        return !list.empty();
    };
    // object-name directory of a model: resident in guest RAM with the objects.rom header (G_MODEL_BASE 0x80247F30 + 4 m,
    // header +0x58 offset of 24-byte entries name[16], radius, u32 object index, up to the texture directory at +0x5C)
    auto object_names = [&](uint32_t model, std::vector<std::string>& list, std::string& dir) {
        if (!tsrc || model > 255) return false;
        dir = tsrc->model_dir(ram, model);
        const uint32_t base = ram.ok(0x80247F30u + 4 * model) ? ram.u32(0x80247F30u + 4 * model) : 0;
        if (!ram.ok(base, 0x68)) return false;
        const uint32_t at = ram.u32(base + 0x58), end = ram.u32(base + 0x5C), count = ram.u32(base + 0x60);
        if (!at || end <= at || end - at > 24u * 8192u || count > 8192 || !ram.ok(base + at, end - at)) return false;
        list.assign(count, std::string());
        for (uint32_t e = base + at; e + 24 <= base + end; e += 24) {
            const uint32_t index = ram.u32(e + 20);
            if (index >= count) continue;
            const char* n = reinterpret_cast<const char*>(ram.ptr(e));
            list[index].assign(n, std::find(n, n + 15, '\0'));      // cut to 15 characters, as the effect map names them
        }
        // objects without a name are "#<index>" in the effect map (assets/fx/effect_map.json, docs/effect_trace.md)
        for (uint32_t k = 0; k < count; ++k) if (list[k].empty()) list[k] = "#" + std::to_string(k);
        return true;
    };
    lap(0);
    gdl::spfx::DrawInput in;
    Tex tex_hold;
    // ---- object batches (meshes, cards, flip-books), in the game's draw order
    // objects already found to hold no effect art (same object, LOD record and texture override) are skipped at once.
    // (fxperf) First a tight pass over the draw order (prefetched) against last frame's keys at the same position; only the
    // rest take the hash probe and the full path below. A clear of the set inside the frame drops the pre-pass result for
    // the remaining objects (they are then asked exactly as before).
    const size_t n_draw = f.draw_order.size();
    if (spfx.pos_key.size() < n_draw) { spfx.pos_key.resize(n_draw, 0); spfx.pos_plain.resize(n_draw, 0); }
    if (spfx.pos_skip.size() < n_draw) spfx.pos_skip.resize(n_draw, 0);
    auto plain_key_of = [](const SceneObject& o) {
        return (static_cast<uint64_t>(o.obj_id) << 32) ^ (static_cast<uint64_t>(o.lodrec) * 0x9E3779B1u) ^
               (static_cast<uint64_t>(o.tex_override) << 7) ^ static_cast<uint16_t>(o.tex_sel);
    };
    {
        const uint16_t* order = f.draw_order.data();
        const SceneObject* objs = f.objects.data();
        constexpr size_t kAhead = 8;
        for (size_t k = 0; k < std::min(kAhead, n_draw); ++k) _mm_prefetch(reinterpret_cast<const char*>(&objs[order[k]].obj_id), _MM_HINT_T0);
        for (size_t k = 0; k < n_draw; ++k) {
            if (k + kAhead < n_draw) _mm_prefetch(reinterpret_cast<const char*>(&objs[order[k + kAhead]].obj_id), _MM_HINT_T0);
            const bool skip = spfx.pos_plain[k] && spfx.pos_key[k] == plain_key_of(objs[order[k]]);
            spfx.pos_skip[k] = skip;
            if (!skip) { _mm_prefetch(reinterpret_cast<const char*>(&objs[order[k]].world), _MM_HINT_T0); _mm_prefetch(reinterpret_cast<const char*>(&objs[order[k]].world) + 47, _MM_HINT_T0); }
        }
    }
    bool plain_cleared = false;
    size_t pos = 0;
    for (uint16_t oi : f.draw_order) {
        const size_t pk = pos++;
        ++pn[0];
        if (!plain_cleared && spfx.pos_skip[pk]) { ++pn[1]; lap(1); continue; }   // same answer as the probe below
        const SceneObject& o = f.objects[oi];
        const uint64_t plain_key = plain_key_of(o);
        if (spfx.pos_plain[pk] && spfx.pos_key[pk] == plain_key) { ++pn[1]; lap(1); continue; }
        if (spfx.plain.count(plain_key)) { spfx.pos_key[pk] = plain_key; spfx.pos_plain[pk] = 1; ++pn[1]; lap(1); continue; }
        spfx.pos_plain[pk] = 0;
        lap(1);
        const uint32_t tentative0 = core.tentative();
        const uint32_t emitters0 = core.frame().emitter_count, adds0 = core.adds();
        const Mesh* g = geo.get(ram, o);
        if (!g || g->tris.empty()) { lap(2); continue; }
        const GpuMesh& gm = gpu_mesh(ram, *g);
        ++pn[2];
        bool have_state = false;
        DrawState ds;
        // the object's own name (class art sets name their props: WAR_PWRA..., COMBO_SPH, MP_FIRE...) classifies every batch
        const bool pickup_hidden = pfx_hides(o, *g);      // scene_pickup_fx draws this one (its own glow and light)
        const gdl::spfx::ClassResult* oc = core.object_class_of(o.obj_id, object_names);   // (one lookup: nullptr for a model without effect art)
        lap(2);
        for (const Batch& b : gm.batches) {
            ++pn[3];
            uint32_t tid = b.tex;
            if (o.tex_override && tid != kNoTexture && (o.tex_sel < -1 || (o.tex_sel >= 0 && (tid & 0xFFFF) == static_cast<uint16_t>(o.tex_sel))))
                tid = o.tex_override;
            if (tid == kNoTexture) continue;
            const gdl::spfx::ClassResult* c = oc;
            if (!c) c = core.class_of(tid, names);
            if (!c) { lap(3); continue; }
            ++pn[4]; lap(3);
            if (!have_state) { ds = object_state(o, *g, o.model_view[11], f.state.shade); have_state = true; }
            if (ds.blend_src == 2 && ds.blend_dst == 0) continue;            // multiply (shadows, dark smoke): no light, no lift
            lap(4);
            const Tex& t = spfx_texture(ram, tid, tex_hold);
            lap(6);
            in = gdl::spfx::DrawInput{};
            in.node = o.node; in.generation = o.generation; in.tex = tid;
            in.key = static_cast<uint32_t>(&b - gm.batches.data());
            in.source = 0;
            in.additive = (ds.blend_dst == 4 && (ds.blend_src == 1 || ds.blend_src == 4)) ? 1 : (!ds.zwrite && ds.blend_src == 1 && ds.blend_dst == 5) ? 2 : 0;
            in.depth_write = ds.zwrite;
            in.world = o.world.data();
            mat_xform(o.world, b.center, in.centre);
            in.radius = std::max(o.radius * std::max({o.scale[0], o.scale[1], o.scale[2], 0.05f}), 0.05f);
            const float alpha = ds.blend_src == 1 ? std::clamp(ds.c0[3], 0.0f, 1.0f) : 1.0f;
            in.brightness = (t.valid ? gdl::spfx::luma(t.avg) : 0.5f) * alpha;
            in.palette = t.spfx_pal;
            in.hidden_by_pickup_fx = pickup_hidden;
            lap(4);
            const std::vector<uint32_t>& idx = spfx_sample_indices(*g, b.tex);
            for (uint32_t i : idx) if (static_cast<size_t>(i) * 3 + 2 < g->pos.size()) mat_xform(o.world, &g->pos[static_cast<size_t>(i) * 3], in.samples[in.sample_count++]);
            lap(4);
            lap(7);
            if (!core.add(in, *c)) break;
            lap(5);
        }
        lap(3);
        if (core.adds() == adds0 && core.frame().emitter_count == emitters0 && core.tentative() == tentative0 && g && !g->tris.empty()) {
            if (spfx.plain.size() > 8192) { spfx.plain.clear(); std::fill(spfx.pos_plain.begin(), spfx.pos_plain.end(), static_cast<uint8_t>(0)); plain_cleared = true; }
            spfx.plain.insert(plain_key);
            spfx.pos_key[pk] = plain_key; spfx.pos_plain[pk] = 1;
        }
    }
    lap(1);
    // ---- polygon list (world-space fans: trails such as STREAK)
    for (size_t pi = 0; pi < f.polys.size(); ++pi) {
        const Poly& p = f.polys[pi];
        if (p.count < 3 || p.hidden || p.tex == kNoTexture || !core.model_has_effects(p.tex >> 16)) continue;
        if (p.first_vertex > f.poly_vertices.size() || static_cast<size_t>(p.count) > f.poly_vertices.size() - p.first_vertex) continue;
        const gdl::spfx::ClassResult* c = core.class_of(p.tex, names);
        if (!c) continue;
        const DrawState ds = poly_state(p.colour, p.alpha);
        const Tex& t = spfx_texture(ram, p.tex, tex_hold);
        in = gdl::spfx::DrawInput{};
        in.node = 0; in.tex = p.tex; in.key = static_cast<uint32_t>(pi); in.source = 1;
        in.additive = (ds.blend_dst == 4 && (ds.blend_src == 1 || ds.blend_src == 4)) ? 1 : 0;
        for (int k = 0; k < p.count; ++k) for (int c3 = 0; c3 < 3; ++c3) in.centre[c3] += f.poly_vertices[p.first_vertex + k].pos[c3] / p.count;
        for (int k = 0; k < p.count; ++k) {
            const float* q = f.poly_vertices[p.first_vertex + k].pos;
            float d2 = 0; for (int c3 = 0; c3 < 3; ++c3) { const float d = q[c3] - in.centre[c3]; d2 += d * d; }
            in.radius = std::max(in.radius, std::sqrt(d2));
            if (in.sample_count < gdl::spfx::kMaxSamples) std::memcpy(in.samples[in.sample_count++], q, 12);
        }
        in.brightness = (t.valid ? gdl::spfx::luma(t.avg) : 0.5f) * (ds.blend_src == 1 ? std::clamp(ds.c0[3], 0.0f, 1.0f) : 1.0f);
        in.palette = t.spfx_pal;
        if (!core.add(in, *c)) break;
    }
    lap(6);
    // ---- the game's particle systems with recognised art (lights only; their draws keep the arcade path)
    for (size_t si = 0; si < f.psys.size(); ++si) {
        const ParticleSystem& ps = f.psys[si];
        if (ps.evaluator == 255 || !ps.particle_count) continue;
        const uint32_t tid = record_tid(ram, ps.texture_record, f.state.model_count);
        if (tid == kNoTexture || !core.model_has_effects(tid >> 16)) continue;
        const gdl::spfx::ClassResult* c = core.class_of(tid, names);
        if (!c) continue;
        in = gdl::spfx::DrawInput{};
        in.node = ps.node; in.tex = tid; in.key = 0xF000u + static_cast<uint32_t>(si); in.source = 2;
        const DrawState ds = particle_state(ps.flags, ps.node_flags);
        in.additive = 0;                        // L1 does not touch the game's particles
        float wsum = 0.0f, rgb = 0.0f, size = 0.0f;
        for (uint32_t k = 0; k < ps.particle_count && ps.first_particle + k < f.particles.size(); ++k) {
            const Particle& q = f.particles[ps.first_particle + k];
            const float w = q.bgra[3] / 255.0f + 0.05f;
            for (int c3 = 0; c3 < 3; ++c3) in.centre[c3] += q.pos[c3] * w;
            rgb += w * (0.2126f * q.bgra[2] + 0.7152f * q.bgra[1] + 0.0722f * q.bgra[0]) / 255.0f;
            wsum += w; size = std::max(size, q.size);
            if (in.sample_count < gdl::spfx::kMaxSamples && (k % std::max(1u, ps.particle_count / gdl::spfx::kMaxSamples)) == 0) std::memcpy(in.samples[in.sample_count++], q.pos, 12);
        }
        if (!(wsum > 0.0f)) continue;
        for (float& x : in.centre) x /= wsum;
        for (uint32_t k = 0; k < in.sample_count; ++k) {
            float d2 = 0; for (int c3 = 0; c3 < 3; ++c3) { const float d = in.samples[k][c3] - in.centre[c3]; d2 += d * d; }
            in.radius = std::max(in.radius, std::sqrt(d2));
        }
        in.radius = std::max(in.radius, size * 0.5f);
        in.brightness = rgb / wsum * (ds.blend_dst == 4 ? 1.0f : 0.6f);
        in.palette = spfx_texture(ram, tid, tex_hold).spfx_pal;
        if (!core.add(in, *c)) break;
    }
    lap(7);
    const auto t_scan = std::chrono::steady_clock::now();
    core.set_scan_ms(std::chrono::duration<double, std::milli>(t_scan - t0).count());
    core.finish();
    lap(8);
    const gdl::spfx::SpfxFrame& sf = core.frame();
    // the gpu_fx smoke / fire is lit by the scene's lights: the effect lights join that set while room is left (16)
    if (fxr.gpu && core.layer_on(gdl::spfx::kLayerLights))
        for (uint32_t i = 0; i < sf.light_count && fxr.light_count < 16; ++i) {
            const gdl::spfx::SpfxLight& l = sf.lights[i];
            const unsigned k = fxr.light_count++;
            std::memcpy(fxr.lights[k * 2], l.view_pos, 12); fxr.lights[k * 2][3] = l.range;
            std::memcpy(fxr.lights[k * 2 + 1], l.rgb, 12); fxr.lights[k * 2 + 1][3] = l.intensity;
        }
    // STOP TIME (power kind 9, flag 8): G_ITEMS_FROZEN, owner = the playing hero with +0xFC bit 8 (+0x8FA mirrors it)
    {
        gdl::spfx::SpfxFrame& wf = core.frame();
        wf.time_stopped = f.heroes_valid && f.items_frozen != 0;
        wf.time_stop_owner = -1;
        if (wf.time_stopped)
            for (int p = 0; p < 4; ++p)
                if (f.heroes[p].present && f.heroes[p].state == 1 && (f.heroes[p].weapon_flags & 8u)) { wf.time_stop_owner = static_cast<int8_t>(p); break; }
        // Enemy Death (kind 27) spectral ghost afterimage targets
        wf.death_ghost_count = 0;
        for (const DeathActor& d : death_fx.actors()) {
            if (d.sleeping || d.dying || !d.visible || wf.death_ghost_count >= 4u) continue;
            auto& g = wf.death_ghosts[wf.death_ghost_count++];
            g.key = d.key; g.node = d.node; g.hero = d.hero_slot;
            g.centre[0] = d.body[0]; g.centre[1] = d.body[1]; g.centre[2] = d.body[2];
            g.ext[0] = std::max(1.8f, d.height * 0.44f);
            g.ext[1] = std::max(2.6f, d.height * 0.62f);
            g.band = std::max(1.6f, d.height * 0.36f);
            g.strength = d.intensity;
        }
        // Enhanced Magic Potion attack sites for SpfxMagicLayer
        wf.magic_site_count = 0;
        for (const MagicSite& ms : magic_fx.sites()) {
            if (wf.magic_site_count >= wf.magic_sites.size()) break;
            auto& dst = wf.magic_sites[wf.magic_site_count++];
            dst.key = ms.key;
            dst.element = static_cast<uint8_t>(ms.element);
            dst.mode = static_cast<uint8_t>(ms.mode);
            dst.hero_slot = ms.hero_slot;
            dst.char_kind = ms.char_kind;
            dst.onset = ms.onset;
            for (int k = 0; k < 3; ++k) { dst.pos[k] = ms.pos[k]; dst.feet[k] = ms.feet[k]; dst.vel[k] = ms.vel[k]; }
            dst.heading = ms.heading;
            dst.radius = ms.radius;
            dst.area_radius = ms.area_radius;
            dst.age = ms.age;
            dst.phase = ms.phase;
            dst.intensity = ms.intensity;
        }
        // Enhanced Turbo, Team Combo, Rage Aura & Power-Up attack sites for SpfxTurboLayer
        wf.turbo_site_count = 0;
        for (const TurboSite& ts : turbo_fx.sites()) {
            if (wf.turbo_site_count >= wf.turbo_sites.size()) break;
            auto& dst = wf.turbo_sites[wf.turbo_site_count++];
            dst.key = ts.key;
            dst.kind = static_cast<uint8_t>(ts.kind);
            dst.tier = ts.tier;
            dst.hero_slot = ts.hero_slot;
            dst.char_kind = ts.char_kind;
            dst.partner_slot = ts.partner_slot;
            dst.onset = ts.onset;
            for (int k = 0; k < 3; ++k) {
                dst.pos[k] = ts.pos[k];
                dst.feet[k] = ts.feet[k];
                dst.partner_pos[k] = ts.partner_pos[k];
                dst.vel[k] = ts.vel[k];
            }
            dst.heading = ts.heading;
            dst.radius = ts.radius;
            dst.age = ts.age;
            dst.phase = ts.phase;
            dst.intensity = ts.intensity;
        }
    }
    for (auto& layer : spfx.layers) layer->prepare(sf, sv);
    // Consume before the opaque/deferred split so a translucent fitted hero
    // never gets a second silhouette drawn from the old arcade limbs.
    for (auto& actor : this->heroes) if (actor.ready) {
        for (auto& layer : spfx.layers)
            if (layer->take_hero_rim(actor.root, actor.aura)) break;
    }
    lap(9);
    if (prof) {
        const double ms_per = std::chrono::duration<double, std::milli>(t_scan - t0).count() / std::max<double>(1.0, static_cast<double>(pc[0] + pc[1] + pc[2] + pc[3] + pc[4] + pc[5] + pc[6] + pc[7]));
        std::fprintf(stderr, "spfxprof pre %.4f plain %.4f geo %.4f cls %.4f body %.4f add %.4f polys %.4f psys %.4f finish %.4f prepare %.4f total %.4f trig %.4f emit %.4f recipes %.4f moves %.4f scaler %.4f lights %.4f gc %.4f | objs %u plain %u meshes %u batches %u hits %u\n",
                     pc[0] * ms_per, pc[1] * ms_per, pc[2] * ms_per, pc[3] * ms_per, pc[4] * ms_per, pc[5] * ms_per, pc[6] * ms_per, pc[7] * ms_per, pc[8] * ms_per, pc[9] * ms_per,
                     (pt - ps0) * ms_per, core.prof_ms()[0], core.prof_ms()[1], core.prof_ms()[2], core.prof_ms()[3], core.prof_ms()[4], core.prof_ms()[5], core.prof_ms()[6], pn[0], pn[1], pn[2], pn[3], pn[4]);
    }
    spfx.ring_used = 0;
    spfx.cur = &f; spfx.ram = &ram;
    stats.spfx_emitters = sf.emitter_count; stats.spfx_lights = sf.light_count; stats.spfx_cpu_ms = core.cpu_ms();
    spfx.scanned = true;
}
uint64_t spfx_frames = 0;

// L1 for one draw of the main pass (source 0 object batch, 1 polygon list). Sets cb.spfx; true when the draw is an
// effect whose soft fade the caller may apply.
bool spfx_batch(uint32_t node, uint32_t key, uint8_t source, const DrawState& ds, DrawCB& cb) {
    if (!spfx.scanned || ds.zwrite) return false;
    float gain = 0, threshold = 0, fade = 0;
    if (!spfx.core->gain_of(node, key, source, gain, threshold, fade)) return false;
    // (fxcore3) no soft depth fade: an effect may only add to the original draw, never remove it. The fade erased whole
    // arcade draws in front of a near surface: the alpha-blended impact flash at the hero's +0x44 (war_aura 103.8..104.0,
    // 2818 pixels darker than off) faded against the hero's own depth. L1 keeps only the lift of hot texels (brightens).
    (void)fade;
    cb.spfx[0] = gain; cb.spfx[1] = 0.0f; cb.spfx[2] = threshold; cb.spfx[3] = 0.0f;
    return true;
}

// L2 with ray-traced lighting: on High the shadowed lights (nearest, inside the cap) join the ray-traced light list; the
// others are drawn by the raster light pass (unshadowed), as on Standard.
void spfx_rt_lights(gdl::rt::Params& p) {
    if (!spfx.scanned || spfx.level < 2 || !spfx.core->layer_on(gdl::spfx::kLayerLights)) return;
    constexpr unsigned budgets[] = {0, 4, 8, 16, 24};
    constexpr unsigned pt_budgets[] = {0, 40, 72, 128};
    const unsigned limit = std::min<unsigned>(gdl::rt::kMaxLights, p.pt_level > 0 ? pt_budgets[std::clamp(p.pt_level, 0, 3)] : budgets[std::clamp(std::max(p.level, p.gi_level), 0, 4)]);
    const gdl::spfx::SpfxFrame& sf = spfx.core->frame();
    for (uint32_t i = 0; i < sf.light_count; ++i) {
        const gdl::spfx::SpfxLight& l = sf.lights[i];
        if (!l.shadowed) continue;
        unsigned slot = p.light_count;
        const float mine = l.intensity;
        if (slot >= limit) {
            float low = 1e30f; slot = limit;
            for (unsigned k = 0; k < p.light_count && k < limit; ++k) {
                const float* c = p.lights[k].color_intensity;
                const float e = c[3] * std::max({c[0], c[1], c[2]});
                if (e < low) { low = e; slot = k; }
            }
            if (slot >= limit || low >= mine) continue;
        } else ++p.light_count;
        gdl::rt::DynamicLight& d = p.lights[slot];
        d = gdl::rt::DynamicLight{};
        std::memcpy(d.position_range, l.view_pos, 12); d.position_range[3] = l.range;
        std::memcpy(d.color_intensity, l.rgb, 12); d.color_intensity[3] = l.intensity;
    }
}

static D3D12_GPU_DESCRIPTOR_HANDLE spfx_cb_copy(void* u) {
    Impl* self = static_cast<Impl*>(u);
    self->copy_destination_for_read();
    return self->srv_gpu_const(kSrvDst);
}
static D3D12_CPU_DESCRIPTOR_HANDLE spfx_cb_srv_cpu(void* u, uint32_t slot, uint32_t index) {
    return static_cast<Impl*>(u)->srv_cpu(kSrvSpfx + std::min(slot, 8u) * gdl::spfx::kSrvPerLayer + std::min(index, gdl::spfx::kSrvPerLayer - 1));
}
static D3D12_GPU_DESCRIPTOR_HANDLE spfx_cb_srv_gpu(void* u, uint32_t slot, uint32_t index) {
    return static_cast<Impl*>(u)->srv_gpu_const(kSrvSpfx + std::min(slot, 8u) * gdl::spfx::kSrvPerLayer + std::min(index, gdl::spfx::kSrvPerLayer - 1));
}
static void spfx_cb_node_mask(void* u, const uint32_t* nodes, uint32_t count, D3D12_CPU_DESCRIPTOR_HANDLE rtv) {
    static_cast<Impl*>(u)->spfx_node_mask(nodes, count, rtv);
}
void spfx_node_mask(const uint32_t* nodes, uint32_t count, D3D12_CPU_DESCRIPTOR_HANDLE rtv) {
    if (!pso_node_mask || !spfx.cur || !spfx.ram || !nodes || !count) return;
    const SceneFrame& f = *spfx.cur;
    const GuestRam& ram = *spfx.ram;
    auto member = [&](const SceneObject& o) {
        uint32_t node = o.node;
        for (unsigned depth = 0; node && depth < 16; ++depth) {
            for (uint32_t k = 0; k < count; ++k) if (nodes[k] == node) return true;
            if (depth == 0) node = o.parent;
            else { if (!ram.ok(node, 0x1Cu)) break; node = ram.u32(node + 0x18u); }
        }
        return false;
    };
    set_graphics_root_signature(root.get());
    cmd->SetGraphicsRootConstantBufferView(1, fx->cb_frame->GetGPUVirtualAddress());
    set_graphics_root_descriptor_table(4, kSrvDst);
    cmd->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    D3D12_INDEX_BUFFER_VIEW ibv{ib_static->GetGPUVirtualAddress(), static_cast<UINT>(kStaticIb), DXGI_FORMAT_R32_UINT};
    cmd->IASetIndexBuffer(&ibv);
    bound_vb = -1;
    bind_vb(0);
    ID3D12PipelineState* const saved = override_pso;
    override_pso = pso_node_mask.get();
    for (uint16_t oi : f.draw_order) {
        const SceneObject& o = f.objects[oi];
        if (!member(o)) continue;
        const Mesh* g = geo.get(ram, o);
        if (!g || g->tris.empty()) continue;
        const GpuMesh& gm = gpu_mesh(ram, *g);
        const DrawState ds = object_state(o, *g, o.model_view[11], f.state.shade);
        for (const Batch& b : gm.batches) {
            uint32_t tid = b.tex;
            if (o.tex_override && tid != kNoTexture && (o.tex_sel < -1 || (o.tex_sel >= 0 && (tid & 0xFFFF) == static_cast<uint16_t>(o.tex_sel)))) tid = o.tex_override;
            const Tex t0 = tid != kNoTexture ? texture(ram, tid) : Tex{};
            DrawCB cb{};
            rows_from(o.model_view, cb.mv); rows_from(o.model_view, cb.pmv);
            cb.tint[0] = cb.tint[1] = cb.tint[2] = 1.0f; cb.tint[3] = static_cast<float>(o.bright);
            if (t0.valid) { const float big = static_cast<float>(std::max(t0.w, t0.h)); cb.uvs[0] = big / (256.0f * t0.w); cb.uvs[1] = big / (256.0f * t0.h); }
            cb.shademode = gm.shade; cb.uvx[0] = cb.uvx[1] = 1.0f;
            if (!submit(ds, cb, t0.valid ? &t0 : nullptr, nullptr, false, false)) break;
            cmd->DrawIndexedInstanced(b.count, 1, b.first, static_cast<INT>(gm.vbase), 0);
        }
    }
    override_pso = saved;
    bound_vb = -1;
}
static void* spfx_cb_upload(void* u, uint32_t bytes, D3D12_GPU_VIRTUAL_ADDRESS* gpu) {
    Impl* self = static_cast<Impl*>(u);
    const unsigned k = self->ctx_index & (kFrameContexts - 1u);
    const uint32_t at = (self->spfx.ring_used + 255u) & ~255u;
    if (!self->spfx.ring_p[k] || at + bytes > (1u << 20)) return nullptr;
    self->spfx.ring_used = at + bytes;
    if (gpu) *gpu = self->spfx.ring[k]->GetGPUVirtualAddress() + at;
    return self->spfx.ring_p[k] + at;
}
gdl::spfx::SpfxRecordContext spfx_context(gdl::spfx::SpfxStage stage, uint32_t slot) {
    gdl::spfx::SpfxRecordContext c;
    c.cmd = cmd.get(); c.device = device.get(); c.ctx_index = ctx_index & (kFrameContexts - 1u); c.msaa = opt.msaa; c.stage = stage;
    c.colour_rtv = rtv(0); c.motion_rtv = rtv(1);
    c.dsv = dsv_heap->GetCPUDescriptorHandleForHeapStart();
    c.srv_heap = srv_heap.get();
    c.depth_srv = srv_gpu_const(kSrvDepth);
    c.frame_cb = fx->cb_frame->GetGPUVirtualAddress();
    c.copy_scene_colour = stage == gdl::spfx::kStageAfterOpaque ? nullptr : &spfx_cb_copy;
    c.srv_cpu = &spfx_cb_srv_cpu; c.srv_gpu = &spfx_cb_srv_gpu; c.upload = &spfx_cb_upload;
    c.draw_node_mask = pso_node_mask ? &spfx_cb_node_mask : nullptr;
    c.user = this; c.layer_slot = slot;
    c.frame = &spfx.core->frame(); c.view = &spfx.view;
    return c;
}

// One stage of the frame (SpfxStage): the depth becomes readable, the colour target is bound alone, the light pass
// (kStageAfterOpaque) and the layers that asked for this stage record, then the main pass state is restored.
void spfx_stage(gdl::spfx::SpfxStage stage, const D3D12_CPU_DESCRIPTOR_HANDLE* targets, const D3D12_CPU_DESCRIPTOR_HANDLE& dsv) {
    if (!spfx.scanned) return;
    const gdl::spfx::SpfxFrame& sf = spfx.core->frame();
    const bool lights = stage == gdl::spfx::kStageAfterOpaque && spfx.lights && sf.light_count && spfx.core->layer_on(gdl::spfx::kLayerLights);
    if (stage == gdl::spfx::kStageAfterOpaque) spfx.lights_drawn[ctx_index & (kFrameContexts - 1u)] = 0;
    if (!lights && !(spfx.layer_stages & stage)) return;
    const D3D12_RESOURCE_STATES sr = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    D3D12_RESOURCE_BARRIER b = transition(depth.get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, sr);
    const D3D12_CPU_DESCRIPTOR_HANDLE colour_rtv = rtv(0);
    cmd->OMSetRenderTargets(1, &colour_rtv, FALSE, nullptr);
    cmd->ResourceBarrier(1, &b);
    if (lights) {
        const bool skip_shadowed = rt_frame && spfx.level >= 2;      // those are ray-traced lights (spfx_rt_lights)
        const uint32_t n = spfx.lights->draw(cmd.get(), ctx_index, sf, spfx.view, srv_gpu_const(kSrvDepth), skip_shadowed, gdl::spfx::kLightGain);
        spfx.lights_drawn[ctx_index & (kFrameContexts - 1u)] = n ? n : 1u;                // stamps were written either way
    }
    uint32_t slot = 0;
    for (auto& layer : spfx.layers) {
        if (layer->stages() & stage) {
            const gdl::spfx::SpfxRecordContext c = spfx_context(stage, slot);
            cmd->OMSetRenderTargets(1, &colour_rtv, FALSE, nullptr);
            layer->record(c);
            spfx.layer_ran[ctx_index & (kFrameContexts - 1u)] = 1;
        }
        ++slot;
    }
    std::swap(b.Transition.StateBefore, b.Transition.StateAfter);
    cmd->ResourceBarrier(1, &b);
    fx_restore_main(targets, dsv);
}
void spfx_mask(const D3D12_CPU_DESCRIPTOR_HANDLE& mask_rtv) {
    // GDL_SPFX_NODE_MASK_TEST=1: the heroes' node masks go into the reactive mask (draw_node_mask check, --raw PREFIX_mask.png)
    static const bool node_test = std::getenv("GDL_SPFX_NODE_MASK_TEST") != nullptr;
    if (node_test && spfx.scanned && spfx.cur && spfx.cur->heroes_valid) {
        uint32_t nodes[4], n = 0;
        for (const SceneHero& h : spfx.cur->heroes) if (h.present && h.node) nodes[n++] = h.node;
        spfx_node_mask(nodes, n, mask_rtv);
    }
    if (!spfx.scanned || spfx.layers.empty()) return;
    const D3D12_RESOURCE_STATES sr = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    D3D12_RESOURCE_BARRIER b = transition(depth.get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, sr);
    cmd->OMSetRenderTargets(1, &mask_rtv, FALSE, nullptr);
    cmd->ResourceBarrier(1, &b);
    uint32_t slot = 0;
    for (auto& layer : spfx.layers) {
        gdl::spfx::SpfxRecordContext c = spfx_context(gdl::spfx::kStagePostScene, slot++);
        c.mask_rtv = mask_rtv;
        layer->mask(c);
    }
    std::swap(b.Transition.StateBefore, b.Transition.StateAfter);
    cmd->ResourceBarrier(1, &b);
}
void spfx_resolve() {
    if (!spfx.on) return;
    if (spfx.lights && spfx.lights_drawn[ctx_index & (kFrameContexts - 1u)]) spfx.lights->resolve(cmd.get(), ctx_index);
    for (auto& layer : spfx.layers) layer->resolve(cmd.get(), ctx_index & (kFrameContexts - 1u));
}
// RenderOptions::sync only (the offline tools): GPU time of the frame that just finished.
void spfx_read() {
    if (!spfx.on) return;
    double light = 0, layers = 0;
    if (spfx.lights && spfx.lights_drawn[ctx_index & (kFrameContexts - 1u)]) light = spfx.lights->read_ms(queue.get(), ctx_index);
    static const bool prof = std::getenv("GDL_SPFX_PROF") != nullptr;   // PROFILING (fxperf): GPU ms per layer
    char line[512]; int at = prof ? std::snprintf(line, sizeof line, "spfxgpu lights %.4f", light) : 0;
    for (auto& layer : spfx.layers) {
        const double ms = layer->read_ms(queue.get(), ctx_index & (kFrameContexts - 1u));
        layers += ms;
        if (prof && at > 0 && at < 480) at += std::snprintf(line + at, sizeof line - at, " %s %.4f", layer->name(), ms);
    }
    if (prof) std::fprintf(stderr, "%s\n", line);
    stats.spfx_gpu_ms = light + layers;
    spfx.light_ms_sum += light; spfx.layer_ms_sum += layers;
    if (++spfx.ms_count == 60) {
        if (spfx.core->log_level() >= 1)
            std::fprintf(stderr, "spfx timing: lights GPU %.4f ms, layers GPU %.4f ms, core CPU %.4f ms per frame (mean of 60)\n",
                         spfx.light_ms_sum / 60.0, spfx.layer_ms_sum / 60.0, spfx.core->cpu_mean_ms());
        spfx.light_ms_sum = spfx.layer_ms_sum = 0; spfx.ms_count = 0;
    }
}
void spfx_flush() {
    if (!spfx.on) return;
    spfx.core->flush();
    spfx.samples.clear();
    spfx.plain.clear();
    std::fill(spfx.pos_plain.begin(), spfx.pos_plain.end(), static_cast<uint8_t>(0));
    spfx.hud_kinds.clear();
}

// ---- post-HUD hook (fxcore3, plan 4A; turbo ready cues 2026-12-04): what the turbo (rage) gauge of each hero says, drawn over
// the HUD. The gauge art (TRBO_*) and the player's face (<ABBR>_FACE_<COL>, HUD blit 3 of PlayerPanelSetup) are kClassFlagHud
// and never become emitters; their screen rectangles come from the frame's HUD blits.
//   * tier marks at 30 and 60 (turbo A and B) along the gauge's full length, gold slices of the gauge art once reached;
//   * a tier-up flash: the gauge lights up and a glint sweeps it when rage crosses 30, 60 or 100 (brighter for each tier);
//   * at full rage (turbo C) the gauge breathes, a soft glint crosses it every 1.5 s and the face's frame glows in the
//     player's colour. No strobe: everything eases in and out, so it stays with special_fx_flash off / reduced motion.
// With the 2D layer (hud_style high_res / inline) the light goes in through pso_layer_add (premultiplied, coverage kept).
// turbo_cues (GDL_SCENE_TURBO_CUES, a mask of players; settings pN_turbo_cues) switches the cues per player.
uint8_t spfx_hud_kind(const GuestRam& ram, uint32_t tid) {
    if (!tsrc || tid == kNoTexture) return 0;
    const uint32_t model = tid >> 16, index = tid & 0xFFFF;
    std::string dir = tsrc->model_dir(ram, model);   // a model slot is reused by the next level: the cache is keyed by its directory too
    auto it = spfx.hud_kinds.find(model);
    if (it == spfx.hud_kinds.end() || it->second.first != dir) {
        std::vector<uint8_t> k;
        const std::vector<std::string> names = tsrc->texture_names(ram, model);
        k.resize(names.size());
        for (size_t i = 0; i < names.size(); ++i) {
            std::string n = names[i];
            for (char& c : n) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            k[i] = n.rfind("TRBO_", 0) == 0 ? 1 : (n.find("_FACE_") != std::string::npos && n.find("_FACE_HS") == std::string::npos) ? 2 : 0;
        }
        it = spfx.hud_kinds.insert_or_assign(model, std::make_pair(std::move(dir), std::move(k))).first;
    }
    return index < it->second.second.size() ? it->second.second[index] : 0;
}
void spfx_hud_note(const GuestRam& ram, const BlitRecord& b, float arcade_w, float xl, float xr, float ybot, float ytop, float oow, float s0, float s1, float t0, float t1) {
    const uint8_t kind = spfx_hud_kind(ram, b.tex);
    if (!kind) return;
    SpfxRuntime::HudRect r;
    r.tex = b.tex; r.x0 = xl; r.x1 = xr; r.y0 = ybot; r.y1 = ytop; r.oow = oow; r.s0 = s0; r.s1 = s1; r.t0 = t0; r.t1 = t1;
    r.bx = b.x; r.by = b.y; r.owner = b.owner; r.bcx = static_cast<float>(b.x) + 0.5f * arcade_w; r.kind = kind;
    if (spfx.hud.size() < 48) spfx.hud.push_back(r);
}
// Player of a gauge / face: the HUD panel it is drawn in. The four panels sit side by side across the 512-wide arcade HUD in
// player order (measured, 4-player red_blast snapshots: gauges at x 9..103, 122..214, 304..384, 443..469 with the widths
// following the rage of P1..P4), so the arcade centre of the blit picks the player.
static int spfx_hud_player(const SpfxRuntime::HudRect& r) { return std::clamp(static_cast<int>(std::floor(r.bcx / 128.0f)), 0, 3); }
static int spfx_rage_tier(float rage) { return rage >= 100.0f - 1e-3f ? 3 : rage >= 60.0f - 1e-3f ? 2 : rage >= 30.0f - 1e-3f ? 1 : 0; }
void spfx_hud_shimmer(const GuestRam& ram, const SceneFrame& f, bool layer) {
    if (spfx.hud.empty()) return;
    if (std::getenv("GDL_SCENE_TURBO_CUES_LOG"))
        for (const auto& r : spfx.hud)
            std::fprintf(stderr, "turbo cues: kind %u tex %08X arcade %d %d screen %.1f..%.1f x %.1f..%.1f player %d rage %.1f\n", r.kind, r.tex, r.bx, r.by,
                         r.x0, r.x1, r.y0, r.y1, spfx_hud_player(r), f.heroes[spfx_hud_player(r)].rage);
    if (!f.heroes_valid) { spfx.hud.clear(); return; }
    ID3D12PipelineState* const saved_override = override_pso;
    if (layer) override_pso = pso_layer_add.get();
    const float now = std::max(0.0f, f.state.game_time);
    static constexpr float kPlayer[4][3] = {{1.0f, 0.30f, 0.18f}, {0.32f, 0.58f, 1.0f}, {1.0f, 0.86f, 0.28f}, {0.36f, 1.0f, 0.42f}};   // red, blue, yellow, green
    static constexpr float kGold[3] = {1.6f, 1.32f, 0.78f};
    bool ok = true;
    // one additive quad: textured (gauge / face art, its alpha shapes the light) or plain (tex null); rgb may exceed 1 (HDR glint)
    const auto quad = [&](float x0, float ya, float x1, float yb, const float rgb[3], float a, const Tex* t, float s0, float s1, float t0, float t1, float oow) {
        if (!ok || !(x1 > x0) || a < 0.004f) return;
        uint32_t first = 0;
        Vertex* vv = dyn(6, first);
        if (!vv) { ok = false; return; }
        const float white[3] = {1, 1, 1};
        Vertex q[4];
        screen_vertex(q[0], x0, yb, oow, s0, t0, x0, yb, white, 1.0f);
        screen_vertex(q[1], x1, yb, oow, s1, t0, x1, yb, white, 1.0f);
        screen_vertex(q[2], x0, ya, oow, s0, t1, x0, ya, white, 1.0f);
        screen_vertex(q[3], x1, ya, oow, s1, t1, x1, ya, white, 1.0f);
        vv[0] = q[0]; vv[1] = q[1]; vv[2] = q[2]; vv[3] = q[1]; vv[4] = q[2]; vv[5] = q[3];
        bind_vb(1);
        DrawState st = blit_state(0, 0xFFFFFF, 0);
        st.blend_src = 1; st.blend_dst = 4;   // additive (SRC_ALPHA, ONE)
        st.depth_test = false; st.zwrite = false;
        for (int k = 0; k < 3; ++k) st.c0[k] = st.c1[k] = rgb[k];
        st.c0[3] = st.c1[3] = std::min(a, 1.0f);
        DrawCB cb{};
        cb.flags = F_SCREEN | F_AFFINE | (layer ? F_NOJIT : 0u);
        cb.tint[0] = cb.tint[1] = cb.tint[2] = 1.0f;
        if (!submit(st, cb, (t && t->valid) ? t : nullptr, nullptr, false, false)) { ok = false; return; }
        cmd->DrawInstanced(6, 1, first, 0);
    };
    const auto plain = [&](float x0, float ya, float x1, float yb, const float rgb[3], float a) { quad(x0, ya, x1, yb, rgb, a, nullptr, 0, 1, 0, 1, 1.0f); };
    for (int p = 0; p < 4 && ok; ++p) {
        const SceneHero& h = f.heroes[p];
        auto& st = spfx.turbo[p];
        if (!(turbo_cues >> p & 1u) || !h.present) { st.tier = -1; continue; }
        const int tier = spfx_rage_tier(h.rage);
        if (st.tier < 0) st.tier = tier;   // first sight of the hero (a level start, a join): no flash for the rage it already has
        if (tier > st.tier) { st.cross_tier = tier; st.cross_time = now; }
        st.tier = tier;
        float gx0 = 1e30f, gx1 = -1e30f, gy0 = 1e30f, gy1 = -1e30f;
        for (const auto& r : spfx.hud)
            if (r.kind == 1 && spfx_hud_player(r) == p) { gx0 = std::min(gx0, r.x0); gx1 = std::max(gx1, r.x1); gy0 = std::min({gy0, r.y0, r.y1}); gy1 = std::max({gy1, r.y0, r.y1}); }
        const bool gauge = gx1 > gx0;
        // the gauge grows with rage from its left end: its full length is the width at full rage (remembered), or the width
        // now scaled by 100 / rage
        if (gauge) {
            const float w = gx1 - gx0;
            if (h.rage >= 99.0f) st.full_w = w;
            else if (h.rage >= 8.0f && st.full_w <= 0.0f) st.full_w = w * 100.0f / h.rage;
        }
        const float full_w = st.full_w > 0.0f ? st.full_w : 0.0f;
        const float gh = gauge ? gy1 - gy0 : 0.0f;
        // game time went back (a new level, a reload): the tier-up of the old run must not flash again when the clock passes it
        if (now - st.cross_time < -1.0f) { st.cross_tier = 0; st.cross_time = -10.0f; }
        const float since = now - st.cross_time;
        // flashes off (or reduced motion): the tier-up light is a soft, slower glow at a third of the strength
        const float flash = (st.cross_tier > 0 && since >= 0.0f && since < 0.6f)
            ? (spfx.flash ? std::exp(-since / 0.16f) * std::min(1.0f, since / 0.03f + 0.4f) : 0.35f * std::exp(-since / 0.3f) * std::min(1.0f, since / 0.15f)) : 0.0f;
        const float tier_gain = st.cross_tier == 3 ? 1.0f : st.cross_tier == 2 ? 0.75f : 0.55f;
        // tier notches at 30 % and 60 % of the full length (they show only once the full length is known)
        // The gauge art is not a straight bar (the high-res HUD draws a curved arc over the panel), so a notch is a narrow
        // slice of the gauge's own texture lit gold: its alpha keeps the mark on the bar, never a line across the panel.
        // A tier not reached yet has no gauge drawn under it and shows nothing; it lights when the fill gets there.
        if (gauge && full_w > 0.0f) {
            (void)gh;
            const float nw = std::max(1.0f, 0.022f * full_w);
            for (const auto& r : spfx.hud) {
                if (r.kind != 1 || spfx_hud_player(r) != p || !(r.x1 > r.x0)) continue;
                const Tex& tg = texture(ram, r.tex, false);
                if (!tg.valid) continue;
                auto su = [&](float x) { return r.s0 + (r.s1 - r.s0) * (x - r.x0) / (r.x1 - r.x0); };
                for (int k = 0; k < 2 && tier >= k + 1; ++k) {
                    const float x = gx0 + full_w * (k == 0 ? 0.30f : 0.60f);
                    const float pop = (st.cross_tier == k + 1) ? flash : 0.0f;
                    for (int ring = 0; ring < (pop > 0.0f ? 2 : 1); ++ring) {   // the mark, and on its own tier-up a wider flare
                        const float half = 0.5f * nw * (ring ? 4.0f : 1.0f);
                        const float x0 = std::max(x - half, r.x0), x1 = std::min(x + half, r.x1);
                        if (!(x1 > x0)) continue;
                        quad(x0, r.y0, x1, r.y1, kGold, ring ? 0.45f * pop : 0.70f + 0.30f * pop, &tg, su(x0), su(x1), r.t0, r.t1, r.oow);
                    }
                }
            }
        }
        for (const auto& r : spfx.hud) {
            if (spfx_hud_player(r) != p || !ok) continue;
            const Tex& t0 = texture(ram, r.tex, false);
            if (!t0.valid) continue;
            if (r.kind == 1) {
                // tier-up flash over the whole gauge (its own art shapes the light), warm white
                const float warm[3] = {1.5f, 1.35f, 1.05f};
                if (flash > 0.0f) quad(r.x0, r.y0, r.x1, r.y1, warm, 0.85f * flash * tier_gain, &t0, r.s0, r.s1, r.t0, r.t1, r.oow);
                // full: the gauge breathes in the player's colour (0.8 s in, 0.8 s out)
                if (tier == 3) {
                    const float breathe = spfx.reduced_motion ? 0.5f : 0.5f - 0.5f * std::cos(now * 3.927f + 0.9f * p);
                    const float c[3] = {0.6f + 0.6f * kPlayer[p][0], 0.6f + 0.6f * kPlayer[p][1], 0.6f + 0.6f * kPlayer[p][2]};
                    quad(r.x0, r.y0, r.x1, r.y1, c, 0.10f + 0.22f * breathe, &t0, r.s0, r.s1, r.t0, r.t1, r.oow);
                }
            } else if (r.kind == 2 && tier == 3) {
                // full: the face's frame glows in the player's colour (a soft border round the portrait, breathing)
                const float breathe = spfx.reduced_motion ? 0.5f : 0.5f - 0.5f * std::cos(now * 3.927f + 0.9f * p);
                const float fx0 = std::min(r.x0, r.x1), fx1 = std::max(r.x0, r.x1), fy0 = std::min(r.y0, r.y1), fy1 = std::max(r.y0, r.y1);
                const float e = 0.10f * std::max(fx1 - fx0, fy1 - fy0);
                const float c[3] = {1.4f * kPlayer[p][0], 1.4f * kPlayer[p][1], 1.4f * kPlayer[p][2]};
                const float a = (0.35f + 0.35f * breathe) * (st.cross_tier == 3 ? 1.0f + 1.2f * flash : 1.0f);
                for (int ring = 0; ring < 2; ++ring) {
                    const float o = e * (ring ? 1.0f : 0.45f), th = e * (ring ? 0.9f : 0.5f), aa = a * (ring ? 0.45f : 1.0f);
                    plain(fx0 - o, fy1 + o - th, fx1 + o, fy1 + o, c, aa);        // top
                    plain(fx0 - o, fy0 - o, fx1 + o, fy0 - o + th, c, aa);        // bottom
                    plain(fx0 - o, fy0 - o + th, fx0 - o + th, fy1 + o - th, c, aa);   // left
                    plain(fx1 + o - th, fy0 - o + th, fx1 + o, fy1 + o - th, c, aa);   // right
                }
            }
        }
        // the glint: on every tier-up a fast one, and at full a gentle sweep every 1.5 s (0.6 s long)
        if (!gauge || !ok) continue;
        float phase = -1.0f, sweep = 0.6f, peak = kHudShimmerPeak;
        if (spfx.reduced_motion) continue;   // reduced motion: no moving glint
        if (flash > 0.0f && since < 0.35f) { phase = since; sweep = 0.35f; peak = kHudShimmerPeak * (1.0f + tier_gain); }
        else if (tier == 3) { phase = std::fmod(now + 0.37f * p, 1.5f); if (phase > sweep) phase = -1.0f; }
        if (phase < 0.0f) continue;
        constexpr int kStrips = 10;
        const float bw = 0.22f * (gx1 - gx0);
        const float s = phase / sweep, ease = s * s * (3.0f - 2.0f * s);
        const float c = gx0 - bw + (gx1 - gx0 + 2.0f * bw) * ease;
        const float fade = std::sin(3.14159265f * s);   // in and out over the sweep: no pop at either end
        const float glint[3] = {1.6f, 1.45f, 1.1f};
        for (const auto& r : spfx.hud) {
            if (r.kind != 1 || spfx_hud_player(r) != p) continue;
            const Tex& t0 = texture(ram, r.tex, false);
            if (!t0.valid) continue;
            for (int k = 0; k < kStrips; ++k) {
                const float a0 = c - bw + 2.0f * bw * k / kStrips, a1 = c - bw + 2.0f * bw * (k + 1) / kStrips;
                const float x0 = std::max(a0, r.x0), x1 = std::min(a1, r.x1);
                if (!(x1 > x0)) continue;
                const float m = (0.5f * (x0 + x1) - c) / (0.5f * bw);
                const float wgt = std::exp(-m * m) * fade * peak;
                auto su = [&](float x) { return r.s0 + (r.s1 - r.s0) * (x - r.x0) / (r.x1 - r.x0); };
                quad(x0, r.y0, x1, r.y1, glint, wgt, &t0, su(x0), su(x1), r.t0, r.t1, r.oow);
            }
        }
    }
    override_pso = saved_override;
    spfx.hud.clear();
}
static constexpr float kHudShimmerPeak = 0.55f;
