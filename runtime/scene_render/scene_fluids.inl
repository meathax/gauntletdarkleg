// Member definitions of SceneRenderer::Impl: fluids (water, lava, ice) beyond the class 8 water pass.
// docs/NEXTGEN_OPTIONS_fluids.md. Nothing here runs unless water_quality is above off
// (fluid_level > 0), except the diagnostic log, which is inert unless GDL_SCENE_FLUID_LOG names a file.

    // ---- diagnostic log (tools only): one line per textured batch with the facts the fluid classifier works from
    //   GDL_SCENE_FLUID_LOG=FILE appends: hash profile name mesh_type zwrite blend lightmapped cls avg_rgb uv_slot uv_entry tris
    // (tools/fluids/scan_fluids.py reads it to find the scenes that show water, lava, ice and the like)
    std::string fluid_log_path = [] { const char* e = std::getenv("GDL_SCENE_FLUID_LOG"); return e ? std::string(e) : std::string(); }();
    void fluid_log(const GuestRam& ram, uint32_t tid, const Tex* t0, const Tex* t1, const DrawState& ds, int mesh_type,
                   MaterialClass cls, const FrameState& st, unsigned triangles) {
        if (fluid_log_path.empty() || !t0 || !t0->valid) return;
        if (FILE* f = std::fopen(fluid_log_path.c_str(), "ab")) {
            float e[4] = {1, 1, 0, 0};
            if (t0->uv_slot >= 0) std::memcpy(e, st.tex_uv_anim[t0->uv_slot], sizeof(e));
            std::fprintf(f, "%016llx %u %s %d %d %u/%u %d %s %.3f %.3f %.3f %d %.4f %.4f %.4f %.4f %u\n",
                         static_cast<unsigned long long>(t0->content_hash), t0->mat_srv ? t0->mat.profile : 0u, audit_tex_name(ram, tid), mesh_type,
                         ds.zwrite ? 1 : 0, ds.blend_src, ds.blend_dst, (t1 && t1->valid) ? 1 : 0, material_class_name(cls),
                         t0->avg[0], t0->avg[1], t0->avg[2], static_cast<int>(t0->uv_slot), e[0], e[1], e[2], e[3], triangles);
            std::fclose(f);
        }
    }

    // ---- flow of the scrolling textures: the game advances the offsets of table 0x8023FE60 a little per logic frame (wrap at 1);
    // the velocity per second of game time, estimated from consecutive rendered frames, aligns the waves of flowing water
    float uv_prev_off[20][2] = {};
    float uv_vel[20][2] = {};            // fractions of 256 Glide units per second
    double uv_prev_time = -1.0;
    int fluid_realm = -1;               // realm of the frame (9 = ice): opaque water of the ice realm is frozen
    void fluid_frame_begin(const GuestRam& ram, const SceneFrame& f, const ViewState& v, int realm) {
        const FrameState& st = f.state;
        fl_box_n = 0;
        ice_pending.clear();
        ocean_pending.clear();
        ocean_bed_ready = false;
        fluid_realm = realm;
        if (!water_level) return;
        ++fluid_frame_no;
        const double now = st.game_time;
        if (uv_prev_time >= 0.0 && now < uv_prev_time - 1.0) { fluid_sticky.clear(); fluid_lava_mesh.clear(); lava_bounds_cache.clear(); }   // a new scene: forget what was learnt
        if (uv_prev_time >= 0.0 && now > uv_prev_time + 1e-4 && now < uv_prev_time + 0.5) {
            const float dt = static_cast<float>(now - uv_prev_time);
            for (int k = 0; k < 20; ++k)
                for (int c = 0; c < 2; ++c) {
                    float d = st.tex_uv_anim[k][1 + 2 * c] - uv_prev_off[k][c];
                    d -= std::round(d);
                    uv_vel[k][c] = d / dt;
                }
            if (!fluid_log_path.empty())
                for (int k = 0; k < 20; ++k)
                    if (uv_vel[k][0] != 0.0f || uv_vel[k][1] != 0.0f)
                        std::fprintf(stderr, "fluid flow: slot %d velocity %.4f %.4f per second (game time %.3f)\n", k, uv_vel[k][0], uv_vel[k][1], now);
        } else if (uv_prev_time >= 0.0 && now != uv_prev_time) {
            std::memset(uv_vel, 0, sizeof(uv_vel));      // a jump in time (a new scene): no velocity known
        }
        if (now != uv_prev_time) {
            for (int k = 0; k < 20; ++k) { uv_prev_off[k][0] = st.tex_uv_anim[k][1]; uv_prev_off[k][1] = st.tex_uv_anim[k][3]; }
            uv_prev_time = now;
        }
        fluid_build_boxes(ram, f, v);
        fluid_update_wake(f, now);
    }

    // ---- wake of a moving hull on ocean water: the large object that moves over the lake (the Sky realm's boat sails to the dock) leaves a trail of points
    // (world x, z, game time, speed) behind its stern; the shader draws a turbulent band and the two bow-wave lines along them (ocean_wake).
    // Candidates: objects of the frame with a radius of 18 to 70 world units that move at least 1.8 units per second over the ground while ocean water is
    // drawn (characters, items and projectiles are smaller; scenery does not move). The fastest one owns the trail.
    struct WakePt { float x, z, t, spd; };
    std::vector<WakePt> wake_trail;                         // oldest first
    std::unordered_map<uint32_t, std::array<float, 3>> wake_pos;     // node -> last x, z, time
    uint32_t wake_owner = 0;
    float wake_head[4] = {0, 0, 0, 0};                      // the hull now: x, z (stern), speed, valid
    double wake_now = 0.0;
    uint32_t ocean_seen_frame = 0;
    void fluid_update_wake(const SceneFrame& f, double now) {
        wake_head[3] = 0.0f;
        wake_now = now;
        if (wake_trail.size() && (now < wake_trail.back().t - 1.0)) { wake_trail.clear(); wake_pos.clear(); wake_owner = 0; }
        if (!water_on || water_level < 2 || !ocean_water_realm() || fluid_frame_no - ocean_seen_frame > 12) { if (wake_trail.size() && now > wake_trail.back().t + 8.0) wake_trail.clear(); return; }
        float best = 0.0f; const SceneObject* hull = nullptr; float hvx = 0, hvz = 0;
        for (const SceneObject& o : f.objects) {
            if (o.radius < 18.0f || o.radius > 70.0f || o.step < 0.0f) continue;
            auto it = wake_pos.find(o.node);
            const float x = o.world[9], z = o.world[11];
            if (it != wake_pos.end()) {
                const float dt = static_cast<float>(now - it->second[2]);
                if (dt > 1e-4f && dt < 0.5f) {
                    const float vx = (x - it->second[0]) / dt, vz = (z - it->second[1]) / dt, s = std::sqrt(vx * vx + vz * vz);
                    if (s > 1.8f && s < 60.0f && s > best) { best = s; hull = &o; hvx = vx; hvz = vz; }
                }
            }
            if (wake_pos.size() > 512) wake_pos.clear();
            wake_pos[o.node] = {x, z, static_cast<float>(now)};
        }
        if (hull) {
            const float s = std::max(best, 1e-3f), hx = hvx / s, hz = hvz / s;
            const float back = hull->radius * 0.42f;                   // the stern, behind the hull's centre
            const float px = hull->world[9] - hx * back, pz = hull->world[11] - hz * back;
            wake_head[0] = px; wake_head[1] = pz; wake_head[2] = std::min(s, 14.0f); wake_head[3] = 1.0f;
            wake_owner = hull->node;
            const bool far_enough = wake_trail.empty() || (std::hypot(px - wake_trail.back().x, pz - wake_trail.back().z) > 1.6f && now > wake_trail.back().t + 0.12);
            if (far_enough) { wake_trail.push_back({px, pz, static_cast<float>(now), std::min(s, 14.0f)}); if (wake_trail.size() > 15) wake_trail.erase(wake_trail.begin()); }
        }
        while (!wake_trail.empty() && now > wake_trail.front().t + 7.0) wake_trail.erase(wake_trail.begin());
    }
    void fluid_fill_wake(FrameCB& fc) {
        unsigned n = 0;
        if (wake_head[3] > 0.5f) { fc.wake[n][0] = wake_head[0]; fc.wake[n][1] = wake_head[1]; fc.wake[n][2] = 0.0f; fc.wake[n][3] = wake_head[2]; ++n; }
        for (size_t i = wake_trail.size(); i > 0 && n < 16; --i) {
            const WakePt& w = wake_trail[i - 1];
            const float age = static_cast<float>(wake_now - w.t);
            if (age < 0.0f) continue;
            fc.wake[n][0] = w.x; fc.wake[n][1] = w.z; fc.wake[n][2] = age; fc.wake[n][3] = w.spd; ++n;
        }
        fc.ocean[0] = n >= 2 ? static_cast<float>(n) : 0.0f;
        stats.ocean_wake_points = n >= 2 ? n : 0;
    }
    // uv velocity of a water batch's texture in the uv space of the shader (draw constant particle.xy)
    void fluid_flow(DrawCB& cb, const Tex* t0) {
        if (!t0 || !t0->valid || t0->uv_slot < 0 || t0->uv_slot >= 20) return;
        float vu = uv_vel[t0->uv_slot][0] * 256.0f, vv = uv_vel[t0->uv_slot][1] * 256.0f;
        static const float red[8] = {1, 1, 0.5f, 0.5f, 0.25f, 0.25f, 0.125f, 0.125f};
        if (t0->aspect >= 2) { if (t0->aspect & 1) vv *= red[t0->aspect]; else vu *= red[t0->aspect]; }
        cb.particle[0] = vu * cb.uvs[0]; cb.particle[1] = vv * cb.uvs[1];
    }

    // ---- classification of opaque fluid surfaces: 1 lava, 2 ice (water the game draws solid: a frozen lake). Sets the shader
    // kind (rtpad2 bits 12..13) and the material the ray tracing sees; returns the kind.
    uint32_t fluid_frame_no = 0;
    // Which opaque named water gets the ocean treatment (not drawn in the opaque pass, resolved at the end of the opaque objects with the bed
    // visible through it). GDL_SCENE_OCEAN=0 turns it off (test switch: the older solid reflection runs); otherwise every realm (a river is water too).
    bool ocean_water_realm() const {
        static const int mode = [] { const char* e = std::getenv("GDL_SCENE_OCEAN"); return e ? std::atoi(e) : 2; }();
        return mode != 0;
    }
    std::unordered_map<uint32_t, uint8_t> fluid_sticky;      // texture id -> kind once seen: animated frames (lava has 61) are not all in the pack or the hash list
    // Goo: slime and sludge surfaces the game names (own material in the shader, rtpad2 bits 18..20: 1 slime, 2 sludge / tar). No static acid, poison, blood or
    // tar surface exists in the recorded scenes (acid is GPU smoke, blood a decal): they are not named here.
    std::unordered_map<uint32_t, uint8_t> fluid_goo_names;
    uint32_t fluid_goo_kind(const GuestRam& ram, uint32_t tid) {
        if (tid == kNoTexture || !tsrc) return 0;
        auto it = fluid_goo_names.find(tid);
        if (it == fluid_goo_names.end()) {
            std::string n = audit_tex_name(ram, tid);
            for (char& ch : n) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
            uint8_t k = 0;
            if (n != "?") { if (n.find("SLIME") != std::string::npos) k = 1; else if (n.find("SLUDGE") != std::string::npos || n.find("OOZE") != std::string::npos || n.find("TARPIT") != std::string::npos) k = 2; }
            it = fluid_goo_names.emplace(tid, k).first;
        }
        return it->second;
    }
    uint32_t fluid_classify(const Tex* t0, const DrawState& ds, uint32_t tid, DrawCB& cb, float& rt_emission, bool named_lava, bool named_water, uint32_t goo = 0) {
        if (!t0 || !t0->valid || !ds.zwrite || (cb.flags & (F_SCREEN | F_PARTICLE | F_EXACT | F_HOST_GLOW | F_WATER))) return 0;
        if (goo && !named_lava && !named_water) {
            cb.rtpad[2] |= ((goo & 7u) << 18) | ((water_level & 3u) << 14);
            fluid_flow(cb, t0);
            return 0;
        }
        uint32_t kind = 0;
        if (named_lava || (t0->mat_srv && t0->mat.profile == 18) || fluid_hash::is_lava(t0->content_hash)) kind = 1;
        else if (named_water || (t0->mat_srv && t0->mat.profile == 16) || fluid_hash::is_water(t0->content_hash)) {
            // opaque water-profile textures: frozen in the ice realm; elsewhere only a texture the game names as water is water
            // (rivers, moats, murky pools); unnamed blue floors, magic and electric floors that scroll are left alone (measured: the
            // Treasury's scrolling floor is in the pack as water)
            if (fluid_realm == 9) kind = 2;
            else if (named_water) kind = 3;
        }
        if (kind) fluid_sticky[tid] = static_cast<uint8_t>(kind);
        else if (tid != kNoTexture) { auto it = fluid_sticky.find(tid); if (it != fluid_sticky.end()) kind = it->second; }
        if (!kind) return 0;
        if (kind == 3 || kind == 1 || kind == 2) fluid_flow(cb, t0);      // lava and ice move with the scroll of their texture too (lava creeps when it does not scroll)
        const bool solid_reflect = kind >= 2 && water_on && water_level >= 2;        // resolved by the water resolve pass (reflection), see flush_water
        cb.rtpad[2] |= (kind << 12) | ((water_level & 3u) << 14) | (solid_reflect ? (1u << 16) : 0u);
        if (kind == 3 && water_on && ocean_water_realm()) cb.rtpad[2] |= 1u << 17;      // ocean water: see ocean_pending in scene_renderer.cpp
        if (kind == 1) { ++stats.lava_batches; rt_emission = std::max(rt_emission, 2.0f); }   // lava: bounce light from the molten surface (ray-traced frames)
        else ++stats.ice_batches;
        // Ice and opaque water keep their material class: giving them the reflective class (7) made the ray-traced composite draw
        // black outlines where the texture is dark (measured on the ice pool, RT high); reflections come from the water resolve pass.
        return kind;
    }

    // ---- heat haze over lava: the hot air above every lava surface drawn this frame bends the picture behind it. The boxes are
    // the world bounds of the lava batches (merged, at most 8); one full-screen resolve pass at the end of the objects measures
    // the length of each pixel's view ray inside the haze volumes (shader heat_haze) and offsets the picture copy by a rising noise.
    // Lava volumes (heat haze and the light lava throws on its surroundings): world boxes fitted to the lava triangles. The triangles of every
    // lava texture of every drawn mesh are grouped in cells of 6 world units and 3 in height, each cell gets the tight bounds of its triangles, so
    // a walkway between pools carries no box; beyond 16 boxes the two nearest merge. Built before the objects are drawn (the Frame constants carry
    // them: lava_n = count, glow, haze height, 0; lava_box = lo.x, lo.z, hi.x, hi.z; lava_top = top y).
    struct FlBox { float lo[3], hi[3]; };
    FlBox fl_boxes[16];
    unsigned fl_box_n = 0;
    std::unordered_map<uint64_t, std::array<float, 6>> lava_bounds_cache;     // unused since pass 2, kept for flush on a new scene
    std::unordered_map<const Mesh*, std::vector<uint32_t>> fluid_lava_mesh;     // distinct texture ids of a mesh
    std::unordered_map<uint32_t, uint32_t> lava_checked;                        // texture id -> frame of the last negative check
    bool fluid_tid_lava(const GuestRam& ram, uint32_t tid) {
        if (tid == kNoTexture) return false;
        auto st = fluid_sticky.find(tid);
        if (st != fluid_sticky.end()) return st->second == 1;
        if (fx_kind_of(ram, tid) == kFxLava) { fluid_sticky[tid] = 1; return true; }
        auto ck = lava_checked.find(tid);
        if (ck != lava_checked.end() && fluid_frame_no - ck->second < 90) return false;
        const Tex t = texture(ram, tid);
        if (!t.valid) return false;
        lava_checked[tid] = fluid_frame_no;
        if ((t.mat_srv && t.mat.profile == 18) || fluid_hash::is_lava(t.content_hash)) { fluid_sticky[tid] = 1; return true; }
        return false;
    }
    void fluid_build_boxes(const GuestRam& ram, const SceneFrame& f, const ViewState& v) {
        static const bool haze_disabled = [] { const char* e = std::getenv("GDL_SCENE_FLUID_HAZE"); return e && e[0] == '0'; }();   // test switch
        if (!water_on || water_level < 2 || haze_disabled) return;
        struct Cell { float lo[3], hi[3]; };
        std::unordered_map<uint64_t, Cell> cells;
        for (auto index : f.draw_order) {
            const SceneObject& o = f.objects[index];
            const Mesh* mesh = geo.get(ram, o);
            if (!mesh || mesh->tris.empty() || mesh->pos.empty()) continue;
            auto mt = fluid_lava_mesh.find(mesh);
            if (mt == fluid_lava_mesh.end()) {
                if (fluid_lava_mesh.size() > 4096) fluid_lava_mesh.clear();
                std::vector<uint32_t> tids;
                for (const MeshTri& t : mesh->tris) if (t.tex != kNoTexture && std::find(tids.begin(), tids.end(), t.tex) == tids.end()) tids.push_back(t.tex);
                mt = fluid_lava_mesh.emplace(mesh, std::move(tids)).first;
            }
            std::array<uint32_t, 4> lava{};
            unsigned nl = 0;
            for (uint32_t tid : mt->second) if (nl < 4 && fluid_tid_lava(ram, tid)) lava[nl++] = tid;
            if (!nl) continue;
            const Mat34 w = mat_concat(v.cam_matrix, o.model_view);
            for (const MeshTri& t : mesh->tris) {
                bool is_lava = false;
                for (unsigned k = 0; k < nl; ++k) is_lava = is_lava || t.tex == lava[k];
                if (!is_lava) continue;
                float q[3][3];
                for (int c = 0; c < 3; ++c) {
                    const uint32_t idx = c == 0 ? t.i0 : c == 1 ? t.i1 : t.i2;
                    mat_xform(w, &mesh->pos[idx * 3], q[c]);
                }
                const float cx = (q[0][0] + q[1][0] + q[2][0]) / 3, cy = (q[0][1] + q[1][1] + q[2][1]) / 3, cz = (q[0][2] + q[1][2] + q[2][2]) / 3;
                const int64_t kx = static_cast<int64_t>(std::floor(cx / 6.0f)), kz = static_cast<int64_t>(std::floor(cz / 6.0f)), ky = static_cast<int64_t>(std::floor(cy / 3.0f));
                const uint64_t key = (static_cast<uint64_t>(kx & 0xFFFFF) << 40) | (static_cast<uint64_t>(kz & 0xFFFFF) << 20) | static_cast<uint64_t>(ky & 0xFFFFF);
                auto it = cells.find(key);
                if (it == cells.end()) it = cells.emplace(key, Cell{{1e30f, 1e30f, 1e30f}, {-1e30f, -1e30f, -1e30f}}).first;
                for (int c = 0; c < 3; ++c)
                    for (int k = 0; k < 3; ++k) { it->second.lo[k] = std::min(it->second.lo[k], q[c][k]); it->second.hi[k] = std::max(it->second.hi[k], q[c][k]); }
            }
        }
        std::vector<FlBox> boxes;
        for (auto& kv : cells) boxes.push_back(FlBox{{kv.second.lo[0], kv.second.lo[1], kv.second.lo[2]}, {kv.second.hi[0], kv.second.hi[1], kv.second.hi[2]}});
        auto gap = [](const FlBox& a, const FlBox& b) {
            const float dx = std::max({0.0f, a.lo[0] - b.hi[0], b.lo[0] - a.hi[0]}), dz = std::max({0.0f, a.lo[2] - b.hi[2], b.lo[2] - a.hi[2]});
            return std::hypot(dx, dz) + std::fabs(a.hi[1] - b.hi[1]) * 4.0f;
        };
        while (boxes.size() > 16) {
            size_t bi = 0, bj = 1;
            float best = 1e30f;
            for (size_t i = 0; i < boxes.size(); ++i)
                for (size_t j = i + 1; j < boxes.size(); ++j) { const float g = gap(boxes[i], boxes[j]); if (g < best) { best = g; bi = i; bj = j; } }
            for (int k = 0; k < 3; ++k) { boxes[bi].lo[k] = std::min(boxes[bi].lo[k], boxes[bj].lo[k]); boxes[bi].hi[k] = std::max(boxes[bi].hi[k], boxes[bj].hi[k]); }
            boxes.erase(boxes.begin() + static_cast<std::ptrdiff_t>(bj));
        }
        fl_box_n = static_cast<unsigned>(boxes.size());
        for (unsigned k = 0; k < fl_box_n; ++k) fl_boxes[k] = boxes[k];
    }
    // Colours of the sky a lake or sea reflects (horizon, zenith), for the levels whose sky is geometry (a painted ring) with a black clear colour:
    // measured from the art of each realm (the Sky realm's ring is dark teal cloud over an orange dusk band).
    static void ocean_sky_colours(int realm, float hor[3], float zen[3]) {
        static const float t[13][6] = {
            {0.30f, 0.33f, 0.36f, 0.12f, 0.16f, 0.22f},    // 0 / unknown
            {0.34f, 0.30f, 0.26f, 0.10f, 0.11f, 0.14f},    // 1 castle
            {0.62f, 0.70f, 0.80f, 0.30f, 0.42f, 0.62f},    // 2 mountain
            {0.95f, 0.85f, 0.70f, 0.55f, 0.75f, 1.00f},    // 3 desert
            {0.30f, 0.36f, 0.30f, 0.10f, 0.16f, 0.14f},    // 4 forest
            {0.34f, 0.30f, 0.26f, 0.10f, 0.11f, 0.14f},    // 5 temple
            {0.70f, 0.30f, 0.12f, 0.16f, 0.06f, 0.04f},    // 6 hell
            {0.70f, 0.72f, 0.74f, 0.32f, 0.46f, 0.68f},    // 7 town
            {0.42f, 0.36f, 0.32f, 0.16f, 0.15f, 0.16f},    // 8 battlefield
            {0.78f, 0.88f, 0.95f, 0.45f, 0.62f, 0.85f},    // 9 ice
            {0.40f, 0.30f, 0.50f, 0.14f, 0.12f, 0.26f},    // 10 dream
            {0.62f, 0.36f, 0.17f, 0.045f, 0.075f, 0.080f}, // 11 sky
            {0.10f, 0.12f, 0.20f, 0.02f, 0.03f, 0.06f}};   // 12 secret
        const float* r = t[(realm >= 0 && realm <= 12) ? realm : 0];
        for (int k = 0; k < 3; ++k) { hor[k] = r[k]; zen[k] = r[3 + k]; }
    }
    // The sun the ocean glitters with: the same as the sky option's (scene_sky.h): the azimuth of the game light, turned to come from above, with its
    // own elevation kept inside the realm's authored range (the Sky realm's dusk sun stands 38 to 60 degrees high). Needs fc.light and the world rows.
    void fluid_fill_sun(FrameCB& fc) const {
        const SkyRealm art = sky_realm(fluid_realm);
        const float ld[3] = {fc.light[0], fc.light[1], -fc.light[2]};
        const float* rows[3] = {fc.world_x, fc.world_y, fc.world_z};
        float sw[3];
        for (int r = 0; r < 3; ++r) sw[r] = rows[r][0] * ld[0] + rows[r][1] * ld[1] + rows[r][2] * ld[2];
        float n = std::sqrt(sw[0] * sw[0] + sw[1] * sw[1] + sw[2] * sw[2]);
        if (n < 0.5f) { sw[0] = 0.35f; sw[1] = 0.8f; sw[2] = 0.45f; n = std::sqrt(0.35f * 0.35f + 0.64f + 0.45f * 0.45f); }
        for (float& v : sw) v /= n;
        if (sw[1] < 0) for (float& v : sw) v = -v;
        const float deg = 3.14159265f / 180.0f;
        const float hz = std::sqrt(sw[0] * sw[0] + sw[2] * sw[2]);
        const float ax = hz > 1e-4f ? sw[0] / hz : 0.6f, az = hz > 1e-4f ? sw[2] / hz : 0.8f;
        const float elev = std::clamp(std::asin(std::clamp(sw[1], 0.0f, 1.0f)), std::max(art.elev_lo, 8.0f) * deg, art.elev_hi * deg);
        fc.ocean_sun[0] = ax * std::cos(elev); fc.ocean_sun[1] = std::sin(elev); fc.ocean_sun[2] = az * std::cos(elev);
        fc.ocean_sun[3] = std::max(art.sun, 0.35f);
    }
    void fluid_fill_frame(FrameCB& fc) {
        ocean_sky_colours(fluid_realm, fc.ocean_h, fc.ocean_z);
        fluid_fill_wake(fc);
        fc.lava_n[0] = static_cast<float>(fl_box_n);
        fc.lava_n[1] = (!rt_frame && water_level >= 2) ? 1.0f : 0.0f;         // glow thrown on the surroundings (ray-traced frames have the emission of the lava itself)
        fc.lava_n[2] = 5.0f;                                                   // height of the hot air
        for (unsigned k = 0; k < fl_box_n; ++k) {
            fc.lava_box[k][0] = fl_boxes[k].lo[0]; fc.lava_box[k][1] = fl_boxes[k].lo[2]; fc.lava_box[k][2] = fl_boxes[k].hi[0]; fc.lava_box[k][3] = fl_boxes[k].hi[2];
            fc.lava_top[k >> 2][k & 3] = fl_boxes[k].hi[1];
        }
    }
    uint32_t heat_haze_runs = 0;
    void flush_heat_haze(const D3D12_CPU_DESCRIPTOR_HANDLE* targets, const D3D12_CPU_DESCRIPTOR_HANDLE& dsv, bool fog_on) {
        if (!fl_box_n || !water_on || !pso_water_resolve) return;
        if (rt_frame && !rt_applied) return;
        ++heat_haze_runs; ++stats.haze_runs; stats.haze_boxes = fl_box_n;
        copy_destination();
        {
            D3D12_RESOURCE_BARRIER b[2] = {transition(depth.get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_RESOURCE_STATE_COPY_SOURCE),
                                           transition(water_depth.get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST)};
            cmd->ResourceBarrier(2, b);
            cmd->CopyResource(water_depth.get(), depth.get());
            std::swap(b[0].Transition.StateBefore, b[0].Transition.StateAfter);
            std::swap(b[1].Transition.StateBefore, b[1].Transition.StateAfter);
            cmd->ResourceBarrier(2, b);
        }
        const D3D12_RESOURCE_STATES readable = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        D3D12_RESOURCE_BARRIER b[3] = {transition(water_base.get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
                                       transition(water_surf.get(), D3D12_RESOURCE_STATE_RENDER_TARGET, readable),
                                       transition(water_geo.get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE)};
        cmd->ResourceBarrier(3, b);
        const D3D12_CPU_DESCRIPTOR_HANDLE c = rtv(0);
        cmd->OMSetRenderTargets(1, &c, FALSE, nullptr);
        ID3D12PipelineState* const saved_override = override_pso;
        override_pso = pso_water_resolve.get();
        {
            DrawCB cb{};
            cb.relief[0] = static_cast<float>(water_level);
            cb.relief[2] = 1.0f;                                   // heat haze mode of the resolve shader
            Tex base_tex, surf_tex;
            base_tex.valid = true; base_tex.srv = kSrvWaterBase; base_tex.mat_srv = kSrvWaterBlock;
            surf_tex.valid = true; surf_tex.srv = kSrvWaterSurf;
            DrawState state;
            state.fog = true;
            if (submit(state, cb, &base_tex, &surf_tex, false, fog_on)) {
                bound_vb = -1;
                cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
                cmd->DrawInstanced(3, 1, 0, 0);
            }
        }
        override_pso = saved_override;
        for (auto& x : b) std::swap(x.Transition.StateBefore, x.Transition.StateAfter);
        cmd->ResourceBarrier(3, b);
        cmd->OMSetRenderTargets(n_targets, targets, FALSE, &dsv);
        refraction_copy_at = ~0u;
    }

    // a texture the game itself names as water (WATER, RIVER*, LAKE*, MURKY*, *_SEA*, WHITECAPS; S1_MARSH is the marsh ground, not water): the pack and the hash
    // list know most of them, but not all (the town's WATER is in neither); cached per texture id
    std::unordered_map<uint32_t, uint8_t> fluid_water_names;
    bool fluid_named_water(const GuestRam& ram, uint32_t tid) {
        if (tid == kNoTexture || !tsrc) return false;
        auto it = fluid_water_names.find(tid);
        if (it == fluid_water_names.end()) {
            std::string n = audit_tex_name(ram, tid);
            for (char& ch : n) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
            const bool water = n != "?" && (n.find("WATER") != std::string::npos || n.find("RIVER") != std::string::npos || n.find("LAKE") != std::string::npos ||
                                            n.find("MURKY") != std::string::npos || n.find("_SEA") != std::string::npos ||
                                            n.find("WHITECAPS") != std::string::npos);
            it = fluid_water_names.emplace(tid, water ? 1 : 0).first;
        }
        return it->second != 0;
    }
