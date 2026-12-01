// Member definitions of SceneRenderer::Impl: GPU smoke / fire simulation and projected decals.
// Included from scene_renderer.cpp after scene_emitters.inl. Types: gpu_fx.h, scene_fx_core.h.
// Everything here is gated by RenderOptions::gpu_fx / decals; with both 0 none of it runs and nothing is created.
// Inputs are only values of the SceneFrame (the game's own particle systems, lights, textures names, gore events);
// nothing is written to guest state and the game's particles are drawn exactly as before.

// Texture-name classes of effect surfaces (low 4 bits; bit 4: acid / cold variant). The names come from the sparse
// directories of the game's objects.rom packs; unknown names classify as 0 and are ignored.
enum FxClass : uint8_t { kFxNone = 0, kFxTorch = 1, kFxLava = 2, kFxSmokeSrc = 3, kFxExplosion = 4, kFxMagic = 5, kFxBlood = 6,
                         kFxSplash = 7, kFxFireball = 8, kFxHazard = 9 };
static uint8_t fx_texture_kind(std::string_view name) {
    while (!name.empty() && name.back() >= '0' && name.back() <= '9') name.remove_suffix(1);
    auto has = [&](std::string_view word) { return name.find(word) != std::string_view::npos; };
    auto is = [&](std::string_view word) { return name == word; };
    if (name.starts_with("BSPLAT") || has("DTH_BLOOD") || is("BLOOD")) return kFxBlood;
    if (is("SPLASH") || is("BIGSPLASH")) return kFxSplash;
    // Sky deck chimney / engine smoke (SKYBLACKSMOKE, BLACKSMOKENEW, GREENSMOKE): bit 5 = the soft plume replaces the flat card
    if (name.starts_with("SKYBLACKSMOKE") || is("BLACKSMOKENEW")) return kFxSmokeSrc | 32;   // not BLACKSMOKES (generic smoke source, below)
    if (has("GREENSMOKE")) return kFxSmokeSrc | 16 | 32;
    if (is("SMOKE") || is("BLACKSMOKES")) return kFxSmokeSrc;   // VOLCAN_SMOKE and ICE_STEAM are huge flat backdrop art: left as authored
    if (name.starts_with("LAVA") || name.starts_with("FLAVA")) return kFxLava;
    if (has("FLAMEJET") || is("FIRE_WALL")) return kFxHazard;
    if (name.starts_with("EXPLBIG") || name.starts_with("EXPLDSML") || name.starts_with("FBALL_EXP") || is("FIRE_HIT") ||
        is("CFLAMEXP") || is("CFLAMEBLUEXP") || is("DTH_FIRE") || is("POT_FIRE_EFX") || is("FIRE_POTION") || name.starts_with("GEN_DEST_FX")) return kFxExplosion;
    if (is("FIREBALL") || is("CFLAMEBLUEBIG") || is("CHAR_FIRE_AXE") || is("FIRE_AMULET")) return kFxFireball;
    if (has("TORCH") || is("FLAME") || is("FIRE_BOWL") || is("FIRE") || is("FIREX") || is("FIRECUT") || name.starts_with("AMFIRE_") ||
        name.starts_with("FIRE_PART") || is("BOSSES_FIRE")) return kFxTorch;
    if (is("DTH_ACID") || has("POT_ACID") || is("ACID_STUN") || is("CHAR_SPITBALL_ACID") || is("GREEN_SPIT")) return kFxMagic | 16;
    if (is("POT_LIGHT") || is("LIGHT_AMULET") || is("DTH_LIGHT") || is("WIZ_TA3_CIRC") || is("SUICIDE_RING") || is("GAS_AMULET") ||
        is("POTION_ARC") || is("ARC_AMULET")) return kFxMagic;
    return kFxNone;
}

uint8_t fx_kind_of(const GuestRam& ram, uint32_t tid) {
    if (!tsrc || tid == kNoTexture) return 0;
    auto found = fxr.kinds.find(tid >> 16);
    if (found == fxr.kinds.end()) {
        std::vector<uint8_t> classes;
        const auto names = tsrc->texture_names(ram, tid >> 16);
        for (const auto& name : names) classes.push_back(fx_texture_kind(name));
        if (names.empty()) return 0;                 // not available yet: ask again next time
        found = fxr.kinds.emplace(tid >> 16, std::move(classes)).first;
    }
    const size_t index = tid & 0xffff;
    return index < found->second.size() ? found->second[index] : 0;
}

void fx_init() {
    fxr.debug = std::getenv("GDL_SCENE_FX_DEBUG") != nullptr;
    fxr.debug_names = std::getenv("GDL_SCENE_FX_NAMES") != nullptr;
    fxr.test_decals = std::getenv("GDL_SCENE_FX_TEST") != nullptr;
    if (fxr.test_decals) fxr.test_reps = static_cast<unsigned>(std::clamp(std::atoi(std::getenv("GDL_SCENE_FX_TEST")), 1, 64));
    if (const char* step = std::getenv("GDL_SCENE_FX_TEST_DT")) fxr.test_dt = std::clamp(static_cast<float>(std::atof(step)), 0.0f, 0.05f);
    if (const char* boost = std::getenv("GDL_SCENE_FX_BOOST")) fxr.boost = std::clamp(static_cast<float>(std::atof(boost)), 0.0f, 100.0f);
    if (opt.exact565 || (!opt.gpu_fx && !opt.decals && !fx_chimney())) return;
    try {
        const auto t0 = std::chrono::steady_clock::now();
        // gpu_fx=0 runs only the chimney plumes (a few columns of ~60 puffs): a small pool instead of the full effects pool
        const unsigned pool = opt.gpu_fx >= 2 ? 24576u : opt.gpu_fx >= 1 ? 8192u : 2048u;
        fxr.gpu = std::make_unique<GpuFx>(device.get(), opt.msaa, pool, opt.gpu_fx > 0 || fx_chimney(), opt.decals > 0, opt.shader_cache_dir);
        fxr.decals.set_capacity(opt.decals >= 2 ? 192 : 64);
        if (fxr.debug) std::fprintf(stderr, "fx: created in %.1f ms (pool %u, msaa %u)\n", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(), pool, opt.msaa);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "scene renderer: GPU effects not available: %s\n", e.what());
        fxr.gpu.reset();
    }
}

// Chimney / engine smoke columns drawn as soft simulated plumes by default (the arcade cards are flat grey slabs seen from above);
// GDL_SCENE_CHIMNEY_SMOKE=0 or RenderOptions::chimney_smoke = false keeps the cards. Independent of gpu_fx.
bool fx_chimney() const { static const bool off = [] { const char* e = std::getenv("GDL_SCENE_CHIMNEY_SMOKE"); return e && std::atoi(e) == 0; }(); return opt.chimney_smoke && !off; }
bool fx_active() const { return fxr.gpu != nullptr && !opt.exact565; }
// true when the GPU flame stands in for this flat flame batch this frame
bool fx_replaces(uint32_t node, size_t batch) const { static const bool off = std::getenv("GDL_SCENE_FX_NOREPLACE") != nullptr; return !off && !fxr.replaced.empty() && fxr.replaced.count((static_cast<uint64_t>(node) << 8) | batch) != 0; }

