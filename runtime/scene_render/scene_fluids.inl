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
    // unwrapped scroll offset of each slot (same units as uv_vel * seconds): the exact position of the scrolling picture. A pattern advected with
    // velocity * absolute game time jumps by (velocity change) * time every time the per-frame velocity estimate wobbles (render frames and logic ticks
    // do not line up), which flickered the ice; the position itself is monotonic.
    double uv_phase[20][2] = {};
    double uv_step_time[20] = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1};      // game time of the last offset step per slot
    double uv_prev_time = -1.0;
    int fluid_realm = -1;               // realm of the frame (9 = ice): opaque water of the ice realm is frozen
    void fluid_frame_begin(const GuestRam& ram, const SceneFrame& f, const ViewState& v, int realm) {
        const FrameState& st = f.state;
        fl_box_n = 0;
        wa_box_n = 0;
        ice_pending.clear();
        ocean_pending.clear();
        ocean_bed_ready = false;
        fluid_realm = realm;
        if (!water_level && !living_fog_level()) return;
        ++fluid_frame_no;
        if (!water_level) { fluid_build_boxes(ram, f, v); return; }
        const double now = st.game_time;
        if (uv_prev_time >= 0.0 && now < uv_prev_time - 1.0) { fluid_sticky.clear(); fluid_lava_mesh.clear(); lava_bounds_cache.clear(); fluid_uv_basis_cache.clear(); }   // a new scene: forget what was learnt
        if (uv_prev_time >= 0.0 && now > uv_prev_time + 1e-4 && now < uv_prev_time + 0.5) {
            // the offsets move in steps per logic tick: a velocity taken between two render frames is 0 on frames without a tick and a multiple on
            // the others, which flipped the flow direction and speed; measure it from one step to the next instead and keep it between steps
            for (int k = 0; k < 20; ++k) {
                float d[2];
                for (int c = 0; c < 2; ++c) { d[c] = st.tex_uv_anim[k][1 + 2 * c] - uv_prev_off[k][c]; d[c] -= std::round(d[c]); }
                if (d[0] != 0.0f || d[1] != 0.0f) {
                    const double span = now - uv_step_time[k];
                    if (uv_step_time[k] >= 0.0 && span > 1e-4 && span < 0.5)
                        for (int c = 0; c < 2; ++c) uv_vel[k][c] = static_cast<float>(d[c] / span);
                    uv_step_time[k] = now;
                } else if (uv_step_time[k] >= 0.0 && now - uv_step_time[k] > 0.5) {
                    uv_vel[k][0] = uv_vel[k][1] = 0.0f;     // the scroll stopped
                }
            }
            if (!fluid_log_path.empty())
                for (int k = 0; k < 20; ++k)
                    if (uv_vel[k][0] != 0.0f || uv_vel[k][1] != 0.0f)
                        std::fprintf(stderr, "fluid flow: slot %d velocity %.4f %.4f per second (game time %.3f)\n", k, uv_vel[k][0], uv_vel[k][1], now);
        } else if (uv_prev_time >= 0.0 && now != uv_prev_time) {
            std::memset(uv_vel, 0, sizeof(uv_vel));      // a jump in time (a new scene): no velocity known
            for (double& s : uv_step_time) s = -1.0;
        }
        if (uv_prev_time >= 0.0 && now != uv_prev_time) {
            for (int k = 0; k < 20; ++k)
                for (int c = 0; c < 2; ++c) {
                    float d = st.tex_uv_anim[k][1 + 2 * c] - uv_prev_off[k][c];
                    d -= std::round(d);
                    uv_phase[k][c] += d;
                    // keep float precision over a long session: past 1024 texture repeats drop whole multiples of 256 (an integer
                    // number of repeats of the texture and of every aspect reduction, so the picture itself never jumps; only the
                    // advected noise of the surface shifts, once per several hours of an unbroken scroll)
                    if (std::fabs(uv_phase[k][c]) > 1024.0) uv_phase[k][c] = std::fmod(uv_phase[k][c], 256.0);
                }
        }
        if (now != uv_prev_time) {
            for (int k = 0; k < 20; ++k) { uv_prev_off[k][0] = st.tex_uv_anim[k][1]; uv_prev_off[k][1] = st.tex_uv_anim[k][3]; }
            uv_prev_time = now;
        }
        fluid_build_boxes(ram, f, v);
    }

    // Object-space UV tangent basis (dP/d(glide_u), dP/d(glide_v)) per (mesh, tri_tex), computed in double precision once and cached.
    // Computing the world-space flow velocity and displacement on the host avoids inverting noisy 2x2 pixel-quad ddx/ddy derivatives in the
    // pixel shader, which amplified float quantization by the growing scroll phase into horizontal scanline streaks on scrolling ice/water.
    struct FluidUvBasis { double du[3] = {}; double dv[3] = {}; bool valid = false; };
    struct FluidUvKey {
        const Mesh* mesh;
        uint32_t tex;
        bool operator==(const FluidUvKey& o) const { return mesh == o.mesh && tex == o.tex; }
    };
    struct FluidUvKeyHash {
        size_t operator()(const FluidUvKey& k) const {
            return (reinterpret_cast<uintptr_t>(k.mesh) * 1315423911ULL) ^ (static_cast<size_t>(k.tex) * 2654435761ULL);
        }
    };
    std::unordered_map<FluidUvKey, FluidUvBasis, FluidUvKeyHash> fluid_uv_basis_cache;
    const FluidUvBasis& fluid_uv_basis(const Mesh* mesh, uint32_t tri_tex) {
        static const FluidUvBasis kEmpty{};
        if (!mesh || mesh->pos.empty() || mesh->uv.empty()) return kEmpty;
        const FluidUvKey key{mesh, tri_tex};
        auto it = fluid_uv_basis_cache.find(key);
        if (it != fluid_uv_basis_cache.end()) return it->second;
        if (fluid_uv_basis_cache.size() > 4096) fluid_uv_basis_cache.clear();
        FluidUvBasis b{};
        double pu_sum[3] = {}, pv_sum[3] = {}, area_sum = 0.0;
        const size_t np = mesh->pos.size() / 3, nu = mesh->uv.size() / 2;
        for (const MeshTri& t : mesh->tris) {
            if (t.tex != tri_tex) continue;
            if (t.i0 >= np || t.i1 >= np || t.i2 >= np || t.i0 >= nu || t.i1 >= nu || t.i2 >= nu) continue;
            const float* p0 = &mesh->pos[size_t(t.i0) * 3];
            const float* p1 = &mesh->pos[size_t(t.i1) * 3];
            const float* p2 = &mesh->pos[size_t(t.i2) * 3];
            const float* u0 = &mesh->uv[size_t(t.i0) * 2];
            const float* u1 = &mesh->uv[size_t(t.i1) * 2];
            const float* u2 = &mesh->uv[size_t(t.i2) * 2];
            const double dp1[3] = {double(p1[0]) - p0[0], double(p1[1]) - p0[1], double(p1[2]) - p0[2]};
            const double dp2[3] = {double(p2[0]) - p0[0], double(p2[1]) - p0[1], double(p2[2]) - p0[2]};
            const double du1[2] = {double(u1[0]) - u0[0], double(u1[1]) - u0[1]};
            const double du2[2] = {double(u2[0]) - u0[0], double(u2[1]) - u0[1]};
            const double det = du1[0] * du2[1] - du1[1] * du2[0];
            if (std::fabs(det) < 1e-12) continue;
            const double cr[3] = {dp1[1] * dp2[2] - dp1[2] * dp2[1], dp1[2] * dp2[0] - dp1[0] * dp2[2], dp1[0] * dp2[1] - dp1[1] * dp2[0]};
            const double area = std::sqrt(cr[0] * cr[0] + cr[1] * cr[1] + cr[2] * cr[2]);
            if (area < 1e-12) continue;
            const double inv_det = area / det;
            for (int c = 0; c < 3; ++c) {
                pu_sum[c] += (du2[1] * dp1[c] - du1[1] * dp2[c]) * inv_det;
                pv_sum[c] += (du1[0] * dp2[c] - du2[0] * dp1[c]) * inv_det;
            }
            area_sum += area;
        }
        if (area_sum > 0.0) {
            for (int c = 0; c < 3; ++c) { b.du[c] = pu_sum[c] / area_sum; b.dv[c] = pv_sum[c] / area_sum; }
            b.valid = true;
        }
        return fluid_uv_basis_cache.emplace(key, b).first->second;
    }

    // world-space XZ flow velocity (particle.xy) and unwrapped world-space XZ flow displacement (particle.zw) of a scrolling fluid batch
    void fluid_flow(DrawCB& cb, const Tex* t0, const Mesh* mesh, const Mat34& world, uint32_t tri_tex) {
        cb.particle[0] = cb.particle[1] = cb.particle[2] = cb.particle[3] = 0.0f;
        if (!t0 || !t0->valid || t0->uv_slot < 0 || t0->uv_slot >= 20 || !mesh) return;
        const FluidUvBasis& b = fluid_uv_basis(mesh, tri_tex);
        if (!b.valid) return;
        double vu = double(uv_vel[t0->uv_slot][0]) * 256.0, vv = double(uv_vel[t0->uv_slot][1]) * 256.0;
        double pu = uv_phase[t0->uv_slot][0] * 256.0, pv = uv_phase[t0->uv_slot][1] * 256.0;
        static const double red[8] = {1.0, 1.0, 0.5, 0.5, 0.25, 0.25, 0.125, 0.125};
        if (t0->aspect >= 2) { if (t0->aspect & 1) { vv *= red[t0->aspect]; pv *= red[t0->aspect]; } else { vu *= red[t0->aspect]; pu *= red[t0->aspect]; } }
        const double su = std::fabs(cb.uvx[0]) > 1e-6f ? 1.0 / double(cb.uvx[0]) : 0.0;
        const double sv = std::fabs(cb.uvx[1]) > 1e-6f ? 1.0 / double(cb.uvx[1]) : 0.0;
        const double du_wx = (double(world[0]) * b.du[0] + double(world[3]) * b.du[1] + double(world[6]) * b.du[2]) * su;
        const double du_wz = (double(world[2]) * b.du[0] + double(world[5]) * b.du[1] + double(world[8]) * b.du[2]) * su;
        const double dv_wx = (double(world[0]) * b.dv[0] + double(world[3]) * b.dv[1] + double(world[6]) * b.dv[2]) * sv;
        const double dv_wz = (double(world[2]) * b.dv[0] + double(world[5]) * b.dv[1] + double(world[8]) * b.dv[2]) * sv;
        cb.particle[0] = static_cast<float>(-(du_wx * vu + dv_wx * vv));
        cb.particle[1] = static_cast<float>(-(du_wz * vu + dv_wz * vv));
        cb.particle[2] = static_cast<float>(-(du_wx * pu + dv_wx * pv));
        cb.particle[3] = static_cast<float>(-(du_wz * pu + dv_wz * pv));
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
    // Goo: sludge / tar surfaces the game names (own material in the shader, rtpad2 bits 18..20: 2 sludge / tar; slime is not shaded). No static acid, poison, blood or
    // tar surface exists in the recorded scenes (acid is GPU smoke, blood a decal): they are not named here.
    std::unordered_map<uint32_t, uint8_t> fluid_goo_names;
    uint32_t fluid_goo_kind(const GuestRam& ram, uint32_t tid) {
        if (tid == kNoTexture || !tsrc) return 0;
        auto it = fluid_goo_names.find(tid);
        if (it == fluid_goo_names.end()) {
            std::string n = audit_tex_name(ram, tid);
            for (char& ch : n) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
            uint8_t k = 0;
            // slime is not shaded (its swell pattern jumped; removed at the user's request, 2026-11-30): the arcade texture stays
            if (n != "?") { if (n.find("SLUDGE") != std::string::npos || n.find("OOZE") != std::string::npos || n.find("TARPIT") != std::string::npos) k = 2; }
            it = fluid_goo_names.emplace(tid, k).first;
        }
        return it->second;
    }
    // [art-surfaces] A texture the game names as water is a lake, river or moat only where it lies level. The same art on a steep face
    // (town-g5's ghost gates are WATER quads stood upright, lit green by their light map) became an ocean surface reflecting the town's
    // sky: white-blue panels instead of green glowing gates. Area-weighted mean of |cos tilt| over the mesh's triangles with this texture
    // (either winding); level = within about 37 degrees of horizontal (>= 0.8). World y is the vertical axis (as fluid_build_boxes).
    static bool fluid_level_surface(const Mesh& mesh, const Mat34& world, uint32_t tid) {
        double up = 0.0, area = 0.0;
        for (const MeshTri& t : mesh.tris) {
            if (t.tex != tid) continue;
            float q[3][3];
            for (int c = 0; c < 3; ++c) mat_xform(world, &mesh.pos[(c == 0 ? t.i0 : c == 1 ? t.i1 : t.i2) * 3], q[c]);
            const double a[3] = {q[1][0] - q[0][0], q[1][1] - q[0][1], q[1][2] - q[0][2]}, b[3] = {q[2][0] - q[0][0], q[2][1] - q[0][1], q[2][2] - q[0][2]};
            const double cr[3] = {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
            up += std::fabs(cr[1]);
            area += std::sqrt(cr[0] * cr[0] + cr[1] * cr[1] + cr[2] * cr[2]);
        }
        return area <= 0.0 || up >= 0.8 * area;   // no triangle found (should not happen): keep the old rule
    }
    // the batch would be named (or remembered) water but stands steep: fluid_classify leaves it to the arcade drawing
    bool fluid_steep_water(const GuestRam& ram, const Mesh* g, const Mat34& world, uint32_t tid, uint32_t tri_tex) {
        if (!g || tid == kNoTexture) return false;
        bool water = fluid_named_water(ram, tid);
        if (!water) { auto it = fluid_sticky.find(tid); water = it != fluid_sticky.end() && it->second == 3; }
        return water && !fluid_level_surface(*g, world, tri_tex);
    }
    uint32_t fluid_classify(const Tex* t0, const DrawState& ds, uint32_t tid, DrawCB& cb, float& rt_emission, bool named_lava, bool named_water, uint32_t goo,
                            bool level, const Mesh* mesh, const Mat34& world, uint32_t tri_tex) {
        if (!t0 || !t0->valid || !ds.zwrite || (cb.flags & (F_SCREEN | F_PARTICLE | F_EXACT | F_HOST_GLOW | F_WATER))) return 0;
        if (goo && !named_lava && !named_water) {
            cb.rtpad[2] |= ((goo & 7u) << 18) | ((water_level & 3u) << 14);
            fluid_flow(cb, t0, mesh, world, tri_tex);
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
        if (kind == 3 && !level) return 0;      // [art-surfaces] named water on a steep face: not a body of water (fluid_level_surface)
        if (!kind) return 0;
        if (kind == 3 || kind == 1 || kind == 2) fluid_flow(cb, t0, mesh, world, tri_tex);      // lava and ice move with the scroll of their texture too (lava creeps when it does not scroll)
        const bool solid_reflect = kind >= 2 && water_on && water_level >= 2;        // resolved by the water resolve pass (reflection), see flush_water
        cb.rtpad[2] |= (kind << 12) | ((water_level & 3u) << 14) | (solid_reflect ? (1u << 16) : 0u);
        if (kind == 3 && water_on && ocean_water_realm()) cb.rtpad[2] |= 1u << 17;      // ocean water: see ocean_pending in scene_renderer.cpp
        if (kind == 1) { ++stats.lava_batches; rt_emission = std::max(rt_emission, 2.0f); }   // lava: bounce light from the molten surface (ray-traced frames)
        else ++stats.ice_batches;
        // Ice and opaque water keep their material class: giving them the reflective class (7) made the ray-traced composite draw
        // black outlines where the texture is dark (measured on the ice pool, RT high); reflections come from the water resolve pass.
        return kind;
    }

    // Lava volumes (the light lava throws on its surroundings): world boxes fitted to the lava triangles. The triangles of every
    // lava texture of every drawn mesh are grouped in cells of 6 world units and 3 in height, each cell gets the tight bounds of its triangles, so
    // a walkway between pools carries no box; beyond 16 boxes the two nearest merge. Built before the objects are drawn (the Frame constants carry
    // them: lava_n = count, glow, 0, 0; lava_box = lo.x, lo.z, hi.x, hi.z; lava_top = top y).
    struct FlBox { float lo[3], hi[3]; };
    FlBox fl_boxes[16];
    unsigned fl_box_n = 0;
    FlBox wa_boxes[8];
    unsigned wa_box_n = 0;
    std::unordered_map<uint32_t, uint32_t> water_checked;
    struct MergeMemo { unsigned cap = 0; std::vector<FlBox> in, out; };     // fluid_build_boxes: last merge inputs and results
    MergeMemo merge_memo[4];
    unsigned merge_memo_next = 0;
    bool fluid_tid_water(const GuestRam& ram, uint32_t tid) {
        if (tid == kNoTexture || fluid_realm == 9) return false;
        auto st = fluid_sticky.find(tid);
        if (st != fluid_sticky.end()) return st->second == 3;
        if (fluid_named_water(ram, tid)) { fluid_sticky[tid] = 3; return true; }
        auto ck = water_checked.find(tid);
        if (ck != water_checked.end() && fluid_frame_no - ck->second < 90) return false;
        const Tex t = texture(ram, tid);
        if (!t.valid) return false;
        water_checked[tid] = fluid_frame_no;
        if ((t.mat_srv && t.mat.profile == 16) || fluid_hash::is_water(t.content_hash)) { fluid_sticky[tid] = 3; return true; }
        return false;
    }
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
        const bool want_boxes = (water_on && water_level >= 2);
        const bool want_water_fog = living_fog_level() > 0;
        if (!want_boxes && !want_water_fog) return;
        struct Cell { float lo[3], hi[3]; };
        std::unordered_map<uint64_t, Cell> cells, wcells;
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
            std::array<uint32_t, 4> lava{}, water{};
            unsigned nl = 0, nw = 0;
            for (uint32_t tid : mt->second) {
                if (nl < 4 && fluid_tid_lava(ram, tid)) lava[nl++] = tid;
                else if (nw < 4 && fluid_tid_water(ram, tid)) water[nw++] = tid;
            }
            if (!nl && !nw) continue;
            const Mat34 w = mat_concat(v.cam_matrix, o.model_view);
            for (const MeshTri& t : mesh->tris) {
                bool is_lava = false, is_water = false;
                for (unsigned k = 0; k < nl; ++k) is_lava = is_lava || t.tex == lava[k];
                if (!is_lava) for (unsigned k = 0; k < nw; ++k) is_water = is_water || t.tex == water[k];
                if (!is_lava && !is_water) continue;
                float q[3][3];
                if (static_cast<size_t>(std::max({t.i0, t.i1, t.i2})) * 3 + 2 >= mesh->pos.size()) continue;
                for (int c = 0; c < 3; ++c) {
                    const uint32_t idx = c == 0 ? t.i0 : c == 1 ? t.i1 : t.i2;
                    mat_xform(w, &mesh->pos[idx * 3], q[c]);
                }
                if (is_water) {
                    // Skip steep decorative waterfalls/gates for horizontal caustic pools
                    const float ax = q[1][0] - q[0][0], ay = q[1][1] - q[0][1], az = q[1][2] - q[0][2];
                    const float bx = q[2][0] - q[0][0], by = q[2][1] - q[0][1], bz = q[2][2] - q[0][2];
                    const float cx_n = ay * bz - az * by, cy_n = az * bx - ax * bz, cz_n = ax * by - ay * bx;
                    const float a2 = cx_n * cx_n + cy_n * cy_n + cz_n * cz_n;
                    if (a2 > 1e-8f && cy_n * cy_n < 0.55f * a2) continue;
                }
                const float cx = (q[0][0] + q[1][0] + q[2][0]) / 3, cy = (q[0][1] + q[1][1] + q[2][1]) / 3, cz = (q[0][2] + q[1][2] + q[2][2]) / 3;
                const float cell_xz = is_water ? 10.0f : 6.0f;
                const int64_t kx = static_cast<int64_t>(std::floor(cx / cell_xz)), kz = static_cast<int64_t>(std::floor(cz / cell_xz)), ky = static_cast<int64_t>(std::floor(cy / 3.0f));
                const uint64_t key = (static_cast<uint64_t>(kx & 0xFFFFF) << 40) | (static_cast<uint64_t>(kz & 0xFFFFF) << 20) | static_cast<uint64_t>(ky & 0xFFFFF);
                auto& cmap = is_water ? wcells : cells;
                auto it = cmap.find(key);
                if (it == cmap.end()) it = cmap.emplace(key, Cell{{1e30f, 1e30f, 1e30f}, {-1e30f, -1e30f, -1e30f}}).first;
                for (int c = 0; c < 3; ++c)
                    for (int k = 0; k < 3; ++k) { it->second.lo[k] = std::min(it->second.lo[k], q[c][k]); it->second.hi[k] = std::max(it->second.hi[k], q[c][k]); }
            }
        }
        auto merge_boxes = [this](std::unordered_map<uint64_t, Cell>& cmap, FlBox* dst, unsigned cap) -> unsigned {
            std::vector<FlBox> boxes;
            boxes.reserve(cmap.size());
            for (auto& kv : cmap) boxes.push_back(FlBox{{kv.second.lo[0], kv.second.lo[1], kv.second.lo[2]}, {kv.second.hi[0], kv.second.hi[1], kv.second.hi[2]}});
            // The merge below is O(n^3) in the cells over the cap. A static pool gives the same cells (same order) every frame, so the
            // result of the last few inputs is kept and reused when the input matches bit for bit (result-identical).
            MergeMemo* memo = nullptr;
            if (boxes.size() > cap) {
                for (MergeMemo& m : merge_memo)
                    if (m.cap == cap && m.in.size() == boxes.size() && std::memcmp(m.in.data(), boxes.data(), boxes.size() * sizeof(FlBox)) == 0) {
                        for (unsigned k = 0; k < m.out.size(); ++k) dst[k] = m.out[k];
                        return static_cast<unsigned>(m.out.size());
                    }
                memo = &merge_memo[merge_memo_next++ % 4];
                memo->cap = cap; memo->in = boxes;
            }
            auto gap = [](const FlBox& a, const FlBox& b) {
                const float dx = std::max({0.0f, a.lo[0] - b.hi[0], b.lo[0] - a.hi[0]}), dz = std::max({0.0f, a.lo[2] - b.hi[2], b.lo[2] - a.hi[2]});
                return std::hypot(dx, dz) + std::fabs(a.hi[1] - b.hi[1]) * 4.0f;
            };
            while (boxes.size() > cap) {
                size_t bi = 0, bj = 1;
                float best = 1e30f;
                for (size_t i = 0; i < boxes.size(); ++i)
                    for (size_t j = i + 1; j < boxes.size(); ++j) { const float g = gap(boxes[i], boxes[j]); if (g < best) { best = g; bi = i; bj = j; } }
                for (int k = 0; k < 3; ++k) { boxes[bi].lo[k] = std::min(boxes[bi].lo[k], boxes[bj].lo[k]); boxes[bi].hi[k] = std::max(boxes[bi].hi[k], boxes[bj].hi[k]); }
                boxes.erase(boxes.begin() + static_cast<std::ptrdiff_t>(bj));
            }
            for (unsigned k = 0; k < boxes.size(); ++k) dst[k] = boxes[k];
            if (memo) memo->out = boxes;
            return static_cast<unsigned>(boxes.size());
        };
        fl_box_n = merge_boxes(cells, fl_boxes, 16);
        wa_box_n = merge_boxes(wcells, wa_boxes, 8);
        {   // footsteps (runtime/surface_hints.h): the sound engine plays water steps inside these boxes
            gdl::surface_hints::Box hb[8];
            for (unsigned k = 0; k < wa_box_n; ++k) for (int c = 0; c < 3; ++c) { hb[k].lo[c] = wa_boxes[k].lo[c]; hb[k].hi[c] = wa_boxes[k].hi[c]; }
            gdl::surface_hints::publish_water(ram.u32(0x8021CBE8u), hb, wa_box_n);
        }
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
        // clear pools: the desert's ocean water lies over a lit floor about 26 units down that the arcade's own translucent edge strip shows plainly;
        // the resolve keeps that floor visible (no deep-bed fade, light absorption, no contact foam against the edge strip) so the two match
        fc.ocean_h[3] = fluid_realm == 3 ? 1.0f : 0.0f;
        fc.lava_n[0] = static_cast<float>(fl_box_n);
        fc.lava_n[1] = (!rt_frame && water_level >= 2) ? 1.0f : 0.0f;         // glow thrown on the surroundings (ray-traced frames have the emission of the lava itself)
        fc.lava_n[2] = (rt_frame && water_level >= 2) ? 1.0f : 0.0f;          // animated molten caustic ripples on nearby cavern walls & bosses even on RT frames
        for (unsigned k = 0; k < fl_box_n; ++k) {
            fc.lava_box[k][0] = fl_boxes[k].lo[0]; fc.lava_box[k][1] = fl_boxes[k].lo[2]; fc.lava_box[k][2] = fl_boxes[k].hi[0]; fc.lava_box[k][3] = fl_boxes[k].hi[2];
            fc.lava_top[k >> 2][k & 3] = fl_boxes[k].hi[1];
        }
        fc.water_n[0] = static_cast<float>(wa_box_n);
        fc.water_n[1] = water_level >= 2 ? (water_level >= 3 ? 1.0f : 0.72f) : 0.0f;
        fc.water_n[2] = static_cast<float>(fluid_realm);
        fc.water_n[3] = 0.0f;
        for (unsigned k = 0; k < wa_box_n; ++k) {
            fc.water_box[k][0] = wa_boxes[k].lo[0]; fc.water_box[k][1] = wa_boxes[k].lo[2]; fc.water_box[k][2] = wa_boxes[k].hi[0]; fc.water_box[k][3] = wa_boxes[k].hi[2];
            fc.water_top[k >> 2][k & 3] = wa_boxes[k].hi[1];
        }
    }
    // a texture the game itself names as water (WATER, RIVER*, LAKE*, MURKY*, *_SEA*, WHITECAPS; S1_MARSH is the marsh ground, not water): the pack and the hash
    // list know most of them, but not all (the town's WATER is in neither); cached per texture id
    std::unordered_map<uint32_t, uint8_t> fluid_water_names;
    // the texture flush (a new level): every per-texture-id verdict above belongs to the textures that are going
    void fluid_forget_textures() {
        fluid_water_names.clear(); fluid_goo_names.clear(); fluid_sticky.clear(); lava_checked.clear(); water_checked.clear();
        fluid_lava_mesh.clear();     // keyed by Mesh*: flush_caches frees the meshes right after (geo.clear()), an address can be reused by another mesh
        fluid_uv_basis_cache.clear();
    }
    bool fluid_named_water(const GuestRam& ram, uint32_t tid) {
        if (tid == kNoTexture || !tsrc) return false;
        auto it = fluid_water_names.find(tid);
        if (it == fluid_water_names.end()) {
            std::string n = audit_tex_name(ram, tid);
            for (char& ch : n) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
            const bool water = n != "?" && (n.find("WATER") != std::string::npos || n.find("RIVER") != std::string::npos || n.find("LAKE") != std::string::npos ||
                                            n.find("MURKY") != std::string::npos || n.find("_SEA") != std::string::npos ||
                                            n.find("WHITECAPS") != std::string::npos);
            if (audit_name_unknown) return false;        // the slot's names are not readable yet: ask again later, do not keep "not water"
            it = fluid_water_names.emplace(tid, water ? 1 : 0).first;
        }
        return it->second != 0;
    }
