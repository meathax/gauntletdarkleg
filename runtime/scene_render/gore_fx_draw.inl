// Member definitions of SceneRenderer::Impl: next-generation gore fluids and environmental blood
// (docs/NEXTGEN_GORE.md sections 6, 8 and 11). Included from scene_gore_draw.inl's neighbourhood in scene_renderer.cpp.
//
// Input: the GoreFx records gore-core adds to GoreState (scene/gore_fx.h). Until that member exists, or with
// GDL_GORE_FX_DEMO=1 (offline captures), a synthetic set around the camera target is drawn instead.
// Everything is CPU-built screen-space geometry like the rest of the gore pass, gathered in three reused host lists
// (no allocation once warm) and uploaded into the existing dynamic vertex ring: one alpha-blended stain draw, one
// alpha-blended airborne draw, one additive draw (spectral residue, embers). No new textures (the gore atlas tiles),
// no readbacks, no resource creation. Off-screen and sub-pixel records are culled; mist is limited in count and
// screen size (overdraw) and drawn with fewer, larger sprites on the lower gore levels.

    template <class G> static const GoreFx* gore_fx_member(const G& g) {
        if constexpr (requires { g.fx; }) return &g.fx;
        else return nullptr;
    }

    static float viscosity_life(GoreFluid fl) { return fl == GoreFluid::kZombie || fl == GoreFluid::kSap ? 1.6f : 1.0f; }
    struct GoreFxHit { float pos[3] = {}, nrm[3] = {}, radius = 0.0f; bool ok = false; };
    std::unordered_map<uint32_t, GoreFxHit> gore_fx_hits_;      // wall decal surfaces by GoreFxDecal::id
    uint64_t gore_fx_epoch_ = ~0ull;
    std::vector<std::pair<uint32_t, uint32_t>> gore_fx_age_index_;   // (seed, index into stain_ages), sorted
    const GoreFx* gore_fx_cur_ = nullptr;                      // this frame's records (draw_gore)
    std::vector<Vertex> gore_fx_stain_, gore_fx_air_, gore_fx_add_;
    std::vector<GoreFxDrip> gore_fx_run_drips_;                  // this frame's drips from wall runs (decal loop -> drip loop)
    GoreFx gore_fx_demo_;
    std::vector<GorePool> gore_fx_demo_pools_;
    float gore_fx_demo_at_ = -1.0e9f;

    // ---- frame set-up: the records to draw and the seed index of the stain ages
    const GoreFx* gore_fx_begin(const SceneFrame& f, const ViewState& v) {
        const GoreFx* fx = gore_fx_member(f.gore);
        static const bool demo = [] { const char* e = std::getenv("GDL_GORE_FX_DEMO"); return e && *e && *e != '0'; }();
        if (demo) fx = gore_fx_demo(f, v);
        if (gore_fx_epoch_ != f.gore.epoch || gore_fx_hits_.size() > 1024) { gore_fx_hits_.clear(); gore_fx_epoch_ = f.gore.epoch; }
        gore_fx_age_index_.clear();
        if (fx) {
            for (uint32_t i = 0; i < fx->stain_ages.size(); ++i) gore_fx_age_index_.emplace_back(fx->stain_ages[i].seed, i);
            std::sort(gore_fx_age_index_.begin(), gore_fx_age_index_.end());
        }
        gore_fx_cur_ = fx;
        return fx;
    }
    // The records for consumers outside draw_gore (light list, actor stains): nothing at gore Off.
    const GoreFx* gore_fx_peek(const SceneFrame& f, const ViewState& v) {
        if (!opt.gore_level || opt.exact565) return nullptr;
        static const bool demo = [] { const char* e = std::getenv("GDL_GORE_FX_DEMO"); return e && *e && *e != '0'; }();
        return demo ? gore_fx_demo(f, v) : gore_fx_member(f.gore);
    }
    // Destruction lights into a light list (gdl::rt::Params) of `limit` entries, after gather_dynamic_lights.
    template <class Params> void gore_fx_lights(const SceneFrame& f, const ViewState& v, Params& p, unsigned limit) {
        const GoreFx* fx = gore_fx_peek(f, v);
        if (!fx || fx->lights.empty()) return;
        gore_fx_add_lights(*fx, f.state.game_time, p, limit, [&](const float* w, float* o) { mat_xform(v.view_matrix, w, o); });
    }
    const GoreFxStainAge* gore_fx_stain_age(uint32_t seed) const {
        if (!gore_fx_cur_ || gore_fx_age_index_.empty()) return nullptr;
        const auto it = std::lower_bound(gore_fx_age_index_.begin(), gore_fx_age_index_.end(), std::make_pair(seed, 0u));
        return it != gore_fx_age_index_.end() && it->first == seed ? &gore_fx_cur_->stain_ages[it->second] : nullptr;
    }

    // ---- synthetic records (GDL_GORE_FX_DEMO=1): one station per fluid in a 4 x 2 grid in front of the camera
    const GoreFx* gore_fx_demo(const SceneFrame& f, const ViewState& v) {
        const float now = f.state.game_time;
        if (gore_fx_demo_at_ == now) return &gore_fx_demo_;
        gore_fx_demo_at_ = now;
        GoreFx& fx = gore_fx_demo_;
        fx.clear(); fx.reserve();
        gore_fx_demo_pools_.clear();
        float c[3] = {f.camera.target[0], f.gore.has_floor ? f.gore.floor_y : f.camera.target[1], f.camera.target[2]};
        if (const char* e = std::getenv("GDL_GORE_FX_DEMO_FLOOR")) c[1] = static_cast<float>(std::atof(e));
        if (const char* e = std::getenv("GDL_GORE_FX_DEMO_DY")) c[1] += static_cast<float>(std::atof(e));
        const float sc = std::getenv("GDL_GORE_FX_DEMO_SCALE") ? static_cast<float>(std::atof(std::getenv("GDL_GORE_FX_DEMO_SCALE"))) : 1.0f;
        float right[3] = {v.cam_matrix[0], 0.0f, v.cam_matrix[2]}, fwd[3] = {v.cam_matrix[6], 0.0f, v.cam_matrix[8]};
        auto norm2 = [](float* a) { const float l = std::hypot(a[0], a[2]); if (l > 1e-4f) { a[0] /= l; a[2] /= l; } else { a[0] = 1; a[2] = 0; } };
        norm2(right); norm2(fwd);
        static bool told = false;
        if (!told) {
            told = true;
            std::fprintf(stderr, "GORE FX DEMO: centre %.2f %.2f %.2f (floor %d %.2f) shade[2] %.3f shade[3] %.3f light %.3f\n", c[0], c[1], c[2],
                         int(f.gore.has_floor), f.gore.floor_y, f.state.shade[2], f.state.shade[3], f.state.light_intensity);
        }
        const GoreLightKind kinds[8] = {GoreLightKind::kSparks, GoreLightKind::kInfernal, GoreLightKind::kGeneric, GoreLightKind::kAcid,
                                        GoreLightKind::kAcid, GoreLightKind::kGeneric, GoreLightKind::kSpectral, GoreLightKind::kShockwave};
        const float light_rgb[8][3] = {{1.0f, 0.85f, 0.55f}, {1.0f, 0.38f, 0.08f}, {0.6f, 0.5f, 0.4f}, {0.35f, 1.0f, 0.25f},
                                       {0.55f, 1.0f, 0.2f}, {1.0f, 0.7f, 0.3f}, {0.3f, 0.9f, 1.0f}, {0.7f, 0.4f, 1.0f}};
        uint32_t id = 1;
        for (unsigned i = 0; i < 8; ++i) {
            const GoreFluid fluid = static_cast<GoreFluid>(i);
            const float gx = (static_cast<float>(i & 3u) - 1.5f) * 5.0f * sc, gz = ((i >> 2) ? 2.5f : -2.5f) * sc;
            const float s[3] = {c[0] + right[0] * gx + fwd[0] * gz, c[1], c[2] + right[2] * gx + fwd[2] * gz};
            const uint32_t seed = 0x9E37u * (i + 1u);
            const FluidLook& look = fluid_look(fluid);
            GorePool pool;
            std::copy_n(s, 3, pool.center);
            pool.radius_x = 1.5f * sc; pool.radius_z = 1.2f * sc; pool.angle = 0.4f * i;
            std::copy_n(look.fresh, 3, pool.colour);
            pool.born = now - 1.5f; pool.grow = 0.8f; pool.seed = seed;
            pool.material = GoreMaterial::kFlesh; pool.alpha = 0.85f;
            gore_fx_demo_pools_.push_back(pool);
            GoreFxStainAge age; age.seed = seed; age.fluid = fluid; age.dry_time = look.dry_time; age.merge_group = static_cast<uint16_t>(1 + (i >> 2));
            GoreFx::add(fx.stain_ages, age, GoreFx::kMaxStainAges);
            GoreFxSheet sh; std::copy_n(s, 3, sh.origin); sh.origin[1] += 3.0f * sc;
            for (int k = 0; k < 3; k += 2) sh.velocity[k] = (right[k] * 7.0f + fwd[k] * -1.5f) * sc;
            sh.velocity[1] = 2.5f * sc; sh.width = 0.9f * sc; sh.floor_y = s[1]; sh.born = now - 0.12f; sh.seed = seed; sh.fluid = fluid;
            GoreFx::add(fx.sheets, sh, GoreFx::kMaxSheets);
            for (unsigned d = 0; d < 6; ++d) {
                GoreFxDroplet dr; std::copy_n(s, 3, dr.origin); dr.origin[1] += 3.0f * sc;
                const float a = d * 1.05f + i;
                dr.velocity[0] = (std::cos(a) * 3.5f + right[0] * 2.0f) * sc; dr.velocity[2] = (std::sin(a) * 3.5f + right[2] * 2.0f) * sc;
                dr.velocity[1] = (5.0f + d * 0.6f) * sc; dr.floor_y = s[1]; dr.radius = 0.14f * sc; dr.flight = 0.75f;
                dr.born = now - 0.12f - 0.12f * d; dr.seed = seed + d; dr.fluid = fluid;
                GoreFx::add(fx.droplets, dr, GoreFx::kMaxDroplets);
            }
            GoreFxPulse pu; std::copy_n(s, 3, pu.wound); pu.wound[1] += 2.4f * sc; std::copy_n(pu.wound, 3, pu.rest);
            pu.dir[0] = -right[0] * 0.5f; pu.dir[1] = 0.86f; pu.dir[2] = -right[2] * 0.5f;
            pu.speed = 6.5f * sc; pu.width = 0.14f * sc; pu.floor_y = s[1]; pu.born = now - 0.33f; pu.period = 0.22f; pu.pulses = 5; pu.seed = seed; pu.fluid = fluid;
            GoreFx::add(fx.pulses, pu, GoreFx::kMaxPulses);
            GoreFxTrail tr; std::copy_n(s, 3, tr.origin); tr.origin[1] += 2.0f * sc;
            tr.velocity[0] = (-right[0] * 3.0f + fwd[0] * 1.0f) * sc; tr.velocity[1] = 9.0f * sc; tr.velocity[2] = (-right[2] * 3.0f + fwd[2] * 1.0f) * sc;
            tr.floor_y = s[1]; tr.born = now - 0.42f; tr.flight = 1.0f; tr.length = 0.22f; tr.width = 0.16f * sc; tr.seed = seed; tr.fluid = fluid;
            GoreFx::add(fx.trails, tr, GoreFx::kMaxTrails);
            GoreFxSplash sp; std::copy_n(s, 3, sp.position); sp.position[0] -= right[0] * 1.8f * sc; sp.position[2] -= right[2] * 1.8f * sc;
            sp.radius = 0.6f * sc; sp.born = now - 0.14f; sp.droplets = 12; sp.seed = seed; sp.fluid = fluid;
            GoreFx::add(fx.splashes, sp, GoreFx::kMaxSplashes);
            GoreFxMist mi; std::copy_n(s, 3, mi.origin); mi.origin[1] += 3.0f * sc; mi.velocity[0] = right[0] * 1.5f * sc; mi.velocity[2] = right[2] * 1.5f * sc;
            mi.radius = 1.4f * sc; mi.rise = (fluid == GoreFluid::kAcid ? 1.5f : 0.4f) * sc; mi.born = now - 0.3f; mi.life = 1.1f; mi.density = 0.45f; mi.seed = seed; mi.fluid = fluid;
            GoreFx::add(fx.mists, mi, GoreFx::kMaxMists);
            GoreFxSmear sm; std::copy_n(s, 3, sm.start); std::copy_n(s, 3, sm.end);
            for (int k = 0; k < 3; k += 2) { sm.start[k] += fwd[k] * 0.8f * sc + right[k] * 1.0f * sc; sm.end[k] += fwd[k] * 1.6f * sc + right[k] * 3.6f * sc; }
            sm.width = 0.55f * sc; sm.born = now - 2.0f; sm.grow = 0.3f; sm.seed = seed; sm.fluid = fluid;
            GoreFx::add(fx.smears, sm, GoreFx::kMaxSmears);
            GoreFxDrip dp; std::copy_n(s, 3, dp.anchor); dp.anchor[1] += 4.5f * sc; dp.anchor[0] += fwd[0] * 1.6f * sc; dp.anchor[2] += fwd[2] * 1.6f * sc;
            dp.floor_y = s[1]; dp.born = now - 2.2f; dp.life = 6.0f; dp.period = 0.35f; dp.radius = 0.07f * sc; dp.seed = seed; dp.fluid = fluid;
            GoreFx::add(fx.drips, dp, GoreFx::kMaxDrips);
            for (unsigned k = 0; k < 4; ++k) {
                GoreFxFootprint fp; const float along = (2.2f + 1.1f * k) * sc, side = (k & 1u) ? 0.35f * sc : -0.35f * sc;
                fp.position[0] = s[0] - fwd[0] * along + right[0] * side; fp.position[1] = s[1]; fp.position[2] = s[2] - fwd[2] * along + right[2] * side;
                fp.yaw = std::atan2(-fwd[0], -fwd[2]); fp.size = 0.75f * sc; fp.born = now - 1.0f - k * 0.6f; fp.side = static_cast<uint8_t>(k & 1u);
                fp.seed = seed + k; fp.fluid = fluid;
                GoreFx::add(fx.footprints, fp, GoreFx::kMaxFootprints);
            }
            const float dirs[5][3] = {{right[0], 0, right[2]}, {-right[0], 0, -right[2]}, {fwd[0], -0.05f, fwd[2]}, {-fwd[0], -0.05f, -fwd[2]},
                                      {right[0] * 0.8f, -1.0f, right[2] * 0.8f}};
            for (unsigned k = 0; k < 5; ++k) {
                GoreFxDecal dc; dc.id = id++; std::copy_n(s, 3, dc.origin); dc.origin[1] += 1.5f * sc; std::copy_n(dirs[k], 3, dc.dir);
                dc.reach = 40.0f * sc; dc.radius = 1.1f * sc; dc.stretch = 1.4f; dc.born = now - 1.0f - 0.5f * k;
                dc.kind = k == 4 ? GoreFxDecal::kSplatter : k == 3 ? GoreFxDecal::kRun : GoreFxDecal::kSplat; dc.seed = seed + 17u * k; dc.fluid = fluid;
                GoreFx::add(fx.decals, dc, GoreFx::kMaxDecals);
            }
            GoreFxLight li; std::copy_n(s, 3, li.position); li.position[1] += 2.5f * sc; std::copy_n(light_rgb[i], 3, li.colour);
            li.radius = 8.0f * sc; li.intensity = 1.4f; li.born = now - 0.06f; li.duration = 0.5f; li.kind = kinds[i]; li.seed = seed;
            GoreFx::add(fx.lights, li, GoreFx::kMaxLights);
        }
        {   // straight down at the camera target (a hero stands there): the floor must be found
            GoreFxDecal dc; dc.id = id++; std::copy_n(c, 3, dc.origin); dc.origin[1] += 1.5f; dc.dir[1] = -1.0f; dc.reach = 10.0f;
            dc.radius = 0.8f; dc.born = now - 1.0f; dc.kind = GoreFxDecal::kSplatter; dc.seed = 77u;
            GoreFx::add(fx.decals, dc, GoreFx::kMaxDecals);
        }
        GoreFxActorStain as; as.id = 1; std::copy_n(f.camera.target, 3, as.center); as.radius = 3.0f * sc; as.born = now - 0.1f; as.fluid = GoreFluid::kBlood;
        GoreFx::add(fx.actor_stains, as, GoreFx::kMaxActorStains);
        return &fx;
    }

    // ---- wall decals: one ray against the captured scene geometry, cached by id
    static bool gore_fx_ray_tri(const float o[3], const float d[3], const float* a, const float* b, const float* c, float& t) {
        const float e1[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, e2[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
        const float p[3] = {d[1] * e2[2] - d[2] * e2[1], d[2] * e2[0] - d[0] * e2[2], d[0] * e2[1] - d[1] * e2[0]};
        const float det = e1[0] * p[0] + e1[1] * p[1] + e1[2] * p[2];
        if (std::fabs(det) < 1e-9f) return false;
        const float inv = 1.0f / det;
        const float s[3] = {o[0] - a[0], o[1] - a[1], o[2] - a[2]};
        const float u = (s[0] * p[0] + s[1] * p[1] + s[2] * p[2]) * inv;
        if (u < 0.0f || u > 1.0f) return false;
        const float q[3] = {s[1] * e1[2] - s[2] * e1[1], s[2] * e1[0] - s[0] * e1[2], s[0] * e1[1] - s[1] * e1[0]};
        const float w = (d[0] * q[0] + d[1] * q[1] + d[2] * q[2]) * inv;
        if (w < 0.0f || u + w > 1.0f) return false;
        t = (e2[0] * q[0] + e2[1] * q[1] + e2[2] * q[2]) * inv;
        return true;
    }
    // Nearest hit of a world ray on one static level object; normal in world space (geometric, or the vertex normals).
    bool gore_fx_ray_object(const SceneObject& o, const Mesh& mesh, const float org[3], const float dir[3], float& best, float n[3]) {
        const auto& m = o.world;
        const float cr[3][3] = {
            {m[4]*m[8]-m[5]*m[7], m[5]*m[6]-m[3]*m[8], m[3]*m[7]-m[4]*m[6]},
            {m[7]*m[2]-m[8]*m[1], m[8]*m[0]-m[6]*m[2], m[6]*m[1]-m[7]*m[0]},
            {m[1]*m[5]-m[2]*m[4], m[2]*m[3]-m[0]*m[5], m[0]*m[4]-m[1]*m[3]}};
        const float det = m[0]*cr[0][0]+m[1]*cr[0][1]+m[2]*cr[0][2];
        if (!std::isfinite(det) || std::fabs(det) < 1e-9f) return false;
        const float rel[3] = {org[0] - m[9], org[1] - m[10], org[2] - m[11]};
        float lo[3], ld[3];
        for (int a = 0; a < 3; ++a) {
            lo[a] = (cr[a][0]*rel[0] + cr[a][1]*rel[1] + cr[a][2]*rel[2]) / det;
            ld[a] = (cr[a][0]*dir[0] + cr[a][1]*dir[1] + cr[a][2]*dir[2]) / det;
        }
        bool hit = false;
        const size_t nv = mesh.pos.size() / 3;
        const bool normals = mesh.nrm.size() == mesh.pos.size();
        for (const MeshTri& tr : mesh.tris) {
            if (tr.i0 >= nv || tr.i1 >= nv || tr.i2 >= nv) continue;
            const float* a = &mesh.pos[tr.i0 * 3]; const float* b = &mesh.pos[tr.i1 * 3]; const float* c = &mesh.pos[tr.i2 * 3];
            float t;
            if (!gore_fx_ray_tri(lo, ld, a, b, c, t) || t <= 0.05f || t >= best) continue;
            // vertex normals when the mesh has real ones (pre-lit level meshes carry zero normals), else the face normal
            float ln[3] = {};
            bool vertex_normals = false;
            if (normals) {
                for (int k = 0; k < 3; ++k) ln[k] = mesh.nrm[tr.i0 * 3 + k] + mesh.nrm[tr.i1 * 3 + k] + mesh.nrm[tr.i2 * 3 + k];
                vertex_normals = ln[0] * ln[0] + ln[1] * ln[1] + ln[2] * ln[2] > 0.25f;
            }
            if (!vertex_normals) {
                const float e1[3] = {b[0]-a[0], b[1]-a[1], b[2]-a[2]}, e2[3] = {c[0]-a[0], c[1]-a[1], c[2]-a[2]};
                ln[0] = e1[1]*e2[2]-e1[2]*e2[1]; ln[1] = e1[2]*e2[0]-e1[0]*e2[2]; ln[2] = e1[0]*e2[1]-e1[1]*e2[0];
            }
            // normals transform with the inverse transpose: rows of the cofactor matrix
            float wn[3];
            for (int k = 0; k < 3; ++k) wn[k] = cr[0][k]*ln[0] + cr[1][k]*ln[1] + cr[2][k]*ln[2];
            const float l = std::sqrt(wn[0]*wn[0] + wn[1]*wn[1] + wn[2]*wn[2]);
            if (!(l > 1e-9f)) continue;
            float s = (det < 0.0f ? -1.0f : 1.0f) / l;
            if (!vertex_normals && (wn[0]*dir[0] + wn[1]*dir[1] + wn[2]*dir[2]) * s > 0.0f) s = -s;   // winding unknown: face the ray
            for (int k = 0; k < 3; ++k) n[k] = wn[k] * s;
            best = t;
            hit = true;
        }
        return hit;
    }
    bool gore_fx_static_surface(const GuestRam& ram, const SceneFrame& f, const SceneObject& o, const Mesh*& mesh) {
        if (o.limb_piece || o.in_alpha_subtree || o.deferred || o.billboard || o.billboard_applied || o.transparency) return false;
        if (o.step > 0.01f || o.node >= 0xC0000000u) return false;                              // moving or port-side
        for (uint32_t a : f.gore.actor_nodes) if (a && (a == o.node || a == o.parent)) return false;   // characters
        mesh = geo.get(ram, o);
        if (!mesh || mesh->tris.empty()) return false;
        // level geometry is pre-lit or light-mapped; lit meshes are actors and props that move
        return !mesh->lightmaps.empty() || (!mesh->shade.empty() && mesh->shade[0] >= 0);
    }
    // object-space bounding sphere of a mesh (the object record radius is not reliable for level pieces)
    std::unordered_map<const Mesh*, std::array<float, 4>> gore_fx_bounds_;
    const std::array<float, 4>& gore_fx_mesh_bounds(const Mesh& m) {
        auto it = gore_fx_bounds_.find(&m);
        if (it != gore_fx_bounds_.end()) return it->second;
        if (gore_fx_bounds_.size() > 8192) gore_fx_bounds_.clear();
        float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
        for (size_t q = 0; q + 2 < m.pos.size(); q += 3) for (int k = 0; k < 3; ++k) { lo[k] = std::min(lo[k], m.pos[q + k]); hi[k] = std::max(hi[k], m.pos[q + k]); }
        std::array<float, 4> b{};
        if (lo[0] <= hi[0]) {
            for (int k = 0; k < 3; ++k) b[k] = (lo[k] + hi[k]) * 0.5f;
            b[3] = 0.5f * std::sqrt((hi[0] - lo[0]) * (hi[0] - lo[0]) + (hi[1] - lo[1]) * (hi[1] - lo[1]) + (hi[2] - lo[2]) * (hi[2] - lo[2]));
        }
        return gore_fx_bounds_.emplace(&m, b).first->second;
    }
    unsigned gore_fx_dbg_[8] = {};   // GDL_GORE_PERF demo: sphere pass, static pass, hits, facing, floor/ceiling, support fail, ok
    bool gore_fx_resolve(const GuestRam& ram, const SceneFrame& f, const GoreFxDecal& d, GoreFxHit& out) {
        float dir[3] = {d.dir[0], d.dir[1], d.dir[2]};
        const float dl = std::sqrt(dir[0]*dir[0] + dir[1]*dir[1] + dir[2]*dir[2]);
        if (!(dl > 1e-5f) || !(d.reach > 0.0f)) return false;
        for (float& c : dir) c /= dl;
        float best = d.reach, n[3] = {};
        const SceneObject* hit_obj = nullptr; const Mesh* hit_mesh = nullptr;
        for (const SceneObject& o : f.objects) {
            const Mesh* mesh = nullptr;
            if (!gore_fx_static_surface(ram, f, o, mesh)) continue;
            ++gore_fx_dbg_[0];
            float sc = 0.0f;
            for (int a = 0; a < 3; ++a) sc = std::max(sc, std::sqrt(o.world[a*3]*o.world[a*3] + o.world[a*3+1]*o.world[a*3+1] + o.world[a*3+2]*o.world[a*3+2]));
            const auto& bs = gore_fx_mesh_bounds(*mesh);
            const float r = bs[3] * sc * 1.02f + 0.01f;
            float wc[3];
            mat_xform(o.world, bs.data(), wc);
            const float oc[3] = {wc[0] - d.origin[0], wc[1] - d.origin[1], wc[2] - d.origin[2]};
            const float tc = oc[0]*dir[0] + oc[1]*dir[1] + oc[2]*dir[2];
            const float d2 = oc[0]*oc[0] + oc[1]*oc[1] + oc[2]*oc[2] - tc * tc;
            if (d2 > r * r || tc + r < 0.0f || tc - r > best) continue;
            ++gore_fx_dbg_[1];
            if (gore_fx_ray_object(o, *mesh, d.origin, dir, best, n)) { hit_obj = &o; hit_mesh = mesh; }
        }
        static const bool decal_log = std::getenv("GDL_GORE_DECAL_LOG") != nullptr;   // diagnostic: one line per resolve
        if (decal_log)
            std::fprintf(stderr, "GORE DECAL id %u kind %u origin (%.2f %.2f %.2f) dir (%.2f %.2f %.2f) reach %.2f radius %.2f -> %s t %.2f n (%.2f %.2f %.2f)\n",
                         d.id, unsigned(d.kind), d.origin[0], d.origin[1], d.origin[2], dir[0], dir[1], dir[2], d.reach, d.radius,
                         hit_obj ? "hit" : "miss", hit_obj ? best : 0.0f, n[0], n[1], n[2]);
        if (!hit_obj) return false;
        ++gore_fx_dbg_[2];
        const float facing = -(n[0]*dir[0] + n[1]*dir[1] + n[2]*dir[2]);
        if (facing < 0.25f) { ++gore_fx_dbg_[3]; return false; }               // back-facing or grazing
        if (n[1] < -0.7f || (n[1] > 0.7f && d.kind != GoreFxDecal::kSplatter)) { ++gore_fx_dbg_[4]; return false; }   // ceilings; floors take pools
        float p[3];
        for (int k = 0; k < 3; ++k) p[k] = d.origin[k] + dir[k] * best;
        // support: the decal's corners must lie on the same surface (no decal hanging over an edge)
        float u[3] = {-n[2], 0.0f, n[0]};
        float ul = std::hypot(u[0], u[2]);
        if (ul < 1e-3f) { u[0] = 1.0f; u[2] = 0.0f; ul = 1.0f; }
        u[0] /= ul; u[2] /= ul;
        const float w[3] = {n[1]*u[2] - n[2]*u[1], n[2]*u[0] - n[0]*u[2], n[0]*u[1] - n[1]*u[0]};
        for (float scale : {1.0f, 0.6f, 0.35f}) {
            const float r = d.radius * std::max(1.0f, d.stretch) * scale * 0.85f;
            bool ok = true;
            for (int c = 0; c < 4 && ok; ++c) {
                const float su = (c & 1) ? r : -r, sw = (c & 2) ? r : -r;
                float o2[3], back[3] = {-n[0], -n[1], -n[2]}, nn[3], t = 0.6f;
                for (int k = 0; k < 3; ++k) o2[k] = p[k] + n[k] * 0.3f + u[k] * su + w[k] * sw;
                ok = gore_fx_ray_object(*hit_obj, *hit_mesh, o2, back, t, nn) && std::fabs(t - 0.3f) < 0.15f &&
                     nn[0]*n[0] + nn[1]*n[1] + nn[2]*n[2] > 0.85f;
            }
            if (ok) {
                ++gore_fx_dbg_[6];
                std::copy_n(p, 3, out.pos); std::copy_n(n, 3, out.nrm);
                out.radius = d.radius * scale; out.ok = true;
                return true;
            }
        }
        ++gore_fx_dbg_[5];
        return false;
    }

    static float gore_fx_ambient(const SceneFrame& f) {
        float clear_rgb[4];
        argb_to_rgba(f.state.clear_colour, clear_rgb);
        return fluid_ambient(f.state.shade[2], 0.3f * clear_rgb[0] + 0.59f * clear_rgb[1] + 0.11f * clear_rgb[2]);
    }

    // ---- the draw
    void draw_gore_fx(const GuestRam& ram, const SceneFrame& f, const GoreFx& fx, const ViewState& v, const ViewState& pv,
                      float xs, float ys, float cx, float cy, float pxs, float pys, float pcx, float pcy, bool fog_on,
                      const OutputTargets& out, const Tex& gore_tex) {
        constexpr float pi = 3.14159265358979323846f;
        const float now = f.state.game_time;
        const float step = gore_step;
        const float near_z = f.view.near_z > 0.0f ? f.view.near_z : 1.0f;
        const unsigned level = opt.gore_level;
        const bool rich = level >= 3;
        gore_fx_stain_.clear(); gore_fx_air_.clear(); gore_fx_add_.clear();
        static const GoreFx nothing;
        const GoreFx& liquid = gore_gpu_on ? nothing : fx;      // stains and flying liquid: gore_gpu.inl has drawn them
        const float ambient = gore_fx_ambient(f);
        static constexpr float key_light[3] = {0.3328f, 0.8875f, 0.3189f};
        const float cam[3] = {v.cam_matrix[9], v.cam_matrix[10], v.cam_matrix[11]};
        constexpr unsigned kGlowTile = 9;

        struct SP { float x, y, oow, px, py; };
        auto proj = [&](const float w[3], const float pw[3], SP& s) {
            float a[3], b[3];
            mat_xform(v.view_matrix, w, a);
            mat_xform(pv.view_matrix, pw, b);
            if (a[2] < near_z || b[2] < near_z) return false;
            s.oow = 1.0f / a[2];
            const float po = 1.0f / b[2];
            s.x = a[0] * s.oow * xs + cx; s.y = a[1] * s.oow * ys + cy;
            s.px = b[0] * po * pxs + pcx; s.py = b[1] * po * pys + pcy;
            return true;
        };
        // on screen (with a margin of the record's world radius) and its radius in pixels; 0 = cull
        auto screen_r = [&](const float w[3], float r) {
            float a[3];
            mat_xform(v.view_matrix, w, a);
            if (a[2] + r < near_z) return 0.0f;
            const float z = std::max(a[2], near_z);
            const float pr = r / z * xs, sx = a[0] / z * xs + cx, sy = a[1] / z * ys + cy;
            if (sx + pr < -8.0f || sx - pr > game_w + 8.0f || sy + pr < -8.0f || sy - pr > 392.0f) return 0.0f;
            return pr;
        };
        auto put = [&](std::vector<Vertex>& list, const SP& s, const float rgb[3], float a, unsigned tile, float u, float vv,
                       float dx = 0.0f, float dy = 0.0f) {
            Vertex q;
            screen_vertex(q, s.x + dx, s.y + dy, s.oow, 0.0f, 0.0f, s.px + dx, s.py + dy, rgb, a);
            gore_tile_uv(tile, u, vv, q.uv);
            list.push_back(q);
        };
        // world fan: centre + closed ring, radial uv on `tile`
        auto fan = [&](std::vector<Vertex>& list, const float c[3], const float (*ring)[3], unsigned n, const float rgb[3], float ac,
                       float ar, unsigned tile, const float rim_rgb[3] = nullptr) {
            SP sc, sr[24]; bool ok[24];
            if (n > 24 || !proj(c, c, sc)) return;
            for (unsigned i = 0; i < n; ++i) ok[i] = proj(ring[i], ring[i], sr[i]);
            for (unsigned i = 0; i < n; ++i) {
                const unsigned j = i + 1 < n ? i + 1 : 0;
                if (!ok[i] || !ok[j]) continue;
                const float ai = i * 2.0f * pi / n, aj = j * 2.0f * pi / n;
                put(list, sc, rgb, ac, tile, 0.5f, 0.5f);
                put(list, sr[i], rim_rgb ? rim_rgb : rgb, ar, tile, 0.5f + 0.48f * std::cos(ai), 0.5f + 0.48f * std::sin(ai));
                put(list, sr[j], rim_rgb ? rim_rgb : rgb, ar, tile, 0.5f + 0.48f * std::cos(aj), 0.5f + 0.48f * std::sin(aj));
            }
        };
        // screen-space ribbon through world points (head = last), tapered, with previous positions for motion vectors
        auto ribbon = [&](std::vector<Vertex>& list, const float (*w)[3], const float (*pw)[3], const float* width, const float* alpha,
                          unsigned n, const float head_rgb[3], const float body_rgb[3], unsigned tile) {
            SP s[12];
            if (n < 2 || n > 12) return;
            for (unsigned i = 0; i < n; ++i) if (!proj(w[i], pw[i], s[i])) return;
            float lx[12], ly[12];
            for (unsigned i = 0; i < n; ++i) {
                const unsigned a = i > 0 ? i - 1 : 0, b = i + 1 < n ? i + 1 : n - 1;
                float tx = s[b].x - s[a].x, ty = s[b].y - s[a].y;
                const float tl = std::hypot(tx, ty);
                if (tl > 1e-3f) { tx /= tl; ty /= tl; } else { tx = 1.0f; ty = 0.0f; }
                const float hw = std::max(0.45f, width[i] * s[i].oow * xs);
                lx[i] = -ty * hw; ly[i] = tx * hw;
            }
            for (unsigned i = 0; i + 1 < n; ++i) {
                const float u0 = static_cast<float>(i) / (n - 1), u1 = static_cast<float>(i + 1) / (n - 1);
                const float* c0 = i + 3 >= n ? head_rgb : body_rgb;
                const float* c1 = i + 4 >= n ? head_rgb : body_rgb;
                // the liquid tile feathers to nothing at its rim: spanning it gives stains soft, organic edges
                const bool soft = tile == kGoreLiquidTile;
                const float ua = soft ? 0.04f : 0.2f, ub = soft ? 0.96f : 0.8f;
                const float v0 = soft ? 0.5f + (u0 - 0.5f) * 0.9f : 0.2f + 0.6f * u0, v1 = soft ? 0.5f + (u1 - 0.5f) * 0.9f : 0.2f + 0.6f * u1;
                put(list, s[i], c0, alpha[i], tile, ua, v0, lx[i], ly[i]);
                put(list, s[i], c0, alpha[i], tile, ub, v0, -lx[i], -ly[i]);
                put(list, s[i + 1], c1, alpha[i + 1], tile, ua, v1, lx[i + 1], ly[i + 1]);
                put(list, s[i], c0, alpha[i], tile, ub, v0, -lx[i], -ly[i]);
                put(list, s[i + 1], c1, alpha[i + 1], tile, ub, v1, -lx[i + 1], -ly[i + 1]);
                put(list, s[i + 1], c1, alpha[i + 1], tile, ua, v1, lx[i + 1], ly[i + 1]);
            }
        };
        // a small screen-aligned droplet stretched along its screen motion (teardrop), soft round tile
        auto droplet = [&](std::vector<Vertex>& list, const float w[3], const float back[3], float radius, const float rgb[3], float a) {
            SP s, b;
            if (!proj(w, back, s) || !proj(back, back, b)) return;
            const float r = radius * s.oow * xs;
            if (r < 0.3f) return;                                            // sub-pixel
            float dx = s.x - b.x, dy = s.y - b.y, len = std::hypot(dx, dy);
            if (len < 1e-3f) { dx = 0.0f; dy = -1.0f; len = 0.0f; } else { dx /= len; dy /= len; }
            len = std::clamp(len, r * 1.1f, r * 7.0f);
            const float r2 = std::max(r, 0.5f);
            const float nx = -dy * r2 * 0.85f, ny = dx * r2 * 0.85f;
            put(list, s, rgb, a, kGlowTile, 0.5f, 0.1f, dx * r2, dy * r2);
            put(list, s, rgb, a, kGlowTile, 0.9f, 0.5f, nx, ny);
            put(list, s, rgb, a, kGlowTile, 0.1f, 0.5f, -nx, -ny);
            put(list, s, rgb, a, kGlowTile, 0.9f, 0.5f, nx, ny);
            put(list, s, rgb, a * 0.3f, kGlowTile, 0.5f, 0.9f, -dx * len, -dy * len);
            put(list, s, rgb, a, kGlowTile, 0.1f, 0.5f, -nx, -ny);
        };
        auto fluid_rgb = [&](GoreFluid fl, float dry, const float at[3], float rgb[3], float& alpha) {
            float la[3];
            gore_lights_at(fx, now, at, la);
            fluid_colour(fl, dry, ambient, la, rgb, alpha);
        };
        auto list_for = [&](GoreFluid fl, std::vector<Vertex>& normal) -> std::vector<Vertex>& {
            return fluid_look(fl).additive ? gore_fx_add_ : normal;
        };
        auto stain_fade = [&](float age) { return gore_life_fade(age, kGoreFxStainLife, kGoreFxStainFade); };
        // wet highlight of a fresh flat stain (reflection of the key light, not emission): a small brightened ellipse
        auto glint = [&](const float c[3], const float n[3], const float t[3], float r, float gloss, const float rgb[3], float fade) {
            if (gloss <= 0.05f) return;
            float vx = cam[0] - c[0], vy = cam[1] - c[1], vz = cam[2] - c[2];
            const float vl = std::sqrt(vx * vx + vy * vy + vz * vz);
            if (vl < 1e-3f) return;
            vx /= vl; vy /= vl; vz /= vl;
            float h[3] = {vx + key_light[0], vy + key_light[1], vz + key_light[2]};
            const float hl = std::sqrt(h[0] * h[0] + h[1] * h[1] + h[2] * h[2]);
            if (hl < 1e-3f) return;
            const float spec = std::pow(std::max(0.0f, (h[0] * n[0] + h[1] * n[1] + h[2] * n[2]) / hl), 12.0f) * gloss;
            if (spec < 0.04f) return;
            const float b[3] = {n[1] * t[2] - n[2] * t[1], n[2] * t[0] - n[0] * t[2], n[0] * t[1] - n[1] * t[0]};
            const float gc[3] = {c[0] + n[0] * 0.006f + t[0] * r * 0.15f, c[1] + n[1] * 0.006f + t[1] * r * 0.15f, c[2] + n[2] * 0.006f + t[2] * r * 0.15f};
            float ring[8][3];
            for (unsigned i = 0; i < 8; ++i) {
                const float a = i * 2.0f * pi / 8.0f, x = std::cos(a) * r * 0.32f, y = std::sin(a) * r * 0.2f;
                for (int k = 0; k < 3; ++k) ring[i][k] = gc[k] + t[k] * x + b[k] * y;
            }
            const float col[3] = {std::min(1.0f, rgb[0] * 1.5f + 0.42f), std::min(1.0f, rgb[1] * 1.5f + 0.24f), std::min(1.0f, rgb[2] * 1.5f + 0.24f)};
            fan(gore_fx_stain_, gc, ring, 8, col, std::min(0.30f, spec * 0.36f) * fade, 0.0f, kGlowTile);
        };
        static constexpr float up[3] = {0.0f, 1.0f, 0.0f};
        auto hash01 = [](uint32_t x) { x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; x ^= x >> 16; return (x >> 8) * (1.0f / 16777216.0f); };
        // acid vapour wisps and demon embers over a fresh stain (decorative: dropped first by the budget)
        auto stain_accents = [&](GoreFluid fl, const float c[3], float r, float dry, uint32_t seed) {
            if (dry > 0.7f || !rich) return;
            const FluidLook& look = fluid_look(fl);
            if (fl == GoreFluid::kAcid) {
                for (unsigned k = 0; k < 2; ++k) {
                    const float ph = std::fmod((now * 0.55f + hash01(seed + k * 31u)), 1.0f);
                    const float w[3] = {c[0] + (hash01(seed + k) - 0.5f) * r, c[1] + 0.2f + ph * 1.6f, c[2] + (hash01(seed + k + 7u) - 0.5f) * r};
                    const float rgb[3] = {look.accent[0] * ambient, look.accent[1] * ambient, look.accent[2] * ambient};
                    const float wb[3] = {w[0], w[1] - 0.3f, w[2]};
                    droplet(gore_fx_air_, w, wb, r * (0.25f + 0.35f * ph), rgb, 0.16f * std::sin(pi * ph) * (1.0f - dry));
                }
            } else if (fl == GoreFluid::kDemon) {
                for (unsigned k = 0; k < 2; ++k) {
                    const uint32_t tick = static_cast<uint32_t>(now * 12.0f) + k * 5u;
                    if (hash01(seed ^ tick * 2654435761u) > 0.55f) continue;
                    const float w[3] = {c[0] + (hash01(seed + k * 3u) - 0.5f) * r * 1.4f, c[1] + 0.02f, c[2] + (hash01(seed + k * 3u + 1u) - 0.5f) * r * 1.4f};
                    const float rgb[3] = {look.accent[0], look.accent[1], look.accent[2]};
                    droplet(gore_fx_add_, w, w, 0.05f, rgb, 0.55f * (1.0f - dry));
                }
            }
        };

        // ================= environmental blood (stain list) =================
        // pool merging: pools of one merge group whose rims touch are bridged into one stain (the liquid of gore_gpu.inl runs
        // together by itself)
        if (!gore_gpu_on) {
            struct Member { uint16_t group; uint32_t idx; };
            Member members[256]; unsigned nm = 0;
            const auto& pools = gore_fx_demo_pools_.empty() ? f.gore.pools : gore_fx_demo_pools_;
            for (uint32_t i = static_cast<uint32_t>(pools.size()); i-- > 0 && nm < 256;)
                if (const GoreFxStainAge* a = gore_fx_stain_age(pools[i].seed); a && a->merge_group) members[nm++] = {a->merge_group, i};
            std::sort(members, members + nm, [](const Member& a, const Member& b) { return a.group < b.group || (a.group == b.group && a.idx < b.idx); });
            for (unsigned i = 0; i + 1 < nm; ++i) for (unsigned j = i + 1; j < nm && j <= i + 10 && members[j].group == members[i].group; ++j) {
                const GorePool& a = pools[members[i].idx];
                const GorePool& b = pools[members[j].idx];
                if (std::fabs(a.center[1] - b.center[1]) > 0.12f || a.carrier != b.carrier ||
                    a.material != b.material || now < a.born || now < b.born) continue;
                const float sa = a.grow > 0.0f ? gore_spread(now - a.born, a.grow) : 1.0f, sb = b.grow > 0.0f ? gore_spread(now - b.born, b.grow) : 1.0f;
                const float ra = std::min(a.radius_x, a.radius_z) * sa, rb = std::min(b.radius_x, b.radius_z) * sb;
                const float dx = b.center[0] - a.center[0], dz = b.center[2] - a.center[2], d = std::hypot(dx, dz);
                if (d < 1e-3f || d > (ra + rb) * 1.35f || ra < 0.2f || rb < 0.2f) continue;
                if (!screen_r(a.center, d + ra)) continue;
                const GoreFxStainAge* age = gore_fx_stain_age(a.seed);
                const float dry = fluid_dryness(now - std::max(a.born, b.born), age->dry_time);
                float rgb[3], alpha;
                const float mid[3] = {(a.center[0] + b.center[0]) * 0.5f, (a.center[1] + b.center[1]) * 0.5f + 0.003f, (a.center[2] + b.center[2]) * 0.5f};
                fluid_rgb(age->fluid, dry, mid, rgb, alpha);
                const float w = std::min(ra, rb) * 0.62f, sx = -dz / d * w, sz = dx / d * w;
                const float p[4][3] = {{a.center[0] + sx, mid[1], a.center[2] + sz}, {a.center[0] - sx, mid[1], a.center[2] - sz},
                                       {b.center[0] + sx, mid[1], b.center[2] + sz}, {b.center[0] - sx, mid[1], b.center[2] - sz}};
                SP s[4];
                if (!proj(p[0], p[0], s[0]) || !proj(p[1], p[1], s[1]) || !proj(p[2], p[2], s[2]) || !proj(p[3], p[3], s[3])) continue;
                const float al = alpha * std::min(a.alpha, b.alpha) * gore_life_fade(now - a.born, kGoreBloodLife, kGoreBloodFade);
                auto& list = list_for(age->fluid, gore_fx_stain_);
                put(list, s[0], rgb, al, kGoreLiquidTile, 0.5f, 0.12f); put(list, s[1], rgb, al, kGoreLiquidTile, 0.5f, 0.88f);
                put(list, s[2], rgb, al, kGoreLiquidTile, 0.5f, 0.12f);
                put(list, s[1], rgb, al, kGoreLiquidTile, 0.5f, 0.88f); put(list, s[3], rgb, al, kGoreLiquidTile, 0.5f, 0.88f);
                put(list, s[2], rgb, al, kGoreLiquidTile, 0.5f, 0.12f);
            }
        }
        // wall / vertical-surface decals and directional floor splatter
        unsigned resolves = 0;
        gore_fx_run_drips_.clear();
        for (const GoreFxDecal& d : liquid.decals) {
            const float age = now - d.born;
            if (age < 0.0f || age > kGoreFxStainLife + kGoreFxStainFade || !d.id) continue;
            GoreFxHit hit;
            if (d.resolved) {
                std::copy_n(d.position, 3, hit.pos); std::copy_n(d.normal, 3, hit.nrm); hit.radius = d.radius; hit.ok = true;
            } else {
                auto it = gore_fx_hits_.find(d.id);
                if (it == gore_fx_hits_.end()) {
                    if (resolves >= 4) continue;                               // bounded surface queries per frame
                    ++resolves;
                    GoreFxHit h;
                    gore_fx_resolve(ram, f, d, h);
                    it = gore_fx_hits_.emplace(d.id, h).first;
                }
                hit = it->second;
            }
            if (!hit.ok) continue;
            const float* n = hit.nrm;
            const float tc[3] = {cam[0] - hit.pos[0], cam[1] - hit.pos[1], cam[2] - hit.pos[2]};
            if (tc[0] * n[0] + tc[1] * n[1] + tc[2] * n[2] <= 0.0f) continue;     // seen from behind
            const float spread = gore_spread(age, 0.12f);
            const float r = hit.radius * spread;
            if (screen_r(hit.pos, r * std::max(1.0f, d.stretch) * 2.0f) < 1.0f) continue;
            // in-surface impact direction (u) and its normal (w)
            float u[3] = {d.dir[0], d.dir[1], d.dir[2]};
            const float un = u[0] * n[0] + u[1] * n[1] + u[2] * n[2];
            for (int k = 0; k < 3; ++k) u[k] -= n[k] * un;
            float ul = std::sqrt(u[0] * u[0] + u[1] * u[1] + u[2] * u[2]);
            if (ul < 1e-3f) { u[0] = -n[2]; u[1] = 0.0f; u[2] = n[0]; ul = std::hypot(u[0], u[2]); if (ul < 1e-3f) { u[0] = 1.0f; ul = 1.0f; } }
            for (float& c : u) c /= ul;
            const float w[3] = {n[1] * u[2] - n[2] * u[1], n[2] * u[0] - n[0] * u[2], n[0] * u[1] - n[1] * u[0]};
            const FluidLook& look = fluid_look(d.fluid);
            const float dry = fluid_dryness(age, look.dry_time * 1.4f);
            float rgb[3], alpha;
            fluid_rgb(d.fluid, dry, hit.pos, rgb, alpha);
            const float fade = stain_fade(age) * d.alpha;
            const float lift = 0.012f + 0.0004f * static_cast<float>(d.id & 15u);
            const float c[3] = {hit.pos[0] + n[0] * lift, hit.pos[1] + n[1] * lift, hit.pos[2] + n[2] * lift};
            uint32_t seed = d.seed ? d.seed : 1u;
            const float st = std::max(1.0f, d.stretch);
            float ring[16][3];
            const float ph = random_wobble(seed) * 6.2831853f;
            for (unsigned i = 0; i < 16; ++i) {
                const float a = i * 2.0f * pi / 16.0f, wob = random_wobble(seed);
                const float lobes = 0.16f * std::sin(a * 3.0f + ph) + 0.08f * std::cos(a * 5.0f - ph);
                const float finger = wob > 0.8f ? (wob - 0.8f) * 2.2f : 0.0f;
                const float rr = r * (0.70f + lobes + 0.22f * wob + finger);
                const float x = std::cos(a) * rr * st + (st - 1.0f) * r * 0.4f, y = std::sin(a) * rr / std::sqrt(st);
                for (int k = 0; k < 3; ++k) ring[i][k] = c[k] + u[k] * x + w[k] * y;
            }
            auto& list = list_for(d.fluid, gore_fx_stain_);
            const float rim[3] = {rgb[0] * 0.82f, rgb[1] * 0.82f, rgb[2] * 0.82f};
            fan(list, c, ring, 16, rgb, alpha * fade, alpha * fade * 0.9f, kGoreLiquidTile, rim);
            // satellite droplets ahead of the impact (more for directional splatter)
            const unsigned sats = d.kind == GoreFxDecal::kSplatter ? 6u : 3u;
            for (unsigned s = 0; s < sats; ++s) {
                const float along = r * st * (1.1f + random_wobble(seed) * 0.9f), side = (random_wobble(seed) - 0.5f) * r * 1.2f;
                const float sr = r * (0.10f + 0.12f * random_wobble(seed));
                const float sc[3] = {c[0] + u[0] * along + w[0] * side, c[1] + u[1] * along + w[1] * side, c[2] + u[2] * along + w[2] * side};
                float sring[6][3];
                for (unsigned i = 0; i < 6; ++i) {
                    const float a = i * pi / 3.0f;
                    for (int k = 0; k < 3; ++k) sring[i][k] = sc[k] + u[k] * std::cos(a) * sr * 1.4f + w[k] * std::sin(a) * sr;
                }
                fan(list, sc, sring, 6, rgb, alpha * fade, alpha * fade * 0.7f, kGoreLiquidTile);
            }
            // gravity runs on walls: streaks crawl down the surface over the first seconds, a bead at each tip
            const bool wall = std::fabs(n[1]) < 0.6f;
            if (wall && !look.additive) {
                float g[3] = {-n[0] * n[1], -1.0f + n[1] * n[1], -n[2] * n[1]};   // -Y projected on the plane
                const float gl = std::sqrt(g[0] * g[0] + g[1] * g[1] + g[2] * g[2]);
                if (gl > 1e-3f) {
                    for (float& k : g) k /= gl;
                    const unsigned runs = d.kind == GoreFxDecal::kRun ? 4u : (rich ? 2u : 1u);
                    float low_tip[3] = {0.0f, 1.0e30f, 0.0f};
                    const float viscosity = d.fluid == GoreFluid::kZombie || d.fluid == GoreFluid::kSap ? 0.45f : 1.0f;
                    for (unsigned k = 0; k < runs; ++k) {
                        const float off = (random_wobble(seed) - 0.5f) * r * 1.3f;
                        const float len = r * (0.6f + 1.8f * random_wobble(seed)) * (1.0f - std::exp(-age * 0.9f * viscosity)) *
                                          (d.kind == GoreFxDecal::kRun ? 1.8f : 1.0f);
                        if (len < r * 0.08f) continue;
                        const float width = r * (0.05f + 0.05f * random_wobble(seed));
                        constexpr unsigned N = 5;
                        float pts[N][3], wid[N], al[N];
                        for (unsigned i = 0; i < N; ++i) {
                            const float t = static_cast<float>(i) / (N - 1);
                            for (int q = 0; q < 3; ++q) pts[i][q] = c[q] + w[q] * off + g[q] * (r * 0.3f + len * t) + n[q] * 0.002f;
                            wid[i] = width * (1.0f - 0.45f * t);
                            al[i] = alpha * fade * (0.95f - 0.2f * t);
                        }
                        ribbon(list, pts, pts, wid, al, N, rgb, rgb, kGoreLiquidTile);
                        float bead[6][3];
                        for (unsigned i = 0; i < 6; ++i) {
                            const float a = i * pi / 3.0f;
                            for (int q = 0; q < 3; ++q) bead[i][q] = pts[N - 1][q] + w[q] * std::cos(a) * width * 1.4f + g[q] * std::sin(a) * width * 1.8f;
                        }
                        fan(list, pts[N - 1], bead, 6, rgb, alpha * fade, alpha * fade * 0.8f, kGlowTile);
                        if (pts[N - 1][1] < low_tip[1]) std::copy_n(pts[N - 1], 3, low_tip);
                    }
                    // a primary run that ends above the floor drips from its lowest tip (deterministic: decal seed)
                    if (d.kind == GoreFxDecal::kRun && d.floor_known && low_tip[1] < 1.0e29f &&
                        low_tip[1] - d.floor_y > 0.25f && gore_fx_run_drips_.size() < 32) {
                        GoreFxDrip dp;
                        for (int q = 0; q < 3; ++q) dp.anchor[q] = low_tip[q] + n[q] * 0.03f;
                        dp.floor_y = d.floor_y;
                        dp.born = d.born + 1.2f; dp.life = 3.5f * viscosity_life(d.fluid); dp.period = 0.75f;
                        dp.radius = std::clamp(r * 0.06f, 0.025f, 0.06f);
                        dp.seed = d.seed ^ 0x5bd1e995u; dp.fluid = d.fluid;
                        gore_fx_run_drips_.push_back(dp);
                    }
                }
            }
            glint(c, n, u, r, fluid_gloss(d.fluid, dry), rgb, fade);
            stain_accents(d.fluid, c, r, dry, d.seed);
        }
        // sliding / impact smears
        for (const GoreFxSmear& sm : liquid.smears) {
            const float age = now - sm.born;
            if (age < 0.0f || age > kGoreFxStainLife + kGoreFxStainFade) continue;
            const float pg = sm.grow > 0.0f ? std::clamp(age / sm.grow, 0.0f, 1.0f) : 1.0f;
            float e[3];
            for (int k = 0; k < 3; ++k) e[k] = sm.start[k] + (sm.end[k] - sm.start[k]) * (1.0f - (1.0f - pg) * (1.0f - pg));
            const float dx = e[0] - sm.start[0], dz = e[2] - sm.start[2], len = std::hypot(dx, dz);
            if (len < 0.02f) continue;
            const float mid[3] = {(sm.start[0] + e[0]) * 0.5f, (sm.start[1] + e[1]) * 0.5f, (sm.start[2] + e[2]) * 0.5f};
            if (screen_r(mid, len * 0.5f + sm.width) < 1.0f) continue;
            const FluidLook& look = fluid_look(sm.fluid);
            const float dry = fluid_dryness(age, look.dry_time);
            float rgb[3], alpha;
            fluid_rgb(sm.fluid, dry, mid, rgb, alpha);
            const float fade = stain_fade(age) * sm.alpha;
            constexpr unsigned N = 8;
            float pts[N][3], wid[N], al[N];
            uint32_t seed = sm.seed ? sm.seed : 1u;
            const float sx = -dz / len, sz = dx / len;
            for (unsigned i = 0; i < N; ++i) {
                const float t = static_cast<float>(i) / (N - 1);
                const float wob = (random_wobble(seed) - 0.5f) * sm.width * 0.25f;
                pts[i][0] = sm.start[0] + dx * t + sx * wob; pts[i][2] = sm.start[2] + dz * t + sz * wob;
                pts[i][1] = sm.start[1] + (e[1] - sm.start[1]) * t + 0.006f;
                wid[i] = sm.width * (1.0f - 0.55f * t) * (0.85f + 0.3f * random_wobble(seed));
                al[i] = alpha * fade * (0.95f - 0.35f * t);
            }
            const float body[3] = {rgb[0] * 0.9f, rgb[1] * 0.9f, rgb[2] * 0.9f};
            ribbon(list_for(sm.fluid, gore_fx_stain_), pts, pts, wid, al, N, rgb, body, kGoreLiquidTile);
            const float t3[3] = {dx / len, 0.0f, dz / len};
            glint(mid, up, t3, len * 0.5f, fluid_gloss(sm.fluid, dry), rgb, fade);
        }
        // footprints
        for (const GoreFxFootprint& fp : liquid.footprints) {
            const float age = now - fp.born;
            if (age < 0.0f || age > fp.life) continue;
            if (screen_r(fp.position, fp.size) < 1.5f) continue;
            const float fade = fp.alpha * (1.0f - age / fp.life) * std::min(1.0f, (fp.life - age) / 2.0f + 0.2f);
            const float dry = fluid_dryness(age + 3.0f, fluid_look(fp.fluid).dry_time);   // a thin film: starts half dry
            float rgb[3], alpha;
            fluid_rgb(fp.fluid, dry, fp.position, rgb, alpha);
            const float fwd[3] = {std::sin(fp.yaw), 0.0f, std::cos(fp.yaw)}, side[3] = {std::cos(fp.yaw), 0.0f, -std::sin(fp.yaw)};
            const float lat = (fp.side ? 1.0f : -1.0f) * fp.size * 0.18f;
            auto ellipse = [&](float along, float rx, float rz, float a) {
                const float c[3] = {fp.position[0] + fwd[0] * along + side[0] * lat, fp.position[1] + 0.008f, fp.position[2] + fwd[2] * along + side[2] * lat};
                float ring[10][3];
                for (unsigned i = 0; i < 10; ++i) {
                    const float ang = i * 2.0f * pi / 10.0f;
                    for (int k = 0; k < 3; k += 2) ring[i][k] = c[k] + side[k] * std::cos(ang) * rx + fwd[k] * std::sin(ang) * rz;
                    ring[i][1] = c[1];
                }
                fan(list_for(fp.fluid, gore_fx_stain_), c, ring, 10, rgb, a, a * 0.75f, kGoreLiquidTile);
            };
            ellipse(fp.size * 0.16f, fp.size * 0.20f, fp.size * 0.30f, alpha * fade);
            ellipse(-fp.size * 0.30f, fp.size * 0.15f, fp.size * 0.15f, alpha * fade * 0.85f);
        }
        // drips: a bead swelling at the anchor, drops falling, a puddle that grows under it
        for (int drip_src = 0; drip_src < (gore_gpu_on ? 0 : 2); ++drip_src)
        for (const GoreFxDrip& dp : drip_src ? std::span<const GoreFxDrip>(gore_fx_run_drips_) : std::span<const GoreFxDrip>(fx.drips)) {
            const float age = now - dp.born;
            if (age < 0.0f || age > dp.life + kGoreFxStainLife + kGoreFxStainFade || dp.period <= 0.0f) continue;
            const float h = dp.anchor[1] - dp.floor_y;
            if (!(h > 0.05f)) continue;
            const float tf = std::sqrt(2.0f * h / 20.0f);
            const float floor_pt[3] = {dp.anchor[0], dp.floor_y + 0.007f, dp.anchor[2]};
            if (screen_r(dp.anchor, h + dp.radius * 12.0f) < 1.0f && screen_r(floor_pt, dp.radius * 12.0f) < 1.0f) continue;
            const FluidLook& look = fluid_look(dp.fluid);
            const unsigned drops = static_cast<unsigned>(std::min(dp.life, age) / dp.period) + 1u;
            unsigned landed = 0;
            float rgb[3], alpha;
            fluid_rgb(dp.fluid, 0.0f, dp.anchor, rgb, alpha);
            auto& air = list_for(dp.fluid, gore_fx_air_);
            for (unsigned k = 0; k < drops; ++k) {
                const float a = age - k * dp.period;
                if (a < 0.0f) continue;
                if (a >= tf) { ++landed; continue; }
                const float p[3] = {dp.anchor[0], dp.anchor[1] - 10.0f * a * a, dp.anchor[2]};
                const float b[3] = {p[0], p[1] + std::min(0.4f, 20.0f * a * 0.04f), p[2]};
                droplet(air, p, b, dp.radius, rgb, alpha);
            }
            if (age < dp.life) {   // swelling bead
                const float swell = std::fmod(age, dp.period) / dp.period;
                const float br = dp.radius * (0.6f + 0.8f * swell);
                const float bp[3] = {dp.anchor[0], dp.anchor[1] - br * 0.6f, dp.anchor[2]};
                const float bb[3] = {bp[0], bp[1] + br, bp[2]};
                droplet(air, bp, bb, br, rgb, alpha);
            }
            if (landed) {
                const float pr = std::min(dp.radius * 2.6f * std::sqrt(static_cast<float>(landed)), dp.radius * 14.0f);
                const float pa = age - tf;
                const float dry = fluid_dryness(std::max(0.0f, age - dp.life), look.dry_time);
                float prgb[3], palpha;
                fluid_rgb(dp.fluid, dry, floor_pt, prgb, palpha);
                const float fade = std::min(1.0f, pa * 4.0f) * stain_fade(std::max(0.0f, age - dp.life));
                float ring[12][3];
                uint32_t seed = dp.seed ? dp.seed : 1u;
                for (unsigned i = 0; i < 12; ++i) {
                    const float ang = i * 2.0f * pi / 12.0f, rr = pr * (0.78f + 0.3f * random_wobble(seed));
                    ring[i][0] = floor_pt[0] + std::cos(ang) * rr; ring[i][1] = floor_pt[1]; ring[i][2] = floor_pt[2] + std::sin(ang) * rr;
                }
                fan(list_for(dp.fluid, gore_fx_stain_), floor_pt, ring, 12, prgb, palpha * fade, palpha * fade * 0.85f, kGoreLiquidTile);
                const float t3[3] = {1.0f, 0.0f, 0.0f};
                glint(floor_pt, up, t3, pr, fluid_gloss(dp.fluid, dry), prgb, fade);
            }
        }

        // ================= airborne fluids =================
        // Short elemental fractures on the held model, fading as the parts separate.
        if (rich && !spfx.reduced_motion && spfx.flash) for (const auto& crack : fx.fractures) {
            const float u = (now - crack.born) / crack.life;
            if (!(u > 0 && u < 1) || screen_r(crack.points[1], crack.width * 20) < 2) continue;
            static constexpr float tint[5][3] = {{1,1,1},{1,0.26f,0.035f},{0.4f,0.55f,1},{0.25f,0.85f,1},{0.48f,1,0.08f}};
            const float* rgb = tint[std::min<unsigned>(crack.element, 4)];
            const float w = crack.width, a = std::min({1.0f, u * 5, (1 - u) * 2.1f});
            const float widths[] = {w * 0.2f, w, w * 0.68f, w * 0.18f};
            const float alpha[] = {a * 0.25f, a, a * 0.82f, 0};
            float points[4][3];
            for (unsigned j = 0; j < 4; ++j) for (unsigned k = 0; k < 3; ++k)
                points[j][k] = crack.points[j][k] + 0.001f * (cam[k] - crack.points[j][k]);
            ribbon(gore_fx_add_, points, points, widths, alpha, 4, rgb, rgb, kGlowTile);
        }
        // directional sheets: a fan of fluid opening along the blow, its front breaking into droplets
        for (const GoreFxSheet& sh : liquid.sheets) {
            const float a = now - sh.born;
            if (a <= 0.0f || a >= sh.life) continue;
            const float speed = std::sqrt(sh.velocity[0] * sh.velocity[0] + sh.velocity[1] * sh.velocity[1] + sh.velocity[2] * sh.velocity[2]);
            if (speed < 1e-3f) continue;
            const float reach = speed * a;
            if (screen_r(sh.origin, reach + sh.width) < 1.0f) continue;
            const float t = a / sh.life;
            float rgb[3], alpha;
            fluid_rgb(sh.fluid, 0.0f, sh.origin, rgb, alpha);
            const float gloss = fluid_gloss(sh.fluid, 0.0f);
            const float head[3] = {std::min(1.0f, rgb[0] * (1.0f + 0.5f * gloss) + 0.04f * gloss), std::min(1.0f, rgb[1] * (1.0f + 0.4f * gloss)),
                                   std::min(1.0f, rgb[2] * (1.0f + 0.4f * gloss))};
            auto& list = list_for(sh.fluid, gore_fx_air_);
            constexpr unsigned M = 7;
            auto at = [&](float theta, float tt, float lateral, float out_p[3]) {
                const float ct = std::cos(theta), st = std::sin(theta);
                const float vx = sh.velocity[0] * ct - sh.velocity[2] * st, vz = sh.velocity[0] * st + sh.velocity[2] * ct;
                const float hl = std::max(1e-3f, std::hypot(vx, vz));
                out_p[0] = sh.origin[0] + vx * tt - vz / hl * lateral;
                out_p[2] = sh.origin[2] + vz * tt + vx / hl * lateral;
                out_p[1] = std::max(sh.floor_y + 0.02f, sh.origin[1] + sh.velocity[1] * tt - 0.5f * sh.gravity * tt * tt);
            };
            SP front[M], back[M]; bool ok = true;
            float alpha_f[M];
            uint32_t seed = sh.seed ? sh.seed : 1u;
            for (unsigned i = 0; i < M && ok; ++i) {
                const float s = static_cast<float>(i) / (M - 1) * 2.0f - 1.0f;
                const float theta = s * sh.spread;
                const float jag = 0.82f + 0.3f * random_wobble(seed);
                float pf[3], pb[3], ppf[3], ppb[3];
                const float ta = a * jag, tb = a * 0.35f, pa = std::max(0.0f, a - step) * jag, pbt = std::max(0.0f, a - step) * 0.35f;
                at(theta, ta, s * sh.width * 0.5f * t, pf); at(theta, pa, s * sh.width * 0.5f * t, ppf);
                at(theta * 0.6f, tb, s * sh.width * 0.2f, pb); at(theta * 0.6f, pbt, s * sh.width * 0.2f, ppb);
                ok = proj(pf, ppf, front[i]) && proj(pb, ppb, back[i]);
                alpha_f[i] = alpha * (1.0f - t * t) * (1.0f - 0.55f * std::fabs(s));
            }
            if (!ok) continue;
            for (unsigned i = 0; i + 1 < M; ++i) {
                const float u0 = 0.06f + 0.88f * i / (M - 1), u1 = 0.06f + 0.88f * (i + 1) / (M - 1);
                put(list, back[i], rgb, alpha_f[i] * 0.45f, kGoreLiquidTile, u0, 0.1f);
                put(list, front[i], head, alpha_f[i], kGoreLiquidTile, u0, 0.75f);
                put(list, front[i + 1], head, alpha_f[i + 1], kGoreLiquidTile, u1, 0.75f);
                put(list, back[i], rgb, alpha_f[i] * 0.45f, kGoreLiquidTile, u0, 0.1f);
                put(list, front[i + 1], head, alpha_f[i + 1], kGoreLiquidTile, u1, 0.75f);
                put(list, back[i + 1], rgb, alpha_f[i + 1] * 0.45f, kGoreLiquidTile, u1, 0.1f);
            }
            // breakup: droplets running ahead of the front in the second half of the sheet's life
            if (t > 0.35f) {
                const unsigned nd = rich ? 5u : 2u;
                for (unsigned k = 0; k < nd; ++k) {
                    const float s = random_wobble(seed) * 2.0f - 1.0f;
                    const float tt = a * (1.02f + 0.18f * random_wobble(seed));
                    float p[3], b[3];
                    at(s * sh.spread * 1.1f, tt, s * sh.width * 0.5f, p);
                    at(s * sh.spread * 1.1f, std::max(0.0f, tt - 0.03f), s * sh.width * 0.5f, b);
                    droplet(list, p, b, sh.width * (0.05f + 0.05f * random_wobble(seed)), head, alpha * (1.0f - t));
                }
            }
        }
        // large ballistic droplets with a landing crown and a splat
        for (const GoreFxDroplet& dr : liquid.droplets) {
            const float a = now - dr.born;
            if (a < 0.0f) continue;
            auto at = [&](float t, float p[3]) {
                for (int k = 0; k < 3; ++k) p[k] = dr.origin[k] + dr.velocity[k] * t;
                p[1] -= 0.5f * dr.gravity * t * t;
                p[1] = std::max(p[1], dr.floor_y);
            };
            if (a < dr.flight) {
                float p[3], b[3];
                at(a, p); at(std::max(0.0f, a - 0.03f), b);
                if (screen_r(p, dr.radius) < 0.3f) continue;
                float rgb[3], alpha;
                fluid_rgb(dr.fluid, 0.0f, p, rgb, alpha);
                const float g = fluid_gloss(dr.fluid, 0.0f);
                const float hi[3] = {std::min(1.0f, rgb[0] * (1.0f + 0.4f * g)), std::min(1.0f, rgb[1] * (1.0f + 0.3f * g)), std::min(1.0f, rgb[2] * (1.0f + 0.3f * g))};
                droplet(list_for(dr.fluid, gore_fx_air_), p, b, dr.radius, hi, std::min(1.0f, alpha + 0.08f));
                continue;
            }
            const float la = a - dr.flight;
            if (la > kGoreFxStainLife + kGoreFxStainFade) continue;
            float l[3];
            at(dr.flight, l);
            if (screen_r(l, dr.radius * 6.0f) < 0.6f) continue;
            const FluidLook& look = fluid_look(dr.fluid);
            if (dr.splash && la < 0.3f && rich) {   // crown
                float rgb[3], alpha;
                fluid_rgb(dr.fluid, 0.0f, l, rgb, alpha);
                for (unsigned k = 0; k < 3; ++k) {
                    const float ang = k * 2.0944f + hash01(dr.seed + k) * 0.9f, hs = 1.2f + 1.4f * hash01(dr.seed * 3u + k), vs = 2.2f + 1.6f * hash01(dr.seed * 7u + k);
                    const float tt = la, pt = std::max(0.0f, la - 0.03f);
                    const float p[3] = {l[0] + std::cos(ang) * hs * tt, l[1] + vs * tt - 10.0f * tt * tt, l[2] + std::sin(ang) * hs * tt};
                    const float b[3] = {l[0] + std::cos(ang) * hs * pt, l[1] + vs * pt - 10.0f * pt * pt, l[2] + std::sin(ang) * hs * pt};
                    if (p[1] < l[1]) continue;
                    droplet(list_for(dr.fluid, gore_fx_air_), p, b, dr.radius * 0.35f, rgb, alpha * (1.0f - la / 0.3f));
                }
            }
            const float dry = fluid_dryness(la, look.dry_time);
            float rgb[3], alpha;
            fluid_rgb(dr.fluid, dry, l, rgb, alpha);
            const float sp = gore_spread(la, 0.1f), r = dr.radius * 2.4f * sp;
            const float sv = std::hypot(dr.velocity[0], dr.velocity[2]);
            const float ux = sv > 1e-3f ? dr.velocity[0] / sv : 1.0f, uz = sv > 1e-3f ? dr.velocity[2] / sv : 0.0f;
            const float stretch = 1.0f + std::clamp(sv * 0.12f, 0.0f, 1.4f);
            const float c[3] = {l[0], l[1] + 0.004f, l[2]};
            float ring[8][3];
            uint32_t seed = dr.seed ? dr.seed : 1u;
            for (unsigned i = 0; i < 8; ++i) {
                const float ang = i * pi / 4.0f, j = 0.75f + 0.45f * random_wobble(seed);
                const float along = (std::cos(ang) * stretch + 0.35f * (stretch - 1.0f)) * r * j, side = std::sin(ang) * r * j / std::sqrt(stretch);
                ring[i][0] = c[0] + ux * along - uz * side; ring[i][1] = c[1]; ring[i][2] = c[2] + uz * along + ux * side;
            }
            fan(list_for(dr.fluid, gore_fx_stain_), c, ring, 8, rgb, alpha * stain_fade(la), alpha * stain_fade(la) * 0.85f, kGoreLiquidTile);
        }
        // arterial pulses following the moving wound
        for (const GoreFxPulse& pu : liquid.pulses) {
            const float age = now - pu.born;
            if (age < 0.0f || pu.period <= 0.0f || age > pu.period * pu.pulses + 0.8f) continue;
            auto wound_at = [&](float t, float p[3]) {
                if (pu.settle > 0.0f && t >= pu.settle) { std::copy_n(pu.rest, 3, p); return; }
                for (int k = 0; k < 3; ++k) p[k] = pu.wound[k] + pu.wound_vel[k] * t;
                p[1] = std::max(pu.floor_y, p[1] - 0.5f * pu.gravity * t * t);
            };
            float w0[3];
            wound_at(age, w0);
            if (screen_r(w0, pu.speed * 0.6f) < 1.0f) continue;
            float rgb[3], alpha;
            fluid_rgb(pu.fluid, 0.0f, w0, rgb, alpha);
            const float head[3] = {std::min(1.0f, rgb[0] * 1.25f + 0.03f), std::min(1.0f, rgb[1] * 1.1f), std::min(1.0f, rgb[2] * 1.1f)};
            const float body[3] = {rgb[0] * 0.8f, rgb[1] * 0.8f, rgb[2] * 0.8f};
            constexpr float kEmit = 0.09f, kLife = 0.55f, kG = 20.0f;
            for (unsigned k = 0; k < pu.pulses; ++k) {
                const float tb = k * pu.period, ak = age - tb;
                if (ak <= 0.0f) break;
                if (ak > kEmit + kLife) continue;
                const float s = std::pow(0.78f, static_cast<float>(k));
                const float vel[3] = {pu.dir[0] * pu.speed * s, pu.dir[1] * pu.speed * s, pu.dir[2] * pu.speed * s};
                constexpr unsigned N = 7;
                const float tau_hi = std::min(ak, kEmit), tau_lo = std::max(0.0f, ak - kLife);
                if (tau_hi - tau_lo < 0.006f) continue;
                float pts[N][3], prv[N][3], wid[N], al[N];
                for (unsigned i = 0; i < N; ++i) {
                    // i = 0: the oldest (furthest) particle, i = N - 1: the newest, at the wound
                    const float tau = tau_lo + (tau_hi - tau_lo) * static_cast<float>(i) / (N - 1);
                    const float fl = ak - tau, pfl = std::max(0.0f, fl - step);
                    float wp[3];
                    wound_at(tb + tau, wp);
                    for (int q = 0; q < 3; ++q) { pts[i][q] = wp[q] + vel[q] * fl; prv[i][q] = wp[q] + vel[q] * pfl; }
                    pts[i][1] = std::max(pu.floor_y + 0.01f, pts[i][1] - 0.5f * kG * fl * fl);
                    prv[i][1] = std::max(pu.floor_y + 0.01f, prv[i][1] - 0.5f * kG * pfl * pfl);
                    const float u = static_cast<float>(i) / (N - 1);
                    wid[i] = pu.width * s * (0.35f + 0.65f * std::sin(pi * (0.15f + 0.85f * u)));
                    al[i] = alpha * (0.35f + 0.65f * u) * (1.0f - std::clamp((fl - 0.3f) / 0.25f, 0.0f, 1.0f));
                }
                // reverse so the head (the leading, oldest particle) is last
                float rp[N][3], rpp[N][3], rw[N], ra[N];
                for (unsigned i = 0; i < N; ++i) { std::copy_n(pts[N - 1 - i], 3, rp[i]); std::copy_n(prv[N - 1 - i], 3, rpp[i]); rw[i] = wid[N - 1 - i]; ra[i] = al[N - 1 - i]; }
                ribbon(list_for(pu.fluid, gore_fx_air_), rp, rpp, rw, ra, N, head, body, kGlowTile);
            }
        }
        // ribbons trailing moving fragments
        for (const GoreFxTrail& tr : liquid.trails) {
            const float age = now - tr.born;
            if (age <= 0.0f || age > tr.flight + tr.length) continue;
            auto at = [&](float t, float p[3]) {
                for (int k = 0; k < 3; ++k) p[k] = tr.origin[k] + tr.velocity[k] * t;
                p[1] = std::max(tr.floor_y + 0.02f, p[1] - 0.5f * tr.gravity * t * t);
            };
            const float th = std::min(age, tr.flight), tt = std::max(0.0f, age - tr.length);
            if (th - tt < 0.01f) continue;
            float hp[3];
            at(th, hp);
            if (screen_r(hp, tr.length * 10.0f) < 1.0f) continue;
            float rgb[3], alpha;
            fluid_rgb(tr.fluid, 0.0f, hp, rgb, alpha);
            const float body[3] = {rgb[0] * 0.78f, rgb[1] * 0.78f, rgb[2] * 0.78f};
            constexpr unsigned N = 7;
            float pts[N][3], prv[N][3], wid[N], al[N];
            for (unsigned i = 0; i < N; ++i) {
                const float u = static_cast<float>(i) / (N - 1), t = tt + (th - tt) * u;
                at(t, pts[i]); at(std::max(0.0f, t - step), prv[i]);
                wid[i] = tr.width * std::sin(pi * (0.1f + 0.85f * u));
                al[i] = alpha * (0.2f + 0.8f * u) * (age > tr.flight ? 1.0f - (age - tr.flight) / tr.length : 1.0f);
            }
            ribbon(list_for(tr.fluid, gore_fx_air_), pts, prv, wid, al, N, rgb, body, kGlowTile);
        }
        // impact-generated secondary splashes: crown of droplets + an expanding wet ring that stays as a splat
        for (const GoreFxSplash& sp : liquid.splashes) {
            const float a = now - sp.born;
            if (a < 0.0f || a > kGoreFxStainLife + kGoreFxStainFade) continue;
            if (screen_r(sp.position, sp.radius * 3.0f) < 1.0f) continue;
            const FluidLook& look = fluid_look(sp.fluid);
            float rgb[3], alpha;
            if (a < sp.life) {
                fluid_rgb(sp.fluid, 0.0f, sp.position, rgb, alpha);
                const unsigned n = std::min<unsigned>(sp.droplets, rich ? 16u : 8u);
                const float* nn = sp.normal;
                float t1[3] = {-nn[2], 0.0f, nn[0]};
                float tl = std::hypot(t1[0], t1[2]);
                if (tl < 1e-3f) { t1[0] = 1.0f; t1[2] = 0.0f; tl = 1.0f; }
                t1[0] /= tl; t1[2] /= tl;
                const float t2[3] = {nn[1] * t1[2] - nn[2] * t1[1], nn[2] * t1[0] - nn[0] * t1[2], nn[0] * t1[1] - nn[1] * t1[0]};
                const float k_s = sp.radius / 0.35f;
                for (unsigned k = 0; k < n; ++k) {
                    const float ang = (k + hash01(sp.seed + k)) * 2.0f * pi / n;
                    const float hs = (1.4f + 1.8f * hash01(sp.seed * 5u + k)) * k_s, vs = (2.4f + 2.2f * hash01(sp.seed * 9u + k)) * k_s;
                    auto pos = [&](float t, float p[3]) {
                        const float hx = std::cos(ang) * hs * t, hz = std::sin(ang) * hs * t, hv = vs * t - 10.0f * t * t;
                        for (int q = 0; q < 3; ++q) p[q] = sp.position[q] + t1[q] * hx + t2[q] * hz + nn[q] * hv;
                    };
                    float p[3], b[3];
                    pos(a, p); pos(std::max(0.0f, a - 0.03f), b);
                    if (vs * a - 10.0f * a * a < 0.0f) continue;   // back on the surface
                    droplet(list_for(sp.fluid, gore_fx_air_), p, b, sp.radius * (0.07f + 0.05f * hash01(sp.seed + 3u * k)), rgb,
                            alpha * (1.0f - a / sp.life));
                }
            }
            const float dry = fluid_dryness(a, look.dry_time);
            fluid_rgb(sp.fluid, dry, sp.position, rgb, alpha);
            const float r = sp.radius * (0.45f + 0.75f * gore_spread(a, 0.18f));
            const float c[3] = {sp.position[0] + sp.normal[0] * 0.005f, sp.position[1] + sp.normal[1] * 0.005f, sp.position[2] + sp.normal[2] * 0.005f};
            float ring[12][3];
            uint32_t seed = sp.seed ? sp.seed : 1u;
            float t1[3] = {1.0f, 0.0f, 0.0f}, t2[3] = {0.0f, 0.0f, 1.0f};
            if (std::fabs(sp.normal[1]) < 0.9f) {
                const float l = std::hypot(-sp.normal[2], sp.normal[0]);
                if (l > 1e-3f) {   // a zero (or non-finite) normal keeps the flat frame above
                    t1[0] = -sp.normal[2] / l; t1[2] = sp.normal[0] / l;
                    t2[0] = sp.normal[1] * t1[2]; t2[1] = sp.normal[2] * t1[0] - sp.normal[0] * t1[2]; t2[2] = -sp.normal[1] * t1[0];
                }
            }
            for (unsigned i = 0; i < 12; ++i) {
                const float ang = i * 2.0f * pi / 12.0f, rr = r * (0.72f + 0.38f * random_wobble(seed));
                for (int q = 0; q < 3; ++q) ring[i][q] = c[q] + t1[q] * std::cos(ang) * rr + t2[q] * std::sin(ang) * rr;
            }
            const float fade = stain_fade(a);
            fan(list_for(sp.fluid, gore_fx_stain_), c, ring, 12, rgb, alpha * fade, alpha * fade * 0.8f, kGoreLiquidTile);
            glint(c, sp.normal, t1, r, fluid_gloss(sp.fluid, dry), rgb, fade);
            stain_accents(sp.fluid, c, r, dry, sp.seed);
        }
        // fine mist: alpha-blended soft puffs in the fluid's colour (never additive white clouds), bounded in count and
        // screen size; the lower levels draw one coarse puff per record instead of two finer lobes
        {
            unsigned drawn = 0;
            const unsigned max_mist = rich ? 24u : 10u;
            for (size_t m = liquid.mists.size(); m-- > 0 && drawn < max_mist;) {
                const GoreFxMist& mi = liquid.mists[m];
                const float a = now - mi.born;
                if (a < 0.0f || a >= mi.life) continue;
                const float t = a / mi.life, ease = 1.0f - (1.0f - t) * (1.0f - t);
                float c[3];
                for (int k = 0; k < 3; ++k) c[k] = mi.origin[k] + mi.velocity[k] * mi.life * 0.5f * ease;
                c[1] += mi.rise * ease;
                const float wr = mi.radius * (0.38f + 0.52f * ease);
                const float pr = screen_r(c, wr);
                if (pr < 1.5f) continue;
                ++drawn;
                float rgb[3], alpha;
                fluid_rgb(mi.fluid, 0.0f, c, rgb, alpha);
                const FluidLook& look = fluid_look(mi.fluid);
                if (mi.fluid == GoreFluid::kAcid) for (int k = 0; k < 3; ++k) rgb[k] = rgb[k] * 0.6f + look.accent[k] * 0.4f * ambient;
                float al = std::min(0.20f, mi.density * 0.34f) * (1.0f - t) * std::sqrt(1.0f - t) * std::min(1.0f, a / 0.06f);
                const float cap = 384.0f * 0.11f;                          // overdraw: a mist puff never fills the screen
                if (pr > cap) al *= (cap / pr) * (cap / pr);
                if (al < 0.01f) continue;
                auto& list = list_for(mi.fluid, gore_fx_air_);
                const unsigned lobes = rich ? 2u : 1u, seg = rich ? 12u : 8u;
                for (unsigned lb = 0; lb < lobes; ++lb) {
                    float lc[3] = {c[0], c[1], c[2]};
                    const float lr = lobes > 1 ? wr * (lb ? 0.7f : 1.0f) : wr * 1.15f;
                    if (lb) { lc[0] += (hash01(mi.seed) - 0.5f) * wr * 0.8f; lc[1] += wr * 0.25f; lc[2] += (hash01(mi.seed + 1u) - 0.5f) * wr * 0.8f; }
                    SP s;
                    float pc[3];
                    const float old = std::max(0.0f, a - step) / mi.life;
                    const float delta = ease - old * (2.0f - old);
                    for (int k = 0; k < 3; ++k) pc[k] = lc[k] - mi.velocity[k] * mi.life * 0.5f * delta;
                    pc[1] -= mi.rise * delta;
                    if (lb) {
                        const float growth = mi.radius * 0.8f * delta;
                        pc[0] -= (hash01(mi.seed) - 0.5f) * growth * 0.8f;
                        pc[1] -= growth * 0.25f;
                        pc[2] -= (hash01(mi.seed + 1u) - 0.5f) * growth * 0.8f;
                    }
                    if (!proj(lc, pc, s)) continue;
                    const float r = lr * s.oow * xs;
                    for (unsigned i = 0; i < seg; ++i) {
                        const float a0 = i * 2.0f * pi / seg, a1 = (i + 1) * 2.0f * pi / seg;
                        put(list, s, rgb, al * (lobes > 1 ? 1.0f : 0.85f), kGlowTile, 0.5f, 0.5f);
                        put(list, s, rgb, 0.0f, kGlowTile, 0.5f + 0.48f * std::cos(a0), 0.5f + 0.48f * std::sin(a0), std::cos(a0) * r, std::sin(a0) * r * 0.85f);
                        put(list, s, rgb, 0.0f, kGlowTile, 0.5f + 0.48f * std::cos(a1), 0.5f + 0.48f * std::sin(a1), std::cos(a1) * r, std::sin(a1) * r * 0.85f);
                    }
                }
            }
        }

        // signature bursts of the destruction sequences (gore-core): 0 coloured shockwave, 8 mist / implosion (with a life),
        // 9 lingering dust / vapour / soul puffs (life >= 0.5 s). The additive host-glow burst pass skips these kinds since
        // the white-cloud report (2026-11-29); here they are straight-alpha, tinted by the scene light, capped in opacity and
        // screen size, so they never stack into white clouds. Short hit puffs (life < 0.5 s) stay off.
        {
            unsigned drawn = 0;
            for (size_t bi = f.gore.bursts.size(); bi-- > 0 && drawn < (rich ? 16u : 8u);) {
                const GoreBurst& b = f.gore.bursts[bi];
                const bool ring = b.kind == 0, mist = b.kind == kGoreMistBurst && b.life > 0.0f, puff = b.kind == kGoreHitPuff && b.life >= 0.5f;
                if ((!ring && !mist && !puff) || (gore_gpu_on && gore_sprays(b))) continue;      // a real spray instead: gore_gpu.inl
                if (ring && (gore_gpu_on || blast_covers(b.origin))) continue;      // a flat coloured disc: the filmed explosions and the real sprays do not need it
                const float life = ring ? 0.5f : b.life;
                const float a = now - b.born;
                if (a < 0.0f || a >= life) continue;
                const float t = a / life, ease = 1.0f - (1.0f - t) * (1.0f - t);
                const float rgb[3] = {std::min(1.0f, b.colour[0] * ambient), std::min(1.0f, b.colour[1] * ambient), std::min(1.0f, b.colour[2] * ambient)};
                if (ring) {
                    const float r0 = b.radius * (0.3f + 1.7f * ease), w = b.radius * 0.2f * (1.0f - 0.5f * t);
                    if (screen_r(b.origin, r0 + w) < 2.0f) continue;
                    ++drawn;
                    const float al = 0.45f * (1.0f - t) * (1.0f - t);
                    constexpr unsigned N = 20;
                    SP in[N], outr[N]; bool ok[N];
                    for (unsigned i = 0; i < N; ++i) {
                        const float ang = i * 2.0f * pi / N, c0 = std::cos(ang), s0 = std::sin(ang);
                        const float pi_[3] = {b.origin[0] + c0 * (r0 - w), b.origin[1], b.origin[2] + s0 * (r0 - w)};
                        const float po[3] = {b.origin[0] + c0 * (r0 + w), b.origin[1], b.origin[2] + s0 * (r0 + w)};
                        ok[i] = proj(pi_, pi_, in[i]) && proj(po, po, outr[i]);
                    }
                    for (unsigned i = 0; i < N; ++i) {
                        const unsigned j = (i + 1) % N;
                        if (!ok[i] || !ok[j]) continue;
                        put(gore_fx_air_, in[i], rgb, 0.0f, kGlowTile, 0.5f, 0.5f); put(gore_fx_air_, outr[i], rgb, al, kGlowTile, 0.5f, 0.5f);
                        put(gore_fx_air_, outr[j], rgb, al, kGlowTile, 0.5f, 0.5f);
                        put(gore_fx_air_, in[i], rgb, 0.0f, kGlowTile, 0.5f, 0.5f); put(gore_fx_air_, outr[j], rgb, al, kGlowTile, 0.5f, 0.5f);
                        put(gore_fx_air_, in[j], rgb, 0.0f, kGlowTile, 0.5f, 0.5f);
                    }
                    continue;
                }
                float c[3] = {b.origin[0] + b.dir[0] * b.radius * 0.6f * ease, b.origin[1] + b.rise * ease, b.origin[2] + b.dir[2] * b.radius * 0.6f * ease};
                const bool implode = mist && life < 0.3f;
                const float wr = b.radius * (implode ? 0.90f - 0.65f * t : 0.36f + 0.54f * ease);
                const float pr = screen_r(c, wr);
                if (pr < 1.5f) continue;
                ++drawn;
                float al = (mist ? 0.17f : 0.14f) * (1.0f - t) * std::sqrt(1.0f - t) * std::min(1.0f, a / 0.05f);
                const float cap = 384.0f * 0.11f;
                if (pr > cap) al *= (cap / pr) * (cap / pr);
                SP sc;
                if (al < 0.01f || !proj(c, c, sc)) continue;
                const float r = wr * sc.oow * xs;
                const unsigned seg = rich ? 12u : 8u;
                for (unsigned i = 0; i < seg; ++i) {
                    const float a0 = i * 2.0f * pi / seg, a1 = (i + 1) * 2.0f * pi / seg;
                    put(gore_fx_air_, sc, rgb, al, kGlowTile, 0.5f, 0.5f);
                    put(gore_fx_air_, sc, rgb, 0.0f, kGlowTile, 0.5f + 0.48f * std::cos(a0), 0.5f + 0.48f * std::sin(a0), std::cos(a0) * r, std::sin(a0) * r * 0.85f);
                    put(gore_fx_air_, sc, rgb, 0.0f, kGlowTile, 0.5f + 0.48f * std::cos(a1), 0.5f + 0.48f * std::sin(a1), std::cos(a1) * r, std::sin(a1) * r * 0.85f);
                }
            }
        }

        // ================= submit: three batched draws through the reused dynamic vertex ring =================
        auto flush = [&](std::vector<Vertex>& list, int kind) {
            if (list.empty()) return;
            uint32_t first = 0;
            const uint32_t count = static_cast<uint32_t>(list.size());
            Vertex* d = dyn(count, first);
            if (!d) return;
            std::memcpy(d, list.data(), list.size() * sizeof(Vertex));
            bind_vb(1);
            // straight alpha for stains and airborne liquid (the 0x800000 particle state is premultiplied: soft puffs
            // would turn into opaque discs); source alpha plus the scene for the additive residue
            DrawState ds = particle_state(0, kind == 2 ? 0x800000u : 0u);
            ds.zwrite = false;
            if (kind == 2) { ds.blend_src = 1; ds.blend_dst = 4; ds.depth_test = true; }
            DrawCB cb{};
            cb.flags = F_SCREEN | F_AFFINE;
            if (submit(ds, cb, &gore_tex, nullptr, false, fog_on)) {
                cmd->DrawInstanced(count, 1, first, 0);
                if (kind != 0 && out.particle_mask) mask_draws.push_back({first, count, ds, cb, gore_tex});
            }
        };
        flush(gore_fx_stain_, 0);
        flush(gore_fx_air_, 1);
        flush(gore_fx_add_, 2);
        static const bool perf = std::getenv("GDL_GORE_PERF") != nullptr;
        if (perf && gore_fx_cur_ == &gore_fx_demo_) {
            unsigned ok = 0;
            for (const auto& h : gore_fx_hits_) ok += h.second.ok;
            std::fprintf(stderr, "GORE FX DEMO: stain %zu air %zu add %zu verts, wall decals %u of %zu resolved (sphere %u static %u hit %u facing %u flat %u support %u ok %u)\n", gore_fx_stain_.size(),
                         gore_fx_air_.size(), gore_fx_add_.size(), ok, gore_fx_hits_.size(), gore_fx_dbg_[0], gore_fx_dbg_[1], gore_fx_dbg_[2],
                         gore_fx_dbg_[3], gore_fx_dbg_[4], gore_fx_dbg_[5], gore_fx_dbg_[6]);
        }
        if (perf) {
            static uint32_t n = 0;
            if ((++n % 30u) == 0u) {
                unsigned ok = 0;
                for (const auto& h : gore_fx_hits_) ok += h.second.ok;
                std::fprintf(stderr, "GORE FX: stain %zu air %zu add %zu verts | decal cache %zu ok %u (sphere %u static %u hit %u facing %u flat %u support %u ok %u) run drips %zu\n",
                             gore_fx_stain_.size(), gore_fx_air_.size(), gore_fx_add_.size(), gore_fx_hits_.size(), ok, gore_fx_dbg_[0],
                             gore_fx_dbg_[1], gore_fx_dbg_[2], gore_fx_dbg_[3], gore_fx_dbg_[4], gore_fx_dbg_[5], gore_fx_dbg_[6], gore_fx_run_drips_.size());
            }
        }
    }