// Once per render(): the effect clock. Game time is the simulation clock, so paused frames freeze the effects and
// interpolated frames advance them smoothly; a jump back (new level, seek) restarts them.
void fx_begin_frame(const GuestRam& ram, const SceneFrame& f, const ViewState& v) {
    if (!fx_active()) return;
    ++fxr.frame;
    const float now = f.state.game_time + fxr.test_dt * static_cast<float>(fxr.frame);

    fxr.dt = 0.0f;
    fxr.reset_pool = false;
    if (fxr.last_time > -1.0e8f) {
        const float d = now - fxr.last_time;
        if (d < -1.0f || d > 2.0f) { fxr.reset_pool = true; fxr.book.clear(); fxr.feet.clear(); fxr.converted_marks.clear(); }
        else fxr.dt = std::clamp(d, 0.0f, 0.05f);
    } else fxr.reset_pool = true;
    if (f.gore.epoch != fxr.epoch) {
        fxr.epoch = f.gore.epoch;
        fxr.decals.clear(); fxr.converted_marks.clear(); fxr.feet.clear();
    }
    fxr.last_time = now;
    fxr.now = now;
    fxr.decals.expire(now);
    fxr.book.prune(fxr.frame);
    fxr.groups.clear();
    fxr.replaced.clear();
    if (fxr.reset_pool) fxr.torch_age.clear();
    else if (fxr.torch_age.size() > 256)
        for (auto it = fxr.torch_age.begin(); it != fxr.torch_age.end();) it = (fxr.frame - it->second.second > 30u) ? fxr.torch_age.erase(it) : std::next(it);
    fxr.spawned = 0;
    fxr.ran[ctx_index] = 0;
    fx_gather(ram, f, v);
    if (fxr.debug && (fxr.frame % 12) == 0) {
        std::fprintf(stderr, "fx: t=%.2f groups %zu spawn %u decals %zu lights %u camera target %.1f %.1f %.1f\n", fxr.now, fxr.groups.size(), fxr.spawned, fxr.decals.size(), fxr.light_count,
                     f.camera.target[0], f.camera.target[1], f.camera.target[2]);
        if ((fxr.frame % 48) == 0)
            for (const DecalDesc& d : fxr.decals.items())
                std::fprintf(stderr, "fx:   decal kind %d at %.1f %.1f %.1f radius %.2f born %.2f opacity %.2f\n", int(d.kind), d.pos[0], d.pos[1], d.pos[2], d.radius, d.born, d.opacity);
    }
}

DecalDesc fx_decal(DecalKind kind, const float pos[3], float radius, float now, uint32_t seed) {
    DecalDesc d;
    d.kind = kind; d.born = now; d.seed = seed ? seed : 1u;
    std::copy_n(pos, 3, d.pos);
    d.radius = radius;
    d.yaw = fx_unit(fx_hash(seed, 11u)) * 6.2831853f;
    d.below = std::clamp(radius * 1.3f, 2.4f, 5.0f);
    d.above = 0.5f;
    const float quiet = 1.0f;
    switch (kind) {
    case DecalKind::kScorch:    d.life = 150.0f * quiet; d.fade_out = 30.0f; d.fade_in = 0.9f;   // soot shows as the fireball dies, not under it (ray-traced frames draw decals after the fireball)
                                d.rgb[0] = 0.11f; d.rgb[1] = 0.09f; d.rgb[2] = 0.08f; d.opacity = 0.88f; d.glow = 1.0f; break;
    case DecalKind::kBlood:     d.life = 110.0f; d.fade_out = 35.0f; d.rgb[0] = 0.36f; d.rgb[1] = 0.04f; d.rgb[2] = 0.04f; d.opacity = 0.86f; d.wet = 1.0f; break;
    case DecalKind::kAcid:      d.life = 80.0f; d.fade_out = 25.0f; d.rgb[0] = 0.42f; d.rgb[1] = 0.66f; d.rgb[2] = 0.16f; d.opacity = 0.80f; d.glow = 0.8f; d.wet = 0.8f; break;
    case DecalKind::kCrack:     d.life = 400.0f; d.fade_out = 90.0f; d.rgb[0] = 0.26f; d.rgb[1] = 0.24f; d.rgb[2] = 0.23f; d.opacity = 0.92f; break;
    case DecalKind::kFootprint: d.life = 16.0f; d.fade_out = 9.0f; d.rgb[0] = 0.34f; d.rgb[1] = 0.06f; d.rgb[2] = 0.05f; d.opacity = 0.80f; d.wet = 1.0f; d.below = 1.1f; d.above = 0.5f; break;
    case DecalKind::kRune:      d.life = 2.6f; d.fade_in = 0.18f; d.fade_out = 1.2f; d.rgb[0] = 0.55f; d.rgb[1] = 0.35f; d.rgb[2] = 1.0f; d.opacity = 1.0f; d.glow = 1.5f; break;
    case DecalKind::kFrost:     d.life = 120.0f; d.fade_out = 40.0f; d.rgb[0] = 0.62f; d.rgb[1] = 0.85f; d.rgb[2] = 1.0f; d.opacity = 0.9f; d.glow = 0.9f; break;
    case DecalKind::kWet:       d.life = 40.0f; d.fade_out = 22.0f; d.rgb[0] = 0.55f; d.rgb[1] = 0.58f; d.rgb[2] = 0.62f; d.opacity = 0.85f; d.wet = 1.0f; break;
    }
    // Soot appears as the fireball fades: from the first frame it would sit under the translucent explosion and read as a black pit
    // in place of the fireball (ray-traced frames: castle explosion at 69 s, vivid pixels 27130 -> 6917 with decals on)
    if (kind == DecalKind::kScorch) d.born += 0.7f;
    return d;
}

// Decals from the game's own particle events: a particle system that produces a burst of new particles of one
// element lands that mark under it (the projection volume finds the ground). Continuous emitters (a torch makes
// one or two particles per tick) are not impacts and leave nothing.
struct FxEvent { float centre[3] = {}; float size = 0, speed = 0, rgb[3] = {}; unsigned count = 0; ParticleElement element = ParticleElement::kDust; };

void fx_decal_from_event(const FxEvent& e) {
    const float now = fxr.now;
    const uint32_t seed = fx_hash(static_cast<uint32_t>(e.centre[0] * 64.0f), static_cast<uint32_t>(e.centre[2] * 64.0f), fxr.frame);
    float p[3] = {e.centre[0], e.centre[1], e.centre[2]};
    auto add = [&](DecalKind k, float radius) { fxr.decals.add(fx_decal(k, p, radius, now, seed), now); };
    switch (e.element) {
    case ParticleElement::kFire:
        if (e.count >= 3 || e.size >= 1.0f) add(DecalKind::kScorch, std::clamp(e.size * 1.1f + 0.2f * e.count, 0.55f, 2.3f));
        break;
    case ParticleElement::kSpark:
        if (e.count >= 4 && fx_unit(seed) < 0.55f) add(DecalKind::kScorch, std::clamp(0.30f + 0.04f * e.count, 0.35f, 0.8f));
        if (e.count >= 9 && e.speed > 0.5f) add(DecalKind::kCrack, std::clamp(0.6f + 0.05f * e.count, 0.8f, 1.5f));
        break;
    case ParticleElement::kBlood:
        if (e.count >= 2) add(DecalKind::kBlood, std::clamp(0.30f + 0.10f * e.count, 0.4f, 1.4f));
        break;
    case ParticleElement::kPoison:
        if (e.count >= 3) add(DecalKind::kAcid, std::clamp(0.45f + 0.08f * e.count, 0.6f, 1.2f));
        break;
    case ParticleElement::kMagic: case ParticleElement::kHoly:
        if (e.count >= 3) {
            DecalDesc d = fx_decal(DecalKind::kRune, p, std::clamp(e.size * 1.6f + 0.5f, 0.9f, 1.9f), now, seed);
            const float hi = std::max({e.rgb[0], e.rgb[1], e.rgb[2], 0.05f});
            for (int k = 0; k < 3; ++k) d.rgb[k] = std::clamp(e.rgb[k] / hi, 0.15f, 1.0f);
            d.above = 0.8f;
            fxr.decals.add(d, now);
        }
        break;
    case ParticleElement::kFrost:
        if (e.count >= 3) add(DecalKind::kFrost, std::clamp(0.6f + 0.06f * e.count, 0.8f, 1.5f));
        break;
    case ParticleElement::kWater:
        if (e.count >= 4) add(DecalKind::kWet, std::clamp(0.45f + 0.06f * e.count, 0.6f, 1.3f));
        break;
    case ParticleElement::kDust:
        if (e.count >= 10 && e.speed > 0.7f) add(DecalKind::kCrack, std::clamp(0.7f + 0.03f * e.count, 0.9f, 1.6f));
        break;
    default: break;
    }
}

