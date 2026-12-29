// Member definitions of SceneRenderer::Impl: the world's sound sources for the sound engine (runtime/world_sound_hints.h,
// docs/audio/WORLD_SOUNDS.md). CPU only, no GPU work: every 4th frame the drawn objects are classified from what the
// renderer already knows (texture names, its lava and water tests, the gore tracker's monster generators) and merged into
// a per-level registry that the sound engine reads. Objects that move are tracked by node and published as dynamic
// sources (moving platforms, boats); the floor round the heroes gives the open edge of a sky deck (wind exposure).
// GDL_WORLD_SOUND_DUMP=FILE rewrites FILE with the registry on every publish; GDL_WORLD_SOUND_NAMES=FILE appends
// "level model index mesh_type kind name" once per texture model and level (tools/audio/world/survey.py reads both).

    struct WsCluster { uint8_t kind; float lo[3], hi[3]; };
    struct WsMesh { std::vector<WsCluster> clusters; std::vector<std::array<float, 9>> floor; bool lightmapped = false, partial = false; };   // partial: some names were not readable yet
    std::unordered_map<const Mesh*, WsMesh> ws_mesh;                 // per mesh: classified clusters (object space)
    std::unordered_map<uint32_t, uint8_t> ws_tex;                    // texture id -> kind (Kind), learnt once per level
    struct WsTrack { float pos[3]; double t = -1, first = -1, still_t = -1; float vel[3] = {}; float speed = 0; float moved = 0; bool dynamic = false; uint16_t id = 0; };
    std::unordered_map<uint32_t, WsTrack> ws_tracks;                 // node -> motion of a classified or large object
    std::unordered_map<uint64_t, uint8_t> ws_done;                   // (node, lodrec) whose static clusters are in the registry
    std::vector<gdl::world_sound::Source> ws_reg;                    // static sources of the level
    std::vector<gdl::world_sound::Source> ws_dyn;                    // dynamic sources of the last scan
    std::vector<gdl::world_sound::Source> ws_dyn_scratch, ws_all_scratch;
    std::unordered_set<uint16_t> ws_live_gens;                       // registry ids of generators the gore tracker has seen alive
    uint32_t ws_level = 0xFFFFFFFFu, ws_frame = 0;
    uint64_t ws_last_serial = ~0ull;
    uint16_t ws_next_id = 1;
    bool ws_dirty = false;
    std::unordered_map<uint32_t, uint8_t> ws_logged_models;

    void ws_forget() { ws_mesh.clear(); ws_tex.clear(); ws_done.clear(); ws_logged_models.clear(); ws_last_serial = ~0ull; }

    uint8_t ws_tex_kind(const GuestRam& ram, uint32_t tid, int8_t mesh_type) {
        using namespace gdl::world_sound;
        audit_name_unknown = false;                                   // the answers below that skip audit_tex_name are known
        if (tid == kNoTexture) return kNone;
        if (auto it = ws_tex.find(tid); it != ws_tex.end()) return it->second;
        std::string name = audit_tex_name(ram, tid);
        if (audit_name_unknown) return kNone;                         // names not readable yet: ask again later
        uint8_t kind = name != "?" ? kind_of_texture(name) : kNone;
        // the renderer's own fluid tests (names, material profile, content hash) find lava and water the names miss
        const bool named_water = kind == kPool;
        if (kind == kNone || kind == kPool) {
            if (fluid_tid_lava(ram, tid)) kind = kLava;
            else if (fluid_realm == 9) {                               // the ice realm draws its water solid: frozen
                const Tex t = texture(ram, tid);
                if (t.valid && fluid_hash::is_water(t.content_hash)) kind = kIce;
            } else if (fluid_tid_water(ram, tid) || kind == kPool) {
                const Tex t = texture(ram, tid);
                const bool green = t.valid && t.avg[1] > t.avg[0] * 1.10f && t.avg[1] > t.avg[2] * 1.05f;
                kind = green && !named_water ? kSwamp : kPool;    // a named moat or pool stays water even when murky
            }
        }
        ws_tex.emplace(tid, kind);
        static const std::string log_path = [] { const char* e = std::getenv("GDL_WORLD_SOUND_NAMES"); return e ? std::string(e) : std::string(); }();
        if (!log_path.empty() && ws_logged_models.emplace(tid >> 16, 1).second && tsrc) {
            if (FILE* log = std::fopen(log_path.c_str(), "ab")) {
                const auto names = tsrc->texture_names(ram, tid >> 16);
                for (size_t i = 0; i < names.size(); ++i)
                    std::fprintf(log, "%04x %u %zu %d %s %s\n", ram.u32(0x8021CBE8u) & 0xFFFFu, tid >> 16, i, int(mesh_type),
                                 kind_name(kind_of_texture(names[i])), names[i].c_str());
                std::fclose(log);
            }
        }
        return kind;
    }

    // Object-space clusters of a mesh: the triangles of each sound kind grouped in 8-unit cells (water that stands steep is a
    // waterfall), plus the near-horizontal triangles (the floor the wind-exposure test looks for).
    const WsMesh& ws_mesh_of(const GuestRam& ram, const Mesh& mesh, int8_t mesh_type) {
        using namespace gdl::world_sound;
        if (auto it = ws_mesh.find(&mesh); it != ws_mesh.end()) return it->second;
        if (ws_mesh.size() > 8192) ws_mesh.clear();
        WsMesh m;
        std::unordered_map<uint64_t, size_t> cells;
        bool unknown = false;
        for (const MeshTri& t : mesh.tris) {
            if (std::max({t.i0, t.i1, t.i2}) * 3u + 2u >= mesh.pos.size()) continue;
            const float* p[3] = {&mesh.pos[t.i0 * 3u], &mesh.pos[t.i1 * 3u], &mesh.pos[t.i2 * 3u]};
            const float ax = p[1][0] - p[0][0], ay = p[1][1] - p[0][1], az = p[1][2] - p[0][2];
            const float bx = p[2][0] - p[0][0], by = p[2][1] - p[0][1], bz = p[2][2] - p[0][2];
            const float nx = ay * bz - az * by, ny = az * bx - ax * bz, nz = ax * by - ay * bx;
            const float n2 = nx * nx + ny * ny + nz * nz;
            if (t.lightmap >= 0) m.lightmapped = true;
            if (n2 > 1e-8f && ny * ny > 0.75f * n2 && m.floor.size() < 20000)
                m.floor.push_back({p[0][0], p[0][1], p[0][2], p[1][0], p[1][1], p[1][2], p[2][0], p[2][1], p[2][2]});
            uint8_t kind = ws_tex_kind(ram, t.tex, mesh_type);
            if (audit_name_unknown) unknown = true;
            if (kind == kNone) continue;
            if ((kind == kPool || kind == kRiver || kind == kSea) && n2 > 1e-8f && ny * ny < 0.30f * n2) kind = kWaterfall;
            const float c[3] = {(p[0][0] + p[1][0] + p[2][0]) / 3, (p[0][1] + p[1][1] + p[2][1]) / 3, (p[0][2] + p[1][2] + p[2][2]) / 3};
            const uint64_t key = (uint64_t(kind) << 56) ^ (uint64_t(uint32_t(int32_t(std::floor(c[0] / 8.0f))) & 0xFFFFFu) << 36) ^
                                 (uint64_t(uint32_t(int32_t(std::floor(c[1] / 8.0f))) & 0xFFFFu) << 20) ^ (uint64_t(uint32_t(int32_t(std::floor(c[2] / 8.0f))) & 0xFFFFFu));
            auto [it, added] = cells.try_emplace(key, m.clusters.size());
            if (added) m.clusters.push_back({kind, {1e30f, 1e30f, 1e30f}, {-1e30f, -1e30f, -1e30f}});
            WsCluster& cl = m.clusters[it->second];
            for (int v = 0; v < 3; ++v) for (int k = 0; k < 3; ++k) { cl.lo[k] = std::min(cl.lo[k], p[v][k]); cl.hi[k] = std::max(cl.hi[k], p[v][k]); }
        }
        if (unknown) { static WsMesh none; m.partial = true; none = std::move(m); return none; }   // names not ready: classify again next time
        return ws_mesh.emplace(&mesh, std::move(m)).first->second;
    }

    static void ws_box_world(const Mat34& w, const float lo[3], const float hi[3], float out_lo[3], float out_hi[3]) {
        for (int k = 0; k < 3; ++k) { out_lo[k] = 1e30f; out_hi[k] = -1e30f; }
        for (int c = 0; c < 8; ++c) {
            const float p[3] = {(c & 1) ? hi[0] : lo[0], (c & 2) ? hi[1] : lo[1], (c & 4) ? hi[2] : lo[2]};
            float q[3];
            mat_xform(w, p, q);
            for (int k = 0; k < 3; ++k) { out_lo[k] = std::min(out_lo[k], q[k]); out_hi[k] = std::max(out_hi[k], q[k]); }
        }
    }

    // A static source joins the registry: merged into a source of its kind it touches (up to a size per kind), else new.
    void ws_add_static(uint8_t kind, const float lo[3], const float hi[3]) {
        using namespace gdl::world_sound;
        const bool wide = kind == kLava || kind == kPool || kind == kRiver || kind == kSwamp || kind == kSea || kind == kIce || kind == kWaterfall;
        const float limit = wide ? 48.0f : 6.0f, touch = wide ? 2.0f : 1.0f;
        for (auto& s : ws_reg) {
            if (s.kind != kind) continue;
            bool touching = true;
            float ulo[3], uhi[3];
            for (int k = 0; k < 3; ++k) {
                if (lo[k] > s.hi[k] + touch || hi[k] < s.lo[k] - touch) touching = false;
                ulo[k] = std::min(lo[k], s.lo[k]); uhi[k] = std::max(hi[k], s.hi[k]);
            }
            if (!touching) continue;
            bool inside = true;
            for (int k = 0; k < 3; ++k) inside = inside && lo[k] >= s.lo[k] && hi[k] <= s.hi[k];
            if (inside) return;
            // boxes that mostly overlap (the same surface seen through another mesh or level of detail) always merge
            const float ix = std::min(hi[0], s.hi[0]) - std::max(lo[0], s.lo[0]), iz = std::min(hi[2], s.hi[2]) - std::max(lo[2], s.lo[2]);
            const float a_new = std::max(hi[0] - lo[0], 0.5f) * std::max(hi[2] - lo[2], 0.5f), a_old = std::max(s.hi[0] - s.lo[0], 0.5f) * std::max(s.hi[2] - s.lo[2], 0.5f);
            const bool same = ix > 0 && iz > 0 && ix * iz > 0.5f * std::min(a_new, a_old);
            if (!same && (uhi[0] - ulo[0] > limit || uhi[2] - ulo[2] > limit)) continue;
            for (int k = 0; k < 3; ++k) { s.lo[k] = ulo[k]; s.hi[k] = uhi[k]; }
            ws_dirty = true;
            return;
        }
        if (ws_reg.size() >= kMaxSources - 24) return;                // room kept for the dynamic sources
        Source s;
        s.kind = kind;
        s.id = ws_next_id++;
        for (int k = 0; k < 3; ++k) { s.lo[k] = lo[k]; s.hi[k] = hi[k]; }
        ws_reg.push_back(s);
        ws_dirty = true;
    }

    // True when a point lies over a known water surface of the level (within its x/z extent, 4 units of its top).
    bool ws_on_water(const float p[3], float r) const {
        using namespace gdl::world_sound;
        for (const auto& s : ws_reg) {
            if (s.kind != kPool && s.kind != kRiver && s.kind != kSea && s.kind != kSwamp) continue;
            if (p[0] < s.lo[0] - r || p[0] > s.hi[0] + r || p[2] < s.lo[2] - r || p[2] > s.hi[2] + r) continue;
            if (std::fabs(p[1] - s.hi[1]) < 4.0f + 0.5f * r) return true;
        }
        return false;
    }
    // Wind exposure: near-horizontal floor round each group of heroes (this frame's drawn world, 2-unit cells over 48 x 48
    // units); the nearest open edge in 16 directions out to 14 units becomes a dynamic windedge source, speed = exposure
    // 0..1. Returns the number of sources (the sound engine plays the one nearest to each player who listens).
    unsigned ws_wind_edges(const GuestRam& ram, const SceneFrame& f, gdl::world_sound::Source (&out)[4]) {
        float at[4][3], place[4][3]; unsigned n = 0;
        if (!f.heroes_valid) return 0;
        for (int p = 0; p < 4; ++p) if (f.heroes[p].present && std::isfinite(f.heroes[p].feet[0] + f.heroes[p].feet[1] + f.heroes[p].feet[2])) { for (int k = 0; k < 3; ++k) at[n][k] = f.heroes[p].feet[k]; ++n; }
        const unsigned places = gdl::world_sound::group_places(at, n, 8.0f, place);
        if (!places) return 0;
        constexpr int G = 24; constexpr float S = 2.0f;
        std::array<std::array<uint8_t, G * G>, 4> grids{};
        for (auto index : f.draw_order) {
            const SceneObject& o = f.objects[index];
            if (o.in_alpha_subtree || o.mesh_type == 9) continue;
            unsigned near_places = 0;
            for (unsigned g = 0; g < places; ++g)
                if (!(std::fabs(o.world[9] - place[g][0]) > o.radius + 30.0f || std::fabs(o.world[11] - place[g][2]) > o.radius + 30.0f)) near_places |= 1u << g;
            if (!near_places) continue;
            const Mesh* mesh = geo.get(ram, o);
            if (!mesh) continue;
            const WsMesh& wm = ws_mesh_of(ram, *mesh, o.mesh_type);
            for (const auto& tr : wm.floor) {
                float q[3][3];
                for (int v = 0; v < 3; ++v) mat_xform(o.world, &tr[size_t(v) * 3], q[v]);
                const float ty = (q[0][1] + q[1][1] + q[2][1]) / 3;
                for (unsigned g = 0; g < places; ++g) {
                    if (!(near_places >> g & 1u)) continue;
                    const float* c = place[g];
                    if (ty < c[1] - 6.0f || ty > c[1] + 2.5f) continue;
                    auto& grid = grids[g];
                    const float x0 = c[0] - G * S * 0.5f, z0 = c[2] - G * S * 0.5f;
                    const float mnx = std::min({q[0][0], q[1][0], q[2][0]}), mxx = std::max({q[0][0], q[1][0], q[2][0]});
                    const float mnz = std::min({q[0][2], q[1][2], q[2][2]}), mxz = std::max({q[0][2], q[1][2], q[2][2]});
                    const int i0 = std::max(0, int(std::floor((mnx - x0) / S))), i1 = std::min(G - 1, int(std::floor((mxx - x0) / S)));
                    const int j0 = std::max(0, int(std::floor((mnz - z0) / S))), j1 = std::min(G - 1, int(std::floor((mxz - z0) / S)));
                    for (int j = j0; j <= j1; ++j)
                        for (int i = i0; i <= i1; ++i) {
                            const float px = x0 + (float(i) + 0.5f) * S, pz = z0 + (float(j) + 0.5f) * S;
                            const float d0 = (q[1][0] - q[0][0]) * (pz - q[0][2]) - (q[1][2] - q[0][2]) * (px - q[0][0]);
                            const float d1 = (q[2][0] - q[1][0]) * (pz - q[1][2]) - (q[2][2] - q[1][2]) * (px - q[1][0]);
                            const float d2 = (q[0][0] - q[2][0]) * (pz - q[2][2]) - (q[0][2] - q[2][2]) * (px - q[2][0]);
                            if ((d0 >= 0 && d1 >= 0 && d2 >= 0) || (d0 <= 0 && d1 <= 0 && d2 <= 0)) grid[size_t(j * G + i)] = 1;
                        }
                }
            }
        }
        unsigned found = 0;
        for (unsigned g = 0; g < places; ++g) if (ws_open_edge(grids[g], place[g], uint16_t(0xFFFFu - g), out[found])) ++found;
        return found;
    }
    // The nearest cell without floor round c in a 24 x 24 grid of 2-unit cells centred on c.
    static bool ws_open_edge(const std::array<uint8_t, 24 * 24>& grid, const float c[3], uint16_t id, gdl::world_sound::Source& out) {
        constexpr int G = 24; constexpr float S = 2.0f;
        const float x0 = c[0] - G * S * 0.5f, z0 = c[2] - G * S * 0.5f;
        float best = 1e9f, bx = 0, bz = 0;
        for (int d = 0; d < 16; ++d) {
            const float a = float(d) * 0.3926991f, dx = std::cos(a), dz = std::sin(a);
            for (float r = 2.0f; r <= 14.0f; r += 1.0f) {
                const int i = int(std::floor((c[0] + dx * r - x0) / S)), j = int(std::floor((c[2] + dz * r - z0) / S));
                if (i < 0 || j < 0 || i >= G || j >= G) break;
                if (!grid[size_t(j * G + i)]) { if (r < best) { best = r; bx = dx; bz = dz; } break; }
            }
        }
        if (best > 14.0f) return false;
        out = {};
        out.kind = gdl::world_sound::kWindEdge;
        out.flags = gdl::world_sound::kDynamic;
        out.id = id;
        const float p[3] = {c[0] + bx * best, c[1], c[2] + bz * best};
        for (int k = 0; k < 3; ++k) { out.lo[k] = p[k]; out.hi[k] = p[k]; }
        out.lo[1] = c[1] - 8.0f;                                       // the drop below the edge
        out.speed = std::clamp(1.0f - (best - 2.0f) / 12.0f, 0.0f, 1.0f);
        return true;
    }

    void world_sound_scan(const GuestRam& ram, const SceneFrame& f) {
        using namespace gdl::world_sound;
        const uint32_t level = ram.u32(0x8021CBE8u);
        if (level != ws_level) {
            ws_level = level; ws_reg.clear(); ws_live_gens.clear(); ws_dyn.clear(); ws_tracks.clear(); ws_done.clear(); ws_next_id = 1; ws_dirty = true; ws_last_serial = ~0ull;
        }
        if (f.serial == ws_last_serial) return;
        ws_last_serial = f.serial;
        if ((ws_frame++ & 3u) != 0) return;
        const double now = f.state.game_time;
        auto& dyn = ws_dyn_scratch;
        dyn.clear();
        for (auto index : f.draw_order) {
            const SceneObject& o = f.objects[index];
            const Mesh* mesh = geo.get(ram, o);
            if (!mesh || mesh->tris.empty()) continue;
            const WsMesh& wm = ws_mesh_of(ram, *mesh, o.mesh_type);
            const bool big = o.radius >= 2.5f && o.mesh_type != 9 && wm.lightmapped;
            if (wm.clusters.empty() && !big) continue;
            // motion of the object (node translation between scans)
            WsTrack& tr = ws_tracks[o.node];
            const float pos[3] = {o.world[9], o.world[10], o.world[11]};
            if (tr.t >= 0 && now > tr.t && now - tr.t < 0.5) {
                const float dt = float(now - tr.t);
                float v[3], d2 = 0;
                for (int k = 0; k < 3; ++k) { v[k] = (pos[k] - tr.pos[k]) / dt; d2 += (pos[k] - tr.pos[k]) * (pos[k] - tr.pos[k]); }
                const float d = std::sqrt(d2);
                if (d < 20.0f) {                                         // a bigger jump is a reused node
                    for (int k = 0; k < 3; ++k) tr.vel[k] += (v[k] - tr.vel[k]) * 0.5f;
                    tr.speed = std::sqrt(tr.vel[0] * tr.vel[0] + tr.vel[1] * tr.vel[1] + tr.vel[2] * tr.vel[2]);
                    tr.moved += d;
                    if (d > 0.02f) tr.still_t = now;
                    if (!tr.dynamic && tr.moved > 1.5f) { tr.dynamic = true; tr.id = uint16_t(0x8000u | (ws_next_id++ & 0x7FFFu)); }
                }
            } else if (tr.t < 0) tr.first = now;
            for (int k = 0; k < 3; ++k) tr.pos[k] = pos[k];
            tr.t = now;
            if (tr.dynamic) {
                const bool moving = tr.still_t >= 0 && now - tr.still_t < 3.0;   // a platform that stopped fades out
                if (!moving) continue;
                // one source per moving object: a boat when a sail, hull or water rides with it, else a mover
                uint8_t kind = big ? kMover : kNone;
                float lo[3], hi[3];
                const float r = std::max(o.radius, 1.0f);
                for (int k = 0; k < 3; ++k) { lo[k] = pos[k] - r * 0.6f; hi[k] = pos[k] + r * 0.6f; }
                for (const auto& cl : wm.clusters) {
                    if (cl.kind == kBoat || cl.kind == kFlag || cl.kind == kPool || cl.kind == kRiver || cl.kind == kSea) { if (big || cl.kind == kBoat) kind = kBoat; }
                    else if (kind == kNone && (cl.kind == kTorch || cl.kind == kBrazier || cl.kind == kChain || cl.kind == kMachine)) kind = cl.kind;
                }
                if (kind == kMover && ws_on_water(pos, r)) kind = kBoat;   // a big mover floating on the level's water
                if (kind == kNone) continue;
                Source s;
                s.kind = kind; s.flags = kDynamic; s.id = tr.id;
                for (int k = 0; k < 3; ++k) { s.lo[k] = lo[k]; s.hi[k] = hi[k]; s.vel[k] = tr.vel[k]; }
                s.speed = tr.speed;
                if (dyn.size() < 20) dyn.push_back(s);
                continue;
            }
            // a static object joins the registry once (per node and level of detail), when all its textures are known
            if (wm.partial) continue;
            const uint64_t key = (uint64_t(o.node) << 32) ^ o.lodrec;
            if (!ws_done.emplace(key, 1).second) continue;
            for (const auto& cl : wm.clusters) {
                float lo[3], hi[3];
                ws_box_world(o.world, cl.lo, cl.hi, lo, hi);
                uint8_t kind = cl.kind;
                // water whose texture scrolls is a river; a lake bigger than 60 units across is the sea
                if (kind == kPool && (o.flags & 0x10000000u) && o.uv_anim_slot < 20 && (uv_vel[o.uv_anim_slot][0] != 0.0f || uv_vel[o.uv_anim_slot][1] != 0.0f)) kind = kRiver;
                ws_add_static(kind, lo, hi);
            }
        }
        for (const auto& gen : f.gore.generators) {                     // monster generators (the gore tracker's glows)
            const float r = std::clamp(gen.radius, 0.5f, 3.0f);
            const float lo[3] = {gen.position[0] - r, gen.position[1], gen.position[2] - r}, hi[3] = {gen.position[0] + r, gen.position[1] + 2 * r, gen.position[2] + r};
            ws_add_static(kGenerator, lo, hi);
        }
        if (f.state.game_state == 0x400Fu)                              // a destroyed generator falls silent (the tracker lists live ones in play only)
            std::erase_if(ws_reg, [&](const Source& s) {
                if (s.kind != kGenerator) return false;
                for (const auto& gen : f.gore.generators) {
                    const float* p = gen.position;
                    if (p[0] < s.lo[0] || p[0] > s.hi[0] || p[1] < s.lo[1] || p[1] > s.hi[1] || p[2] < s.lo[2] || p[2] > s.hi[2]) continue;
                    ws_live_gens.insert(s.id);
                    return false;
                }
                if (!ws_live_gens.erase(s.id)) return false;               // known by its texture only, never by the tracker
                ws_dirty = true;
                return true;
            });
        for (auto& s : ws_reg)                                           // a pool wider than 60 units is open water
            if (s.kind == kPool && (s.hi[0] - s.lo[0] > 60.0f || s.hi[2] - s.lo[2] > 60.0f)) { s.kind = kSea; ws_dirty = true; }
        Source edges[4];
        dyn.insert(dyn.end(), edges, edges + ws_wind_edges(ram, f, edges));
        for (auto it = ws_tracks.begin(); it != ws_tracks.end();)           // forget objects not seen for 10 s
            it = now - it->second.t > 10.0 || now < it->second.t - 1.0 ? ws_tracks.erase(it) : std::next(it);
        if (!ws_dirty && dyn.empty() && ws_dyn.empty()) return;
        ws_dyn.assign(dyn.begin(), dyn.end());
        ws_dirty = false;
        auto& all = ws_all_scratch;
        all.clear();
        all.reserve(ws_reg.size() + ws_dyn.size());
        all.insert(all.end(), ws_reg.begin(), ws_reg.end());
        all.insert(all.end(), ws_dyn.begin(), ws_dyn.end());
        publish(level, all.data(), unsigned(all.size()));
        static const std::string dump = [] { const char* e = std::getenv("GDL_WORLD_SOUND_DUMP"); return e ? std::string(e) : std::string(); }();
        if (!dump.empty())
            if (FILE* out = std::fopen(dump.c_str(), "wb")) {
                for (const auto& s : all)
                    std::fprintf(out, "%04x %s %u %u %.2f %.2f %.2f %.2f %.2f %.2f %.3f\n", level & 0xFFFFu, kind_name(s.kind), unsigned(s.id), unsigned(s.flags),
                                 s.lo[0], s.lo[1], s.lo[2], s.hi[0], s.hi[1], s.hi[2], s.speed);
                std::fclose(out);
            }
    }
