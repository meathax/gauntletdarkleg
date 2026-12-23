    // ---- summoning (kSummoningEffects): per-object constants for materialising creatures and charging generators
    struct SummonTarget {
        uint32_t node = 0, rgb = 0;
        uint32_t form = 0, glow = 0;          // 0..255; form 0 = not materialising, glow 0 = no generator glow
        float origin[4] = {}, up[4] = {};
    };
    std::vector<SummonTarget> summon_targets_;
    static uint32_t pack_rgb(const std::array<float, 3>& c) {
        uint32_t rgb = 0;
        for (unsigned k = 0; k < 3; ++k) rgb |= static_cast<uint32_t>(std::clamp(c[k], 0.0f, 1.0f) * 255.0f + 0.5f) << (k * 8);
        return rgb;
    }
    void gather_summon_targets(const SceneFrame& f, const ViewState& v, unsigned effects) {
        summon_targets_.clear();
        // spawn-in is only the flash-and-sparks pop now: no dissolve-in and no generator mesh glow (user, 2026-11-26)
        (void)f; (void)v; (void)effects;
    }
    // Summoning geometry, part of the additive gore glow draw (bloom, upscaler reactive mask and motion vectors as the
    // other host glows): per spawn only the "pop" - a flash at the body and sparks thrown out of it. The generator
    // charge-up, dissolve-in, shockwaves, pillar and arc were removed (user, 2026-11-26). room() guards every write.
    template <class Project, class Visible>
    void draw_summoning(const SceneFrame& f, Vertex* out, uint32_t& count, size_t capacity, Project& project,
                        Visible& visible, float xs, unsigned sparks) {
        constexpr float pi = 3.14159265358979323846f;
        const float time = f.state.game_time;
        const float dt = gore_step;   // to the previous picture: motion vectors
        auto room = [&](size_t n) { return count + n <= capacity; };
        auto hot_of = [](const float* c, float* hot) { for (unsigned k = 0; k < 3; ++k) hot[k] = std::min(1.0f, c[k] * 0.5f + 0.5f); };
        // a screen-facing glow disc of a world radius (the glow tile gives the falloff)
        auto glow_disc = [&](const float c[3], float world_radius, const float colour[3], float alpha, unsigned rays) {
            Vertex mid;
            if (alpha <= 0.003f || !project(c, c, mid, colour, std::min(alpha, 1.0f))) return;
            const float r = world_radius * mid.pos[2] * xs;
            for (unsigned j = 0; j < rays; ++j) {
                if (!room(3)) return;
                Vertex* t = out + count;
                const float a = j * 2.0f * pi / rays, b = (j + 1) * 2.0f * pi / rays;
                t[0] = t[1] = t[2] = mid;
                const float ca = std::cos(a), sa = std::sin(a), cb = std::cos(b), sb = std::sin(b);
                t[1].pos[0] += ca * r; t[1].pos[1] += sa * r; t[1].uv2[0] += ca * r; t[1].uv2[1] += sa * r;
                t[2].pos[0] += cb * r; t[2].pos[1] += sb * r; t[2].uv2[0] += cb * r; t[2].uv2[1] += sb * r;
                gore_texture_uv(GoreMaterial::kGlow, 0.5f, 0.5f, t[0].uv);
                gore_texture_uv(GoreMaterial::kGlow, 0.5f + ca * 0.48f, 0.5f + sa * 0.48f, t[1].uv);
                gore_texture_uv(GoreMaterial::kGlow, 0.5f + cb * 0.48f, 0.5f + sb * 0.48f, t[2].uv);
                count += 3;
            }
        };
        // a tapering streak from head (full width) to tail (a point)
        auto streak = [&](const Vertex& head, const Vertex& tail, float width, float tail_alpha) {
            if (!room(3)) return;
            const float dx = tail.pos[0] - head.pos[0], dy = tail.pos[1] - head.pos[1];
            const float len = std::hypot(dx, dy);
            if (!(len > 0.05f)) return;
            const float nx = -dy / len * width, ny = dx / len * width;
            Vertex* t = out + count;
            t[0] = head; t[1] = head; t[2] = tail;
            t[0].pos[0] += nx; t[0].pos[1] += ny; t[0].uv2[0] += nx; t[0].uv2[1] += ny;
            t[1].pos[0] -= nx; t[1].pos[1] -= ny; t[1].uv2[0] -= nx; t[1].uv2[1] -= ny;
            t[2].shade *= tail_alpha;
            for (unsigned k = 0; k < 3; ++k) gore_texture_uv(GoreMaterial::kGlow, 0.5f, 0.5f, t[k].uv);
            count += 3;
        };
        for (const SummonEvent& s : f.gore.summons) {
            const float age = time - s.born;
            if (age < 0.0f || age >= kSummonLife || !visible(s.origin)) continue;
            const float* colour = s.colour.data();
            float hot[3];
            hot_of(colour, hot);
            const float body[3] = {s.origin[0], s.origin[1] + s.height * 0.5f, s.origin[2]};
            const float reach = std::max(s.radius, s.height * 0.6f);
            // no flash disc at the body: it read as a bright white glow above the spawn holes (user, 2026-11-27)
            (void)glow_disc;
            // sparks thrown out of the burst
            for (unsigned k = 0; k < sparks; ++k) {
                uint32_t h = (s.seed + k * 0x85EBCA6Bu) | 1u;
                const float theta = random_wobble(h) * 2.0f * pi, speed = (2.5f + 4.5f * random_wobble(h)) * reach * 0.5f;
                const float up = (2.0f + 5.0f * random_wobble(h)) * s.height * 0.5f, life = 0.45f + 0.4f * random_wobble(h);
                if (age >= life) continue;
                const float gravity = 9.0f * s.height;
                auto at = [&](float a, float p[3]) {
                    a = std::max(a, 0.0f);
                    p[0] = body[0] + std::cos(theta) * speed * a;
                    p[1] = body[1] - s.height * 0.2f + up * a - 0.5f * gravity * a * a;
                    p[2] = body[2] + std::sin(theta) * speed * a;
                };
                float hp[3], tp[3], op[3];
                at(age, hp); at(age - 0.10f, tp); at(age - dt, op);
                Vertex head, tail;
                const float al = 1.0f - age / life;
                if (project(hp, op, head, hot, al) && project(tp, tp, tail, colour, al))
                    streak(head, tail, std::clamp(xs * head.pos[2] * s.height * 0.016f, 0.5f, 1.8f), 0.0f);
            }
        }
    }

    // The creature / generator node is often an invisible parent of the drawn meshes: walk up (as the gore walk does).
    const SummonTarget* summon_target(const GuestRam& ram, const SceneObject& o) const {
        if (summon_targets_.empty()) return nullptr;
        uint32_t node = o.node;
        for (unsigned depth = 0; node && depth < 24; ++depth) {
            const auto it = std::lower_bound(summon_targets_.begin(), summon_targets_.end(), node,
                                             [](const SummonTarget& t, uint32_t n) { return t.node < n; });
            if (it != summon_targets_.end() && it->node == node) return &*it;
            if (!ram.ok(node, 0x1Cu)) break;
            node = depth == 0 ? o.parent : ram.u32(node + 0x18u);
        }
        return nullptr;
    }

    // ---- realm-select hub atmosphere (scene_realm_hub_fx.h): per-diorama god rays, fog, lights, bats, storms, grade
    realm_hub::HubFx hub_fx_;
    bool hub_built_ = false;        // hub_fx_ already built this frame (the sky curtain layer is drawn early, the rest after the scene)
    bool hub_sky_early_ = false;    // layer kSkyAlpha already drawn right after the sky ring
    bool hub_ring_seen_ = false;
    std::vector<std::pair<Mat34, char>> hub_key_fx_;   // stage-select keys drawn this frame (world matrix, realm letter): their subtle sparkle (pfx_draw)
    void realm_hub_pass(const GuestRam& ram, const SceneFrame& f, const ViewState& v, const ViewState& pv, float xs, float ys,
                        float cx, float cy, float pxs, float pys, float pcx, float pcy,
                        const D3D12_CPU_DESCRIPTOR_HANDLE* targets, const D3D12_CPU_DESCRIPTOR_HANDLE& dsv, unsigned layers = ~0u) {
        if (!hub_built_) realm_hub::build(f, v, [&](const SceneObject& o) { return geo.get(ram, o); }, hub_fx_);
        hub_built_ = true;
        if (hub_fx_.prims.empty() && hub_fx_.grade.weight <= 0.0f) return;
        auto gore_tex_it = tex_cache.find(kGoreTextureId);
        if (gore_tex_it == tex_cache.end())
            gore_tex_it = tex_cache.emplace(kGoreTextureId, upload(gore_texture_atlas().data(), kGoreAtlasWidth, kGoreAtlasHeight, 0xC0)).first;
        const Tex& glow = gore_tex_it->second;
        auto cloud_it = tex_cache.find(0xFFFFFFFCu);    // procedural cloud puffs (realm_hub::cloud_texture)
        if (cloud_it == tex_cache.end())
            cloud_it = tex_cache.emplace(0xFFFFFFFCu, upload(realm_hub::cloud_texture().data(), 512, 512, 0xC0)).first;
        const Tex& cloud = cloud_it->second;
        int cur_tex = 0, cur_var = 0;
        const float near_z = f.view.near_z > 0.0f ? f.view.near_z : 1.0f;
        struct P2 { float x, y, oow, px, py; };
        auto proj = [&](const float w[3], P2& o) {
            float a[3], b[3];
            mat_xform(v.view_matrix, w, a);
            mat_xform(pv.view_matrix, w, b);
            if (a[2] < near_z || b[2] < near_z) return false;
            o.oow = 1.0f / a[2];
            o.x = a[0] * o.oow * xs + cx; o.y = a[1] * o.oow * ys + cy;
            o.px = b[0] / b[2] * pxs + pcx; o.py = b[1] / b[2] * pys + pcy;
            return true;
        };
        auto put = [&](Vertex& vert, const P2& p, float dx, float dy, float u, float t, const float* c) {
            const float rgb[3] = {c[0], c[1], c[2]};
            screen_vertex(vert, p.x + dx, p.y + dy, p.oow, 0.0f, 0.0f, p.px + dx, p.py + dy, rgb, c[3]);
            if (cur_tex >= 2) {
                vert.uv[0] = static_cast<float>(cur_var & 15) + 0.002f + u * 0.996f;
                vert.uv[1] = static_cast<float>((cur_var >> 4) & 15) + 0.002f + t * 0.996f;
            } else if (cur_tex == 1) {
                vert.uv[0] = ((cur_var & 1) + 0.01f + u * 0.98f) * 0.5f;
                vert.uv[1] = ((cur_var >> 1) + 0.01f + t * 0.98f) * 0.5f;
            } else {
                gore_texture_uv(GoreMaterial::kGlow, u, t, vert.uv);
            }
        };
        const bool motion_was = no_motion;
        no_motion = true;
        bind_vb(1);
        static const unsigned layer_mask = [] { const char* e = std::getenv("GDL_SCENE_REALM_HUB_LAYERS"); return e && *e ? static_cast<unsigned>(std::strtoul(e, nullptr, 0)) : ~0u; }();   // diagnostic
        for (uint8_t layer = 0; layer < realm_hub::kLayers; ++layer) {
            if (!(layer_mask >> layer & 1u) || !(layers >> layer & 1u)) continue;
            if (layer == realm_hub::kGrade) {
                const auto& gr = hub_fx_.grade;
                if (gr.weight <= 0.001f) continue;
                cur_tex = 0; cur_var = 0;   // put() reads these: the grade quad must not inherit the last cloud layer's atlas UV
                constexpr int N = 8;
                uint32_t first = 0;
                Vertex* vv = dyn(N * N * 6, first);
                if (!vv) continue;
                uint32_t n = 0;
                auto col = [&](int i, int j, float out[4]) {
                    const float u = i / float(N) * 2.0f - 1.0f, w = j / float(N) * 2.0f - 1.0f;
                    const float r2 = std::min(1.0f, (u * u * 0.85f + w * w) * 0.6f);
                    const float e = r2 * r2 * (3.0f - 2.0f * r2);
                    for (int k = 0; k < 3; ++k) {
                        const float m = gr.centre[k] + (gr.edge[k] - gr.centre[k]) * e;
                        out[k] = 1.0f + (m - 1.0f) * gr.weight;
                    }
                    out[3] = 1.0f;
                };
                for (int j = 0; j < N; ++j) for (int i = 0; i < N; ++i) {
                    const int ci[6][2] = {{i, j}, {i + 1, j}, {i + 1, j + 1}, {i, j}, {i + 1, j + 1}, {i, j + 1}};
                    for (auto& q : ci) {
                        float c4[4]; col(q[0], q[1], c4);
                        const float sx = game_w * q[0] / N - wide_dx * 0.0f, sy = 384.0f * q[1] / N;
                        const P2 p{sx, sy, 1.0f / 4096.0f, sx, sy};
                        put(vv[n++], p, 0, 0, 0.5f, 0.5f, c4);
                    }
                }
                DrawState ds = particle_state(0, 0x800000u);
                ds.blend_src = 2; ds.blend_dst = 0; ds.depth_test = false; ds.zwrite = false;
                DrawCB cb{}; cb.flags = F_SCREEN | F_HOST_GLOW;
                if (submit(ds, cb, &glow, nullptr, false, false)) cmd->DrawInstanced(n, 1, first, 0);
                continue;
            }
            for (int texi = 0; texi < 4; ++texi) {
            cur_tex = texi;
            size_t count = 0;
            for (const auto& p : hub_fx_.prims) if (p.layer == layer && p.tex == texi) count += p.kind == realm_hub::Prim::kTri ? 3 : 6;
            if (!count) continue;
            uint32_t first = 0;
            Vertex* vv = dyn(static_cast<uint32_t>(count), first);
            if (!vv) continue;
            uint32_t n = 0;
            for (const auto& p : hub_fx_.prims) {
                if (p.layer != layer || p.tex != texi) continue;
                cur_var = p.variant;
                if (p.kind == realm_hub::Prim::kSprite) {
                    P2 c;
                    if (!proj(p.p[0], c)) continue;
                    const float hx = p.size[0] * xs * c.oow, hy = p.size[1] * ys * c.oow;
                    if (hx < 0.05f && hy < 0.05f) continue;
                    const float cr = std::cos(p.rot), sr = std::sin(p.rot);
                    const float corner[6][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 0}, {1, 1}, {0, 1}};
                    for (auto& q : corner) {
                        const float a = (q[0] * 2 - 1) * hx, b = (q[1] * 2 - 1) * hy;
                        put(vv[n++], c, a * cr - b * sr, a * sr + b * cr, q[0], q[1], p.rgba[0]);
                    }
                } else if (p.kind == realm_hub::Prim::kBeam) {
                    P2 a, b;
                    if (!proj(p.p[0], a) || !proj(p.p[1], b)) continue;
                    float dx = b.x - a.x, dy = b.y - a.y;
                    const float l = std::sqrt(dx * dx + dy * dy);
                    if (l < 1e-3f) continue;
                    dx /= l; dy /= l;
                    const float nx = -dy, ny = dx;
                    const float wa = std::max(0.6f, p.size[0] * xs * a.oow), wb = std::max(0.6f, p.size[1] * xs * b.oow);
                    put(vv[n++], a, -nx * wa, -ny * wa, 0, 0.5f, p.rgba[0]);
                    put(vv[n++], a, nx * wa, ny * wa, 1, 0.5f, p.rgba[0]);
                    put(vv[n++], b, nx * wb, ny * wb, 1, 0.5f, p.rgba[1]);
                    put(vv[n++], a, -nx * wa, -ny * wa, 0, 0.5f, p.rgba[0]);
                    put(vv[n++], b, nx * wb, ny * wb, 1, 0.5f, p.rgba[1]);
                    put(vv[n++], b, -nx * wb, -ny * wb, 0, 0.5f, p.rgba[1]);
                } else {
                    P2 q[3];
                    if (!proj(p.p[0], q[0]) || !proj(p.p[1], q[1]) || !proj(p.p[2], q[2])) continue;
                    for (auto& x : q) put(vv[n++], x, 0, 0, 0.5f, 0.5f, p.rgba[0]);
                }
            }
            if (!n) continue;
            const bool additive = layer == realm_hub::kSkyAdd || layer == realm_hub::kGlowAdd;
            // Sky layers: a short soft fade (about 1.7 units at the ring) instead of a hard depth test. The painted sky ring is
            // only a few units behind the dioramas, so a hard test cut sky bands, beams and aurora along straight lines
            // wherever they crossed it (horizontal steps in the mountain sky, vertical edges on the desert beam).
            const bool sky = layer == realm_hub::kSkyAlpha || layer == realm_hub::kSkyAdd;
            const bool soft = (layer == realm_hub::kFogAlpha || sky) && soft_on;
            DrawState ds = particle_state(0, 0x800000u);
            ds.blend_src = 1; ds.blend_dst = additive ? 4 : 5;
            ds.depth_test = true; ds.zwrite = false;
            DrawCB cb{}; cb.flags = F_SCREEN | F_HOST_GLOW;
            if (texi >= 2) { cb.spfx[2] = f.state.game_time; cb.spfx[3] = static_cast<float>(texi); }
            Tex t0 = texi == 1 ? cloud : glow;
            if (soft) {
                if (soft_depth_dirty) { resolve_soft_depth(targets, dsv); bind_vb(1); }
                t0.mat_srv = kSrvSoftBlock; cb.flags |= F_SOFT;
                if (sky) cb.spfx[1] = 1.0f;   // fade length (scene_shaders.h F_SOFT): 1.0 x (1 + 0.02 z)
            }
            // The two heat-haze layers read a copy of the picture so far (dsttex, t2 = root table 4, bound explicitly:
            // nothing earlier in the pass guarantees it). scene_shaders.h F_HOST_GLOW: kHeat | F_ALPHA_MASK1 shifts the
            // picture by rgba.rg per sprite (dream, battlefield); kHaze | F_ENV1 ripples it (mountain, desert).
            if (layer == realm_hub::kHeat || layer == realm_hub::kHaze) {
                copy_destination_for_read();
                set_graphics_root_descriptor_table(4, kSrvDst);
                cb.flags |= layer == realm_hub::kHeat ? F_ALPHA_MASK1 : F_ENV1;
            }
            if (submit(ds, cb, &t0, nullptr, false, false)) cmd->DrawInstanced(n, 1, first, 0);
            }
        }
        no_motion = motion_was;
    }