void fx_group(FxKind kind, const float world[3], float radius, const float vel[3], float spread, const float rgb[3], float heat,
              float size, float life, float opacity, uint32_t count, uint32_t seed) {
    if (!count || fxr.groups.size() >= GpuFx::kMaxGroups) return;
    FxGroup g;
    std::copy_n(world, 3, g.pos_radius); g.pos_radius[3] = radius;
    std::copy_n(vel, 3, g.vel_spread); g.vel_spread[3] = spread;
    std::copy_n(rgb, 3, g.col_heat); g.col_heat[3] = heat;
    g.size_life[0] = size; g.size_life[1] = life;
    g.extra[0] = opacity;
    g.kcfs[0] = kind; g.kcfs[1] = count; g.kcfs[3] = seed;
    fxr.groups.push_back(g);
    fxr.spawned += count;
}

// Collects what this frame spawns and which marks it leaves. Runs once per frame, before the passes.
void fx_gather(const GuestRam& ram, const SceneFrame& f, const ViewState& v) {
    const auto t_start = std::chrono::steady_clock::now();
    const bool full = opt.gpu_fx > 0;
    const bool particles = (full || fx_chimney()) && fxr.gpu->has_particles();
    const bool high = opt.gpu_fx >= 2;
    // marks belong to the level: no new decal is created in menus, the hub or movies (the pool is cleared on a level change)
    const bool want_decals = opt.decals > 0 && fxr.gpu->has_decals() && f.state.game_state == 0x400fu;
    const float scale = adaptive_scale_ * fxr.boost;
    const unsigned budget = static_cast<unsigned>((high ? 480u : 160u) * scale);
    unsigned spent = 0;
    auto to_world = [&](const float* local, float* out) { mat_xform(v.cam_matrix, local, out); };

    // ---- the game's particle systems
    for (const ParticleSystem& ps : f.psys) {
        if (ps.evaluator == 255 || !ps.particle_count || (ps.node_flags & 0x40000000u) || ps.first_particle >= f.particles.size()) continue;
        const uint32_t count = std::min<uint32_t>(ps.particle_count, static_cast<uint32_t>(f.particles.size()) - ps.first_particle);
        const Particle* p0 = f.particles.data() + ps.first_particle;
        // classification as the particle quality does: multiply = smoke, additive = light
        const DrawState ds = particle_state(ps.flags, ps.node_flags);
        const ParticleProfile profile = particle_profile(ps, p0, count, ds.blend_src, ds.blend_dst);
        if (fxr.debug && (fxr.frame % 12) == 0)
            std::fprintf(stderr, "fx: psys %08x element %d particles %u eval %u flags %04x node_flags %08x\n", ps.psys, int(profile.element), count, ps.evaluator, ps.flags, ps.node_flags);
        FxEvent ev;
        ev.element = profile.element;
        float rgb_sum[3] = {};
        for (uint32_t k = 0; k < count; ++k) {
            const Particle& q = p0[k];
            if (!(q.age == q.age) || q.bgra[3] < 6) continue;
            if (!fxr.book.newborn(ps.psys, q.slot, q.age, fxr.frame)) continue;
            ++ev.count;
            for (int c = 0; c < 3; ++c) { ev.centre[c] += q.pos[c]; }
            ev.size += q.size / std::max(v.xscale, 1.0f);
            ev.speed += std::sqrt(q.vel[0] * q.vel[0] + q.vel[1] * q.vel[1] + q.vel[2] * q.vel[2]);
            rgb_sum[0] += q.bgra[2] / 255.0f; rgb_sum[1] += q.bgra[1] / 255.0f; rgb_sum[2] += q.bgra[0] / 255.0f;
            if (!particles || !full) continue;
            const float rgb[3] = {q.bgra[2] / 255.0f, q.bgra[1] / 255.0f, q.bgra[0] / 255.0f};
            const uint32_t seed = fx_hash(ps.psys, q.slot, fxr.frame);
            const float vel[3] = {q.vel[0] * 30.0f * 0.35f, q.vel[1] * 30.0f * 0.35f + 0.5f, q.vel[2] * 30.0f * 0.35f};
            const float sz = std::clamp(q.size / std::max(v.xscale, 1.0f), 0.05f, 2.5f);
            const unsigned multi = high ? 2u : 1u;
            switch (profile.element) {
            case ParticleElement::kFire: {
                if (spent + multi > budget) break;
                spent += multi;
                const float hot[3] = {std::max(rgb[0], 0.9f), std::max(rgb[1], 0.45f), std::max(rgb[2], 0.1f)};
                fx_group(kFxFlame, q.pos, sz * 0.35f, vel, 0.25f, hot, 1.0f, sz * 0.75f, 0.55f + 0.35f * profile.energy, 0.95f, multi, seed);
                if (high && (seed & 1u) && spent < budget) {
                    ++spent;
                    const float grey[3] = {0.30f, 0.27f, 0.25f};
                    fx_group(kFxSmoke, q.pos, sz * 0.4f, vel, 0.2f, grey, 0.0f, sz * 0.8f, 1.9f, 0.5f, 1, seed ^ 0x5bd1e995u);
                }
                break;
            }
            case ParticleElement::kSmoke: {
                if (spent + 1 > budget) break;
                ++spent;
                const float tone = std::clamp((rgb[0] + rgb[1] + rgb[2]) * 0.33f, 0.18f, 0.6f);
                const float grey[3] = {tone * 0.8f, tone * 0.78f, tone * 0.75f};
                fx_group(kFxSmoke, q.pos, sz * 0.35f, vel, 0.2f, grey, 0.0f, sz * 0.9f, 2.0f + 0.5f * profile.energy, 0.55f, 1, seed);
                break;
            }
            case ParticleElement::kSpark: {
                if (spent + multi > budget) break;
                spent += multi;
                const float hot[3] = {std::max(rgb[0], 0.95f), std::max(rgb[1], 0.6f), std::max(rgb[2], 0.2f)};
                fx_group(kFxEmber, q.pos, 0.06f, vel, 1.6f, hot, 1.0f, 0.045f + 0.02f * sz, 0.5f + 0.5f * profile.energy, 1.0f, multi, seed);
                break;
            }
            case ParticleElement::kMagic: case ParticleElement::kHoly: case ParticleElement::kFrost: case ParticleElement::kPoison: {
                if (!high || spent + 1 > budget) break;
                // No glowing wisps from white / colourless particles: their colour is in the texture (the Swamp spawn
                // holes' green gas is white particles on a green card), so the wisps came out as a bright white cloud
                // hovering over the gas (user, 2026-11-28: remove it totally). Coloured spell particles keep theirs.
                const float hi = std::max({rgb[0], rgb[1], rgb[2], 0.05f});
                const float lo = std::min({rgb[0], rgb[1], rgb[2]});
                if (profile.element == ParticleElement::kHoly || hi - lo < 0.25f * hi) break;
                ++spent;
                const float tint[3] = {std::clamp(rgb[0] / hi, 0.2f, 1.0f), std::clamp(rgb[1] / hi, 0.2f, 1.0f), std::clamp(rgb[2] / hi, 0.2f, 1.0f)};
                fx_group(kFxWisp, q.pos, sz * 0.3f, vel, 0.5f, tint, 1.0f, sz * 0.5f, 0.8f, 0.9f, 1, seed);
                break;
            }
            default: break;
            }
        }
        if (ev.count && fxr.debug)
            std::fprintf(stderr, "fx: psys %08x element %d n %u size %.2f speed %.2f count %u at %.1f %.1f %.1f\n", ps.psys, int(ev.element), ev.count, ev.size / ev.count, ev.speed / ev.count, count,
                         ev.centre[0] / ev.count, ev.centre[1] / ev.count, ev.centre[2] / ev.count);
        if (ev.count && want_decals) {
            const float inv = 1.0f / static_cast<float>(ev.count);
            for (int c = 0; c < 3; ++c) { ev.centre[c] *= inv; ev.rgb[c] = rgb_sum[c] * inv; }
            ev.size *= inv; ev.speed *= inv * 30.0f / 10.0f;
            fx_decal_from_event(ev);
        }
    }

    const auto t_psys = std::chrono::steady_clock::now();
    // ---- effect meshes and sprites of the level: torches, explosions, lava, smoke columns, spell and blood sprites.
    // Most of the game's fire is not a particle system but a billboard / strip object with a named texture, so
    // that is what drives the simulation: continuous classes emit while drawn, one-shot classes (explosion,
    // blood, splash, spell light) also leave a decal the first frame their object appears.
    if (particles || want_decals) {
        const unsigned source_cap = high ? 56u : 28u;
        unsigned sources = 0;
        auto effect = [&](uint64_t key, uint8_t cls, const float local_pos[3], float radius, const float tint_in[3], uint64_t replace_key) {
            const uint8_t base = cls & 15u;
            const bool acid = (cls & 16u) != 0;
            if (sources >= source_cap && !(want_decals && (base == kFxBlood || base == kFxSplash))) return;
            float world[3];
            to_world(local_pos, world);
            ++sources;
            const bool first = fxr.book.first_sight(key, fxr.frame);
            const float dt = fxr.dt;
            const uint32_t seed = fx_hash(static_cast<uint32_t>(key), static_cast<uint32_t>(key >> 32), fxr.frame);
            const float su = std::clamp(radius * 0.5f, 0.2f, 2.5f);              // world size of one flame puff
            const float grey[3] = {0.30f, 0.27f, 0.25f};
            const float cool[3] = {0.55f, 0.62f, 0.70f};
            float tint[3] = {1.0f, 0.52f, 0.14f};
            if (tint_in) {
                const float hi = std::max({tint_in[0], tint_in[1], tint_in[2], 0.05f});
                for (int k = 0; k < 3; ++k) tint[k] = std::clamp(tint_in[k] / hi, 0.1f, 1.0f);
            }
            auto rate = [&](uint64_t salt, float per_second) { return fxr.book.accumulate(key ^ salt, per_second * scale, dt, fxr.frame); };
            auto emit = [&](FxKind kind, uint32_t n, float spread_r, const float vel[3], float spread_v, const float* rgb, float heat, float size, float life, float opacity, uint32_t salt) {
                if (!particles || !n || (!full && !(base == kFxSmokeSrc && (cls & 32u)))) return;   // gpu_fx=0: chimney plumes only
                // a torch whose flat flame the GPU flame replaces keeps its emission when the frame's budget is spent: otherwise the
                // flat flame would be gone and nothing drawn in its place (busy scenes lost every later torch)
                const bool stands_in = kind == kFxFlame && replace_key && base == kFxTorch && high;
                n = std::min(n, budget > spent ? budget - spent : (stands_in ? 2u : 0u));
                if (!n) return;
                spent += n;
                fx_group(kind, world, spread_r, vel, spread_v, rgb, heat, size, life, opacity, n, seed ^ salt);
            };
            switch (base) {
            case kFxTorch: case kFxHazard: case kFxFireball: {
                // high: the volumetric flame stands in for the flat flame billboard of a torch or brazier (never for hazards)
                if (replace_key && base == kFxTorch && high && particles) {
                    // keep drawing the flat flame until the GPU flame has had 0.3 s to grow: a flame object that appears (a crater
                    // fire, a burning floor patch) used to show nothing for its first fraction of a second
                    const auto age = fxr.torch_age.try_emplace(replace_key, std::make_pair(fxr.now, fxr.frame)).first;
                    age->second.second = fxr.frame;
                    if (fxr.now - age->second.first >= 0.3f) fxr.replaced.insert(replace_key);
                }
                const float up[3] = {0, 0.4f * su, 0};
                const float strength = base == kFxFireball ? 1.4f : 1.0f;
                emit(kFxFlame, rate(0x11, (high ? 34.0f : 18.0f) * strength), 0.15f * su, up, 0.12f * su, tint, 1.0f, 0.75f * su, 0.62f, 0.95f, 1u);
                const float rise[3] = {0, 0.8f * su, 0};
                emit(kFxSmoke, rate(0x22, high ? 5.0f : 2.5f), 0.15f * su, rise, 0.15f * su, grey, 0.0f, 0.5f * su, 2.4f, 0.40f, 2u);
                if (high) { const float ve[3] = {0, 1.4f * su, 0}; emit(kFxEmber, rate(0x33, 3.5f), 0.1f * su, ve, 1.1f * su, tint, 1.0f, 0.06f * su, 1.1f, 1.0f, 3u); }
                break;
            }
            case kFxExplosion: {
                const float up[3] = {0, 1.2f * su, 0};
                emit(kFxFlame, rate(0x44, high ? 150.0f : 80.0f), 0.55f * su, up, 0.9f * su, tint, 1.0f, 0.85f * su, 0.7f, 1.0f, 4u);
                // The game's own explosion sprite is the fireball: the smoke must not bury it. The first version (50 puffs / s at 0.55
                // opacity, 0.9 su) stacked into an opaque tan ball in front of the whole fireball and the actors around it
                // (castle explosion at 69 s: effects_matrix.py, docs/effects_audit.md), so it is thinner, smaller and starts higher.
                const float smoke_up[3] = {0, 1.8f * su, 0};
                emit(kFxSmoke, rate(0x55, high ? 20.0f : 10.0f), 0.4f * su, smoke_up, 0.5f * su, grey, 0.0f, 0.7f * su, 2.6f, 0.28f, 5u);
                if (high) emit(kFxEmber, rate(0x66, 70.0f), 0.5f * su, up, 3.0f * su, tint, 1.0f, 0.08f * su, 1.2f, 1.0f, 6u);
                if (first && want_decals) {
                    const bool big = radius > 3.5f;
                    DecalDesc d = fx_decal(DecalKind::kScorch, world, std::clamp(radius * 0.85f, 1.0f, 5.0f), fxr.now, seed);
                    d.below = std::clamp(radius * 0.9f, 3.0f, 6.0f);
                    if (tint_in && tint[1] > tint[0] * 1.1f) { for (int k = 0; k < 3; ++k) d.rgb[k] = 0.12f + 0.08f * tint[k]; }   // green / blue fire leaves cold soot
                    fxr.decals.add(d, fxr.now);
                    if (big) {
                        DecalDesc c = fx_decal(DecalKind::kCrack, world, std::clamp(radius * 0.5f, 1.0f, 3.2f), fxr.now, seed ^ 0xA5u);
                        c.below = d.below;
                        fxr.decals.add(c, fxr.now);
                    }
                }
                break;
            }
            case kFxLava: {
                const float ve[3] = {0, 1.2f * su, 0};
                emit(kFxEmber, rate(0x77, high ? 2.5f : 1.2f), std::min(radius, 8.0f) * 0.5f, ve, 0.9f * su, tint, 1.0f, 0.06f * su, 1.6f, 1.0f, 7u);
                if (high) { const float rise[3] = {0, 0.7f * su, 0}; emit(kFxSmoke, rate(0x88, 0.8f), std::min(radius, 8.0f) * 0.5f, rise, 0.2f * su, grey, 0.0f, 0.9f * su, 3.0f, 0.30f, 8u); }
                break;
            }
            case kFxSmokeSrc: {
                if (replace_key && particles && (cls & 32u)) fxr.replaced.insert(replace_key);
                world[1] -= 0.35f * radius;                                  // the centre of a smoke column picture is mid-air: start at its foot
                const float rise[3] = {0, 1.0f * su, 0};
                // a chimney plume (the card it replaces) is denser and darker than the generic smoke source: a steady column of black puffs
                const bool plume = (cls & 32u) != 0;
                const float soot[3] = {0.14f, 0.13f, 0.12f};
                emit(kFxSmoke, rate(0x99, plume ? (high ? 16.0f : 11.0f) : (high ? 9.0f : 5.0f)), 0.3f * su, rise, 0.25f * su, acid ? cool : (plume ? soot : grey), 0.0f,
                     (plume ? 1.0f : 0.8f) * su, plume ? 3.6f : 3.2f, plume ? 0.62f : 0.45f, 9u);
                break;
            }
            case kFxMagic: {
                const float up[3] = {0, 0.6f * su, 0};
                if (high) emit(kFxWisp, rate(0xAA, 40.0f), 0.45f * su, up, 0.7f * su, tint, 1.0f, 0.45f * su, 0.8f, 0.9f, 10u);
                if (first && want_decals) {
                    if (acid) fxr.decals.add(fx_decal(DecalKind::kAcid, world, std::clamp(radius * 0.45f, 0.6f, 2.5f), fxr.now, seed), fxr.now);
                    else {
                        DecalDesc d = fx_decal(DecalKind::kRune, world, std::clamp(radius * 0.7f, 0.9f, 3.0f), fxr.now, seed);
                        for (int k = 0; k < 3; ++k) d.rgb[k] = tint[k];
                        d.above = 0.8f;
                        fxr.decals.add(d, fxr.now);
                    }
                }
                break;
            }
            case kFxBlood:
                if (first && want_decals) fxr.decals.add(fx_decal(DecalKind::kBlood, world, std::clamp(radius * 0.5f, 0.5f, 3.0f), fxr.now, seed), fxr.now);
                break;
            case kFxSplash:
                if (first && want_decals) fxr.decals.add(fx_decal(DecalKind::kWet, world, std::clamp(radius * 0.5f, 0.6f, 3.0f), fxr.now, seed), fxr.now);
                break;
            default: break;
            }
        };
        for (auto index : f.draw_order) {
            if (sources >= source_cap) break;
            const auto& o = f.objects[index];
            if (o.radius <= 0.0f || o.radius > 60.0f) continue;
            const Mesh* mesh = geo.get(ram, o);
            if (!mesh || mesh->tris.empty()) continue;
            const GpuMesh& gm = gpu_mesh(ram, *mesh);
            for (size_t b = 0; b < gm.batches.size(); ++b) {
                const Batch& batch = gm.batches[b];
                uint32_t tid = batch.tex;
                if (o.tex_override && tid != kNoTexture && (o.tex_sel < -1 ||
                    (o.tex_sel >= 0 && (tid & 0xffff) == static_cast<unsigned>(o.tex_sel)))) tid = o.tex_override;
                const uint8_t cls = fx_kind_of(ram, tid);
                if (fxr.debug_names && tsrc && tid != kNoTexture && fxr.named.insert(tid).second) {
                    const auto names = tsrc->texture_names(ram, tid >> 16);
                    if ((tid & 0xffff) < names.size())
                        std::fprintf(stderr, "fxname: %08x '%s' class %u luminous %d obj_radius %.2f\n", tid, names[tid & 0xffff].c_str(), cls, finish_for(ram, tid).second ? 1 : 0, o.radius);
                }
                if (!cls) continue;
                float local[3];
                mat_xform(o.model_view, batch.center, local);
                if (local[2] < 2.0f || local[2] > 140.0f) continue;
                const float sx = local[0] / local[2] * v.xscale + v.xcenter;
                if (sx < -120.0f || sx > 640.0f + 2.0f * wide_dx) continue;
                const Tex t = texture(ram, tid);
                const uint64_t key = (static_cast<uint64_t>(o.node) << 24) ^ (static_cast<uint64_t>(o.generation) << 8) ^ (b + 1) ^ (static_cast<uint64_t>(cls) << 56);
                // size of the effect: a flat flame / fire patch is a quad whose extent is not the object's bounding radius (a burning floor
                // patch of ~10 units had o.radius ~0.4: its GPU flame was a spark and the replaced patch looked gone)
                float extent = 0.0f;
                for (const MeshTri& tri : mesh->tris) {
                    if (tri.tex != batch.tex) continue;
                    for (uint32_t vi : {tri.i0, tri.i1, tri.i2}) {
                        if (static_cast<size_t>(vi) * 3 + 2 >= mesh->pos.size()) continue;
                        const float* q = &mesh->pos[static_cast<size_t>(vi) * 3];
                        extent = std::max(extent, std::sqrt((q[0] - batch.center[0]) * (q[0] - batch.center[0]) + (q[1] - batch.center[1]) * (q[1] - batch.center[1]) +
                                                            (q[2] - batch.center[2]) * (q[2] - batch.center[2])));
                    }
                }
                const float world_scale = std::sqrt(o.model_view[0] * o.model_view[0] + o.model_view[1] * o.model_view[1] + o.model_view[2] * o.model_view[2]);
                const float effect_radius = std::max(o.radius, extent * (world_scale > 1e-4f ? world_scale : 1.0f));
                effect(key, cls, local, effect_radius, t.valid ? t.emitter_rgb : nullptr, (static_cast<uint64_t>(o.node) << 8) | b);
                if (sources >= source_cap) break;
            }
        }
        for (const SpriteNode& sprite : f.sprites) {
            if (sources >= source_cap) break;
            if (!sprite.blit.address || sprite.view_pos[2] < 2.0f || sprite.view_pos[2] > 140.0f) continue;
            const uint8_t cls = fx_kind_of(ram, sprite.blit.tex);
            if (!cls) continue;
            const Tex t = texture(ram, sprite.blit.tex);
            const uint64_t key = (static_cast<uint64_t>(sprite.node) << 24) ^ (static_cast<uint64_t>(sprite.generation) << 8) ^ 0x51 ^ (static_cast<uint64_t>(cls) << 56);
            effect(key, cls, sprite.view_pos, std::max(sprite.size[0], sprite.size[1]) * 0.5f, t.valid ? t.emitter_rgb : nullptr, 0);
        }
    }

    // ---- GDL_SCENE_FX_TEST=1: one decal of every kind laid on the ground plane under fixed screen positions (visual
    // check of the decal shapes on recordings that carry no gore events; never active unless the variable is set)
    if (want_decals && fxr.test_decals && fxr.decals.size() < 4 && f.state.game_state == 0x400fu) {
        // ground under the party: the lowest root height of the objects within 9 units of the camera target
        float ground = f.camera.target[1] - 1.5f, lowest = 1.0e9f;
        for (const SceneObject& o : f.objects) {
            const float dx = o.world[9] - f.camera.target[0], dz = o.world[11] - f.camera.target[2];
            if (dx * dx + dz * dz < 81.0f && o.radius > 0.0f && o.radius < 12.0f) lowest = std::min(lowest, o.world[10]);
        }
        if (lowest < 1.0e8f) ground = lowest - 0.2f;
        if (const char* adjust = std::getenv("GDL_SCENE_FX_TEST_Y")) ground += static_cast<float>(std::atof(adjust));
        auto on_ground = [&](float u, float w, float out[3]) {
            // view ray through the screen point (u, w in 0..1), intersected with the plane y = ground
            const float dx = (u * game_w - (v.xcenter + wide_dx)) / v.xscale, dy = ((1.0f - w) * 384.0f - v.ycenter) / v.yscale;
            const float dir_view[3] = {dx, dy, 1.0f};
            float o[3] = {v.cam_matrix[9], v.cam_matrix[10], v.cam_matrix[11]}, d[3];
            for (int k = 0; k < 3; ++k) d[k] = v.cam_matrix[k] * dir_view[0] + v.cam_matrix[3 + k] * dir_view[1] + v.cam_matrix[6 + k] * dir_view[2];
            const float t = std::fabs(d[1]) > 1e-4f ? (ground - o[1]) / d[1] : -1.0f;
            if (t <= 0.0f) return false;
            for (int k = 0; k < 3; ++k) out[k] = o[k] + d[k] * t;
            return true;
        };
        struct Slot { DecalKind kind; float u, w, radius; };
        const Slot slots[] = {{DecalKind::kScorch, 0.42f, 0.34f, 2.4f}, {DecalKind::kBlood, 0.54f, 0.34f, 2.0f}, {DecalKind::kAcid, 0.66f, 0.34f, 1.8f},
                              {DecalKind::kCrack, 0.78f, 0.34f, 2.4f}, {DecalKind::kRune, 0.42f, 0.52f, 2.2f}, {DecalKind::kFrost, 0.54f, 0.52f, 2.0f},
                              {DecalKind::kWet, 0.66f, 0.52f, 1.8f}};
        for (unsigned rep = 0; rep < fxr.test_reps; ++rep)
        for (const Slot& sl : slots) {
            float p[3];
            const float du = (rep % 8) * 0.04f - 0.14f * (rep > 0 ? 1.0f : 0.0f), dw = (rep / 8) * 0.07f;
            if (!on_ground(std::clamp(sl.u + du, 0.05f, 0.95f), std::clamp(sl.w + dw, 0.05f, 0.95f), p)) continue;
            DecalDesc d = fx_decal(sl.kind, p, sl.radius * 1.7f, fxr.now, fx_hash(unsigned(sl.u * 100), unsigned(sl.w * 100), 5u + rep));
            d.life = 1.0e5f; d.fade_out = 1.0f; d.below = 14.0f; d.above = 3.0f; d.born = fxr.now - 5.0f;   // already faded in: a one-frame offline render shows them
            if (sl.kind == DecalKind::kScorch) d.glow = 1.2f;
            fxr.decals.add(d, fxr.now);
        }
        for (int i = 0; i < 6; ++i) {
            float p[3];
            if (!on_ground(0.80f + (i & 1 ? 0.012f : -0.012f), 0.46f + 0.035f * i, p)) continue;
            DecalDesc d = fx_decal(DecalKind::kFootprint, p, 0.9f, fxr.now, 90u + i);
            d.life = 1.0e5f; d.fade_out = 1.0f; d.below = 14.0f; d.above = 3.0f; d.born = fxr.now - 5.0f; d.yaw = 3.14159265f; d.flip = (i & 1) ? 1.0f : -1.0f; d.opacity = 0.9f - 0.1f * i;
            fxr.decals.add(d, fxr.now);
        }
    }

    // ---- elemental kills (Blood & Guts / death spectacle): real flames, embers and smoke over a burnt body, sparking
    // wisps over a lightning kill, a green vapour over an acid kill, a cold mist over a shattered frozen body
    if (full && particles && f.state.game_state == 0x400fu) for (const ElementalDeath& e : f.gore.elemental) {
        const float age = f.state.game_time - e.born;
        if (age < 0.0f || age >= kElementalDeathLife || spent >= budget) continue;
        const uint64_t key = (uint64_t(e.seed) << 8) ^ e.element;
        const float fade = 1.0f - age / kElementalDeathLife;
        const float su = std::clamp(e.height * 0.35f, 0.3f, 2.5f);
        auto emit = [&](FxKind kind, float per_second, uint64_t salt, float spread_r, const float vel[3], float spread_v,
                        const float rgb[3], float heat, float size, float life, float opacity) {
            uint32_t n = fxr.book.accumulate(key ^ salt, per_second * fade * scale, fxr.dt, fxr.frame);
            n = std::min(n, budget - spent);
            if (!n) return;
            spent += n;
            fx_group(kind, e.position, spread_r, vel, spread_v, rgb, heat, size, life, opacity, n, fx_hash(e.seed, static_cast<uint32_t>(salt), fxr.frame));
        };
        const float up[3] = {0.0f, 1.2f, 0.0f}, drift[3] = {0.0f, 0.5f, 0.0f}, sparks[3] = {0.0f, 2.2f, 0.0f};
        switch (e.element) {
        case 1: {
            const float hot[3] = {1.0f, 0.45f, 0.10f}, grey[3] = {0.22f, 0.20f, 0.19f};
            if (age < 1.2f) emit(kFxFlame, 18.0f, 1, su, up, 0.4f, hot, 1.0f, su * 0.8f, 0.7f, 0.9f);
            emit(kFxEmber, 30.0f, 2, su * 1.2f, sparks, 1.4f, hot, 1.0f, 0.05f, 1.1f, 1.0f);
            emit(kFxSmoke, 9.0f, 3, su, drift, 0.3f, grey, 0.0f, su * 1.1f, 2.2f, 0.55f);
            break;
        }
        case 2: if (age < 1.1f) {
            const float arc[3] = {0.62f, 0.72f, 1.0f}, grey[3] = {0.25f, 0.25f, 0.28f};
            emit(kFxWisp, 26.0f, 4, su * 1.3f, drift, 1.8f, arc, 1.0f, su * 0.35f, 0.25f, 0.95f);
            emit(kFxSmoke, 6.0f, 5, su, drift, 0.3f, grey, 0.0f, su, 1.8f, 0.45f);
            break;
        }
        case 3: break;   // no white cold mist over frozen kills (user, 2026-11-29: remove the white mist clouds totally)
        case 4: {
            const float vapour[3] = {0.45f, 0.85f, 0.25f};
            const float low[3] = {e.position[0], e.position[1] - e.height * 0.35f, e.position[2]};
            uint32_t n = fxr.book.accumulate(key ^ 7, 10.0f * fade * scale, fxr.dt, fxr.frame);
            n = std::min(n, budget - spent);
            if (n) { spent += n; fx_group(kFxSmoke, low, su * 1.4f, drift, 0.4f, vapour, 0.0f, su * 0.8f, 2.0f, 0.4f, n, fx_hash(e.seed, 7u, fxr.frame)); }
            break;
        }
        default: break;
        }
    }

    const auto t_sources = std::chrono::steady_clock::now();
    // ---- marks of the battle-marks enhancement become projected decals (the floor polygons are not drawn then)
    if (want_decals) {
        for (const GorePool& mark : f.gore.marks) {
            const uint64_t key = (uint64_t(mark.seed) << 32) ^ uint32_t(mark.center[0] * 32.0f) * 31u ^ uint32_t(mark.center[2] * 32.0f);
            if (!fxr.converted_marks.insert(key).second) continue;
            DecalKind kind = DecalKind::kScorch;
            switch (mark.material) {
            case GoreMaterial::kFlesh: kind = DecalKind::kBlood; break;
            case GoreMaterial::kIchor: case GoreMaterial::kAcid: kind = DecalKind::kAcid; break;
            case GoreMaterial::kStone: case GoreMaterial::kBone: case GoreMaterial::kWood: kind = DecalKind::kCrack; break;
            case GoreMaterial::kIce: kind = DecalKind::kFrost; break;
            case GoreMaterial::kEctoplasm: case GoreMaterial::kGlow: kind = DecalKind::kRune; break;
            default: break;
            }
            DecalDesc d = fx_decal(kind, mark.center, std::max(mark.radius_x, mark.radius_z) * 1.5f, fxr.now, mark.seed);
            d.yaw = mark.angle;
            d.opacity = std::clamp(mark.alpha * 1.1f, 0.4f, 0.95f);
            if (kind == DecalKind::kBlood || kind == DecalKind::kAcid) for (int k = 0; k < 3; ++k) d.rgb[k] = std::clamp(mark.colour[k] * 1.2f + 0.03f, 0.02f, 0.9f);
            fxr.decals.add(d, fxr.now);
        }
        if (fxr.converted_marks.size() > 4096) fxr.converted_marks.clear();
        // wet footprints of the four players
        for (unsigned player = 0; player < 4; ++player) {
            const uint32_t node = f.gore.actor_nodes[25 + player];
            if (!node) continue;
            const SceneObject* found = nullptr;
            for (const SceneObject& o : f.objects) if (o.node == node) { found = &o; break; }
            if (!found) continue;
            const float* w = found->world.data() + 9;
            float wet = fxr.decals.wetness_at(w[0], w[1], w[2], fxr.now);
            for (const GorePool& pool : f.gore.pools) {
                const float dx = w[0] - pool.center[0], dz = w[2] - pool.center[2];
                const float rx = pool.radius_x * 0.7f, rz = pool.radius_z * 0.7f;
                if (dx * dx / (rx * rx) + dz * dz / (rz * rz) < 1.0f && std::fabs(w[1] - pool.center[1]) < 1.5f)
                    wet = std::max(wet, std::min(1.0f, pool.alpha));
            }
            const FootprintOut step = fxr.feet.update(node, w[0], w[1], w[2], wet, fxr.now);
            if (step.emit) {
                const float pos[3] = {step.x, step.y, step.z};
                DecalDesc d = fx_decal(DecalKind::kFootprint, pos, 0.34f, fxr.now, fx_hash(node, fxr.frame));
                d.yaw = step.yaw; d.flip = step.flip; d.opacity = 0.8f * std::clamp(step.wet, 0.25f, 1.0f);
                fxr.decals.add(d, fxr.now);
            }
        }
    }

    // ---- the lights smoke and fire are lit by: the scene's own and the emitters' (the same set the ray-traced
    // lighting uses; the budget here is 16)
    gdl::rt::Params lights;
    lights.level = 3; lights.gi_level = 0;
    const auto t_lights0 = std::chrono::steady_clock::now();
    gather_dynamic_lights(ram, f, v, lights);
    if (fxr.debug && (fxr.frame % 12) == 0) {
        const auto t_end = std::chrono::steady_clock::now();
        auto ms = [](auto a, auto b) { return std::chrono::duration<double, std::milli>(b - a).count(); };
        std::fprintf(stderr, "fx: gather ms: psys %.3f sources %.3f marks %.3f lights %.3f\n", ms(t_start, t_psys), ms(t_psys, t_sources), ms(t_sources, t_lights0), ms(t_lights0, t_end));
    }
    fxr.light_count = std::min(lights.light_count, 16u);
    for (unsigned i = 0; i < fxr.light_count; ++i) {
        std::memcpy(fxr.lights[i * 2], lights.lights[i].position_range, 16);
        std::memcpy(fxr.lights[i * 2 + 1], lights.lights[i].color_intensity, 16);
    }
}

