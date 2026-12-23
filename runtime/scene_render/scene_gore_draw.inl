    // Game time since the previous displayed picture (0: none, or the game stands still): how far everything in the air
    // moved for the motion vectors. Not the game's own tick (f.state.dt), which lasts several pictures on a fast display.
    float gore_step = 0.0f;
    void draw_gore(const GuestRam& ram, const SceneFrame& f, const ViewState& v, const ViewState& pv, float xs, float ys,
                   float cx, float cy, float pxs, float pys, float pcx, float pcy, bool fog_on,
                   const OutputTargets& out) {
        const bool death_spectacle = (opt.enhancements & kDeathSpectacle) != 0;
        // projected decals take over the floor marks of the battle-marks enhancement
        const bool marks = (opt.enhancements & kBattleMarks) != 0 && !(opt.decals && fxr.gpu && fxr.gpu->has_decals());
        const bool remains = opt.gore_level != 0;
        const bool solids = remains && !gore_gpu_on;       // pools, drops and chunks drawn here; else gore_gpu.inl has drawn them
        const bool summoning = (opt.enhancements & kSummoningEffects) != 0 && !opt.exact565 &&
                               !(f.gore.generators.empty() && f.gore.summons.empty());
        if (!(death_spectacle || marks || remains || summoning || (opt.enhancements & (kDamageReactions | kProjectileFeedback)))) return;
        static const bool gore_perf = std::getenv("GDL_GORE_PERF") != nullptr;
        gpu_mark("pre_gore");
        // next-generation fluids (gore_fx_draw.inl): records from gore-core, or the GDL_GORE_FX_DEMO set
        const GoreFx* gfx = remains ? gore_fx_begin(f, v) : nullptr;
        const std::vector<GorePool>& fx_pools = gore_fx_demo_pools_;
        const float fx_ambient = gfx ? gore_fx_ambient(f) : 1.0f;
        const auto gore_t0 = gore_perf ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
        const float near_z = f.view.near_z > 0.0f ? f.view.near_z : 1.0f;
        auto gore_tex_it = tex_cache.find(kGoreTextureId);
        if (gore_tex_it == tex_cache.end())
            gore_tex_it = tex_cache.emplace(kGoreTextureId,
                                            upload(gore_texture_atlas().data(), kGoreAtlasWidth,
                                                   kGoreAtlasHeight, 0xC0)).first;
        const Tex& gore_tex = gore_tex_it->second;
        constexpr float pi = 3.14159265358979323846f;
        const float time = f.state.game_time;
        auto project = [&](const float world[3], const float previous[3], Vertex& vertex, const float colour[3],
                           float alpha, float alpha2 = -1.0f) {
            float now[3], old[3];
            mat_xform(v.view_matrix, world, now);
            mat_xform(pv.view_matrix, previous, old);
            if (now[2] < near_z || old[2] < near_z) return false;
            const float oow = 1.0f / now[2], poow = 1.0f / old[2];
            const float sx = now[0] * oow * xs + cx, sy = now[1] * oow * ys + cy;
            const float psx = old[0] * poow * pxs + pcx, psy = old[1] * poow * pys + pcy;
            screen_vertex(vertex, sx, sy, oow, 0.0f, 0.0f, psx, psy, colour, alpha2 < 0.0f ? alpha : alpha2);
            return true;
        };
        auto visible = [&](const float world[3]) {
            float p[3];
            mat_xform(v.view_matrix, world, p);
            if (p[2] < near_z) return false;
            const float sx = p[0] / p[2] * xs + cx, sy = p[1] / p[2] * ys + cy;
            return sx > -game_w * 0.5f && sx < game_w * 1.5f && sy > -384.0f && sy < 768.0f;
        };
        auto terrain_triangle = [&](Vertex* out, const float center[3], const float a[3], const float b[3],
                                    const float colour[3], float alpha, GoreMaterial material,
                                    float uc, float vc, float ua, float va, float ub, float vb) {
            if (!project(center, center, out[0], colour, alpha) ||
                !project(a, a, out[1], colour, alpha) ||
                !project(b, b, out[2], colour, alpha)) return false;
            gore_pool_uv(material, uc, vc, out[0].uv);
            gore_pool_uv(material, ua, va, out[1].uv);
            gore_pool_uv(material, ub, vb, out[2].uv);
            return true;
        };
        // A triangle fan (centre + closed ring of n points, n <= 20) with every vertex projected once and built in local
        // memory, then copied out: the per-triangle form projected the centre n times and each ring point twice and read
        // back the (write-combined) vertex buffer for the tint. Same vertices, same triangles (benchmark 2026-12-05).
        auto emit_fan = [&](Vertex* out, const float center[3], const float (*ring)[3], const float (*ring_uv)[2], unsigned n,
                            const float colour[3], float alpha, GoreMaterial material, float sheen, float rim, bool tint) {
            Vertex c;
            if (!project(center, center, c, colour, alpha)) return 0u;
            gore_pool_uv(material, 0.5f, 0.5f, c.uv);
            // Multiplicative tint preserves deep arterial hue (additive white turns stacked blood pools milky pink-white!)
            if (tint) for (int k = 0; k < 3; ++k) c.nrm[k] = std::min(1.0f, c.nrm[k] * (1.0f + sheen));
            Vertex rv[20]; bool ok[20];
            for (unsigned i = 0; i < n; ++i) {
                ok[i] = project(ring[i], ring[i], rv[i], colour, alpha);
                if (!ok[i]) continue;
                gore_pool_uv(material, ring_uv[i][0], ring_uv[i][1], rv[i].uv);
                if (tint) for (int k = 0; k < 3; ++k) rv[i].nrm[k] *= rim;
            }
            Vertex tri[60]; unsigned count = 0;
            for (unsigned i = 0; i < n; ++i) {
                const unsigned j = i + 1 < n ? i + 1 : 0;
                if (!ok[i] || !ok[j]) continue;
                tri[count] = c; tri[count + 1] = rv[i]; tri[count + 2] = rv[j]; count += 3;
            }
            if (count) std::memcpy(out, tri, count * sizeof(Vertex));
            return count;
        };
        struct FanTable { float cs[20][2]; float uv[20][2]; };
        static const auto fan_table = [](unsigned n) {
            FanTable t{};
            for (unsigned i = 0; i < n; ++i) {
                const float a = i * 2.0f * 3.14159265358979323846f / n;
                t.cs[i][0] = std::cos(a); t.cs[i][1] = std::sin(a);
                t.uv[i][0] = 0.5f + t.cs[i][0] * 0.48f; t.uv[i][1] = 0.5f + t.cs[i][1] * 0.48f;
            }
            return t;
        };
        static const FanTable fan20 = fan_table(20), fan8 = fan_table(8), fan6 = fan_table(6);

        // Persistent, irregular pools are one batched alpha-blended draw. Their seed is stable, so
        // the silhouette never crawls while the camera or interpolation phase changes. Pools bleed
        // outwards after they are born; fresh pools catch a view-dependent wet specular glint.
        const uint32_t pool_vertices = static_cast<uint32_t>(
            (solids ? (f.gore.pools.size() + (gfx ? fx_pools.size() : 0u)) * 78u + f.gore.drops.size() * 18u : 0u) +
            (marks ? f.gore.marks.size() * 60u : 0u) +
            ((remains || death_spectacle) && !gore_gpu_on ? f.gore.fragments.size() * 24u : 0u));
        uint32_t first = 0;
        Vertex* pools = dyn(pool_vertices, first);
        uint32_t pool_count = 0;
        static const auto hexagon = [] {
            std::array<std::array<float, 2>, 6> points{};
            for (unsigned i = 0; i < points.size(); ++i)
                points[i] = {std::cos(i * pi / 3.0f), std::sin(i * pi / 3.0f)};
            return points;
        }();
        static const auto hex_uv = [] {
            std::array<std::array<float, 2>, 6> uv{};
            for (unsigned i = 0; i < 6; ++i) uv[i] = {0.5f + hexagon[i][0] * 0.48f, 0.5f + hexagon[i][1] * 0.48f};
            return uv;
        }();
        static constexpr float key_light[3] = {0.3328f, 0.8875f, 0.3189f};
        const float cam_pos[3] = {v.cam_matrix[9], v.cam_matrix[10], v.cam_matrix[11]};
        auto draw_pool = [&](const GorePool& pool, bool remains_pool) {
            const float spread = pool.grow > 0.0f ? gore_spread(time - pool.born, pool.grow)
                                                  : (time >= pool.born ? 1.0f : 0.0f);
            const float life_fade = gore_life_fade(time - pool.born, kGoreBloodLife, kGoreBloodFade);
            if (spread <= 0.0f || life_fade <= 0.0f || !visible(pool.center)) return;
            // Liquids land glossy and dry over about 15 s: the sheen goes, the colour darkens
            // (blood to a dark coagulated maroon-black, slime to a duller green) and the rim dries darkest.
            float colour[3] = {pool.colour[0], pool.colour[1], pool.colour[2]};
            float sheen = 0.0f, rim = 1.0f, dry = 1.0f;
            const bool liquid = pool.material == GoreMaterial::kFlesh || pool.material == GoreMaterial::kIchor ||
                                pool.material == GoreMaterial::kAcid;
            // wetness / age record from gore-core (GoreFxStainAge): fluid table colour, its own drying time and wetness
            const GoreFxStainAge* stain_age = remains_pool && gfx ? gore_fx_stain_age(pool.seed) : nullptr;
            float spectral_pool = 1.0f;   // spectral residue: a faint translucent film, fading as it ages
            if (stain_age) {
                dry = fluid_dryness(time - pool.born, stain_age->dry_time);
                const float no_light[3] = {0.0f, 0.0f, 0.0f};
                float fade_alpha = 1.0f;
                fluid_colour(stain_age->fluid, dry, fx_ambient, no_light, colour, fade_alpha);
                const float wet = std::clamp(stain_age->wet, 0.0f, 1.0f);
                sheen = 0.22f * (1.0f - dry) * wet;
                rim = 0.88f - 0.24f * dry;
                if (fluid_look(stain_age->fluid).additive) { sheen = 0.0f; spectral_pool = 0.45f * fade_alpha / fluid_look(stain_age->fluid).opacity; }
            } else if (remains_pool && liquid) {
                dry = gore_dryness(time - pool.born);
                // Deep wet oxblood crimson drying to dark coagulated maroon-black
                if (pool.material == GoreMaterial::kFlesh) {
                    colour[0] *= 0.80f; colour[1] *= 0.55f; colour[2] *= 0.55f;
                }
                const float keep[3] = {0.42f, 0.55f, 0.55f}, brown[3] = {0.045f, 0.022f, 0.018f};
                for (int k = 0; k < 3; ++k) {
                    const float dried = pool.material == GoreMaterial::kFlesh ? colour[k] * keep[k] + brown[k] : colour[k] * 0.62f;
                    colour[k] += (dried - colour[k]) * dry;
                }
                sheen = 0.22f * (1.0f - dry);
                rim = 0.88f - 0.24f * dry;
            }
            uint32_t seed = pool.seed ? pool.seed : 1u;
            const unsigned segments = 20;
            float ring[20][3];
            const float ca = std::cos(pool.angle), sa = std::sin(pool.angle);
            const float ph1 = random_wobble(seed) * 6.2831853f;
            const float ph2 = random_wobble(seed) * 6.2831853f;
            for (unsigned i = 0; i < segments; ++i) {
                const float ang = i * (2.0f * pi / segments);
                const float w = random_wobble(seed);
                // Organic multi-lobe silhouette with occasional radiating splatter fingers
                const float lobes = 0.14f * std::sin(ang * 3.0f + ph1) + 0.09f * std::cos(ang * 5.0f + ph2);
                const float finger = (liquid && w > 0.78f) ? (w - 0.78f) * 1.65f : 0.0f;
                const float wobble = (0.72f + lobes + w * 0.28f + finger) * spread;
                const float x = fan20.cs[i][0] * pool.radius_x * wobble;
                const float z = fan20.cs[i][1] * pool.radius_z * wobble;
                ring[i][0] = pool.center[0] + ca * x - sa * z * 0.86f;
                ring[i][1] = pool.center[1] + ((i % 3 == 0) ? 0.0025f : 0.0f);
                ring[i][2] = pool.center[2] + sa * x + ca * z * 0.86f;
            }
            pool_count += emit_fan(pools + pool_count, pool.center, ring, fan20.uv, segments, colour, pool.alpha * life_fade * spectral_pool, pool.material,
                                   sheen, rim, true);
            // View-dependent glossy wet specular glint on fresh liquid pools (fades out as blood dries)
            if (remains_pool && (liquid || stain_age) && dry < 0.85f && pool.radius_x * spread > 0.35f &&
                (!stain_age || fluid_gloss(stain_age->fluid, dry) > 0.05f)) {
                float vx = cam_pos[0] - pool.center[0], vy = cam_pos[1] - pool.center[1], vz = cam_pos[2] - pool.center[2];
                const float vl = std::sqrt(vx * vx + vy * vy + vz * vz);
                if (vl > 1e-3f) {
                    vx /= vl; vy /= vl; vz /= vl;
                    float hx = vx + key_light[0], hy = vy + key_light[1], hz = vz + key_light[2];
                    const float hl = std::sqrt(hx * hx + hy * hy + hz * hz);
                    if (hl > 1e-3f) {
                        const float ndh = std::max(0.0f, hy / hl);
                        const float spec = std::pow(ndh, 14.0f) * (1.0f - dry);
                        if (spec > 0.04f) {
                            const float gx = pool.center[0] + (hx / hl) * pool.radius_x * spread * 0.22f;
                            const float gz = pool.center[2] + (hz / hl) * pool.radius_z * spread * 0.22f;
                            const float gc[3] = {gx, pool.center[1] + 0.004f, gz};
                            const float grx = pool.radius_x * spread * 0.34f, grz = pool.radius_z * spread * 0.22f;
                            float gring[6][3];
                            for (unsigned i = 0; i < 6; ++i) {
                                const float x = hexagon[i][0] * grx, z = hexagon[i][1] * grz;
                                gring[i][0] = gc[0] + ca * x - sa * z;
                                gring[i][1] = gc[1];
                                gring[i][2] = gc[2] + sa * x + ca * z;
                            }
                            const float glint_col[3] = {
                                std::min(1.0f, colour[0] * 1.4f + 0.45f),
                                std::min(1.0f, colour[1] * 1.4f + 0.22f),
                                std::min(1.0f, colour[2] * 1.4f + 0.22f)
                            };
                            pool_count += emit_fan(pools + pool_count, gc, gring, reinterpret_cast<const float(*)[2]>(hex_uv.data()), 6,
                                                   glint_col, std::min(0.28f, spec * 0.34f) * life_fade, GoreMaterial::kGlow, 0.0f, 1.0f, false);
                        }
                    }
                }
            }
            ++stats.gore_pools;
        };
        if (pools && solids) for (const auto& pool : f.gore.pools) draw_pool(pool, true);
        if (pools && marks) for (const auto& pool : f.gore.marks) draw_pool(pool, false);
        if (pools && solids && gfx) for (const auto& pool : fx_pools) draw_pool(pool, true);
        const auto perf_now = [&] { return gore_perf ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{}; };
        const auto tp_pools = perf_now();
        // Single-pass fragment evaluation (avoids running the multi-hop bounce solver twice for shadows + 3D chunks).
        // Resting-chunk cache (render thread only; view independent): once a chunk lies still its pose, world corners and face
        // normals never change again (only its fade, sink and drying colour do), so they are built once per chunk and level of
        // detail instead of every frame (measured 2026-12-12: corner/normal rebuilds of ~1800 resting chunks were most of
        // draw_gore's CPU at Carnage). Open-addressed table keyed by the chunk's identity; stale slots are reused.
        struct RestingChunk {
            float still_age = 0.0f;
            GoreFragmentPose pose{};
            uint8_t lods = 0;           // bit 0: low-detail corners built, bit 1: high-detail
            float corners[2][12][3];    // world corners without the end-of-life sink
            float normal[2][20][3];     // unit outward face normals
        };
        struct RestingKey { uint64_t key = 0; uint32_t used = 0; GoreFragment source{}; };   // used 0 = never filled
        constexpr size_t kRestSlots = 4096;   // 2x the largest chunk budget (Carnage 2048)
        static thread_local std::vector<RestingKey> rest_keys;
        static thread_local std::vector<RestingChunk> rest_cache;
        static thread_local uint32_t rest_call = 0;
        if (++rest_call == 0) { for (RestingKey& e : rest_keys) e = RestingKey{}; rest_call = 1; }
        const auto chunk_key = [](const GoreFragment& g) {
            uint32_t b, x, z;
            std::memcpy(&b, &g.born, 4); std::memcpy(&x, &g.origin[0], 4); std::memcpy(&z, &g.origin[2], 4);
            return (uint64_t(g.seed ^ x * 0x9E3779B1u) << 32 | (b ^ z * 0x85EBCA77u)) | 1u;
        };
        // Linear probing; slots are only ever reused (never emptied), so a lookup ends at the first never-filled slot.
        const auto find_rest = [&](const GoreFragment& g, uint64_t key, bool insert) -> RestingChunk* {
            if (rest_keys.empty()) {
                if (!insert) return nullptr;
                rest_cache.resize(kRestSlots);
                rest_keys.resize(kRestSlots);
            }
            constexpr size_t mask = kRestSlots - 1;
            size_t at = static_cast<size_t>((key * 0x9E3779B97F4A7C15ull) >> 40) & mask;
            for (unsigned probe = 0; probe < 16; ++probe, at = (at + 1) & mask) {
                RestingKey& e = rest_keys[at];
                if (e.used && e.key == key && e.source == g) { e.used = rest_call; return &rest_cache[at]; }
                // a slot not touched for a while belongs to a chunk that is gone
                if (insert && (e.used == 0 || rest_call - e.used > 240u)) {
                    e = RestingKey{key, rest_call, g};
                    rest_cache[at].lods = 0;
                    return &rest_cache[at];
                }
                if (!insert && e.used == 0) break;
            }
            return nullptr;
        };
        struct FragEval {
            uint32_t idx = 0;
            float age = 0.0f;
            float px_r = 0.0f;
            RestingChunk* rest = nullptr;   // set when the chunk lies still (pose and corners from the cache)
            GoreFragmentPath path{};
            GoreFragmentPose pose{};
            bool organ_hi = false;
        };
        DebrisWaves waves;
        if (opt.gore_level >= 3) for (const auto& d : f.gore.deaths) waves.consider(d, time);
        std::vector<FragEval> visible_frags;
        if ((remains || death_spectacle) && !gore_gpu_on) {
            visible_frags.reserve(f.gore.fragments.size());
            for (uint32_t fi = 0; fi < f.gore.fragments.size(); ++fi) {
                const GoreFragment& fragment = f.gore.fragments[fi];
                const float age = time - fragment.born;
                if (age < 0.0f) continue;
                if (age >= kGoreChunkLife) continue;
                const uint64_t key = fragment.bowel || fragment.fall || fragment.carrier || fragment.element == 4 ||
                                     fragment.material == GoreMaterial::kEctoplasm ? 0u : chunk_key(fragment);
                RestingChunk* rest = key ? find_rest(fragment, key, false) : nullptr;
                if (rest && !(age > rest->still_age)) rest = nullptr;   // time went back (rewind): evaluate normally
                GoreFragmentPath path{};
                GoreFragmentPose pose{};
                if (rest) {
                    pose = rest->pose;
                } else {
                    path = gore_fragment_path(fragment);
                    if (fragment.fall && age >= path.contact) continue;
                    pose = gore_fragment_pose(fragment, path, age);
                    if (pose.shrink >= 0.99f) continue;
                    // lying still: resting, not dissolving, past the landing wobble (as the "still" test of the chunk pass)
                    if (key && pose.resting && pose.shrink <= 0.0f && age - path.contact > 0.4f) {
                        rest = find_rest(fragment, key, true);
                        if (rest) {
                            rest->pose = pose;
                            rest->still_age = std::max(path.total, path.contact + 0.4f);
                        }
                    }
                }
                float vp[3];
                mat_xform(v.view_matrix, pose.position.data(), vp);
                if (vp[2] < near_z) continue;
                const float oow = 1.0f / vp[2];
                const float sx = vp[0] * oow * xs + cx, sy = vp[1] * oow * ys + cy;
                if (!(sx > -game_w * 0.5f && sx < game_w * 1.5f && sy > -384.0f && sy < 768.0f)) continue;
                const float px_r = fragment.radius * oow * xs;
                if (px_r < (fragment.organ == Organ::None ? .7f : .22f)) continue;
                visible_frags.push_back({fi, age, px_r, rest, path, pose});
            }
        }
        // Contact shadows: a soft dark disc on the floor under every visible chunk (skipped for tiny <1.5px chunks).
        if (pools && !visible_frags.empty()) for (const FragEval& fe : visible_frags) {
            const GoreFragment& fragment = f.gore.fragments[fe.idx];
            if (fragment.fall || fragment.bowel || fe.px_r < 1.5f) continue;
            const float rest_y = fragment.floor_y + gore_rest_lift(fragment);
            const float above = std::max(0.0f, fe.pose.position[1] - rest_y);
            const float strength = std::clamp(1.0f - above / 2.5f, 0.0f, 1.0f) * (1.0f - fe.pose.shrink) *
                                   gore_life_fade(fe.age, kGoreChunkLife, kGoreChunkFade);
            if (strength <= 0.02f) continue;
            const float centre[3] = {fe.pose.position[0], fragment.floor_y + 0.03f, fe.pose.position[2]};
            const GoreShapeDims dims = gore_shape_dims(fragment.shape);
            const float radius = fragment.radius * std::max(dims.width, dims.length) * 1.25f * (1.0f + 0.25f * above) * (1.0f - fe.pose.shrink);
            static constexpr float black[3] = {0.0f, 0.0f, 0.0f};
            // a soft disc only a few pixels across reads the same as a hexagon (low-detail budget: 18 vertices, not 24)
            const bool small = fe.px_r * radius < 6.0f * fragment.radius;
            const FanTable& fan = small ? fan6 : fan8;
            const unsigned segments = small ? 6u : 8u;
            float ring[8][3];
            for (unsigned i = 0; i < segments; ++i) {
                ring[i][0] = centre[0] + fan.cs[i][0] * radius; ring[i][1] = centre[1]; ring[i][2] = centre[2] + fan.cs[i][1] * radius;
            }
            pool_count += emit_fan(pools + pool_count, centre, ring, fan.uv, segments, black, 0.55f * strength, GoreMaterial::kGlow,
                                   0.0f, 1.0f, false);
        }
        if (pools && solids) for (const GoreDrop& drop : f.gore.drops) {
            const float landed = time - drop.born - drop.flight;
            const float drop_fade = gore_life_fade(landed, kGoreBloodLife, kGoreBloodFade);
            if (landed < 0.0f || drop.fall || drop_fade <= 0.0f) continue;
            const auto p = gore_drop_at(drop, drop.flight);
            if (!visible(p.data())) continue;
            const float spread = gore_spread(landed, 0.12f);
            const float speed = std::hypot(drop.velocity[0], drop.velocity[2]);
            const float ux = speed > 1e-3f ? drop.velocity[0] / speed : 1.0f;
            const float uz = speed > 1e-3f ? drop.velocity[2] / speed : 0.0f;
            // Faster drops leave longer, narrower splats that lead in their direction of travel.
            const float stretch = 1.0f + std::clamp(speed * 0.16f, 0.0f, 1.85f);
            // Fine blood spray settles into pinpoints. Keep heavy directional globs readable.
            const float footprint = drop.material == GoreMaterial::kFlesh
                ? .56f + .35f * ((drop.seed >> 8) & 255) / 255.f + std::min(.3f, drop.radius * 1.6f) : 1.15f;
            const float r = drop.radius * spread * footprint;
            float drop_col[3] = {drop.colour[0], drop.colour[1], drop.colour[2]};
            const bool liquid_drop = drop.material == GoreMaterial::kFlesh || drop.material == GoreMaterial::kIchor ||
                                     drop.material == GoreMaterial::kAcid;
            float drop_sheen = 0.0f, drop_rim = 1.0f;
            if (liquid_drop) {
                const float dry = gore_dryness(drop.material == GoreMaterial::kFlesh ? landed * 2.5f : landed);
                if (drop.material == GoreMaterial::kFlesh) {
                    drop_col[0] *= 0.78f; drop_col[1] *= 0.55f; drop_col[2] *= 0.55f;
                }
                const float keep[3] = {0.42f, 0.55f, 0.55f}, brown[3] = {0.045f, 0.022f, 0.018f};
                for (int k = 0; k < 3; ++k) {
                    const float dried = drop.material == GoreMaterial::kFlesh ? drop_col[k] * keep[k] + brown[k] : drop_col[k] * 0.62f;
                    drop_col[k] += (dried - drop_col[k]) * dry;
                }
                drop_sheen = 0.16f * (1.0f - dry);
                drop_rim = 0.90f - 0.20f * dry;
            }
            uint32_t seed = drop.seed ? drop.seed : 1u;
            float ring[7][3] = {};
            for (unsigned i = 0; i < 6; ++i) {
                const float jitter = 0.76f + random_wobble(seed) * 0.44f;
                const float along = (hexagon[i][0] * stretch + 0.38f * (stretch - 1.0f)) * r * jitter;
                const float side = hexagon[i][1] * r * jitter / std::sqrt(stretch);
                ring[i][0] = p[0] + ux * along - uz * side;
                ring[i][1] = p[1] + 0.002f;
                ring[i][2] = p[2] + uz * along + ux * side;
            }
            pool_count += emit_fan(pools + pool_count, p.data(), ring, reinterpret_cast<const float(*)[2]>(hex_uv.data()), 6,
                                   drop_col, 0.88f * drop_fade, drop.material, drop_sheen, drop_rim, liquid_drop);
        }
        if (pool_count) {
            bind_vb(1);
            DrawState ds = particle_state(0, 0);
            ds.zwrite = false;
            DrawCB cb{};
            cb.flags = F_SCREEN | F_AFFINE;
            if (submit(ds, cb, &gore_tex, nullptr, false, fog_on)) {
                cmd->DrawInstanced(pool_count, 1, first, 0);
            }
        }

        // Flying blood / slime teardrops + continuous whipping 3D arterial blood ribbons. Liquids belong to Blood & Guts:
        // with it Off, "Spectacular deaths" throws its debris without blood (as the landed drops and pools above).
        uint32_t flying_first = 0;
        unsigned mist_left = 0;
        for (const auto& drop : f.gore.drops)
            if (drop.material == GoreMaterial::kFlesh && time >= drop.born && time < drop.born + drop.flight)
                mist_left = std::min(1024u, mist_left + 3);
        const uint32_t flying_budget = static_cast<uint32_t>((f.gore.drops.size() + mist_left) * 6u + f.gore.ribbons.size() * 48u);
        Vertex* flying = solids && flying_budget ? dyn(flying_budget, flying_first) : nullptr;
        uint32_t flying_count = 0;
        const float step = gore_step;
        if (flying) for (const GoreRibbon& rib : f.gore.ribbons) {
            const float age = time - rib.born;
            if (age <= 0.0f || age >= rib.flight + rib.duration) continue;
            const float t_head = std::min(age, rib.flight);
            const float t_tail = std::max(0.0f, age - rib.duration);
            if (t_head - t_tail < 0.012f) continue;
            constexpr unsigned N = 9;
            float sx[N], sy[N], soow[N], psx[N], psy[N];
            const float g = rib.gravity > 0.0f ? rib.gravity : 20.0f;
            const float wave_ph = static_cast<float>(rib.seed & 255u) * 0.02454f;
            bool ok = true;
            for (unsigned i = 0; i < N; ++i) {
                const float u = static_cast<float>(i) / static_cast<float>(N - 1);
                const float ti = t_tail + (t_head - t_tail) * u;
                const float pti = std::max(0.0f, ti - step);
                const float wobble = std::sin(u * 9.0f + wave_ph) * rib.width * 0.45f * (1.0f - u);
                const float wpos[3] = {
                    rib.origin[0] + rib.velocity[0] * ti + wobble,
                    std::max(rib.floor_y, rib.origin[1] + rib.velocity[1] * ti - 0.5f * g * ti * ti),
                    rib.origin[2] + rib.velocity[2] * ti - wobble
                };
                const float pwpos[3] = {
                    rib.origin[0] + rib.velocity[0] * pti + wobble,
                    std::max(rib.floor_y, rib.origin[1] + rib.velocity[1] * pti - 0.5f * g * pti * pti),
                    rib.origin[2] + rib.velocity[2] * pti - wobble
                };
                float now_v[3], old_v[3];
                mat_xform(v.view_matrix, wpos, now_v);
                mat_xform(pv.view_matrix, pwpos, old_v);
                if (now_v[2] < near_z || old_v[2] < near_z) { ok = false; break; }
                soow[i] = 1.0f / now_v[2];
                const float poow = 1.0f / old_v[2];
                sx[i] = now_v[0] * soow[i] * xs + cx; sy[i] = now_v[1] * soow[i] * ys + cy;
                psx[i] = old_v[0] * poow * pxs + pcx; psy[i] = old_v[1] * poow * pys + pcy;
            }
            if (!ok) continue;
            const float fade = age > rib.flight ? std::clamp(1.0f - (age - rib.flight) / std::max(0.01f, rib.duration), 0.0f, 1.0f) : 1.0f;
            float lx[N], ly[N], rx[N], ry[N], plx[N], ply[N], prx[N], pry[N], al[N];
            for (unsigned i = 0; i < N; ++i) {
                const float u = static_cast<float>(i) / static_cast<float>(N - 1);
                const unsigned a = i > 0 ? i - 1 : 0, b = i + 1 < N ? i + 1 : N - 1;
                float tx = sx[b] - sx[a], ty = sy[b] - sy[a];
                const float tl = std::hypot(tx, ty);
                if (tl > 1e-3f) { tx /= tl; ty /= tl; } else { tx = 1.0f; ty = 0.0f; }
                const float taper = std::sin(u * pi) * (0.35f + 0.65f * u);
                const float hw = std::max(0.24f, rib.width * taper * soow[i] * xs);
                const float nx = -ty * hw, ny = tx * hw;
                lx[i] = sx[i] + nx; ly[i] = sy[i] + ny;
                rx[i] = sx[i] - nx; ry[i] = sy[i] - ny;
                plx[i] = psx[i] + nx; ply[i] = psy[i] + ny;
                prx[i] = psx[i] - nx; pry[i] = psy[i] - ny;
                al[i] = (0.18f + 0.78f * std::sin(u * pi)) * fade;
            }
            const bool flesh_rib = rib.material == GoreMaterial::kFlesh;
            float head_col[3] = {
                std::min(1.0f, rib.colour[0] * (flesh_rib ? 0.96f : 1.08f)),
                std::min(1.0f, rib.colour[1] * (flesh_rib ? 0.42f : 0.90f)),
                std::min(1.0f, rib.colour[2] * (flesh_rib ? 0.42f : 0.90f))
            };
            float body_col[3] = {
                rib.colour[0] * (flesh_rib ? 0.72f : 0.85f),
                rib.colour[1] * (flesh_rib ? 0.32f : 0.65f),
                rib.colour[2] * (flesh_rib ? 0.32f : 0.65f)
            };
            if (flesh_rib) {
                head_col[1] = .26f; head_col[2] = .23f;
                body_col[1] = .17f; body_col[2] = .14f;
            }
            for (unsigned i = 0; i + 1 < N; ++i) {
                const float* col0 = i >= N - 3 ? head_col : body_col;
                const float* col1 = i + 1 >= N - 3 ? head_col : body_col;
                const float u0 = static_cast<float>(i) / static_cast<float>(N - 1);
                const float u1 = static_cast<float>(i + 1) / static_cast<float>(N - 1);
                Vertex* q = flying + flying_count;
                screen_vertex(q[0], lx[i],   ly[i],   soow[i],   0, 0, plx[i],   ply[i],   col0, al[i]);
                screen_vertex(q[1], rx[i],   ry[i],   soow[i],   0, 0, prx[i],   pry[i],   col0, al[i]);
                screen_vertex(q[2], lx[i+1], ly[i+1], soow[i+1], 0, 0, plx[i+1], ply[i+1], col1, al[i+1]);
                screen_vertex(q[3], rx[i],   ry[i],   soow[i],   0, 0, prx[i],   pry[i],   col0, al[i]);
                screen_vertex(q[4], rx[i+1], ry[i+1], soow[i+1], 0, 0, prx[i+1], pry[i+1], col1, al[i+1]);
                screen_vertex(q[5], lx[i+1], ly[i+1], soow[i+1], 0, 0, plx[i+1], ply[i+1], col1, al[i+1]);
                for (unsigned j=0;j<6;++j) {
                    const float side = j==1 || j==3 || j==4 ? 1.f : 0.f;
                    const float along = j==2 || j>=4 ? u1 : u0;
                    if (flesh_rib) blood::uv(blood::jet, side, along, q[j].uv);
                    else gore_pool_uv(rib.material, .05f+.9f*side, .1f+.8f*along, q[j].uv);
                }
                flying_count += 6;
            }
        }
        if (flying) for (const GoreDrop& drop : f.gore.drops) {
            const float age = time - drop.born;
            if (age < 0.0f || age >= drop.flight) continue;
            const auto p = gore_drop_at(drop, age);
            if (!visible(p.data())) continue;
            const auto pp = gore_drop_at(drop, std::max(0.0f, age - step));
            const auto tail = gore_drop_at(drop, std::max(0.0f, age - 0.035f));
            float now[3], old[3], back[3];
            mat_xform(v.view_matrix, p.data(), now); mat_xform(pv.view_matrix, pp.data(), old);
            mat_xform(v.view_matrix, tail.data(), back);
            if (now[2] < near_z || old[2] < near_z || back[2] < near_z) continue;
            const float oow = 1.0f / now[2], poow = 1.0f / old[2];
            const float sx = now[0] * oow * xs + cx, sy = now[1] * oow * ys + cy;
            const float psx = old[0] * poow * pxs + pcx, psy = old[1] * poow * pys + pcy;
            const float tx = back[0] / back[2] * xs + cx, ty = back[1] / back[2] * ys + cy;
            const bool blood_drop = drop.material == GoreMaterial::kFlesh;
            const float size = drop.radius * (blood_drop ? .22f+.37f*((drop.seed>>8)&255)/255.f : 1.f);
            const float r = std::max(.22f, size * oow * xs);
            const float pr = std::max(.22f, size * poow * pxs) / r;
            float dx = sx - tx, dy = sy - ty;
            float len = std::hypot(dx, dy);
            if (len < 1e-3f) { dx = 0.0f; dy = -1.0f; len = 0.0f; } else { dx /= len; dy /= len; }
            len = blood_drop ? std::clamp(len*.84f, r*1.6f, r*6.f) : std::clamp(len, r*1.15f, r*8.5f);
            if (blood_drop) {
                // The rounded head stays on the simulated path. Stretch only the wake.
                constexpr float corners[6][2] = {{0,0},{1,0},{0,1},{1,0},{1,1},{0,1}};
                const float tint[3] = {drop.colour[0],.23f,.20f};
                auto bead = [&](float width, float trail, float lateral, float lag, float opacity) {
                    const float half_width = width*(.64f+.55f*std::sqrt(width/trail));
                    for (auto& uv : corners) {
                        const float along = (uv[1] ? -trail : width) - lag;
                        const float side = (uv[0]*2-1)*half_width + lateral;
                        const float ox = dx*along-dy*side, oy = dy*along+dx*side;
                        auto& dst = flying[flying_count++];
                        screen_vertex(dst,sx+ox,sy+oy,oow,0,0,psx+ox*pr,psy+oy*pr,tint,opacity*(uv[1] ? .64f : .99f));
                        blood::uv(blood::bead,uv[0],uv[1],dst.uv);
                    }
                };
                bead(r,len,0,0,1);
                // Drag separates fine spray from the core. Stable seed offsets follow the flight,
                // fading before contact so only the parent drop leaves a persistent splat.
                if (r>.55f && mist_left) {
                    uint32_t seed = drop.seed | 1u;
                    float spread = r*std::min(1.f,age*10);
                    float fade = .87f*std::clamp((drop.flight-age)*12,0.f,1.f);
                    unsigned n = std::min(mist_left, 1u + (drop.seed%3u));
                    mist_left -= n;
                    for (unsigned j=0;j<n;++j) {
                        float size_fine = std::clamp(r*(.10f+.18f*random_wobble(seed)),.16f,.64f);
                        float lateral = (random_wobble(seed)-.5f)*spread*9;
                        float lag = spread*(1+random_wobble(seed)*6);
                        bead(size_fine, std::min(size_fine*5,len*.6f), lateral, lag, fade);
                    }
                }
                ++stats.gore_drops;
                continue;
            }
            const float nx = -dy * r * 0.85f, ny = dx * r * 0.85f;
            const float offsets[6][2] = {
                {dx * r * 0.92f, dy * r * 0.92f}, {nx, ny}, {-nx, -ny},
                {nx, ny}, {-dx * len, -dy * len}, {-nx, -ny}};
            const float alpha[6] = {0.96f, 0.88f, 0.88f, 0.88f, 0.24f, 0.88f};
            constexpr float tex[6][2] = {{0.5f, 0.1f}, {0.9f, 0.5f}, {0.1f, 0.5f},
                                         {0.9f, 0.5f}, {0.5f, 0.9f}, {0.1f, 0.5f}};
            const float bright[3] = {std::min(1.0f, drop.colour[0] * 1.28f + 0.04f),
                                     std::min(1.0f, drop.colour[1] * 1.15f),
                                     std::min(1.0f, drop.colour[2] * 1.15f)};
            for (unsigned k = 0; k < 6; ++k) {
                Vertex& vertex = flying[flying_count++];
                screen_vertex(vertex, sx + offsets[k][0], sy + offsets[k][1], oow, 0, 0,
                              psx + offsets[k][0] * pr, psy + offsets[k][1] * pr, k == 0 ? bright : drop.colour, alpha[k]);
                gore_texture_uv(drop.material, tex[k][0], tex[k][1], vertex.uv);
            }
            ++stats.gore_drops;
        }
        if (flying_count) {
            bind_vb(1);
            DrawState ds = particle_state(0, 0); // liquid absorbs light, even over a bright floor
            ds.zwrite = false;
            DrawCB cb{};
            cb.flags = F_SCREEN | F_AFFINE | F_PARTICLE;
            if (submit(ds, cb, &gore_tex, nullptr, false, fog_on)) {
                cmd->DrawInstanced(flying_count, 1, flying_first, 0);
                if (out.particle_mask) mask_draws.push_back({flying_first, flying_count, ds, cb, gore_tex});
            }
        }

        // Chunks are solid, depth-tested and persistent. Screen-size LOD: close/large chunks (>= 4.2 px) use
        // 12-vertex organic icosahedrons (20 faces); smaller/distant chunks use fast 6-vertex octahedrons (8 faces).
        static constexpr uint8_t shard_indices[] = {
            0,11,5,  0,5,1,  0,1,7,  0,7,10,  0,10,11,
            1,5,9,   5,11,4, 11,10,2, 10,7,6,  7,1,8,
            3,9,4,   3,4,2,  3,2,6,   3,6,8,   3,8,9,
            4,9,5,   2,4,11, 6,2,10,  8,6,7,   9,8,1
        };
        static constexpr uint8_t oct_indices[] = {
            0, 2, 3, 0, 3, 4, 0, 4, 5, 0, 5, 2,
            1, 3, 2, 1, 4, 3, 1, 5, 4, 1, 2, 5
        };
        static constexpr float kPhi = 0.8506508f, kInv = 0.5257311f;
        static constexpr float shard[12][3] = {
            {-kInv,  kPhi,  0.0f}, { kInv,  kPhi,  0.0f}, {-kInv, -kPhi,  0.0f}, { kInv, -kPhi,  0.0f},
            { 0.0f, -kInv,  kPhi}, { 0.0f,  kInv,  kPhi}, { 0.0f, -kInv, -kPhi}, { 0.0f,  kInv, -kPhi},
            { kPhi,  0.0f, -kInv}, { kPhi,  0.0f,  kInv}, {-kPhi,  0.0f, -kInv}, {-kPhi,  0.0f,  kInv}
        };
        static constexpr float oct_verts[6][3] = {
            {-.18f,.12f,-1.f}, {.22f,-.08f,1.f}, {-1.f,0.f,-.12f},
            {-.10f,1.f,.06f}, {1.f,.15f,.18f}, {.08f,-1.f,-.04f}
        };
        const auto tp_drops = perf_now();
        uint32_t frag_budget = 0, frags_hi = 0, frags_lo = 0;
        // Reserve the low LOD first. Spend remaining geometry on recent, close kills.
        for (const FragEval& fe : visible_frags) {
            const auto& g = f.gore.fragments[fe.idx];
            if (g.organ != Organ::None) {
                frag_budget += static_cast<uint32_t>(3 * viscera::Geometry::triangles(g, false));
                continue;
            }
            const bool hi = fe.px_r >= 4.2f;
            frag_budget += hi ? static_cast<uint32_t>(std::size(shard_indices)) : static_cast<uint32_t>(std::size(oct_indices));
            if (hi) ++frags_hi; else ++frags_lo;
        }
        for (auto it = visible_frags.rbegin(); it != visible_frags.rend(); ++it) {
            const auto& g = f.gore.fragments[it->idx];
            if (g.organ == Organ::None || it->px_r < 3.f) continue;
            const auto extra = 3 * (viscera::Geometry::triangles(g,true) - viscera::Geometry::triangles(g,false));
            if (frag_budget + extra <= 240000u) {
                frag_budget += static_cast<uint32_t>(extra);
                it->organ_hi = true;
            }
        }
        viscera::Geometry anatomy_mesh;
        uint32_t fragment_first = 0;
        Vertex* fragments = frag_budget ? dyn(frag_budget, fragment_first) : nullptr;
        uint32_t fragment_count = 0, opaque_count = 0;
        // Pass 0: solid chunks (depth-written). Pass 1: chunks fading out at the end of their life, drawn after the solid
        // ones without depth writes and with their back faces dropped, so a translucent chunk never hides its own faces
        // or a neighbour (no flicker); chunks are near convex, so their remaining front faces do not overlap.
        if (fragments) for (int pass = 0; pass < 2; ++pass) for (const FragEval& fe : visible_frags) {
            const GoreFragment& fragment = f.gore.fragments[fe.idx];
            const float age = fe.age;
            const GoreFragmentPath& path = fe.path;
            const GoreFragmentPose& pose = fe.pose;
            const bool hi_lod = fe.px_r >= 4.2f;
            // end of life: the chunk turns translucent and sinks a little into the floor as it goes
            const float chunk_fade = gore_life_fade(age, kGoreChunkLife, kGoreChunkFade);
            const bool fading = chunk_fade < 1.0f;
            if (fading != (pass == 1)) continue;
            const float sink = fragment.fall ? 0.0f : (1.0f - chunk_fade) * fragment.radius * 0.6f;
            if (fragment.organ != Organ::None) {
                const auto prev = fe.rest ? pose : gore_fragment_pose(fragment,path,std::max(0.f,age-step));
                float m[9], pm[9];
                gore_rotation_matrix(pose.rotation,m);
                gore_rotation_matrix(prev.rotation,pm);
                anatomy_mesh.build(fragment,fe.organ_hi,age,step,sink,pose,prev,m,pm);
                const auto& w = anatomy_mesh.now;
                const float dry = gore_dryness(age);
                const float scorch = fragment.element == 1 || fragment.element == 2 ? .45f : 1.f;
                for (const auto& face : anatomy_mesh.faces) {
                    auto normal = viscera::cross(viscera::sub(w[face.b],w[face.a]),viscera::sub(w[face.c],w[face.a]));
                    // The Blender-to-world Y/Z swap reverses winding, except on mirrored anatomy.
                    if (!fragment.bowel && fragment.cm > 0) for (float& x : normal) x = -x;
                    const auto eye = viscera::sub({cam_pos[0],cam_pos[1],cam_pos[2]},w[face.a]);
                    if (viscera::dot(eye,normal) <= 0.f) continue;
                    normal = viscera::unit(normal);
                    const viscera::V light{key_light[0],key_light[1],key_light[2]};
                    auto half = viscera::unit(eye);
                    for (int k=0;k<3;++k) half[k] += light[k];
                    const float lambert = std::max(0.f,viscera::dot(normal,light));
                    float glint = std::max(0.f,viscera::dot(normal,viscera::unit(half)));
                    for (int i=0;i<5;++i) glint *= glint;
                    const unsigned rgb = fragment.material == GoreMaterial::kIce ? 0xa6d5fau : viscera::tissue_rgb[face.material];
                    float colour[3];
                    for (int k=0;k<3;++k) {
                        float channel = ((rgb >> (16-8*k)) & 255u) / 255.f;
                        if (fragment.material == GoreMaterial::kIchor && face.material != 6)
                            channel *= k == 1 ? 1.5f : .53f;
                        colour[k] = std::min(1.f,scorch*(channel*channel*(.46f+.87f*lambert)*(1-.28f*dry)
                                                + glint*(.42f-.37f*dry)));
                    }
                    uint32_t start = fragment_count;
                    for (auto i : {face.a,face.b,face.c}) {
                        Vertex& dst = fragments[fragment_count];
                        if (!project(w[i].data(),anatomy_mesh.old[i].data(),dst,colour,chunk_fade)) {
                            fragment_count = start;
                            break;
                        }
                        dst.uv[0] = (1.5f+125*anatomy_mesh.uv[i][0])/kGoreAtlasWidth;
                        dst.uv[1] = (97.5f+125*anatomy_mesh.uv[i][1])/kGoreAtlasHeight;
                        ++fragment_count;
                    }
                }
                if (!pass) opaque_count = fragment_count;
                ++stats.gore_fragments;
                continue;
            }
            const unsigned nverts = hi_lod ? 12u : 6u;
            const uint8_t* indices = hi_lod ? shard_indices : oct_indices;
            const unsigned nfaces = hi_lod ? 20u : 8u;
            const auto* base_v = hi_lod ? shard : oct_verts;
            // a resting chunk can still be settling its splat or dissolving: sample the previous pose then too
            const bool still = fe.rest || (pose.resting && pose.shrink <= 0.0f && age - path.contact > 0.4f);
            float corners[12][3], previous[12][3];
            float face_normal[20][3];
            const unsigned lod = hi_lod ? 1u : 0u;
            RestingChunk* const rest = fe.rest;
            if (rest && (rest->lods >> lod & 1u)) {
                // cached: only the end-of-life sink moves the chunk now
                for (unsigned i = 0; i < nverts; ++i) {
                    corners[i][0] = rest->corners[lod][i][0];
                    corners[i][1] = rest->corners[lod][i][1] - sink;
                    corners[i][2] = rest->corners[lod][i][2];
                }
                std::memcpy(previous, corners, sizeof(float) * 3 * nverts);
                std::memcpy(face_normal, rest->normal[lod], sizeof(float) * 3 * nfaces);
                } else {
                const GoreFragmentPose prev = still ? pose : gore_fragment_pose(fragment, path, std::max(0.0f, age - step));
                float m[9], pm[9];
                gore_rotation_matrix(pose.rotation, m);
                if (pose.resting) std::memcpy(pm, m, sizeof m); else gore_rotation_matrix(prev.rotation, pm);
                const GoreShapeDims dims = gore_shape_dims(fragment.shape);
                uint32_t corner_seed = fragment.seed ? fragment.seed : 1u;
                for (unsigned i = 0; i < nverts; ++i) {
                    const float jitter = 0.70f + random_wobble(corner_seed) * 0.48f;
                    const float radius = fragment.radius * jitter;
                    float local[3] = {base_v[i][0] * radius * dims.width, base_v[i][1] * radius * dims.height,
                                      base_v[i][2] * radius * dims.length};
                    if (hi_lod) {
                        if (fragment.shape == 1) {
                            const float znorm = shard[i][2] / kPhi;
                            local[1] += (1.0f - znorm * znorm) * radius * 0.42f;
                            if (std::fabs(znorm) > 0.7f) { local[0] *= 1.35f; local[1] *= 1.25f; }
                        } else if (fragment.shape == 3) {
                            if (i & 1u) local[2] *= 1.25f;
                        } else if (fragment.shape == 4) {
                            for (int a = 0; a < 3; ++a) local[a] = shard[i][a] * fragment.radius * (0.85f + 0.18f * (jitter - 0.70f)) *
                                                                    (a == 0 ? dims.width : a == 1 ? dims.height : dims.length);
                        } else if (fragment.shape == 6) {
                            if ((i % 3u) == 0u) { local[0] *= 1.18f; local[1] *= 1.14f; }
                        }
                    }
                    for (int axis = 0; axis < 3; ++axis) {
                        const float size = 1.0f - pose.shrink, psize = 1.0f - prev.shrink;
                        const float flat = axis == 1 ? 1.0f - pose.flatten : 1.0f, pflat = axis == 1 ? 1.0f - prev.flatten : 1.0f;
                        const float lift = axis == 1 ? pose.rise - fragment.radius * dims.height * 0.82f * pose.flatten - sink : 0.0f;
                        const float plift = axis == 1 ? prev.rise - fragment.radius * dims.height * 0.82f * prev.flatten - sink : 0.0f;
                        corners[i][axis] = pose.position[axis] + lift + size * flat * (m[axis * 3] * local[0] +
                                           m[axis * 3 + 1] * local[1] + m[axis * 3 + 2] * local[2]);
                        previous[i][axis] = prev.position[axis] + plift + psize * pflat * (pm[axis * 3] * local[0] +
                                            pm[axis * 3 + 1] * local[1] + pm[axis * 3 + 2] * local[2]);
                    }
                }
                // unit outward face normals (outward: away from the chunk centre)
                for (unsigned face = 0; face < nfaces; ++face) {
                    const float* a = corners[indices[face * 3]];
                    const float* b = corners[indices[face * 3 + 1]];
                    const float* c = corners[indices[face * 3 + 2]];
                    const float n[3] = {(b[1]-a[1])*(c[2]-a[2]) - (b[2]-a[2])*(c[1]-a[1]),
                                        (b[2]-a[2])*(c[0]-a[0]) - (b[0]-a[0])*(c[2]-a[2]),
                                        (b[0]-a[0])*(c[1]-a[1]) - (b[1]-a[1])*(c[0]-a[0])};
                    const float out_dir = (a[0]+b[0]+c[0]-3*pose.position[0])*n[0] +
                                          (a[1]+b[1]+c[1]-3*(pose.position[1]-sink))*n[1] +
                                          (a[2]+b[2]+c[2]-3*pose.position[2])*n[2];
                    const float length = std::sqrt(n[0]*n[0] + n[1]*n[1] + n[2]*n[2]);
                    const float sign = (out_dir < 0.0f ? -1.0f : 1.0f) / std::max(length, 1e-12f);
                    for (int k = 0; k < 3; ++k) face_normal[face][k] = n[k] * sign;
                }
                if (rest) {
                    for (unsigned i = 0; i < nverts; ++i) {
                        rest->corners[lod][i][0] = corners[i][0];
                        rest->corners[lod][i][1] = corners[i][1] + sink;
                        rest->corners[lod][i][2] = corners[i][2];
                    }
                    std::memcpy(rest->normal[lod], face_normal, sizeof(float) * 3 * nfaces);
                    rest->lods |= static_cast<uint8_t>(1u << lod);
            }
            }
            // Apply the shock after cache lookup. Cached geometry stays at rest.
            if (waves.count && pose.resting && !fragment.carrier && !fragment.fall) {
                const auto lift = [&](float t) {
                    return 0.64f * waves.lift(t, pose.position[0], fragment.floor_y, pose.position[2], fragment.born + fragment.flight);
                };
                const float up = lift(time), last_up = lift(time - step);
                for (unsigned i = 0; i < nverts; ++i) {
                    corners[i][1] += up;
                    previous[i][1] += last_up;
                }
            }
            // every corner projected once (a corner is shared by four or five faces): screen position, 1/w and the
            // previous frame's position, then copied into each face with that face's shade (measured 2026-12-12: the
            // per-face projection was most of draw_gore's 0.8 ms with ~1800 chunks in the benchmark1 crowd at Carnage)
            struct CornerScreen { float sx, sy, oow, psx, psy; bool ok; };
            CornerScreen screen[12];
            for (unsigned i = 0; i < nverts; ++i) {
                float now_v[3], old_v[3];
                mat_xform(v.view_matrix, corners[i], now_v);
                mat_xform(pv.view_matrix, previous[i], old_v);
                CornerScreen& cs = screen[i];
                cs.ok = !(now_v[2] < near_z || old_v[2] < near_z);
                if (!cs.ok) continue;
                cs.oow = 1.0f / now_v[2];
                const float poow = 1.0f / old_v[2];
                cs.sx = now_v[0] * cs.oow * xs + cx; cs.sy = now_v[1] * cs.oow * ys + cy;
                cs.psx = old_v[0] * poow * pxs + pcx; cs.psy = old_v[1] * poow * pys + pcy;
            }
            const bool wet = fragment.material == GoreMaterial::kFlesh || fragment.material == GoreMaterial::kIchor ||
                             fragment.material == GoreMaterial::kAcid || fragment.material == GoreMaterial::kEctoplasm ||
                             fragment.material == GoreMaterial::kIce;
            bool complete = true;
            const uint32_t fragment_start = fragment_count;
            for (unsigned face = 0; face < nfaces && complete; ++face) {
                const float* a = corners[indices[face * 3]];
                const float* b = corners[indices[face * 3 + 1]];
                const float* c = corners[indices[face * 3 + 2]];
                const float* n = face_normal[face];
                if (fading) {
                    const float to_cam = (3*cam_pos[0]-a[0]-b[0]-c[0])*n[0] + (3*cam_pos[1]-a[1]-b[1]-c[1])*n[1] +
                                         (3*cam_pos[2]-a[2]-b[2]-c[2])*n[2];
                    if (to_cam <= 0.0f) continue;   // back face
                }
                const float lambert = std::max(0.0f, n[0]*key_light[0] + n[1]*key_light[1] + n[2]*key_light[2]);
                const float variation = 0.88f + static_cast<float>((face * 11u + fragment.seed) % 17u) / 17.0f * 0.20f;
                const float shade = (0.34f + 0.68f * lambert) * variation;
                const bool drying = wet && fragment.material != GoreMaterial::kIce && fragment.material != GoreMaterial::kEctoplasm;
                const float dry = drying ? gore_dryness(age) : 0.0f;
                const float l2 = lambert * lambert, l4 = l2 * l2, l8 = l4 * l4;
                const float spec = wet ? (0.22f - 0.17f * dry) * (l8 * l8) : 0.0f;   // lambert^16
                float colour[3];
                for (int k = 0; k < 3; ++k) colour[k] = std::min(1.0f, fragment.colour[k] * shade * (1.0f - 0.22f * dry) + spec);
                if (fragment.element == 1 && age < 3.0f) {
                    const float heat = (1.0f - age / 3.0f) * (1.0f - age / 3.0f);
                    const float flicker = 0.78f + 0.22f * std::sin(time * 15.0f + static_cast<float>(fragment.seed & 255u));
                    const float ember[3] = {1.0f, 0.44f, 0.08f};
                    for (int k = 0; k < 3; ++k) colour[k] = std::min(1.0f, colour[k] + ember[k] * heat * flicker * (0.65f + 0.45f * (1.0f - lambert)));
                } else if (fragment.element == 2 && age < 1.4f) {
                    const uint32_t tick = static_cast<uint32_t>(time * 32.0f) * 2654435761u ^ fragment.seed * 40503u ^ face * 97u;
                    if (((tick >> 13) & 7u) < 3u) {
                        const float arc[3] = {0.65f, 0.80f, 1.0f};
                        for (int k = 0; k < 3; ++k) colour[k] = std::min(1.0f, colour[k] + arc[k] * (1.0f - age / 1.4f));
                    }
                }
                for (unsigned corner = 0; corner < 3; ++corner) {
                    const CornerScreen& cs = screen[indices[face * 3 + corner]];
                    if (!cs.ok) {
                        complete = false;
                        break;
                    }
                    screen_vertex(fragments[fragment_count], cs.sx, cs.sy, cs.oow, 0.0f, 0.0f, cs.psx, cs.psy, colour, chunk_fade);
                    gore_texture_uv(fragment.material, corner == 0 ? 0.5f : (corner == 1 ? 0.f : 1.f),
                                    corner == 0 ? 0.f : 1.f, fragments[fragment_count].uv);
                    ++fragment_count;
                }
            }
            if (!complete) fragment_count = fragment_start;
            if (pass == 0) opaque_count = fragment_count;
            ++stats.gore_fragments;
        }
        if (fragment_count) {
            bind_vb(1);
            DrawCB cb{};
            cb.flags = F_SCREEN | F_AFFINE;
            if (opaque_count) {
                DrawState ds = particle_state(0, 0);
                ds.zwrite = true;
                if (submit(ds, cb, &gore_tex, nullptr, false, fog_on))
                    cmd->DrawInstanced(opaque_count, 1, fragment_first, 0);
            }
            if (fragment_count > opaque_count) {
                DrawState ds = particle_state(0, 0);
                ds.zwrite = false;
                if (submit(ds, cb, &gore_tex, nullptr, false, fog_on))
                    cmd->DrawInstanced(fragment_count - opaque_count, 1, fragment_first + opaque_count, 0);
            }
        }
        // next-generation fluids and environmental blood: after the solid chunks (they occlude stains under them),
        // before the additive bursts
        const auto tp_frags = perf_now();
        gpu_mark("gore_base");
        if (gfx && (!gfx->empty() || !f.gore.bursts.empty())) draw_gore_fx(ram, f, *gfx, v, pv, xs, ys, cx, cy, pxs, pys, pcx, pcy, fog_on, out, gore_tex);
        gpu_mark("gore_fx");
        if (gore_perf) {
            static uint32_t perf_n = 0;
            if ((++perf_n % 30u) == 0u && (pool_count || flying_count || fragment_count)) {
                const auto us = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - gore_t0).count();
                const auto us_of = [](auto a, auto b) { return static_cast<long long>(std::chrono::duration_cast<std::chrono::microseconds>(b - a).count()); };
                std::fprintf(stderr, "GORE PERF split: pools %lld drops+shadows %lld frags %lld fx %lld us\n", us_of(gore_t0, tp_pools),
                             us_of(tp_pools, tp_drops), us_of(tp_drops, tp_frags), us_of(tp_frags, std::chrono::steady_clock::now()));
                std::fprintf(stderr, "GORE PERF: %lld us | pools %zu | drops %zu | ribbons %zu | frags %u/%u (hi/lo) | verts %u\n",
                             static_cast<long long>(us), f.gore.pools.size(), f.gore.drops.size(), f.gore.ribbons.size(),
                             frags_hi, frags_lo, pool_count + flying_count + fragment_count);
            }
        }

        uint32_t burst_first = 0;
        const bool dense_volley = f.gore.combat.size() > 16 || adaptive_scale_ < .75f;
        const unsigned ring_segments = dense_volley ? 8 : 16;
        size_t burst_vertices = (f.gore.bursts.size() + f.gore.impacts.size()) * 96 + (f.gore.bursts.size() + f.gore.impacts.size()) * 32;
        if (opt.enhancements & kProjectileFeedback) for (const auto& cue : f.gore.combat) {
            switch (cue.cue) {
            case CombatCue::Ring: case CombatCue::WeaponPulse: burst_vertices += ring_segments * 6; break;
            case CombatCue::Shot: burst_vertices += 15; break;
            case CombatCue::Chips: burst_vertices += 9; break;
            case CombatCue::SpellImpact: burst_vertices += dense_volley ? 12 : 24; break;
            }
        }
        constexpr unsigned kSummonSparks = 20;
        if (summoning) burst_vertices += f.gore.summons.size() * (24 * 3 + kSummonSparks * 3);
        Vertex* bursts = burst_vertices ? dyn(static_cast<uint32_t>(burst_vertices), burst_first) : nullptr;
        uint32_t burst_count = 0;
        // Hit puff (kGoreHitPuff): a soft puff of the body's material thrown out of the far side of the body along the
        // blow, stretched along its screen direction, with four smaller lobes ahead of it in a cone. Unlit.
        auto draw_hit_puff = [&](const GoreBurst& burst) {
            const float life = burst.life > 0.0f ? burst.life : kGoreHitPuffLife;   // death puffs and mists last longer
            const float age = time - burst.born;
            if (age < 0.0f || age >= life) return;
            const float step = gore_step;
            auto centre = [&](float a, float reach, float rise, float out[3]) {
                const float p = std::clamp(a / life, 0.0f, 1.0f);
                const float ease = 1.0f - (1.0f - p) * (1.0f - p) * (1.0f - p);
                for (unsigned k = 0; k < 3; ++k) out[k] = burst.origin[k] + burst.dir[k] * burst.radius * reach * ease;
                out[1] += burst.radius * rise * p + burst.rise * (1.0f - (1.0f - p) * (1.0f - p));   // smoke and vapour climb
            };
            float base[3]; centre(age, 0.9f, 0.18f, base);
            if (!visible(base)) return;
            float tip[3] = {base[0] + burst.dir[0], base[1], base[2] + burst.dir[2]};
            float bn[3], tn[3];
            mat_xform(v.view_matrix, base, bn); mat_xform(v.view_matrix, tip, tn);
            if (bn[2] < near_z || tn[2] < near_z) return;
            float sdx = tn[0] / tn[2] - bn[0] / bn[2], sdy = tn[1] / tn[2] - bn[1] / bn[2];
            const float slen = std::hypot(sdx * xs, sdy * ys);
            const bool aimed = slen > 1e-4f && (burst.dir[0] != 0.0f || burst.dir[2] != 0.0f);
            if (aimed) { sdx = sdx * xs / slen; sdy = sdy * ys / slen; } else { sdx = 1.0f; sdy = 0.0f; }
            const float progress = age / life;
            const float fade = (1.0f - progress) * std::sqrt(1.0f - progress);
            auto blob = [&](float reach, float rise, float lateral, float size, float stretch, float alpha, unsigned segments) {
                float now_w[3], old_w[3];
                centre(age, reach, rise, now_w); centre(std::max(0.0f, age - step), reach, rise, old_w);
                // lateral spread perpendicular to the blow, in the floor plane
                const float lx = -burst.dir[2] * lateral * burst.radius, lz = burst.dir[0] * lateral * burst.radius;
                const float ep = 1.0f - (1.0f - progress) * (1.0f - progress);
                now_w[0] += lx * ep; now_w[2] += lz * ep;
                old_w[0] += lx * ep; old_w[2] += lz * ep;
                float now[3], old[3];
                mat_xform(v.view_matrix, now_w, now); mat_xform(pv.view_matrix, old_w, old);
                if (now[2] < near_z || old[2] < near_z) return;
                const float oow = 1.0f / now[2], poow = 1.0f / old[2];
                const float x = now[0] * oow * xs + cx, y = now[1] * oow * ys + cy;
                const float px = old[0] * poow * pxs + pcx, py = old[1] * poow * pys + pcy;
                const float grow = 0.35f + 0.80f * (1.0f - (1.0f - progress) * (1.0f - progress));
                const float r = std::max(0.6f, burst.radius * size * grow * oow * xs);
                const float pr = burst.radius * size * grow * poow * pxs / r;
                const float along = aimed ? r * (stretch - 0.35f * progress * (stretch - 1.0f)) : r, across = r;
                for (unsigned i = 0; i < segments; ++i) {
                    const float a = i * 2.0f * pi / segments, b = (i + 1) * 2.0f * pi / segments;
                    const float ox = std::cos(a) * along, oy = std::sin(a) * across;
                    const float qx = std::cos(b) * along, qy = std::sin(b) * across;
                    const float ax = ox * sdx - oy * sdy, ay = ox * sdy + oy * sdx;
                    const float bx = qx * sdx - qy * sdy, by = qx * sdy + qy * sdx;
                    screen_vertex(bursts[burst_count++], x, y, oow, 0.5f, 0.5f, px, py, burst.colour, alpha);
                    screen_vertex(bursts[burst_count++], x + ax, y + ay, oow, 1.0f, 1.0f, px + ax * pr, py + ay * pr, burst.colour, 0.0f);
                    screen_vertex(bursts[burst_count++], x + bx, y + by, oow, 0.0f, 1.0f, px + bx * pr, py + by * pr, burst.colour, 0.0f);
                    const unsigned v0 = burst_count - 3;
                    gore_texture_uv(burst.material, 0.5f, 0.5f, bursts[v0].uv);
                    gore_texture_uv(burst.material, 0.5f + std::cos(a) * 0.48f, 0.5f + std::sin(a) * 0.48f, bursts[v0 + 1].uv);
                    gore_texture_uv(burst.material, 0.5f + std::cos(b) * 0.48f, 0.5f + std::sin(b) * 0.48f, bursts[v0 + 2].uv);
                }
            };
            blob(0.9f, 0.18f, 0.0f, 0.62f, 1.7f, 0.78f * fade, 16);
            if (aimed) {
                // lobes: faster and smaller, fanned across the blow (fixed per burst, so they do not flicker)
                const uint32_t seed = static_cast<uint32_t>(burst.born * 977.0f) ^ static_cast<uint32_t>(burst.origin[0] * 131.0f);
                for (unsigned j = 0; j < 4; ++j) {
                    const float jitter = static_cast<float>((seed >> (j * 7)) & 127u) / 127.0f;
                    const float lateral = (static_cast<float>(j) - 1.5f) * 0.32f + (jitter - 0.5f) * 0.18f;
                    blob(1.5f + 0.7f * jitter, 0.10f + 0.25f * jitter, lateral, 0.26f + 0.10f * jitter, 1.4f, 0.62f * fade * fade, 6);
                }
            }
        };
        auto draw_burst = [&](const GoreBurst& burst) {
            // No soft clouds at all (user, 2026-11-29, 4th report: "white overblown mist clouds ... TOTALLY REMOVE"):
            // hit/death puffs, spray mist, dust and the round blasts were additive blobs with host glow, so their lobes
            // stacked and bloomed into white clouds over kills and spawn holes. Only the small spiky hit flash stays.
            if (burst.kind != 6) return;
            if (burst.kind == kGoreHitPuff || (burst.kind == kGoreMistBurst && (burst.dir[0] != 0.0f || burst.dir[2] != 0.0f))) {
                draw_hit_puff(burst);            // directed: thrown along the blow
                return;
            }
            // no white death flash on kills (user, 2026-11-27); blasts, mist and hit flashes remain
            if (burst.kind == 7) return;
            const float age = std::max(0.0f, time - burst.born);
            const bool mist = burst.kind == kGoreMistBurst;
            const float lifetime = burst.kind == 6 ? 0.24f : mist ? 0.60f : 0.72f;
            if (time < burst.born || age >= lifetime || !visible(burst.origin)) return;
            float now[3], old[3];
            mat_xform(v.view_matrix, burst.origin, now); mat_xform(pv.view_matrix, burst.origin, old);
            if (now[2] < near_z || old[2] < near_z) return;
            const float oow = 1.0f / now[2], poow = 1.0f / old[2];
            const float x = now[0] * oow * xs + cx, y = now[1] * oow * ys + cy;
            const float px = old[0] * poow * pxs + pcx, py = old[1] * poow * pys + pcy;
            const float progress = age / lifetime;
            const float grow0 = mist ? 0.40f : 0.28f, grow1 = mist ? 0.85f : 1.25f;
            const float radius = burst.radius * (grow0 + progress * grow1) * oow * xs;
            const float old_radius = std::max(0.1f, radius / (grow0 + progress * grow1) * (grow0 + std::max(0.0f, progress - 0.08f) * grow1));
            const float alpha = mist ? 0.62f * (1.0f - progress) * std::sqrt(1.0f - progress)
                                     : (1.0f - progress) * (1.0f - progress);
            const unsigned rays = burst.kind == 7 ? 32 : burst.kind == 6 ? 12 : mist ? 18 : 20;
            const bool spiky = burst.kind == 6 || burst.kind == 7;
            for (unsigned i = 0; i < rays; ++i) {
                const float a = i * 2.0f * pi / rays;
                const float b = (i + (spiky ? 0.30f : 1.0f)) * 2.0f * pi / rays;
                screen_vertex(bursts[burst_count++], x, y, oow, 0.5f, 0.5f, px, py, burst.colour, alpha);
                screen_vertex(bursts[burst_count++], x + std::cos(a) * radius, y + std::sin(a) * radius,
                              oow, 1.0f, 1.0f, px + std::cos(a) * old_radius, py + std::sin(a) * old_radius, burst.colour, alpha * 0.5f);
                screen_vertex(bursts[burst_count++], x + std::cos(b) * radius, y + std::sin(b) * radius,
                              oow, 0.0f, 1.0f, px + std::cos(b) * old_radius, py + std::sin(b) * old_radius, burst.colour, 0.0f);
                const unsigned base = burst_count - 3;
                const auto material = spiky ? GoreMaterial::kGlow : burst.material;
                gore_texture_uv(material, 0.5f, 0.5f, bursts[base].uv);
                gore_texture_uv(material, 0.5f + std::cos(a) * 0.48f,
                                0.5f + std::sin(a) * 0.48f, bursts[base + 1].uv);
                gore_texture_uv(material, 0.5f + std::cos(b) * 0.48f,
                                0.5f + std::sin(b) * 0.48f, bursts[base + 2].uv);
            }
        };
        if (bursts) {
            if (remains || death_spectacle) for (const auto& burst : f.gore.bursts) draw_burst(burst);
            for (const auto& burst : f.gore.impacts) draw_burst(burst);
            if (opt.enhancements & kProjectileFeedback) for (const CombatAccent& cue : f.gore.combat) {
                const float* p = cue.position;
                if (!visible(p)) continue;
                const float* colour = cue.colour.data();
                if (cue.cue == CombatCue::Ring && blast_covers(p)) continue;      // the explosion has its own pressure wave
                if (cue.cue == CombatCue::Ring || cue.cue == CombatCue::WeaponPulse) {
                    const bool potion = cue.cue == CombatCue::Ring;
                    const float t = std::clamp(cue.age / (potion ? .36f : .32f), 0.f, 1.f);
                    const float radius = potion ? (.18f + .82f * t) * cue.scale : 1.15f - .85f * t;
                    static const auto circle = [] {
                        std::array<std::array<float, 2>, 16> points{};
                        for (unsigned j = 0; j < points.size(); ++j) {
                            const float angle = j * (2.f * pi / 16.f);
                            points[j] = {std::cos(angle), std::sin(angle)};
                        }
                        return points;
                    }();
                    for (unsigned j = 0; j < ring_segments; ++j) {
                        float corners[4][3];
                        for (unsigned k = 0; k < 4; ++k) {
                            const auto& axis = circle[((j + k / 2) * (16 / ring_segments)) % 16];
                            const float r = radius * ((k & 1) ? 1.f : .84f);
                            corners[k][0] = p[0] + axis[0] * r;
                            corners[k][1] = p[1] + .08f;
                            corners[k][2] = p[2] + axis[1] * r;
                        }
                        for (unsigned side = 0; side < 2; ++side) {
                            if (terrain_triangle(bursts + burst_count, corners[side], corners[side+1], corners[side+2],
                                colour, .8f * (1.f-t), GoreMaterial::kGlow, .5f,.45f,.54f,.56f,.46f,.56f))
                                burst_count += 3;
                        }
                    }
                    continue;
                }
                Vertex head;
                if (!project(p, p, head, colour, 1.f)) continue;
                const float unit = std::clamp(xs * head.pos[2], 1.f, 24.f);
                auto streak = [&](float dx, float dy, float tx, float ty, float width, float opacity) {
                    const float len = std::hypot(tx, ty);
                    if (!(len > .01f)) return;
                    const float nx = -ty / len * width, ny = tx / len * width;
                    const float offsets[3][2] = {{dx+nx,dy+ny},{dx-nx,dy-ny},{dx+tx,dy+ty}};
                    for (unsigned k = 0; k < 3; ++k) {
                        auto& vert = bursts[burst_count++];
                        vert = head;
                        vert.pos[0] += offsets[k][0]; vert.pos[1] += offsets[k][1];
                        vert.uv2[0] += offsets[k][0]; vert.uv2[1] += offsets[k][1];
                        vert.shade *= k == 2 ? opacity * .18f : opacity;
                        gore_texture_uv(GoreMaterial::kGlow, .5f, .5f, vert.uv);
                    }
                };
                if (cue.cue == CombatCue::Shot) {
                    const float launch = std::max(0.f, 1.f - cue.age / .085f);
                    float tail[3];
                    for (unsigned k = 0; k < 3; ++k)
                        tail[k] = p[k] - cue.velocity[k] * (.023f + .024f * launch);
                    Vertex back;
                    if (project(tail, tail, back, colour, 1.f))
                        streak(0, 0, back.pos[0]-head.pos[0], back.pos[1]-head.pos[1],
                               (.09f + .13f * launch) * unit * cue.scale, .75f);
                    if (launch > 0) {
                        float release[3];
                        for (unsigned k = 0; k < 3; ++k)
                            release[k] = p[k] - cue.velocity[k] * cue.age;
                        Vertex muzzle;
                        if (project(release, release, muzzle, colour, 1.f)) for (unsigned j = 0; j < 4; ++j) {
                            const float a = j * pi * .5f;
                            streak(muzzle.pos[0]-head.pos[0], muzzle.pos[1]-head.pos[1],
                                   std::cos(a)*unit*.65f, std::sin(a)*unit*.65f, unit*.10f, launch);
                        }
                    }
                } else {
                    const bool chips = cue.cue == CombatCue::Chips;
                    const unsigned rays = chips ? 3 : dense_volley ? 4 : 8;
                    const float t = cue.age / .16f;
                    for (unsigned j = 0; j < rays; ++j) {
                        const float a = chips ? -2.55f + .98f*j : j*2.f*pi/rays;
                        const float dx = std::cos(a)*unit, dy = std::sin(a)*unit;
                        streak(dx*t, dy*t + (chips ? unit*t*t*.6f : 0.f), dx*.45f, dy*.45f,
                               unit*(chips ? .11f : .16f), 1.f-t);
                    }
                }
            }
            if (summoning) draw_summoning(f, bursts, burst_count, burst_vertices, project, visible, xs, kSummonSparks);
        }
        if (burst_count) {
            bind_vb(1);
            DrawState ds = particle_state(0, 0x800000u);
            ds.blend_src = 1; ds.blend_dst = 4;  // source alpha plus the existing scene
            ds.depth_test = true; ds.zwrite = false;
            DrawCB cb{};
            cb.flags = F_SCREEN | F_HOST_GLOW;
            if (submit(ds, cb, &gore_tex, nullptr, false, fog_on)) {
                cmd->DrawInstanced(burst_count, 1, burst_first, 0);
                if (out.particle_mask) mask_draws.push_back({burst_first, burst_count, ds, cb, gore_tex});
            }
        }
    }
