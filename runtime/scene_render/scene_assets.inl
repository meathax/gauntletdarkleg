    // ---- authored material maps
    static std::string executable_folder() {
        char path[MAX_PATH] = {};
        const DWORD n = GetModuleFileNameA(nullptr, path, MAX_PATH);
        std::string s(path, n < MAX_PATH ? n : 0);
        const size_t slash = s.find_last_of("\\/");   // both separators: a Windows module path uses backslashes
        return slash == std::string::npos ? std::string(".") : s.substr(0, slash);
    }
    void load_material_pack() {
        if (!opt.material_model || opt.exact565) return;
        map_level = opt.material_maps >= 0 ? std::min(static_cast<unsigned>(opt.material_maps), 2u)
                                           : resolve_material_maps(std::getenv("GDL_SCENE_MATERIAL_MAPS"), opt.material_model);
        if (!map_level) return;
        const unsigned level = map_level;
        map_max_dim = level >= 2 ? 0 : 128;                                   // 0 = keep every level
        map_budget = static_cast<uint64_t>(level >= 2 ? 256 : 96) * 1024 * 1024;
        std::vector<std::string> candidates;
        if (!opt.material_pack_path.empty()) candidates.push_back(opt.material_pack_path);
        if (const char* env = std::getenv("GDL_SCENE_MATERIAL_PACK")) if (*env) candidates.push_back(env);
        candidates.push_back(executable_folder() + "/materials");
        candidates.push_back("materials");
        for (const std::string& c : candidates) {
            std::string why;
            if (pack.open(c, &why)) { maps_on = true; pack_status = "material pack " + pack.file(); break; }
            pack_status = "material pack: " + why;
        }
        if (debug_log || std::getenv("GDL_SCENE_MATERIAL_LOG"))
            std::fprintf(stderr, "scene renderer: %s (%zu entries, level %u, budget %llu MB)\n", pack_status.c_str(), pack.size(), level,
                         static_cast<unsigned long long>(map_budget >> 20));
    }
    // 3D pickup models (scene_props.h). GDL_SCENE_PROPS=1 turns them on (the pickup_models setting sets it); never in the
    // exact arcade mode. The pack is props3d/props3d.gdlprop beside the executable (+ props3d.gdlmat, the maps).
    void load_props() {
        if (opt.exact565) return;
        const char* env = std::getenv("GDL_SCENE_PROPS");
        const bool want_pickups = env && *env && *env != '0';
        if (!want_pickups) return;
        {
            std::vector<std::string> candidates;
            if (const char* p = std::getenv("GDL_SCENE_PROPS_PACK")) if (*p) candidates.push_back(p);
            candidates.push_back(executable_folder() + "/props3d/props3d.gdlprop");     // package
            candidates.push_back("assets/props3d/props3d.gdlprop");                      // repository (tools/props3d)
            for (const std::string& c : candidates) {
                std::string why;
                if (props.open(c, &why)) {
                    props_on = true;
                    props_status = "pickup models " + c + " (" + std::to_string(props.size()) + " models)";
                    const std::string maps = c.substr(0, c.size() - 8) + ".gdlmat";
                    if (opt.material_model && map_level && props_maps.open(maps, &why)) { maps_on = true; props_status += ", maps " + maps; }
                    break;
                }
                props_status = "pickup models: " + why;
            }
        }
        if (debug_log || std::getenv("GDL_SCENE_MATERIAL_LOG")) std::fprintf(stderr, "scene renderer: %s\n", props_status.c_str());
    }
    // World matrix of a 3D pickup model in place of its card (scene_props.h). The model stands on the card's lower edge,
    // its height is the card's height times the model's fit, it leans back from the camera (kPropLean) and turns about
    // its leaning axis: in step with the card's flipbook when the card has one (at kFlipSpeed), else at the model's spin
    // rate (phase from the item node).
    // icon: the item's icon meshes (scene_props.h gather()): the model stands on their lowest point, centred on their
    // bounds, as tall as they are times fit.
    Mat34 prop_world(const PropModel& m, const SceneObject& card, const Mesh& g, float time, const Mat34& cam, const PropLibrary::Icon* icon = nullptr) const {
        float lo = 1e30f, hi = -1e30f;
        for (size_t i = 0; i < g.vertex_count(); ++i) { lo = std::min(lo, g.pos[i * 3 + 1]); hi = std::max(hi, g.pos[i * 3 + 1]); }
        if (!(hi > lo)) { lo = -0.5f; hi = 0.5f; }
        const Mat34& w = card.world;
        const float sy = std::sqrt(w[3] * w[3] + w[4] * w[4] + w[5] * w[5]);         // length of the card's local y axis
        const float card_h = icon ? icon->height : (hi - lo) * (sy > 0.0f ? sy : 1.0f);
        // kPropFitBox: into the height and the width of what it replaces (a heap is wide and low; a model of other proportions must not spill over)
        const float fit_h = (icon && (m.flags & kPropFitBox)) ? std::min(card_h, icon->width / m.width) : card_h;
        const float pop = props.pop_scale(card, time);
        const float size = fit_h * m.fit * prop_pulse(m.flags, time) * pop;
        const float phase = static_cast<float>((card.parent * 2654435761u) >> 8) * (6.2831853f / 16777216.0f);
        // kPropPart: one particular draw of the item, followed in its own frame (scene_props.h part_world)
        if (m.flags & kPropPart) {
            Mat34 pw = PropLibrary::part_world(m, w, g);
            if (pop < 1.0f) for (int k = 0; k < 9; ++k) pw[k] *= pop;
            return pw;
        }
        // kPropGameYaw: the game turns this draw itself (power-up icons); take its yaw from the world x axis
        // kPropRock: flat things with no flipbook swing to and fro about facing the camera instead of turning right round,
        // so they are never seen edge-on
        float a = (m.flags & kPropGameYaw) ? (icon ? icon->yaw : std::atan2(-w[2], w[0]))
                : (m.flags & kPropRock) ? 0.85f * std::sin(m.spin * time + phase) : m.spin * time + phase;
        // A card that is a flipbook of the item turning (scene_props.h flip_turn): the model turns with the pictures, one
        // turn per kFlipCycles picture cycles (kFlipSpeed: half speed), whatever kPropRock / spin say, the same way round: the near side
        // goes towards the picture's left. The angle is the one of frame time props_time, extrapolated for other times
        // (the previous frame's motion vectors).
        float turn = 0.0f, rate = 0.0f, right[3] = {};
        const bool flip = !icon && !(m.flags & kPropGameYaw) && props.flip_turn(g, turn, rate);
        if (flip) {
            float mx = 0.0f, mu = 0.0f, sxu = 0.0f;              // the picture's right: the card's local x, signed by how u runs
            const size_t nv = std::min(g.vertex_count(), g.uv.size() / 2);
            for (size_t i = 0; i < nv; ++i) { mx += g.pos[i * 3]; mu += g.uv[i * 2]; }
            if (nv) { mx /= static_cast<float>(nv); mu /= static_cast<float>(nv); }
            for (size_t i = 0; i < nv; ++i) sxu += (g.pos[i * 3] - mx) * (g.uv[i * 2] - mu);
            for (int k = 0; k < 3; ++k) right[k] = (sxu < 0.0f ? -1.0f : 1.0f) * w[k];
            a = 6.2831853f * PropLibrary::kFlipSpeed * (turn + rate * (time - props_time));
        }
        // A card model leans back, its top away from the camera (as a card facing the camera would), by kPropLean of the camera's elevation as seen from the item: the game
        // looks down steeply, and seen from above an upright key or bottle shows mostly its top and stops reading as what
        // it is (the arcade's pictures were drawn from the side on upright cards). It turns about its own leaning axis.
        float u[3] = {0.0f, 1.0f, 0.0f}, e1[3] = {1.0f, 0.0f, 0.0f}, e2[3] = {0.0f, 0.0f, 1.0f};
        if (!icon) {
            const float dx = cam[9] - w[9], dy = cam[10] - w[10], dz = cam[11] - w[11], hl = std::sqrt(dx * dx + dz * dz);
            if (hl > 1e-3f && dy > 0.0f) {
                const float th = PropLibrary::kPropLean * std::atan2(dy, hl), hx = -dx / hl, hz = -dz / hl;   // away from the camera
                u[0] = std::sin(th) * hx; u[1] = std::cos(th); u[2] = std::sin(th) * hz;
                e1[0] = hz; e1[1] = 0.0f; e1[2] = -hx;                                 // horizontal, across the lean
                e2[0] = e1[1] * u[2] - e1[2] * u[1]; e2[1] = e1[2] * u[0] - e1[0] * u[2]; e2[2] = e1[0] * u[1] - e1[1] * u[0];
            }
        }
        // flipbook direction: the near side (local -z, facing the camera at a = 0) sits at -sin(a) e1, so it moves to the
        // picture's left as a grows when e1 points to the picture's right; otherwise a has to fall
        if (flip && e1[0] * right[0] + e1[1] * right[1] + e1[2] * right[2] < 0.0f) a = -a;
        // kPropTurnBack: measured for the realm boss keys (tools/props3d/bosskey_compare.py, camera raised 24 degrees: the dragon's
        // snout comes towards the camera, then goes to the picture's right): their near side moves to the picture's right
        if (flip && (m.flags & kPropTurnBack)) a = -a;
        const float c = std::cos(a), sn = std::sin(a);
        Mat34 out{};
        for (int k = 0; k < 3; ++k) {
            out[k] = (c * e1[k] - sn * e2[k]) * size;          // column x
            out[3 + k] = u[k] * size;                          // column y (the model's up)
            out[6 + k] = (sn * e1[k] + c * e2[k]) * size;      // column z
        }
        // the card's bottom edge (card origin + lo along its local y), lifted by the model's lift
        out[9] = w[9] + w[3] * lo; out[10] = w[10] + w[4] * lo + card_h * m.lift; out[11] = w[11] + w[5] * lo;
        if (icon) {
            out[9] = icon->base[0]; out[10] = icon->base[1] + card_h * m.lift; out[11] = icon->base[2];
        }
        return out;
    }
    // Green-barrel poison (item BARPOI, broken): the game hangs a green gas mesh (mesh type 9, no billboard bits) at local
    // +2.48 above the barrel's base, radius about 6.7. In the high top-down camera it reads as a slab of ooze floating at
    // barrel height with a straight lower edge where the floor cuts it. Enhanced modes lay it on the ground: flattened
    // along the world vertical to kOozeFlat of its height, its lowest point just above the base (the parent group's origin:
    // the node's local translation, node +0x60..+0x68, taken off its world position). Arcade-exact mode keeps the cloud.
    static constexpr float kOozeFlat = 0.06f, kOozeLift = 0.035f;
    // the cloud is object 0xA2 of the /weapons pack (animated textures 0x20D.. of that pack), found from a recorded break
    static constexpr uint32_t kOozeObject = 0xA2;
    static bool ooze_pack_dir(const std::string& dir) { return dir == "/weapons"; }
    bool ooze_model(const GuestRam& ram, const Mesh& g) {
        if (!tsrc) return false;
        auto [it, inserted] = ooze_models.try_emplace(g.model_base, 0);
        if (inserted) it->second = ooze_pack_dir(tsrc->model_dir(ram, g.model)) ? 1 : 0;
        return it->second != 0;
    }
    bool ooze_world(const GuestRam& ram, const SceneObject& o, const Mesh& g, Mat34& out) {
        if (g.mesh_type != 9 || ((o.flags >> 24) & 15u) || !ooze_model(ram, g) || !ram.ok(o.node, 0x6C)) return false;
        if ((o.obj_id & 0xFFFFu) != kOozeObject) return false;
        const Mat34& w = o.world;
        const float local_y = ram.f32(o.node + 0x64);
        if (!std::isfinite(local_y) || local_y < 0.5f || local_y > 6.0f) return false;
        float lowest = 1e30f;
        for (size_t i = 0; i < g.vertex_count(); ++i)
            lowest = std::min(lowest, w[1] * g.pos[i * 3] + w[4] * g.pos[i * 3 + 1] + w[7] * g.pos[i * 3 + 2]);
        if (!(lowest < 1e29f)) return false;
        const float base = w[10] - local_y;
        out = w;
        out[1] *= kOozeFlat; out[4] *= kOozeFlat; out[7] *= kOozeFlat;
        out[10] = base + kOozeLift - kOozeFlat * lowest;
        return true;
    }
    static D3D12_RESOURCE_DESC map_desc(uint32_t format, uint32_t w, uint32_t h, unsigned levels) {
        return tex_desc(w, h, format == kMapFormatBC5 ? DXGI_FORMAT_BC5_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM, 1, levels, D3D12_RESOURCE_FLAG_NONE);
    }
    // Any thread: reads the pack entry of a content hash and stages its maps (bounded by the VRAM budget); null when
    // there is none, it is damaged, or the budget is used up (the draw then keeps the derived PBR path).
    std::shared_ptr<PreparedMaterial> prepare_material(uint64_t hash) {
        if (!maps_on || !hash) return nullptr;
        MaterialPack* source = pack.contains(hash) ? &pack : props_maps.contains(hash) ? &props_maps : nullptr;
        if (!source) return nullptr;
        std::unique_ptr<MaterialEntry> entry = source->read(hash, map_max_dim);
        if (!entry) return nullptr;
        if (map_resident->load() + entry->gpu_bytes > map_budget) return nullptr;
        auto out = std::make_shared<PreparedMaterial>();
        out->info = entry->info;
        for (uint32_t k = 0; k < kMapCount; ++k) {
            const MaterialMapData& m = entry->maps[k];
            if (m.format == kMapFormatNone || m.levels.empty()) { out->info.map_mask &= ~(1u << k); continue; }
            const unsigned n = static_cast<unsigned>(m.levels.size());
            const D3D12_RESOURCE_DESC d = map_desc(m.format, m.width, m.height, n);
            out->tex[k] = texture_storage(d);
            out->fp[k].resize(n);
            std::vector<UINT> rows(n);
            std::vector<UINT64> row_bytes(n);
            UINT64 total = 0;
            device->GetCopyableFootprints(&d, 0, n, 0, out->fp[k].data(), rows.data(), row_bytes.data(), &total);
            uint64_t upload_offset = 0;
            uint8_t* p = texture_upload(out->up[k], total, upload_offset);
            for (unsigned l = 0; l < n; ++l) {
                const size_t src_row = m.levels[l].size / std::max<UINT>(rows[l], 1);
                for (UINT y = 0; y < rows[l]; ++y)
                    std::memcpy(p + out->fp[k][l].Offset + static_cast<size_t>(y) * out->fp[k][l].Footprint.RowPitch,
                                m.levels[l].data + static_cast<size_t>(y) * src_row, static_cast<size_t>(std::min<UINT64>(row_bytes[l], src_row)));
                out->fp[k][l].Offset += upload_offset;
            }
        }
        if (!(out->info.map_mask & 7u)) return nullptr;
        out->bytes = entry->gpu_bytes;
        out->resident = map_resident;
        out->live_count = map_textures;
        map_resident->fetch_add(out->bytes);
        ++*map_textures;
        return out;
    }
    // Render thread, command list open: neutral stand-ins for the descriptors of absent maps (and the "no maps" draw)
    void ensure_neutral_materials() {
        if (neutral_ready) return;
        neutral_ready = true;
        static const uint8_t texel[kMapCount][4] = {{128, 128, 0, 255}, {255, 0, 0, 255}, {128, 0, 0, 255}, {0, 0, 0, 0}};
        for (uint32_t k = 0; k < kMapCount; ++k) {
            const D3D12_RESOURCE_DESC d = tex_desc(1, 1, kColour, 1, 1, D3D12_RESOURCE_FLAG_NONE);
            neutral_tex[k] = texture_storage(d);
            D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{};
            UINT rows = 0; UINT64 row_bytes = 0, total = 0;
            device->GetCopyableFootprints(&d, 0, 1, 0, &fp, &rows, &row_bytes, &total);
            Com<ID3D12Resource> up;
            uint64_t upload_offset = 0;
            uint8_t* p = texture_upload(up, total, upload_offset);
            std::memcpy(p + fp.Offset, texel[k], 4);
            fp.Offset += upload_offset;
            D3D12_TEXTURE_COPY_LOCATION dst{}, src{};
            dst.pResource = neutral_tex[k].get(); dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            src.pResource = up.get(); src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; src.PlacedFootprint = fp;
            cmd->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
            const D3D12_RESOURCE_BARRIER b = transition(neutral_tex[k].get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            cmd->ResourceBarrier(1, &b);
            fx->pending_uploads.push_back(std::move(up));
            device->CreateShaderResourceView(neutral_tex[k].get(), nullptr, srv_cpu(kSrvMatNone + k));
            if (k > 0) device->CreateShaderResourceView(neutral_tex[k].get(), nullptr, srv_cpu(kSrvSoftBlock + k));    // t4..t6 of the soft-shaft block (t3 is the depth copy)
        }
    }
    // Render thread, command list open: copies the maps once and gives this texture entry four consecutive descriptors.
    void install_material(const std::shared_ptr<PreparedMaterial>& shared, Tex& t) {
        if (next_srv + kMapCount >= kSrvTextureEnd) {
            static bool warned = false;      // no descriptors left for the material maps of this texture: it keeps the derived material (once per run)
            if (!warned) { warned = true; std::fprintf(stderr, "scene renderer: texture descriptors exhausted; material maps of further textures are not installed\n"); }
            return;
        }
        PreparedMaterial& pm = *shared;
        if (!pm.leased) { pm.leased = true; material_leases.push_back(shared); }       // counted as resident until the cache flush
        if (!pm.installed) {
            for (uint32_t k = 0; k < kMapCount; ++k) {
                if (!pm.tex[k]) continue;
                for (unsigned l = 0; l < pm.fp[k].size(); ++l) {
                    D3D12_TEXTURE_COPY_LOCATION dst{}, src{};
                    dst.pResource = pm.tex[k].get(); dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; dst.SubresourceIndex = l;
                    src.pResource = pm.up[k].get(); src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; src.PlacedFootprint = pm.fp[k][l];
                    cmd->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
                }
                const D3D12_RESOURCE_BARRIER b = transition(pm.tex[k].get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
                if (defer_install_barriers) install_barriers.push_back(b);
                else cmd->ResourceBarrier(1, &b);
                fx->pending_uploads.push_back(std::move(pm.up[k]));
            }
            pm.installed = true;
        }
        ensure_neutral_materials();
        t.mat_srv = next_srv;
        next_srv += kMapCount;
        for (uint32_t k = 0; k < kMapCount; ++k) {
            ID3D12Resource* r = pm.tex[k] ? pm.tex[k].get() : neutral_tex[k].get();
            device->CreateShaderResourceView(r, nullptr, srv_cpu(t.mat_srv + k));
            if (pm.tex[k]) textures.push_back(pm.tex[k]);
        }
        t.mat = pm.info;
    }

    // ---- textures
    // Any thread (device calls only): the texture and its filled upload buffer.
    // hud_alias: HUD pack key to show instead of the texels' own (code_char_art: a code character's select column).
    std::shared_ptr<PreparedTexture> prepare(const uint8_t* rgba, uint32_t w, uint32_t h, uint32_t texture_mode, bool world_texture=false, bool hud_hd=false,
                                             const std::string* hud_alias=nullptr, const std::string& character_model={}) {
        const uint32_t logical_w=w,logical_h=h;
        const uint8_t* const original=rgba;   // the decoded arcade texels: hashes and class maps are keyed by them
        std::vector<uint8_t> hd_replacement;
        uint32_t hd_scale=4;
        const bool hud_pack=hud_hd&&!world_texture;
        std::string hud_id;
        if(hud_pack&&gdl::textures::hud_enabled.load()&&w&&h&&w<=256&&h<=256)hud_id=hud_alias?*hud_alias:gdl::textures::identity(rgba,w,h);
        const bool hd_hud_art=hud_pack?!hud_id.empty()&&gdl::textures::replacement_key(hud_id,w,h,hd_replacement,true,&hd_scale)
                                      :world_texture&&gdl::textures::replacement(rgba,w,h,hd_replacement,false,&hd_scale,character_model);
        if(hd_hud_art){rgba=hd_replacement.data();w*=hd_scale;h*=hd_scale;}
        const auto prep_t0 = std::chrono::steady_clock::now();
        auto out = std::make_shared<PreparedTexture>();
        out->hd_art = hd_hud_art && hud_hd && !world_texture;
        if (hud_pack && !hud_alias && !hud_id.empty()) out->hud_key = std::strtoull(hud_id.c_str(), nullptr, 16);
        static const bool audit_keys = std::getenv("GDL_SCENE_AUDIT") != nullptr;
        if (audit_keys) out->pack_key = std::strtoull(gdl::textures::identity(original, logical_w, logical_h).c_str(), nullptr, 16);
        std::vector<std::vector<uint8_t>> levels;
        levels.emplace_back(rgba, rgba + static_cast<size_t>(w) * h * 4);
        uint32_t lw = w, lh = h;
        while (opt.mips && (lw > 1 || lh > 1)) {
            const uint32_t nw = std::max(1u, lw / 2), nh = std::max(1u, lh / 2);
            const std::vector<uint8_t>& src = levels.back();
            std::vector<uint8_t> dst(static_cast<size_t>(nw) * nh * 4);
            // 2 x 2 box, rounded; the last row / column repeats on odd sizes (row pointers and offsets hoisted out of the
            // texel loop: the same sums as the per-channel form)
            for (uint32_t y = 0; y < nh; ++y) {
                const uint8_t* r0 = src.data() + static_cast<size_t>(std::min(y * 2, lh - 1)) * lw * 4;
                const uint8_t* r1 = src.data() + static_cast<size_t>(std::min(y * 2 + 1, lh - 1)) * lw * 4;
                uint8_t* o = dst.data() + static_cast<size_t>(y) * nw * 4;
                for (uint32_t x = 0; x < nw; ++x) {
                    const size_t a = static_cast<size_t>(std::min(x * 2, lw - 1)) * 4, b = static_cast<size_t>(std::min(x * 2 + 1, lw - 1)) * 4;
                    for (int c = 0; c < 4; ++c)
                        o[x * 4 + c] = static_cast<uint8_t>((static_cast<unsigned>(r0[a + c]) + r0[b + c] + r1[a + c] + r1[b + c] + 2) / 4);
                }
            }
            levels.push_back(std::move(dst));
            lw = nw; lh = nh;
        }
        const unsigned n = static_cast<unsigned>(levels.size());
        const D3D12_RESOURCE_DESC d = tex_desc(w, h, kColour, 1, n, D3D12_RESOURCE_FLAG_NONE);
        const auto prep_t1 = std::chrono::steady_clock::now();
        out->tex = texture_storage(d, &out->gpu_bytes);
        const auto prep_t2 = std::chrono::steady_clock::now();
        prep_ns_mips += std::chrono::duration_cast<std::chrono::nanoseconds>(prep_t1 - prep_t0).count();
        prep_ns_storage += std::chrono::duration_cast<std::chrono::nanoseconds>(prep_t2 - prep_t1).count();
        out->fp.resize(n);
        std::vector<UINT> rows(n);
        UINT64 total = 0;
        device->GetCopyableFootprints(&d, 0, n, 0, out->fp.data(), rows.data(), nullptr, &total);
        uint64_t upload_offset = 0;
        uint8_t* p = texture_upload(out->up, total, upload_offset);
        for (unsigned l = 0; l < n; ++l) {
            const uint32_t rw = out->fp[l].Footprint.Width;
            for (UINT y = 0; y < rows[l]; ++y)
                std::memcpy(p + out->fp[l].Offset + static_cast<size_t>(y) * out->fp[l].Footprint.RowPitch, levels[l].data() + static_cast<size_t>(y) * rw * 4, static_cast<size_t>(rw) * 4);
        }
        out->w = logical_w; out->h = logical_h; out->texture_mode = texture_mode;
        prep_ns_copy += std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - prep_t2).count();
        ++prep_count;
        for (auto& footprint : out->fp) footprint.Offset += upload_offset;
        {
            // mean colour and cut-out test for the ray-traced lighting (cheap: one pass over the largest level)
            uint64_t emission[3]{}, emission_weight = 0;
            uint64_t sum[3] = {0, 0, 0}, holes = 0, translucent = 0, partial = 0;
            uint8_t max_a = 0;
            const size_t n_px = static_cast<size_t>(w) * h;
            for (size_t i = 0; i < n_px; ++i) {
                const uint8_t* q = rgba + i * 4;
                sum[0] += q[0]; sum[1] += q[1]; sum[2] += q[2];
                const unsigned weight = q[3] * std::max({q[0], q[1], q[2]});
                emission_weight += weight;
                for (int c = 0; c < 3; ++c) emission[c] += q[c] * weight;
                holes += q[3] < 128;
                translucent += q[3] != 255;
                partial += q[3] >= 8 && q[3] <= 247;
                if (q[3] > max_a) max_a = q[3];
            }
            out->partial_share = n_px ? static_cast<float>(partial) / static_cast<float>(n_px) : 0.0f;
            out->max_alpha = n_px ? max_a : 255u;
            if (emission_weight)
                for (int c = 0; c < 3; ++c) out->emitter_rgb[c] = float(emission[c]) / (255.f * emission_weight);
            if (n_px) for (int c = 0; c < 3; ++c) out->avg[c] = static_cast<float>(sum[c]) / (255.0f * n_px);
            out->cutout = holes != 0;
            out->opaque = n_px != 0 && translucent == 0;
        }
        if (spfx_palettes) out->spfx_pal = gdl::spfx::extract_palette(rgba, w, h);   // special_fx (§6.5): once per texture
        if (world_texture && (maps_on || dump_textures || water_level)) {
            // authored material maps are keyed by the content hash of the decoded texels; the original texture is untouched
            out->content_hash = material_content_hash(original, logical_w, logical_h);
            if (maps_on && logical_w >= 4 && logical_h >= 4) out->material = prepare_material(out->content_hash);
        }
        // ray-traced scenes only; from the uploaded picture at its own size (an HD replacement is 4x the logical size)
        if (world_texture) delit_prepare(*out, rgba, w, h, texture_mode);
        if (world_texture && character_level && logical_w <= 512 && logical_h <= 512 && logical_w >= 2 && logical_h >= 2) {   // class map input
            if (character_level >= 2 && hd_hud_art) {
                // Ultra + HD texture: feed crisp HD mip (up to 256x256) so skin/metal/leather/hair boundaries stay sharp
                uint32_t cw = w, ch = h;
                size_t lvl = 0;
                while (lvl + 1 < levels.size() && (cw > 256 || ch > 256)) {
                    ++lvl; cw = std::max(1u, cw / 2); ch = std::max(1u, ch / 2);
                }
                const auto& src = levels[lvl];
                out->chr_texels = std::make_shared<const std::vector<uint8_t>>(src);
                out->chr_w = cw; out->chr_h = ch;
                out->chr_hash = charclass::texel_hash(src.data(), src.size()) ^ (static_cast<uint64_t>(cw) << 40) ^ (static_cast<uint64_t>(ch) << 48);
            } else {
                const size_t bytes = static_cast<size_t>(logical_w) * logical_h * 4;
                out->chr_texels = std::make_shared<const std::vector<uint8_t>>(original, original + bytes);
                out->chr_w = logical_w; out->chr_h = logical_h;
                out->chr_hash = charclass::texel_hash(original, bytes) ^ (static_cast<uint64_t>(logical_w) << 40) ^ (static_cast<uint64_t>(logical_h) << 48);
            }
        }
        return out;
    }
    // Render thread, command list open: the copy, the state change and the descriptor.
    Tex install(PreparedTexture& pt, uint32_t texture_mode) {
        Tex t;
        if (next_srv >= kSrvTextureEnd || !pt.tex) {
            static bool warned = false;      // the descriptor range for textures is full: later textures draw as missing (once per run)
            if (next_srv >= kSrvTextureEnd && !warned) { warned = true; std::fprintf(stderr, "scene renderer: texture descriptors exhausted (%u); further textures are not installed until the next cache flush\n", static_cast<unsigned>(kSrvTextureEnd - kSrvFirstTexture)); }
            return t;
        }
        if (!pt.installed) {
            for (unsigned l = 0; l < pt.fp.size(); ++l) {
                D3D12_TEXTURE_COPY_LOCATION dst{}, src{};
                dst.pResource = pt.tex.get(); dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; dst.SubresourceIndex = l;
                src.pResource = pt.up.get(); src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; src.PlacedFootprint = pt.fp[l];
                cmd->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
            }
            const D3D12_RESOURCE_BARRIER b = transition(pt.tex.get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            if (defer_install_barriers) install_barriers.push_back(b);     // install_adopted(): one barrier call for the batch
            else cmd->ResourceBarrier(1, &b);
            fx->pending_uploads.push_back(std::move(pt.up));
            pt.installed = true;       // a second id, or the cache after a flush, only needs a descriptor
        }
        t.srv = next_srv++;
        device->CreateShaderResourceView(pt.tex.get(), nullptr, srv_cpu(t.srv));
        t.w = pt.w; t.h = pt.h; t.clamp_s = (texture_mode & 0x40) != 0; t.clamp_t = (texture_mode & 0x80) != 0; t.valid = true;
        t.cutout = pt.cutout; t.opaque = pt.opaque; t.max_alpha = pt.max_alpha; t.partial_share = pt.partial_share; t.hd_art = pt.hd_art; t.pack_key = pt.pack_key;
        t.content_hash = pt.content_hash; t.hud_key = pt.hud_key;
        if (pt.material) install_material(pt.material, t);
        if (pt.delit) { const Tex d = install(*pt.delit, texture_mode); if (d.valid) t.delit_srv = d.srv; }   // de-lit copy (ray-traced frames)
        t.chr_texels = pt.chr_texels; t.chr_w = pt.chr_w; t.chr_h = pt.chr_h; t.chr_hash = pt.chr_hash;
        std::copy_n(pt.emitter_rgb, 3, t.emitter_rgb);
        t.avg[0] = pt.avg[0]; t.avg[1] = pt.avg[1]; t.avg[2] = pt.avg[2];
        t.spfx_pal = pt.spfx_pal;
        textures.push_back(pt.tex);
        return t;
    }
    Tex upload(const uint8_t* rgba, uint32_t w, uint32_t h, uint32_t texture_mode, bool world_texture=false,
               bool hud_hd=false, const std::string& character_model={}) {
        if (next_srv >= kSrvTextureEnd) return Tex();
        return install(*prepare(rgba, w, h, texture_mode, world_texture, hud_hd, nullptr, character_model), texture_mode);
    }
    // ---- HD movies (import/movie_frames.h, docs/HD_MOVIES.md): the movie blit draws the HD frame in place of the
    // arcade texture, with the same placement, fade and text. One texture of its own, rewritten when the frame changes
    // (a new texture per frame would use up descriptors); reset by flush_caches.
    Com<ID3D12Resource> hd_movie_res;
    Tex hd_movie_tex;
    std::string hd_movie_name;
    int32_t hd_movie_frame = -1;
    const Tex* hd_movie_texture(const GuestRam& ram, const BlitRecord& b, const Tex& arcade) {
        const auto hook = gdl::movies::hd_frame_hook.load(std::memory_order_acquire);
        if (!hook) return nullptr;
        // The movie playing (src/game/movie.h): G_MOVIE 0x8021CEA0 indexes the MovieDef table at 0x8015463C (0x28 bytes,
        // +0 model directory "movies/<name>"); the blit's texture id is (model << 16) | frame.
        constexpr uint32_t kMovie = 0x8021CEA0u, kMovies = 0x8015463Cu;
        if (!ram.ok(kMovie)) return nullptr;
        const int32_t movie = ram.i32(kMovie);
        if (movie < 0 || movie >= 36) return nullptr;
        const uint32_t str = ram.u32(kMovies + static_cast<uint32_t>(movie) * 0x28u);
        if (!ram.ok(str, 48)) return nullptr;
        char path[49] = {};
        for (uint32_t i = 0; i < 48; ++i) { path[i] = static_cast<char>(ram.u8(str + i)); if (!path[i]) break; }
        if (std::strncmp(path, "movies/", 7) != 0 || !path[7]) return nullptr;
        const char* name = path + 7;
        const int32_t frame = static_cast<int32_t>(b.tex & 0xFFFFu);
        gdl::movies::HdFrame hf;
        if (!hook(name, frame, hf) || !hf.rgba || !hf.width || !hf.height || hf.rgba->size() < size_t(hf.width) * hf.height * 4) return nullptr;
        if (hd_movie_tex.valid && hd_movie_frame == hf.frame && hd_movie_name == name && hd_movie_tex.w == hf.width && hd_movie_tex.h == hf.height)
            return &hd_movie_tex;
        const D3D12_RESOURCE_DESC d = tex_desc(hf.width, hf.height, kColour, 1, 1, D3D12_RESOURCE_FLAG_NONE);
        if (!hd_movie_res || !hd_movie_tex.valid || hd_movie_tex.w != hf.width || hd_movie_tex.h != hf.height) {
            if (next_srv >= kSrvTextureEnd) return nullptr;
            hd_movie_res = committed(d, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, "HD movie frame");
            textures.push_back(hd_movie_res);   // released with the other textures (flush_caches)
            hd_movie_tex = Tex();
            hd_movie_tex.srv = next_srv++;
            device->CreateShaderResourceView(hd_movie_res.get(), nullptr, srv_cpu(hd_movie_tex.srv));
            hd_movie_tex.w = hf.width; hd_movie_tex.h = hf.height;
        } else {
            const D3D12_RESOURCE_BARRIER to_copy = transition(hd_movie_res.get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST);
            cmd->ResourceBarrier(1, &to_copy);
        }
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{};
        UINT rows = 0; UINT64 row_bytes = 0, total = 0;
        device->GetCopyableFootprints(&d, 0, 1, 0, &fp, &rows, &row_bytes, &total);
        Com<ID3D12Resource> up;
        uint64_t upload_offset = 0;
        uint8_t* dst_bytes = texture_upload(up, total, upload_offset);
        const uint8_t* src_bytes = hf.rgba->data();
        for (UINT y = 0; y < rows; ++y)
            std::memcpy(dst_bytes + fp.Offset + size_t(y) * fp.Footprint.RowPitch, src_bytes + size_t(y) * hf.width * 4, size_t(hf.width) * 4);
        fp.Offset += upload_offset;
        D3D12_TEXTURE_COPY_LOCATION dst{}, src{};
        dst.pResource = hd_movie_res.get(); dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        src.pResource = up.get(); src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; src.PlacedFootprint = fp;
        cmd->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        const D3D12_RESOURCE_BARRIER to_read = transition(hd_movie_res.get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        cmd->ResourceBarrier(1, &to_read);
        fx->pending_uploads.push_back(std::move(up));
        hd_movie_tex.clamp_s = arcade.clamp_s; hd_movie_tex.clamp_t = arcade.clamp_t;
        hd_movie_tex.valid = true; hd_movie_tex.opaque = true;
        std::copy_n(arcade.avg, 3, hd_movie_tex.avg);
        hd_movie_name = name; hd_movie_frame = hf.frame;
        ++stats.textures;
        return &hd_movie_tex;
    }
    // The 2D layer is drawn at output resolution (hud_style high_res or inline): the HUD pack (hd_hud/) may replace its
    // textures. On the arcade grid (original_pixels) and in the exact 5-6-5 mode the HUD keeps the arcade texels.
    bool hud_hd_on() const {
        // Not "layer size != target size": the targets are the 3D render size, which differs from the output-size
        // layer with an upscaler or render scale, and a 4:3 HUD layer inside a wide picture differs in width.
        return !opt.layer_arcade_grid && !opt.exact565;
    }
    std::function<void(std::shared_ptr<void>)> retire_sink;
    void retire(std::vector<Com<ID3D12Resource>>& list) {
        if (list.empty()) return;
        if (retire_sink) retire_sink(std::make_shared<std::vector<Com<ID3D12Resource>>>(std::move(list)));
        list.clear();
    }
    // What a worker prepared, waiting for the next render().
    struct AdoptTex { bool lightmap; uint32_t tid; std::pair<uint32_t, uint32_t> key; std::shared_ptr<PreparedTexture> tex; int16_t uv_slot; uint8_t aspect; uint32_t texture_mode; };
    std::vector<AdoptTex> adopt_textures;
    bool defer_install_barriers = false;
    std::vector<D3D12_RESOURCE_BARRIER> install_barriers;
    void install_adopted() {
        // the copies of all new textures first, then their transitions in one call (nothing draws in between)
        defer_install_barriers = true;
        for (AdoptTex& a : adopt_textures) {
            Tex t;
            if (a.tex) { t = install(*a.tex, a.texture_mode); t.uv_slot = a.uv_slot; t.aspect = a.aspect; }
            if (a.lightmap) {
                auto [it, fresh] = lm_cache.try_emplace(a.key, t);
                if (!fresh) { ++tex_gen; it->second = t; }
                if (t.valid) ++stats.lightmaps; else ++stats.textures_missing;
            } else {
                auto [it, fresh] = tex_cache.try_emplace(a.tid, t);
                if (!fresh) { ++tex_gen; it->second = t; }
                set_world_tex_ptr(a.tid, &it->second);
                if (t.valid) ++stats.textures; else ++stats.textures_missing;
            }
        }
        defer_install_barriers = false;
        if (!install_barriers.empty()) cmd->ResourceBarrier(static_cast<UINT>(install_barriers.size()), install_barriers.data());
        install_barriers.clear();
        adopt_textures.clear();
    }
    void forget_mesh(const Mesh* m) {
        mesh_cache.erase(m); mask_card_cache.erase(m); soft_obj_cache.erase(m); glow_obj_cache.erase(m);
        fluid_lava_mesh.erase(m); ws_mesh.erase(m); fog_mesh_sources.erase(m);   // all keyed by Mesh*: a freed address may be reused by another mesh
        for (auto it = fluid_uv_basis_cache.begin(); it != fluid_uv_basis_cache.end();) it = it->first.mesh == m ? fluid_uv_basis_cache.erase(it) : std::next(it);
        spfx.samples.clear();   // special_fx sample indices are keyed by a hash of (Mesh*, texture): drop them so a reused address cannot return another mesh's vertices
        if (rt) rt->forget_mesh(m);
        for (auto it = rt_ghosts.begin(); it != rt_ghosts.end();) it = it->second.mesh == m ? rt_ghosts.erase(it) : std::next(it);
        for (auto it = world_res.begin(); it != world_res.end();) it = it->second.mesh == m ? world_res.erase(it) : std::next(it);
    }
    void adopt_mesh(uint32_t lodrec, std::unique_ptr<Mesh> mesh) {
        std::unique_ptr<Mesh> old = geo.put(lodrec, std::move(mesh));
        if (old) {
            forget_mesh(old.get());
            for (auto it = limb_meshes.begin(); it != limb_meshes.end();) {
                if (it->second.base != old.get()) { ++it; continue; }
                if (it->second.mesh) forget_mesh(it->second.mesh.get());
                it = limb_meshes.erase(it);
            }
        }    // its vertices stay in the static buffer until the next flush
    }
    // Dismemberment (scene_limbs.h): a flying piece of an enemy draws the triangles of its piece of the body mesh.
    struct LimbMesh { const Mesh* base = nullptr; size_t base_tris = 0; std::unique_ptr<Mesh> mesh; };
    std::unordered_map<uint64_t, LimbMesh> limb_meshes;
    const Mesh* limb_mesh(const Mesh& base, uint32_t lodrec, uint8_t code, uint8_t limb_mat) {
        LimbMesh& e = limb_meshes[(static_cast<uint64_t>(lodrec) << 16) | (static_cast<uint64_t>(limb_mat) << 8) | code];
        if (e.base != &base || e.base_tris != base.tris.size()) {
            if (e.mesh) forget_mesh(e.mesh.get());
            e.base = &base; e.base_tris = base.tris.size();
            e.mesh = gdl::scene::limb_submesh(base, code, limb_mat);
        }
        return e.mesh.get();
    }

    std::unordered_set<uint32_t> animated_tids;      // texture ids whose record the game has swapped for another frame (until the flush)
    // Smooth floor arrows (GDL_SCENE_ARROWS, default on; 0 = the arcade's wipe-on flipbook): which texture ids are arrows (by
    // texture name, until the flush). The filled-in copy of a frame lives in tex_cache under kArrowSolidKey | frame id.
    static constexpr uint32_t kArrowSolidKey = 0x40000000u;   // above every model << 16 | index, below the prop ids
    bool smooth_arrows = true;
    bool smooth_keys = true;    // keyframe morph of creature flipbooks (GDL_SCENE_KEYMORPH=0: the arcade's stepped keys)
    std::unordered_map<uint32_t, bool> arrow_tids;
    bool arrow_texture(const GuestRam& ram, uint32_t tid) {
        auto it = arrow_tids.find(tid);
        if (it == arrow_tids.end()) {
            bool arrow = false;
            if (tsrc) {
                const auto names = tsrc->texture_names(ram, tid >> 16);
                if ((tid & 0xFFFF) < names.size()) arrow = names[tid & 0xFFFF].rfind("RED_ARROW", 0) == 0;
            }
            it = arrow_tids.emplace(tid, arrow).first;
        }
        return it->second;
    }
    // The solid frame of an arrow's flipbook (arrow tid -> frame id, 0 = none found). The flipbook is 15 wipe-on frames
    // (8 x 8, alpha 0..0xDF growing) then 7 identical solid frames (4 x 4, darker soft rim, 0xFF inside) per loop. Filling the
    // wipe-on frames' holes (below) leaves them a flat 0xDF alpha with a different rim, so the arrow still pulsed by about
    // 12 % of its opacity once per loop. Every frame of the loop now draws the solid frame, so the arrow looks the same at
    // every moment. The solid frame is found among the records that follow the arrow's own: small, all red, all alpha >= 0xC0.
    std::unordered_map<uint32_t, uint32_t> arrow_solid_frames;
    uint32_t arrow_solid_frame(const GuestRam& ram, uint32_t tid) {
        auto it = arrow_solid_frames.find(tid);
        if (it != arrow_solid_frames.end()) return it->second;
        uint32_t found = 0;
        if (tsrc) {
            for (uint32_t k = 1; k <= 48 && !found; ++k) {
                const uint32_t cand = tid + k;
                TextureDesc d;
                if ((cand >> 16) != (tid >> 16) || !tsrc->describe(ram, cand, d)) { if (k == 1) return 0; break; }   // records not there yet: ask again
                if (d.width > 4 || d.height > 4) continue;
                Image img;
                if (!tsrc->load(ram, cand, img) || !img.width || !img.height) continue;
                bool solid = true;
                for (size_t p = 0; p + 3 < img.rgba.size() && solid; p += 4)
                    solid = img.rgba[p] >= 0xC0 && img.rgba[p + 1] <= 0x70 && img.rgba[p + 2] <= 0x10 && img.rgba[p + 3] >= 0xC0;
                if (solid) found = cand;
            }
        }
        arrow_solid_frames.emplace(tid, found);
        return found;
    }
    Tex texture(const GuestRam& ram, uint32_t tid, bool world_texture=true) {
        if (tid == kLimbCapFleshTex || tid == kLimbCapIchorTex) {
            auto it = tex_cache.find(tid);
            if (it == tex_cache.end()) {
                constexpr unsigned S = 32;
                std::array<uint8_t, S * S * 4> rgba{};
                const bool flesh = tid == kLimbCapFleshTex;
                for (unsigned y = 0; y < S; ++y) for (unsigned x = 0; x < S; ++x) {
                    const float u = (x + 0.5f) * (2.0f / S) - 1.0f, v = (y + 0.5f) * (2.0f / S) - 1.0f;
                    const float r = std::sqrt(u * u + v * v);
                    const uint32_t h = (x + 7u) * 0x9E3779B1u ^ (y + 13u) * 0x85EBCA77u;
                    const float n = static_cast<float>((h ^ (h >> 15)) & 255u) / 255.0f;
                    const float fiber = 0.5f + 0.5f * std::sin(r * 14.0f + std::atan2(v, u) * 5.0f + n * 1.4f);
                    float R, G, B;
                    if (flesh) {
                        // Raw wet crimson meat cross-section with a pale ivory bone-marrow core in the center
                        const float bone = std::clamp(1.0f - (r - 0.16f) / 0.14f, 0.0f, 1.0f);
                        const float meat_r = 0.34f + 0.22f * fiber + 0.08f * n;
                        const float meat_g = 0.025f + 0.025f * fiber;
                        const float meat_b = 0.025f + 0.02f * fiber;
                        R = meat_r * (1.0f - bone) + 0.78f * bone;
                        G = meat_g * (1.0f - bone) + 0.68f * bone;
                        B = meat_b * (1.0f - bone) + 0.54f * bone;
                    } else {
                        // Toxic glowing ichor/acid cross-section
                        R = 0.14f + 0.18f * fiber;
                        G = 0.44f + 0.28f * fiber + 0.10f * n;
                        B = 0.04f + 0.05f * n;
                    }
                    const size_t o = (static_cast<size_t>(y) * S + x) * 4u;
                    rgba[o] = static_cast<uint8_t>(std::clamp(R, 0.0f, 1.0f) * 255.0f);
                    rgba[o + 1] = static_cast<uint8_t>(std::clamp(G, 0.0f, 1.0f) * 255.0f);
                    rgba[o + 2] = static_cast<uint8_t>(std::clamp(B, 0.0f, 1.0f) * 255.0f);
                    rgba[o + 3] = 255;
                }
                it = tex_cache.emplace(tid, upload(rgba.data(), S, S, 0xC0)).first;
            }
            return it->second;
        }
        if (is_prop_texture(tid)) return cached_texture(ram, tid, world_texture);
        const uint32_t frame = tsrc ? tsrc->frame_id(ram, tid) : tid;
        Tex t = cached_texture(ram, frame, world_texture);
        const uint32_t arrow_solid = (frame != tid && smooth_arrows && world_texture && arrow_texture(ram, tid)) ? arrow_solid_frame(ram, tid) : 0;
        if (arrow_solid && arrow_solid != frame) {
            const Tex& solid = cached_texture(ram, arrow_solid, world_texture);
            if (solid.valid) t = solid;
        }
        if (!arrow_solid && frame != tid && smooth_arrows && world_texture && arrow_texture(ram, tid)) {
            // Floor guide arrows (RED_ARROW): the game swaps their record through a wipe-on flipbook, 8 x 8 frames whose alpha
            // fills in column by column, then solid 4 x 4 frames, and restarts; sections of the arrow blink out at every
            // restart (the arcade does the same). Every frame is one red with only the alpha changing, so smooth arrows draw
            // a copy of the frame with its holes filled to the alpha of the solid frames (0xDF, 0xFF inside).
            if (t.valid && t.cutout) {
                auto it = tex_cache.find(kArrowSolidKey | frame);
                if (it == tex_cache.end()) {
                    Tex solid = t;
                    Image img;
                    TextureDesc d;
                    if (tsrc->describe(ram, frame, d) && tsrc->load(ram, frame, img) && img.width && img.height) {
                        for (size_t k = 3; k < img.rgba.size(); k += 4) img.rgba[k] = std::max<uint8_t>(img.rgba[k], 0xDF);
                        solid = upload(img.rgba.data(), img.width, img.height, d.texture_mode, true);
                        if (!solid.valid) solid = t;
                    }
                    it = tex_cache.emplace(kArrowSolidKey | frame, solid).first;
                }
                t = it->second;
            }
        }
        if (frame != tid) {
            TextureDesc target;
            if (tsrc->describe(ram, tid, target))
                t.uv_slot = (target.flags & 0x20) && target.uv_slot < 20 ? static_cast<int16_t>(target.uv_slot) : -1;
            animated_tids.insert(tid);
        }
        // An animated texture (the game swaps the record between frames: lava, 61 frames) draws every frame with one
        // material. The pack is keyed by content and holds maps for only some frames (7 of the lava's), so those frames
        // came up with relief, an emissive gain and another class for a few refreshes: the surface flickered. No frame of
        // an animated texture takes authored maps; all keep the derived path.
        if (t.mat_srv && animated_tids.count(tid)) { t.mat_srv = 0; t.mat = MaterialInfo{}; }
        return t;
    }
    const Tex& texture_ref(const GuestRam& ram, uint32_t tid, Tex& hold, bool world_texture = true) {
        if (tid == kLimbCapFleshTex || tid == kLimbCapIchorTex) { hold = texture(ram, tid, world_texture); return hold; }
        if (is_prop_texture(tid)) return cached_texture(ram, tid, world_texture);
        const uint32_t frame = tsrc ? tsrc->frame_id(ram, tid) : tid;
        if (frame == tid) {
            const Tex& t = cached_texture(ram, tid, world_texture);
            if (t.mat_srv && !animated_tids.empty() && animated_tids.count(tid)) {
                hold = t.shallow_copy();
                hold.mat_srv = 0;
                hold.mat = MaterialInfo{};
                return hold;
            }
            return t;
        }
        hold = texture(ram, tid, world_texture);
        return hold;
    }
    // (fxperf) special_fx scan: texture(ram, tid) for its valid / avg / spfx_pal only, without copying the Tex (two copies with
    // a shared_ptr each) and without the uv-slot record read. Same cache entries, same creation on first use, same
    // animated_tids note; the smooth-arrow copy takes the full texture() into `hold`.
    const Tex& spfx_texture(const GuestRam& ram, uint32_t tid, Tex& hold) {
        if (is_prop_texture(tid)) return cached_texture(ram, tid, true);
        const uint32_t frame = tsrc ? tsrc->frame_id(ram, tid) : tid;
        const Tex& t = cached_texture(ram, frame, true);
        if (frame != tid && smooth_arrows && arrow_texture(ram, tid) && t.valid && t.cutout) { hold = texture(ram, tid); return hold; }
        if (frame != tid) animated_tids.insert(tid);
        return t;
    }

    // Authoring aid (GDL_SCENE_DUMP_TEXTURES=<folder>): one <hash>.rgba (u32 width, u32 height, RGBA bytes) per distinct world
    // texture drawn, and index.tsv rows "hash name model width height" for tools/materials.
    void dump_texture(const GuestRam& ram, uint32_t tid, const Image& img, uint64_t hash) {
        if (!dump_textures || !hash || !dumped_textures.insert(hash).second) return;
        char name[32];
        std::snprintf(name, sizeof name, "/%016llx.rgba", static_cast<unsigned long long>(hash));
        const std::string dir = dump_textures;
        if (FILE* f = std::fopen((dir + name).c_str(), "wb")) {
            const uint32_t size[2] = {img.width, img.height};
            std::fwrite(size, 4, 2, f);
            std::fwrite(img.rgba.data(), 1, static_cast<size_t>(img.width) * img.height * 4, f);
            std::fclose(f);
        }
        std::string texture_name = "?";
        const auto names = tsrc ? tsrc->texture_names(ram, tid >> 16) : std::vector<std::string>();
        if ((tid & 0xffff) < names.size()) texture_name = names[tid & 0xffff];
        if (FILE* f = std::fopen((dir + "/index.tsv").c_str(), "ab")) {
            std::fprintf(f, "%016llx\t%s\t%u\t%u\t%u\n", static_cast<unsigned long long>(hash), texture_name.c_str(), tid >> 16, img.width, img.height);
            std::fclose(f);
        }
    }

    // A code character's select column (textures::hud_alias, runtime/code_char_art.cpp) in place of the HUD texture
    // `base` of tid; null when no alias holds or its image is not in the pack. Built once per pack key.
    std::unordered_map<std::string, std::pair<std::shared_ptr<PreparedTexture>, uint32_t>> hud_alias_kept;   // survives flush_caches
    const Tex* hud_alias_texture(const GuestRam& ram, uint32_t tid, const Tex& base) {
        const std::string alias = gdl::textures::hud_alias(base.hud_key);
        if (alias.empty()) return nullptr;
        auto it = hud_alias_cache.find(alias);
        if (it == hud_alias_cache.end()) {
            Tex t;
            Image img;
            TextureDesc d;
            // The pack image is read and decoded once per run: kept across cache flushes (hud_alias_kept), so the
            // first frame of the next screen only makes the descriptor again. Reading them in that frame was most
            // of the 0.3 s it still took after the class maps left it (measured 2026-12-09).
            const auto kept = hud_alias_kept.find(alias);
            if (kept != hud_alias_kept.end()) {
                if (next_srv < kSrvTextureEnd && kept->second.first) {
                    t = install(*kept->second.first, kept->second.second);
                    t.uv_slot = base.uv_slot; t.aspect = base.aspect;
                }
            } else if (next_srv < kSrvTextureEnd && tsrc && tsrc->describe(ram, tid, d) && tsrc->load(ram, tid, img)) {
                const auto prepared = prepare(img.rgba.data(), img.width, img.height, d.texture_mode, false, true, &alias);
                hud_alias_kept.emplace(alias, std::make_pair(prepared, d.texture_mode));
                t = install(*prepared, d.texture_mode);
                t.uv_slot = base.uv_slot; t.aspect = base.aspect;
            }
            it = hud_alias_cache.emplace(alias, t).first;
        }
        return it->second.valid && it->second.hd_art ? &it->second : nullptr;
    }

    // Enhanced item models (scene_props.h): their textures are large, and preparing one (mips, GPU copy source) takes
    // 20-90 ms. Prepared once per run and kept across cache flushes; in the game a thread prepares them all at start
    // (prop_warm), so no screen's first frame pays for them (0.3 s of every level start, measured 2026-12-09).
    std::mutex prop_lock; std::thread prop_thread; std::atomic<bool> prop_stop{false};
    std::unordered_map<uint64_t, std::shared_ptr<PreparedTexture>> prop_kept;   // under prop_lock
    std::shared_ptr<PreparedTexture> prop_prepared(uint32_t tid, const PropModel& m, bool world_texture) {
        const uint64_t key = (static_cast<uint64_t>(world_texture ? 1 : 0) << 32) | tid;
        {
            std::lock_guard<std::mutex> hold(prop_lock);
            if (const auto it = prop_kept.find(key); it != prop_kept.end()) return it->second;
        }
        auto prepared = prepare(m.albedo.data(), m.tex_w, m.tex_h, 0, world_texture);
        std::lock_guard<std::mutex> hold(prop_lock);
        return prop_kept.try_emplace(key, std::move(prepared)).first->second;
    }
    void prop_warm() {            // render thread, once, when the game's first textures are adopted
        if (prop_thread.joinable()) return;
        prop_thread = std::thread([this] {
            for (size_t i = 0; !prop_stop.load(); ++i) {
                const PropModel* m = props.model(i);
                if (!m) break;
                if (!m->albedo.empty() && m->tex_w && m->tex_h) prop_prepared(kPropTextureBase | static_cast<uint32_t>(i), *m, true);
            }
        });
    }
    void prop_close() { prop_stop.store(true); if (prop_thread.joinable()) prop_thread.join(); }
    const Tex& cached_texture(const GuestRam& ram, uint32_t tid, bool world_texture) {
        if (world_texture) {
            const uint32_t model = tid >> 16, idx = tid & 0xFFFFu;
            if (model < world_tex_ptrs.size() && idx < world_tex_ptrs[model].size())
                if (const Tex* p = world_tex_ptrs[model][idx]) return *p;
        }
        const bool hud_hd = !world_texture && hud_hd_on();
        auto& cache=world_texture?tex_cache:hud_hd?hud_hd_tex_cache:hud_tex_cache;
        auto it = cache.find(tid);
        if (it != cache.end()) {
            if (world_texture) set_world_tex_ptr(tid, &it->second);
            if (hud_hd && it->second.hud_key)
                if (const Tex* alias = hud_alias_texture(ram, tid, it->second)) return *alias;
            return it->second;
        }
        Tex t;
        Image img;
        TextureDesc d;
        const auto b0 = std::chrono::steady_clock::now();
        struct Timer { std::chrono::steady_clock::time_point t0; RenderStats& s; ~Timer() { s.tex_load_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(); ++s.built_textures; } } timer{b0, stats};
        if (is_prop_texture(tid)) {
            if (const PropModel* m = props.model(tid & 0xFFFFFu)) {
                if (next_srv < kSrvTextureEnd) t = install(*prop_prepared(tid, *m, world_texture), 0);
                ++stats.textures;
            }
            const Tex& prop_stored = cache.emplace(tid, t).first->second;
            if (world_texture) set_world_tex_ptr(tid, &prop_stored);
            return prop_stored;
        }
        gdl::scene::TextureKey source;
        if (tid != kNoTexture && tsrc && tsrc->describe(ram, tid, d) && tsrc->resolve(ram, tid, source) && tsrc->read(source, img)) {
            t = upload(img.rgba.data(), img.width, img.height, d.texture_mode, world_texture, hud_hd, source.character_model);
            if (dump_textures && world_texture && t.valid) dump_texture(ram, tid, img, t.content_hash);
            if ((d.flags & 0x20) && d.uv_slot < 20) t.uv_slot = static_cast<int16_t>(d.uv_slot);
            t.aspect = static_cast<uint8_t>((d.tlod >> 20) & 7);
            ++stats.textures;
        } else {
            ++stats.textures_missing;
        }
        const Tex& stored = cache.emplace(tid, t).first->second;
        if (world_texture) set_world_tex_ptr(tid, &stored);
        if (hud_hd && stored.hud_key)
            if (const Tex* alias = hud_alias_texture(ram, tid, stored)) return *alias;
        return stored;
    }

    const Tex* stage_hud_art(int image) {
        const uint32_t id = 0xfffe0000u | static_cast<uint32_t>(image);
        const auto existing = hud_hd_tex_cache.find(id);
        if (existing != hud_hd_tex_cache.end())
            return existing->second.valid ? &existing->second : nullptr;
        char key[17];
        std::snprintf(key, sizeof(key), "a31e5e1ec70000%02x", static_cast<unsigned>(image));
        std::vector<uint8_t> rgba;
        uint32_t scale = 4;
        const uint32_t width = image >= 44 && image <= 64 ? 64 : image >= 37 && image <= 42 ? 32 : 128;
        const uint32_t height = image >= 65 && image <= 90 ? 16 : image == 64 ? 8 : image == 43 ? 64 : image == 12 ? 18 : (image == 35 || image == 36) ? 128 : 32;
        Tex art;
        if (gdl::textures::replacement_key(key, width, height, rgba, true, &scale))
            art = upload(rgba.data(), width * scale, height * scale, 0, false);
        art.hd_art = art.valid;   // pack art (stage titles / status plate): display colours
        auto& stored = hud_hd_tex_cache.emplace(id, art).first->second;
        return stored.valid ? &stored : nullptr;
    }

    const Tex* hud_btmbk_art(unsigned player, const char* key) {
        const uint32_t id = 0xfffd0000u | player;
        const auto existing = hud_hd_tex_cache.find(id);
        if (existing != hud_hd_tex_cache.end())
            return existing->second.valid ? &existing->second : nullptr;
        std::vector<uint8_t> rgba;
        uint32_t scale = 0;
        Tex art;
        if (gdl::textures::replacement_key(key, 128, 64, rgba, true, &scale) && scale > 0)
            art = upload(rgba.data(), 128 * scale, 64 * scale, 0, false);
        art.hd_art = art.valid;
        auto& stored = hud_hd_tex_cache.emplace(id, art).first->second;
        return stored.valid ? &stored : nullptr;
    }

    const Tex& lightmap(const GuestRam& ram, const LightMapDesc& lm) {
        const auto key = std::make_pair(lm.model, lm.offset_word_address);
        auto it = lm_cache.find(key);
        if (it != lm_cache.end()) return it->second;
        Tex t;
        Image img;
        const auto b0 = std::chrono::steady_clock::now();
        struct Timer { std::chrono::steady_clock::time_point t0; RenderStats& s; ~Timer() { s.tex_load_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(); ++s.built_textures; } } timer{b0, stats};
        if (tsrc && tsrc->load_lightmap(ram, lm, img)) {
            t = upload(img.rgba.data(), img.width, img.height, lm.texture_mode);
            ++stats.lightmaps;
        } else {
            ++stats.textures_missing;
        }
        return lm_cache.emplace(key, t).first->second;
    }

    // texture id of a texture record address (particle systems hold the record pointer)
    gdl::scene::ParticleTextureLookup particle_textures;
    uint32_t record_tid(const GuestRam& s, uint32_t rec, uint32_t model_count) {
        return particle_textures.find(s, rec, model_count);
    }

    // Swamp levelD1 stone crossing: five deck edges, but only two end walls
    // in the arcade mesh. Match the decoded asset, independent of RAM slot.
    // Backdrop rings (the desert panorama, skylines, sky domes): a ring of flat panels around the level whose pre-lit vertex
    // shades differ from panel to panel, so a seam (a step in brightness) shows at every panel joint once the art is smooth
    // (the backdrop panoramas, tools/textures/hd_backdrops.py). A ring: a pre-lit type-12 mesh, at least 16 vertices, every
    // vertex at least 60 % of the largest horizontal distance from the centre (no inner vertices) and that distance over 50
    // object units, spanning more than a quarter turn. Measured matches: desert C2, town G3, forest D2, battlefield H1 rings
    // (radius 220..450); the small type-11 discs (radius 1..4) and every other mesh are left alone.
    static bool is_backdrop_ring(const Mesh& m) {
        const size_t nv = m.vertex_count();
        if (m.mesh_type != 12 || nv < 16 || m.pos.size() < nv * 3) return false;
        bool shaded = false;
        for (int16_t s : m.shade) shaded = shaded || s >= 0;
        if (!shaded) return false;
        float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
        for (size_t i = 0; i < nv; ++i) for (int k = 0; k < 3; ++k) { lo[k] = std::min(lo[k], m.pos[3 * i + k]); hi[k] = std::max(hi[k], m.pos[3 * i + k]); }
        const float cx = 0.5f * (lo[0] + hi[0]), cz = 0.5f * (lo[2] + hi[2]);
        double sum = 0.0;
        for (size_t i = 0; i < nv; ++i) sum += std::hypot(m.pos[3 * i] - cx, m.pos[3 * i + 2] - cz);
        const float mean = static_cast<float>(sum / nv);
        if (mean < 1.0f) return false;
        float amin = 10.0f, amax = -10.0f, rmax = 0.0f, rmin = 1e30f;
        for (size_t i = 0; i < nv; ++i) {
            const float r = std::hypot(m.pos[3 * i] - cx, m.pos[3 * i + 2] - cz);
            rmax = std::max(rmax, r); rmin = std::min(rmin, r);
            const float a = std::atan2(m.pos[3 * i + 2] - cz, m.pos[3 * i] - cx);
            amin = std::min(amin, a); amax = std::max(amax, a);
        }
        return rmax > 50.0f && rmin > 0.6f * rmax && amax - amin > 1.5f;
    }
    // Seam repair of a backdrop ring:
    //  * UV glitches of the arcade data (desert C2: one vertex at u -672 / v 85 where its neighbours at the same angle and
    //    height say -640 / 128, another at u 80 for 32) shear the art of two panels. A vertex whose u disagrees with every
    //    other vertex at its angle (modulo one texture width, 256 Glide units) while those agree with each other takes
    //    theirs (at its own wrap); a v that disagrees with the agreeing rest of its height row takes the row's v.
    //  * every vertex takes the mean pre-lit shade of its height row (rows: vertices within 2 % of the ring's height of each
    //    other): the gradient from top to bottom stays, steps between panels go.
    static void even_backdrop_ring(Mesh& m) {
        const size_t nv = m.vertex_count();
        if (m.uv.size() >= nv * 2) {
            float cx = 0.0f, cz = 0.0f;
            {
                float lo[2] = {1e30f, 1e30f}, hi[2] = {-1e30f, -1e30f};
                for (size_t i = 0; i < nv; ++i) {
                    lo[0] = std::min(lo[0], m.pos[3 * i]); hi[0] = std::max(hi[0], m.pos[3 * i]);
                    lo[1] = std::min(lo[1], m.pos[3 * i + 2]); hi[1] = std::max(hi[1], m.pos[3 * i + 2]);
                }
                cx = 0.5f * (lo[0] + hi[0]); cz = 0.5f * (lo[1] + hi[1]);
            }
            auto ang = [&](size_t i) { return std::atan2(m.pos[3 * i + 2] - cz, m.pos[3 * i] - cx); };
            auto same_u = [](float a, float b) { const float r = std::fmod(std::fabs(a - b), 256.0f); return r < 0.5f || r > 255.5f; };
            std::vector<float> uv = m.uv;
            for (size_t i = 0; i < nv; ++i) {
                std::vector<size_t> grp;
                for (size_t j = 0; j < nv; ++j)
                    if (j != i && std::fabs(std::remainder(ang(j) - ang(i), 6.2831853f)) < 0.01f) grp.push_back(j);
                if (grp.size() < 2) continue;
                bool fits = false, agree = true;
                for (size_t j : grp) fits = fits || same_u(m.uv[2 * i], m.uv[2 * j]);
                for (size_t j : grp) agree = agree && same_u(m.uv[2 * grp[0]], m.uv[2 * j]);
                if (!fits && agree) {
                    const float ref = m.uv[2 * grp[0]];
                    uv[2 * i] = ref + 256.0f * std::round((m.uv[2 * i] - ref) / 256.0f);
                }
                std::vector<size_t> row;
                for (size_t j = 0; j < nv; ++j)
                    if (j != i && std::fabs(m.pos[3 * j + 1] - m.pos[3 * i + 1]) < 0.5f) row.push_back(j);
                if (row.size() < 3) continue;
                bool vfits = false, vagree = true;
                for (size_t j : row) vfits = vfits || std::fabs(m.uv[2 * i + 1] - m.uv[2 * j + 1]) < 0.5f;
                for (size_t j : row) vagree = vagree && std::fabs(m.uv[2 * row[0] + 1] - m.uv[2 * j + 1]) < 0.5f;
                if (!vfits && vagree) uv[2 * i + 1] = m.uv[2 * row[0] + 1];
            }
            m.uv = std::move(uv);
        }
        float ylo = 1e30f, yhi = -1e30f;
        for (size_t i = 0; i < nv; ++i) { ylo = std::min(ylo, m.pos[3 * i + 1]); yhi = std::max(yhi, m.pos[3 * i + 1]); }
        const float tol = std::max(0.02f * (yhi - ylo), 1e-3f);
        std::vector<int16_t> out = m.shade;
        for (size_t i = 0; i < nv; ++i) {
            if (m.shade[i] < 0) continue;
            int sum = 0, n = 0;
            for (size_t j = 0; j < nv; ++j)
                if (m.shade[j] >= 0 && std::fabs(m.pos[3 * j + 1] - m.pos[3 * i + 1]) <= tol) { sum += m.shade[j]; ++n; }
            out[i] = static_cast<int16_t>((sum + n / 2) / std::max(n, 1));
        }
        m.shade = std::move(out);
    }
    static bool is_open_swamp_bridge(const Mesh& mesh) {
        if (!mesh.complete || mesh.mesh_type != 7 || mesh.vertex_count() != 13 || mesh.tris.size() != 7)
            return false;
        static constexpr float deck[5][3] = {
            {-6.875f,5.625f,-0.625f}, {1.875f,5.625f,5.625f}, {-4.375f,5.625f,-5.625f},
            {6.875f,5.625f,1.2549972534179688f}, {1.875f,5.625f,-3.125f}
        };
        if (std::memcmp(mesh.pos.data()+24, deck, sizeof(deck)) != 0) return false;
        static constexpr unsigned corners[] = {8,8,10,10,9,11,9,11};
        for (unsigned i = 0; i < 8; ++i) {
            const float* v = &mesh.pos[i*3];
            const float* top = &mesh.pos[corners[i]*3];
            if (v[0] != top[0] || v[2] != top[2] ||
                v[1] != ((i==0 || i==2 || i==4 || i==5) ? -5.625f : 5.625f)) return false;
        }
        static constexpr unsigned first[] = {0,1,4,5,8,9,10};
        for (unsigned i = 0; i < 7; ++i) {
            const auto& t = mesh.tris[i];
            if (t.i0 != first[i] || t.i1 != first[i]+1 || t.i2 != first[i]+2 ||
                t.tex != mesh.tris.front().tex || t.lightmap < 0) return false;
        }
        return true;
    }

    static void complete_swamp_bridge(Mesh& mesh) {
        // Extend the first end wall along each open deck edge. Its UVs set the
        // brick size, and its vertical span sets the underside of the stone.
        const float span = std::hypot(mesh.pos[6]-mesh.pos[0], mesh.pos[8]-mesh.pos[2]);
        static constexpr unsigned edges[][2] = {{10,12},{12,11},{9,8}};
        for (const auto& edge : edges) {
            const uint32_t base = static_cast<uint32_t>(mesh.vertex_count());
            const auto a = edge[0]*3, b = edge[1]*3;
            const float scale = std::hypot(mesh.pos[b]-mesh.pos[a],mesh.pos[b+2]-mesh.pos[a+2]) / span;
            for (unsigned k = 0; k < 4; ++k) {
                const unsigned j = edge[k/2]*3;
                const float x = mesh.pos[j], y = mesh.pos[k*3+1], z = mesh.pos[j+2];
                mesh.pos.insert(mesh.pos.end(), {x,y,z});
                const float u = mesh.uv[0] + (mesh.uv[k*2]-mesh.uv[0])*scale;
                const float v = mesh.uv[k*2+1], lu = mesh.uv2[k*2], lv = mesh.uv2[k*2+1];
                mesh.uv.insert(mesh.uv.end(), {u,v});
                mesh.uv2.insert(mesh.uv2.end(), {lu,lv});
                mesh.nrm.insert(mesh.nrm.end(), {0,0,0});
                mesh.shade.push_back(mesh.shade[k]);
                mesh.vflags.push_back(mesh.vflags[k]);
            }
            for (unsigned i = 0; i < 2; ++i) {
                MeshTri t = mesh.tris[i];
                t.i0 += base; t.i1 += base; t.i2 += base;
                mesh.tris.push_back(t);
            }
        }
    }

    // Hell's cracked-rock crossings have separately textured decks and end walls.
    // Match positions across strip/lightmap seams when counting perimeter edges.
    static void complete_lava_crossing(Mesh& mesh) {
        using Point = std::array<float, 3>;
        struct Edge { unsigned a = 0, b = 0, decks = 0; bool wall = false; };
        std::map<std::pair<Point, Point>, Edge> edges;
        auto point = [&](unsigned i) -> Point {
            return {mesh.pos[3*i], mesh.pos[3*i+1], mesh.pos[3*i+2]};
        };
        const uint32_t wall_tex = (mesh.model << 16) | 32u;
        const uint32_t deck_tex = (mesh.model << 16) | 156u;
        size_t donor = mesh.tris.size();
        for (size_t i = 0; i < mesh.tris.size(); ++i) {
            const auto& tri = mesh.tris[i];
            if (tri.lightmap < 0 || (tri.tex != deck_tex && tri.tex != wall_tex)) return;
            if (tri.tex == wall_tex && donor == mesh.tris.size()) donor = i;
            const unsigned corners[] = {tri.i0, tri.i1, tri.i2};
            for (unsigned j = 0; j < 3; ++j) {
                unsigned a = corners[j], b = corners[(j+1)%3];
                const Point p = point(a), q = point(b), r = point(corners[(j+2)%3]);
                auto& edge = edges[std::minmax(p, q)];
                if (tri.tex == wall_tex) { edge.wall = true; continue; }
                if ((q[0]-p[0])*(r[2]-p[2]) > (q[2]-p[2])*(r[0]-p[0])) std::swap(a,b);
                edge.a = a; edge.b = b; ++edge.decks;
            }
        }
        if (donor + 1 >= mesh.tris.size()) return;
        const MeshTri first = mesh.tris[donor], second = mesh.tris[donor+1];
        const unsigned start = first.i0;
        if (second.tex != wall_tex || first.i1 != start+1 || first.i2 != start+2 ||
            second.i0 != start+1 || second.i1 != start+2 || second.i2 != start+3) return;
        const Point left = point(start), right = point(start+1);
        const float span = std::hypot(left[0]-right[0], left[2]-right[2]);
        if (span <= 0 || left[1] != right[1]) return;
        for (const auto& item : edges) {
            const Edge& edge = item.second;
            if (edge.decks != 1 || edge.wall) continue;
            const Point a = point(edge.a), b = point(edge.b);
            const float scale = std::hypot(a[0]-b[0], a[2]-b[2]) / span;
            const unsigned base = static_cast<unsigned>(mesh.vertex_count());
            for (unsigned k = 0; k < 4; ++k) {
                const Point& p = (k % 2) ? b : a;
                mesh.pos.insert(mesh.pos.end(), {p[0], k < 2 ? left[1] : p[1], p[2]});
                const unsigned v = start+k;
                const float u = mesh.uv[start*2] + (mesh.uv[v*2]-mesh.uv[start*2])*scale;
                mesh.uv.insert(mesh.uv.end(), {u, mesh.uv[v*2+1]});
                mesh.uv2.insert(mesh.uv2.end(), {mesh.uv2[v*2], mesh.uv2[v*2+1]});
                mesh.nrm.insert(mesh.nrm.end(), {0,0,0});
                mesh.shade.push_back(mesh.shade[v]);
                mesh.vflags.push_back(mesh.vflags[v]);
            }
            MeshTri t = first;
            t.i0 = base; t.i1 = base+1; t.i2 = base+2; mesh.tris.push_back(t);
            t = second;
            t.i0 = base+1; t.i1 = base+2; t.i2 = base+3; mesh.tris.push_back(t);
        }
    }

    const GpuMesh& gpu_mesh(const GuestRam& ram, const Mesh& source) {
        auto it = mesh_cache.find(&source);
        if (it != mesh_cache.end()) return it->second;
        if (!opt.exact565 && is_open_swamp_bridge(source)) {
            Mesh complete = source;
            complete_swamp_bridge(complete);
            return upload_mesh(complete, &source);
        }
        if (!opt.exact565 && is_backdrop_ring(source)) {
            Mesh even = source;
            even_backdrop_ring(even);
            return upload_mesh(even, &source);
        }
        if (!opt.exact565 && source.complete && source.mesh_type == 7 && !source.tris.empty() &&
            ((source.tris.front().tex & 0xffff) == 32 || (source.tris.front().tex & 0xffff) == 156) &&
            tsrc && tsrc->model_dir(ram, source.model) == "/levels/levelF1") {
            Mesh complete = source;
            complete_lava_crossing(complete);
            return upload_mesh(complete, &source);
        }
        return upload_mesh(source, &source);
    }

    const GpuMesh& upload_mesh(const Mesh& g, const Mesh* cache_key) {
        GpuMesh gm;
        const size_t nv = g.vertex_count();
        gm.shade = shade_mode(g);
        const bool subdivide = opt.geometry_detail != 0 && !opt.snap;
        // Two windings are possible when culling is disabled. Reserve the complete
        // four-triangle, two-winding outcome even when adaptive eligibility skips a triangle.
        const size_t vertex_budget = subdivide ? nv + g.tris.size() * 6 : nv;
        const size_t index_budget = g.tris.size() * (subdivide ? 96 : 24);
        if (vb_static_used + vertex_budget * sizeof(Vertex) > kStaticVb || ib_static_used + index_budget > kStaticIb)
            throw std::runtime_error("scene renderer: static geometry buffers are full");
        gm.vbase = static_cast<uint32_t>(vb_static_used / sizeof(Vertex));
        for (int k = 0; k < 3; ++k) { gm.bmin[k] = 1e30f; gm.bmax[k] = -1e30f; }
        for (size_t i = 0; i < nv; ++i) for (int k = 0; k < 3; ++k) { gm.bmin[k] = std::min(gm.bmin[k], g.pos[3 * i + k]); gm.bmax[k] = std::max(gm.bmax[k], g.pos[3 * i + k]); }
        gm.bounds_of_source = nv > 0 && g.pos.size() >= nv * 3 && &g == cache_key;
        std::vector<Vertex> vertices(nv);
        for (size_t i = 0; i < nv; ++i) {
            std::memcpy(vertices[i].pos, &g.pos[3 * i], 12);
            std::memcpy(vertices[i].uv, &g.uv[2 * i], 8);
            std::memcpy(vertices[i].uv2, &g.uv2[2 * i], 8);
            std::memcpy(vertices[i].nrm, &g.nrm[3 * i], 12);
            vertices[i].shade = static_cast<float>(g.shade[i]);
        }
        std::vector<uint32_t> indices;
        indices.reserve(g.tris.size() * (subdivide ? 24 : 6));
        // geometry detail: positions that carry one normal everywhere (smooth); a position with several normals is a
        // crease, and an edge touching it is not bent (see midpoint below)
        std::unordered_map<uint64_t, std::pair<std::array<float, 3>, bool>> creases;
        auto position_key = [](const Vertex& x) {
            uint64_t k = 1469598103934665603ull;
            for (float c : x.pos) { uint32_t u; std::memcpy(&u, &c, 4); k = (k ^ u) * 1099511628211ull; }
            return k;
        };
        if (subdivide) {
            for (const Vertex& x : vertices) {
                const float l = std::sqrt(x.nrm[0] * x.nrm[0] + x.nrm[1] * x.nrm[1] + x.nrm[2] * x.nrm[2]);
                if (l < 0.1f) continue;
                const std::array<float, 3> nn{x.nrm[0] / l, x.nrm[1] / l, x.nrm[2] / l};
                auto [it, added] = creases.try_emplace(position_key(x), nn, false);
                if (!added && nn[0] * it->second.first[0] + nn[1] * it->second.first[1] + nn[2] * it->second.first[2] < 0.999f)
                    it->second.second = true;
            }
        }
        auto smooth_vertex = [&](const Vertex& x) {
            const auto it = creases.find(position_key(x));
            return it != creases.end() && !it->second.second;
        };
        uint32_t first = static_cast<uint32_t>(ib_static_used / 4), n = 0;
        Batch cur{kNoTexture, -1, first, 0};
        bool open = false;
        for (const MeshTri& t : g.tris) {
            // With sampling disabled only the authored presence affects culling. Keep
            // refraction batches separate because each may read the previous draw.
            const int32_t lightmap = (!opt.lightmaps && !opt.transparent_surfaces && t.lightmap >= 0)
                ? 0 : t.lightmap;
            // two-texture items (combine_mode_uses_tex1): the second texture, its combine mode and parameter split batches
            const bool two = t.tex2 != kNoTexture && combine_mode_uses_tex1(t.tex2_mode);
            const uint32_t tex2 = two ? t.tex2 : kNoTexture;
            const uint8_t mode2 = two ? t.tex2_mode : 0xFF, param2 = two ? t.tex2_param : 0, env2 = two ? t.tex2_env : 0;
            if (!open || t.tex != cur.tex || lightmap != cur.lightmap || tex2 != cur.tex2 || mode2 != cur.tex2_mode || param2 != cur.tex2_param ||
                env2 != cur.tex2_env) {
                if (open && n) { cur.count = n; gm.batches.push_back(cur); }
                cur = Batch{t.tex, lightmap, first + static_cast<uint32_t>(indices.size()), 0};
                cur.tex2 = tex2; cur.tex2_mode = mode2; cur.tex2_param = param2; cur.tex2_env = env2;
                n = 0; open = true;
            }
            ++cur.triangles;
            for (int axis = 0; axis < 3; ++axis) {
                const float center = (g.pos[3*t.i0+axis] + g.pos[3*t.i1+axis] + g.pos[3*t.i2+axis]) / 3.f;
                cur.center[axis] += (center - cur.center[axis]) / cur.triangles;
            }
            auto append_winding = [&](uint32_t i0, uint32_t i1, uint32_t i2) {
                auto edge2 = [&](const Vertex& a, const Vertex& b) {
                    const float dx = a.pos[0] - b.pos[0], dy = a.pos[1] - b.pos[1], dz = a.pos[2] - b.pos[2];
                    return dx * dx + dy * dy + dz * dz;
                };
                const Vertex& v0 = vertices[i0], &v1 = vertices[i1], &v2 = vertices[i2];
                const float max_edge = std::sqrt(std::max({edge2(v0, v1), edge2(v1, v2), edge2(v2, v0)}));
                auto normal_dot = [](const Vertex& a, const Vertex& b) {
                    const float na = std::sqrt(a.nrm[0] * a.nrm[0] + a.nrm[1] * a.nrm[1] + a.nrm[2] * a.nrm[2]);
                    const float nb = std::sqrt(b.nrm[0] * b.nrm[0] + b.nrm[1] * b.nrm[1] + b.nrm[2] * b.nrm[2]);
                    if (na < 0.1f || nb < 0.1f) return 1.0f;
                    return (a.nrm[0] * b.nrm[0] + a.nrm[1] * b.nrm[1] + a.nrm[2] * b.nrm[2]) / (na * nb);
                };
                const float min_normal = std::min({normal_dot(v0, v1), normal_dot(v1, v2), normal_dot(v2, v0)});
                // Curved faces only (the normals differ across the triangle), never the light-mapped world: its
                // architecture stays sharp. The old test (edges longer than 1.0 world unit) excluded nearly every
                // character and prop triangle, so the option changed almost nothing.
                const bool eligible = subdivide && g.mesh_type != 7 && min_normal < 0.995f && min_normal > 0.2f &&
                                      max_edge > (opt.geometry_detail > 1 ? 0.10f : 0.22f);
                if (!eligible) {
                    indices.push_back(i0); indices.push_back(i1); indices.push_back(i2); n += 3;
                    return;
                }
                auto midpoint = [&](uint32_t ia, uint32_t ib) {
                    const Vertex& a = vertices[ia];
                    const Vertex& b = vertices[ib];
                    Vertex m{};
                    for (int k = 0; k < 3; ++k) {
                        m.pos[k] = (a.pos[k] + b.pos[k]) * 0.5f;
                        m.nrm[k] = (a.nrm[k] + b.nrm[k]) * 0.5f;
                    }
                    for (int k = 0; k < 2; ++k) {
                        m.uv[k] = (a.uv[k] + b.uv[k]) * 0.5f;
                        m.uv2[k] = (a.uv2[k] + b.uv2[k]) * 0.5f;
                    }
                    m.shade = (a.shade + b.shade) * 0.5f;
                    // Rounded silhouette: the midpoint of the cubic Hermite curve through both ends with tangents
                    // perpendicular to their normals (PN-triangle edge), m = (a + b) / 2 + ((d.nb) nb - (d.na) na) / 8.
                    // It depends on the edge's two end vertices only, so the triangle on the other side computes the
                    // same point; edges touching a hard crease (one position, several normals) stay straight so that
                    // no crack can open there. Bounded to a fifth of the edge.
                    if (smooth_vertex(a) && smooth_vertex(b)) {
                        const float d[3] = {b.pos[0] - a.pos[0], b.pos[1] - a.pos[1], b.pos[2] - a.pos[2]};
                        const float la = std::sqrt(a.nrm[0] * a.nrm[0] + a.nrm[1] * a.nrm[1] + a.nrm[2] * a.nrm[2]);
                        const float lb = std::sqrt(b.nrm[0] * b.nrm[0] + b.nrm[1] * b.nrm[1] + b.nrm[2] * b.nrm[2]);
                        const float da = (d[0] * a.nrm[0] + d[1] * a.nrm[1] + d[2] * a.nrm[2]) / (la * la);
                        const float db = (d[0] * b.nrm[0] + d[1] * b.nrm[1] + d[2] * b.nrm[2]) / (lb * lb);
                        float off[3];
                        for (int k = 0; k < 3; ++k) off[k] = (db * b.nrm[k] - da * a.nrm[k]) * 0.125f;
                        const float len = std::sqrt(off[0] * off[0] + off[1] * off[1] + off[2] * off[2]);
                        const float limit = 0.2f * std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                        const float s = len > limit ? limit / len : 1.0f;
                        for (int k = 0; k < 3; ++k) m.pos[k] += off[k] * s;
                    }
                    const float normal_length = std::sqrt(m.nrm[0] * m.nrm[0] + m.nrm[1] * m.nrm[1] + m.nrm[2] * m.nrm[2]);
                    if (normal_length > 0.1f) {
                        // Preserve authored depth at seams and coplanar decals while smoothing lighting.
                        for (float& component : m.nrm) component /= normal_length;
                    }
                    const uint32_t index = static_cast<uint32_t>(vertices.size());
                    vertices.push_back(m);
                    return index;
                };
                const uint32_t ab = midpoint(i0, i1), bc = midpoint(i1, i2), ca = midpoint(i2, i0);
                const uint32_t sub[12] = {i0, ab, ca, ab, i1, bc, ca, bc, i2, ab, bc, ca};
                indices.insert(indices.end(), sub, sub + 12); n += 12;
            };
            // Voodoo culling sign to a fixed winding: front = counter-clockwise with y up
            if (!t.cull || t.sign) append_winding(t.i0, t.i1, t.i2);
            if (!t.cull || !t.sign) append_winding(t.i0, t.i2, t.i1);
        }
        if (open && n) { cur.count = n; gm.batches.push_back(cur); }
        if (g.mesh_type != 7 && vertices.size() <= kMorphMaxVertices) {
            uint64_t h = 1469598103934665603ull ^ vertices.size();
            for (uint32_t i : indices) h = (h ^ i) * 1099511628211ull;
            for (const Batch& b : gm.batches) h = (h ^ (static_cast<uint64_t>(b.first - first) << 32 | b.count)) * 1099511628211ull;
            gm.topology = h;
            gm.cpu = vertices;
        }
        std::memcpy(vb_static_p + vb_static_used, vertices.data(), vertices.size() * sizeof(Vertex));
        std::memcpy(ib_static_p + ib_static_used, indices.data(), indices.size() * sizeof(uint32_t));
        gm.vertex_count = static_cast<uint32_t>(vertices.size());
        vb_static_used += vertices.size() * sizeof(Vertex);
        ib_static_used += indices.size() * sizeof(uint32_t);
        ++stats.meshes;
        return mesh_cache.emplace(cache_key, std::move(gm)).first->second;
    }