// Constants shared by both passes.
FxConstants fx_constants(const SceneFrame& f, const ViewState& v, float jx, float jy) const {
    FxConstants c;
    float rows[3][4];
    rows_from(v.view_matrix, rows);
    std::memcpy(c.vrow, rows, sizeof rows);
    c.vproj[0] = v.xscale; c.vproj[1] = v.yscale; c.vproj[2] = v.xcenter + wide_dx; c.vproj[3] = v.ycenter;
    c.scr[0] = game_w; c.scr[1] = 384.0f; c.scr[2] = v.near_z > 0 ? v.near_z : 1.0f; c.scr[3] = static_cast<float>(opt.msaa);
    c.tgt[0] = static_cast<float>(opt.width); c.tgt[1] = static_cast<float>(opt.height);
    c.tgt[2] = 1.0f / opt.width; c.tgt[3] = 1.0f / opt.height;
    c.tm[0] = 2.0f * jx / opt.width; c.tm[1] = -2.0f * jy / opt.height; c.tm[2] = f.state.game_time; c.tm[3] = fxr.dt;
    c.simp[0] = 0.35f; c.simp[1] = 0.0f; c.simp[2] = 0.15f; c.simp[3] = opt.gpu_fx >= 2 ? 1.35f : 1.1f;
    c.misc[0] = rt_frame && gbuf && material ? 1.0f : 0.0f;
    c.misc[2] = opt.gpu_fx >= 2 ? 0.22f : 0.16f;
    c.misc[3] = static_cast<float>(std::max(opt.gpu_fx, 1u));
    c.upv[0] = rows[0][1]; c.upv[1] = rows[1][1]; c.upv[2] = rows[2][1];
    c.upv[3] = f.gore.has_floor ? f.gore.floor_y : -1.0e9f;
    const float ambient = std::clamp(f.state.shade[1] / 255.0f, 0.14f, 0.55f);
    c.amb[0] = c.amb[1] = c.amb[2] = ambient; c.amb[3] = 1.0f;
    std::memcpy(c.lights, fxr.lights, sizeof c.lights);
    return c;
}

FxViews fx_views() const {
    FxViews w;
    w.depth = srv_gpu_const(kSrvDepth);
    w.gbuffer = srv_gpu_const(rt_frame && gbuf ? kSrvGbuf : kSrvWhite);
    w.material = srv_gpu_const(rt_frame && material ? kSrvMaterial : kSrvWhite);
    w.frame_cb = fx->cb_frame->GetGPUVirtualAddress();
    return w;
}
D3D12_GPU_DESCRIPTOR_HANDLE srv_gpu_const(unsigned i) const {
    auto h = srv_heap->GetGPUDescriptorHandleForHeapStart();
    h.ptr += static_cast<UINT64>(i) * srv_inc;
    return h;
}

// Back to the state the main pass expects after an effect pass.
void fx_restore_main(const D3D12_CPU_DESCRIPTOR_HANDLE* targets, const D3D12_CPU_DESCRIPTOR_HANDLE& dsv) {
    set_graphics_root_signature(root.get());
    cmd->SetGraphicsRootConstantBufferView(1, fx->cb_frame->GetGPUVirtualAddress());
    set_graphics_root_descriptor_table(4, kSrvDst);
    cmd->OMSetRenderTargets(n_targets, targets, FALSE, &dsv);
    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    D3D12_INDEX_BUFFER_VIEW ibv{ib_static->GetGPUVirtualAddress(), static_cast<UINT>(kStaticIb), DXGI_FORMAT_R32_UINT};
    cmd->IASetIndexBuffer(&ibv);
    bound_vb = -1;
}

// Projected decals: after the opaque scene (and the ray-traced lighting), before translucent draws.
void fx_decals(const SceneFrame& f, const ViewState& v, float jx, float jy,
               const D3D12_CPU_DESCRIPTOR_HANDLE* targets, const D3D12_CPU_DESCRIPTOR_HANDLE& dsv) {
    if (!fx_active() || !opt.decals || !fxr.gpu->has_decals() || f.objects.empty()) return;
    // visible decals, nearest first
    struct Item { float dist; const DecalDesc* d; };
    std::vector<Item> items;
    const float near_z = v.near_z > 0 ? v.near_z : 1.0f;
    float rows[3][4];
    rows_from(v.view_matrix, rows);
    const float fade_start = opt.decals >= 2 ? 70.0f : 45.0f, fade_end = opt.decals >= 2 ? 120.0f : 80.0f;
    for (const DecalDesc& d : fxr.decals.items()) {
        const float p[4] = {d.pos[0], d.pos[1] + 0.5f * (d.above - d.below), d.pos[2], 1.0f};
        float c[3];
        for (int k = 0; k < 3; ++k) c[k] = rows[k][0] * p[0] + rows[k][1] * p[1] + rows[k][2] * p[2] + rows[k][3];
        const float reach = d.radius * 1.5f + 1.0f;
        if (c[2] + reach < near_z) continue;
        const float dist = std::sqrt(c[0] * c[0] + c[1] * c[1] + c[2] * c[2]);
        if (dist > fade_end + reach) continue;
        const float zz = std::max(c[2], near_z);
        const float sx = c[0] / zz * v.xscale + v.xcenter + wide_dx;
        const float margin = reach / zz * v.xscale + 8.0f;
        if (sx < -margin || sx > game_w + margin) continue;
        items.push_back({dist, &d});
    }
    if (fxr.debug && (fxr.frame % 12) == 0)
        std::fprintf(stderr, "fx: decal pass: pool %zu visible %zu nearest %.1f\n", fxr.decals.size(), items.size(), items.empty() ? 0.0f : std::min_element(items.begin(), items.end(), [](const Item& x, const Item& y) { return x.dist < y.dist; })->dist);
    if (items.empty()) return;
    std::sort(items.begin(), items.end(), [](const Item& a, const Item& b) { return a.dist < b.dist; });
    const size_t limit = opt.decals >= 2 ? 128 : 48;
    if (items.size() > limit) items.resize(limit);
    fxr.decal_gpu.clear();
    for (const Item& it : items) {
        const DecalDesc& d = *it.d;
        const float env = decal_envelope(d, fxr.now) * decal_distance_fade(it.dist, fade_start, fade_end);
        if (env <= 0.002f) continue;
        FxDecalGpu g;
        const float half_y = 0.5f * (d.above + d.below);
        const float centre[4] = {d.pos[0], d.pos[1] + 0.5f * (d.above - d.below), d.pos[2], 1.0f};
        for (int k = 0; k < 3; ++k) g.c[k] = rows[k][0] * centre[0] + rows[k][1] * centre[1] + rows[k][2] * centre[2] + rows[k][3];
        g.c[3] = static_cast<float>(d.kind);
        const float cy = std::cos(d.yaw), sy = std::sin(d.yaw);
        const float wx[3] = {cy, 0, sy}, wy[3] = {0, 1, 0}, wz[3] = {-sy, 0, cy};
        for (int k = 0; k < 3; ++k) {
            g.ax[k] = rows[k][0] * wx[0] + rows[k][1] * wx[1] + rows[k][2] * wx[2];
            g.ay[k] = rows[k][0] * wy[0] + rows[k][1] * wy[1] + rows[k][2] * wy[2];
            g.az[k] = rows[k][0] * wz[0] + rows[k][1] * wz[1] + rows[k][2] * wz[2];
        }
        g.ax[3] = d.radius; g.ay[3] = half_y; g.az[3] = d.radius;
        std::copy_n(d.rgb, 3, g.col);
        g.col[3] = d.opacity * env;
        const float age = fxr.now - d.born;
        g.prm[0] = fx_unit(d.seed);
        g.prm[1] = d.kind == DecalKind::kRune ? std::clamp(age / std::max(d.life, 0.1f), 0.0f, 1.0f) : std::clamp(age / 8.0f, 0.0f, 1.0f);
        g.prm[2] = d.glow; g.prm[3] = d.wet;
        g.ext[0] = 1.0f; g.ext[1] = d.flip; g.ext[2] = 0.5f * (d.below - d.above);   // box centre up to the ground point
        fxr.decal_gpu.push_back(g);
    }
    if (fxr.decal_gpu.empty()) return;
    fxr.decals_drawn = static_cast<uint32_t>(fxr.decal_gpu.size());
    const FxConstants cb = fx_constants(f, v, jx, jy);
    FxViews views = fx_views();
    const D3D12_RESOURCE_STATES sr = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    const bool have_g = rt_frame && gbuf && material;
    std::vector<D3D12_RESOURCE_BARRIER> to_sr, to_rt;
    to_sr.push_back(transition(depth.get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, sr));
    to_rt.push_back(transition(depth.get(), sr, D3D12_RESOURCE_STATE_DEPTH_WRITE));
    if (have_g) {
        to_sr.push_back(transition(gbuf.get(), D3D12_RESOURCE_STATE_RENDER_TARGET, sr));
        to_sr.push_back(transition(material.get(), D3D12_RESOURCE_STATE_RENDER_TARGET, sr));
        to_rt.push_back(transition(gbuf.get(), sr, D3D12_RESOURCE_STATE_RENDER_TARGET));
        to_rt.push_back(transition(material.get(), sr, D3D12_RESOURCE_STATE_RENDER_TARGET));
    }
    const D3D12_CPU_DESCRIPTOR_HANDLE colour_rtv = rtv(0);
    cmd->OMSetRenderTargets(1, &colour_rtv, FALSE, nullptr);
    cmd->ResourceBarrier(static_cast<UINT>(to_sr.size()), to_sr.data());
    fxr.gpu->stamp(cmd.get(), 2);
    fxr.gpu->draw_decals(cmd.get(), ctx_index, cb, fxr.decal_gpu, views);
    fxr.gpu->stamp(cmd.get(), 3);
    cmd->ResourceBarrier(static_cast<UINT>(to_rt.size()), to_rt.data());
    fxr.ran[ctx_index] |= 2;
    stats.fx_decals = fxr.decals_drawn;
    fx_restore_main(targets, dsv);
}

// Particles: simulation step, then the soft, lit quads over the finished scene (before the 2D layer).
void fx_particles(const SceneFrame& f, const ViewState& v, float jx, float jy,
                  const D3D12_CPU_DESCRIPTOR_HANDLE* targets, const D3D12_CPU_DESCRIPTOR_HANDLE& dsv) {
    if (!fx_active() || !(opt.gpu_fx || fx_chimney()) || !fxr.gpu->has_particles()) return;
    const bool active = !fxr.groups.empty() || fxr.now < fxr.live_until;
    if (!fxr.groups.empty()) fxr.live_until = fxr.now + 4.5f;
    if (!active && !fxr.reset_pool) return;
    FxConstants cb = fx_constants(f, v, jx, jy);
    // order groups by their first index
    uint32_t total = 0;
    for (FxGroup& g : fxr.groups) { g.kcfs[2] = total; total += g.kcfs[1]; }
    const uint32_t pool = fxr.gpu->pool_size();
    if (total > pool) total = pool;
    fxr.gpu->stamp(cmd.get(), 0);
    fxr.gpu->simulate(cmd.get(), ctx_index, cb, fxr.groups, total, fxr.head, fxr.reset_pool);
    fxr.head = (fxr.head + total) % pool;
    stats.fx_groups = static_cast<uint32_t>(fxr.groups.size());
    stats.fx_spawned = fxr.spawned;
    const D3D12_RESOURCE_STATES sr = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    D3D12_RESOURCE_BARRIER b = transition(depth.get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, sr);
    const D3D12_CPU_DESCRIPTOR_HANDLE colour_rtv = rtv(0);
    cmd->OMSetRenderTargets(1, &colour_rtv, FALSE, nullptr);
    cmd->ResourceBarrier(1, &b);
    fxr.gpu->draw_particles(cmd.get(), ctx_index, fx_views());
    std::swap(b.Transition.StateBefore, b.Transition.StateAfter);
    cmd->ResourceBarrier(1, &b);
    fxr.gpu->stamp(cmd.get(), 1);
    fxr.ran[ctx_index] |= 1;
    fx_restore_main(targets, dsv);
}

// The effect quads again into the reactive mask of a temporal upscaler (the game's own particles are replayed there too):
// the simulated smoke and flames have no motion vectors of their own, so the upscaler must not trust history under them.
void fx_particle_mask(const D3D12_CPU_DESCRIPTOR_HANDLE& mask_rtv) {
    if (!fx_active() || !(fxr.ran[ctx_index] & 1u)) return;
    const D3D12_RESOURCE_STATES sr = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    D3D12_RESOURCE_BARRIER b = transition(depth.get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, sr);
    cmd->OMSetRenderTargets(1, &mask_rtv, FALSE, nullptr);
    cmd->ResourceBarrier(1, &b);
    fxr.gpu->draw_particle_mask(cmd.get(), ctx_index, fx_views());
    std::swap(b.Transition.StateBefore, b.Transition.StateAfter);
    cmd->ResourceBarrier(1, &b);
}

void fx_resolve_stamps() {
    if (!fx_active()) return;
    // a stage that did not run still writes its two stamps, so that the resolve never reads an unwritten query
    if (!(fxr.ran[ctx_index] & 1)) { fxr.gpu->stamp(cmd.get(), 0); fxr.gpu->stamp(cmd.get(), 1); }
    if (!(fxr.ran[ctx_index] & 2)) { fxr.gpu->stamp(cmd.get(), 2); fxr.gpu->stamp(cmd.get(), 3); }
    fxr.gpu->resolve(cmd.get(), ctx_index);
}
void fx_read_stamps() {
    if (!fx_active()) return;
    double p = 0, d = 0;
    fxr.gpu->read(queue.get(), ctx_index, p, d);
    stats.fx_ms = (fxr.ran[ctx_index] & 1) ? p : 0.0;
    stats.fx_decal_ms = (fxr.ran[ctx_index] & 2) ? d : 0.0;
}
