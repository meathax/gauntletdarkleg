// Member definitions of SceneRenderer::Impl: GPU smoke / fire simulation and projected decals.
// Included from scene_renderer.cpp after scene_emitters.inl. Types: gpu_fx.h, scene_fx_core.h.
// Everything here is gated by RenderOptions::gpu_fx / decals; with both 0 none of it runs and nothing is created.
// Inputs are only values of the SceneFrame (the game's own particle systems, lights, textures names, gore events);
// nothing is written to guest state and the game's particles are drawn exactly as before.

// Texture-name classes of effect surfaces (FxClass in gpu_fx.h; low 4 bits, bit 4: acid / cold variant, bit 5: big blast / plume).
// The names come from the sparse directories of the game's objects.rom packs; unknown names classify as 0 and are ignored.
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
    if (is("FIRE_HIT") || is("DTH_FIRE") || is("FIRE_POTION")) return kFxFireHit;
    // Big fire explosions: fire potion area blast (POT_FIRE_EFX on /weapons 0x81..0x8d; shields filtered below)
    // Note: EXPLBIG_ / EXPLDSML_ are HITDIEFFACE / HITCOLFFACE (plain hit/death puffs on wooden barrels, crates, skeletons, golems) — NOT explosions!
    // Note: GEN_DEST_FX (enemy spawner destruction) is intentionally excluded — big spawner explosion removed.
    if (name.starts_with("EXPLOSION") || is("POT_FIRE_EFX")) return kFxExplosion | 32;
    // Big acid / toxic explosions: green potion area blast (POT_ACID on /weapons 0x67..0x73; shield filtered below), green fireball blasts (FBALL_EXP_GRN)
    // Note: POT_ACID_FX is ACIDDIE (acid enemy death), GAS_AMULET is a /powerups pickup icon — NOT explosions!
    if (is("POT_ACID") || is("FBALL_EXP_GRN")) return kFxExplosion | 16 | 32;
    // Cold / arcane blue fire explosions
    if (is("CFLAMEBLUEXP") || is("FBALL_EXP_ARC")) return kFxExplosion | 16;
    // Standard explosions: Jester bombs / small blasts (EXPSMALLCF), fireballs (FBALL_EXP; /weapons 0x51 EXPLOSIONCF promoted to big below)
    if (name.starts_with("EXPSMALL") || name.starts_with("FBALL_EXP") || is("CFLAMEXP")) return kFxExplosion;
    if (is("FIREBALL") || is("CFLAMEBLUEBIG") || is("CHAR_FIRE_AXE") || is("FIRE_AMULET")) return kFxFireball;
    if (has("TORCH") || is("FLAME") || is("FIRE_BOWL") || is("FIRE") || is("FIREX") || is("FIRECUT") || name.starts_with("AMFIRE_") ||
        name.starts_with("FIRE_PART") || is("BOSSES_FIRE") || name.starts_with("H_FIREWOOD") || name.starts_with("FIRE_PORT_BK") ||
        is("WAR_TA3_FIRE") || is("TE3JESFIRE")) return kFxTorch;
    // Lit bombs & fuse sparks (Jester, Hyena, enemy bombers): real GPU flame & sparks at fuse while keeping bomb visible
    if (is("BOMB") || is("BOMB_SPARKS")) return kFxFuse;
    if (is("ICE_BOMB")) return kFxFuse | 16;
    if (is("PLAB_BOMB")) return kFxFuse | 32;
    // Held character magic orbs, icy head glows, and glowing energy whips (tight swirling wisps + sparks, no ground rune spam)
    if (has("HANDGLOW") || is("DRI_WHIP_GLOW")) return kFxHeldMagic;
    if (is("ICE1_HEADGLOW")) return kFxHeldMagic | 16;
    if (is("DTH_ACID") || is("ACID_STUN") || is("POT_ACID_FX") || is("CHAR_SPITBALL_ACID") || is("SPITBALL_ACID") || is("GREEN_SPIT")) return kFxMagic | 16;
    if (is("POT_LIGHT") || is("LIGHT_AMULET") || is("DTH_LIGHT") || is("WIZ_TA3_CIRC") || is("POTION_ARC") || is("ARC_AMULET")) return kFxMagic;
    return kFxNone;
}

uint8_t fx_kind_of(const GuestRam& ram, uint32_t tid) {
    return tex_traits(ram, tid).fx_kind;
}

void fx_init() {
    fxr.debug = std::getenv("GDL_SCENE_FX_DEBUG") != nullptr;
    fxr.debug_names = std::getenv("GDL_SCENE_FX_NAMES") != nullptr;
    fxr.test_decals = std::getenv("GDL_SCENE_FX_TEST") != nullptr;
    if (fxr.test_decals) fxr.test_reps = static_cast<unsigned>(std::clamp(std::atoi(std::getenv("GDL_SCENE_FX_TEST")), 1, 64));
    if (const char* step = std::getenv("GDL_SCENE_FX_TEST_DT")) fxr.test_dt = std::clamp(static_cast<float>(std::atof(step)), 0.0f, 0.05f);
    if (const char* boost = std::getenv("GDL_SCENE_FX_BOOST")) fxr.boost = std::clamp(static_cast<float>(std::atof(boost)), 0.0f, 100.0f);
    if (opt.exact565 || (!opt.gpu_fx && !opt.decals && !fx_chimney() && weather_level <= 0)) return;
    try {
        const auto t0 = std::chrono::steady_clock::now();
        // Chimney plumes alone only need a small pool. Weather can use the full pool independently.
        const unsigned pool = (opt.gpu_fx >= 2 || weather_level >= 2) ? 24576u : (opt.gpu_fx >= 1 || weather_level >= 1) ? 12288u : 2048u;
        fxr.gpu = std::make_unique<GpuFx>(device.get(), opt.msaa, pool, opt.gpu_fx > 0 || fx_chimney() || weather_level > 0, opt.decals > 0, opt.shader_cache_dir);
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
    fxr.last_weather = cur_weather.kind;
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
    case DecalKind::kBlood:     d.life = kGoreBloodLife; d.fade_out = kGoreBloodFade; d.rgb[0] = 0.36f; d.rgb[1] = 0.04f; d.rgb[2] = 0.04f; d.opacity = 0.86f; d.wet = 1.0f; break;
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
    // (via int32: a negative world coordinate converted straight to uint32 is undefined; the value is the same on x64)
    const uint32_t seed = fx_hash(static_cast<uint32_t>(static_cast<int32_t>(e.centre[0] * 64.0f)), static_cast<uint32_t>(static_cast<int32_t>(e.centre[2] * 64.0f)), fxr.frame);
    float p[3] = {e.centre[0], e.centre[1], e.centre[2]};
    auto add = [&](DecalKind k, float radius) { fxr.decals.add(fx_decal(k, p, radius, now, seed), now); };
    switch (e.element) {
    case ParticleElement::kFire:
        if (e.count >= 3 || e.size >= 1.0f) add(DecalKind::kScorch, std::clamp(e.size * 0.75f + 0.12f * e.count, 0.45f, 1.6f));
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
    const unsigned budget = static_cast<unsigned>((high ? 960u : 320u) * scale);
    const unsigned blast_reserve = static_cast<unsigned>((high ? 320u : 128u) * scale);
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
            const float sz = std::clamp(q.size / std::max(v.xscale, 1.0f), 0.05f, 1.15f);
            const unsigned multi = high ? 2u : 1u;
            switch (profile.element) {
            case ParticleElement::kFire: {
                if (spent + 1 > budget) break;
                ++spent;
                const float hot[3] = {std::max(rgb[0], 0.9f), std::max(rgb[1], 0.45f), std::max(rgb[2], 0.1f)};
                fx_group(kFxFlame, q.pos, sz * 0.28f, vel, 0.22f, hot, 1.0f, sz * 0.52f, 0.40f + 0.22f * profile.energy, 0.68f, 1, seed);
                // no smoke puffs from flames: lit by the flame's own light they read as a bright white cloud (user, 2026-12-02)
                break;
            }
            case ParticleElement::kSmoke: {
                if (spent + 1 > budget) break;
                ++spent;
                const float tone = std::clamp((rgb[0] + rgb[1] + rgb[2]) * 0.33f, 0.18f, 0.6f);
                const float grey[3] = {tone * 0.8f, tone * 0.78f, tone * 0.75f};
                fx_group(kFxSmoke, q.pos, sz * 0.30f, vel, 0.2f, grey, 0.0f, sz * 0.65f, 1.4f + 0.4f * profile.energy, 0.36f, 1, seed);
                break;
            }
            case ParticleElement::kSpark: {
                if (spent + multi > budget) break;
                spent += multi;
                const float hot[3] = {std::max(rgb[0], 0.95f), std::max(rgb[1], 0.6f), std::max(rgb[2], 0.2f)};
                fx_group(kFxEmber, q.pos, 0.06f, vel, 1.4f, hot, 1.0f, 0.036f + 0.015f * sz, 0.40f + 0.35f * profile.energy, 0.88f, multi, seed);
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
                fx_group(kFxWisp, q.pos, sz * 0.25f, vel, 0.45f, tint, 1.0f, sz * 0.38f, 0.55f, 0.68f, 1, seed);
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
        const unsigned source_cap = high ? 80u : 44u;
        unsigned sources = 0;
        auto effect = [&](uint64_t key, uint8_t cls, const float local_pos[3], float radius, const float tint_in[3], uint64_t replace_key, int wizard_palette = -1, bool fitted = false) {
            const uint8_t base = cls & 15u;
            const bool acid = (cls & 16u) != 0;
            const bool big_cls = (cls & 32u) != 0;
            if (sources >= source_cap && base != kFxExplosion && !(want_decals && (base == kFxBlood || base == kFxSplash))) return;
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
                // The fitted core moves with the grip. Only shed tiny, short
                // lived particles or a quick turn leaves duplicate light orbs.
                if(fitted){
                    const bool spark=kind==kFxEmber||kind==kFxMote;
                    life=std::min(life,spark?.21f:.105f);
                    size*=spark?.87f:.56f;
                    opacity*=spark?.84f:.49f;
                }
                // a torch whose flat flame the GPU flame replaces keeps its emission when the frame's budget is spent;
                // explosions also get a dedicated reserve so they always detonate at full spectacle in busy rooms
                const bool stands_in = kind == kFxFlame && replace_key && base == kFxTorch && high;
                const unsigned eff_budget = base == kFxExplosion ? budget + blast_reserve : budget;
                n = std::min(n, eff_budget > spent ? eff_budget - spent : (stands_in ? 2u : 0u));
                if (!n) return;
                spent += n;
                fx_group(kind, world, spread_r, vel, spread_v, rgb, heat, size, life, opacity, n, seed ^ salt);
            };
            switch (base) {
            case kFxTorch: case kFxHazard: {
                // high: the volumetric flame stands in for the flat flame billboard of a torch or brazier (never for hazards)
                if (replace_key && base == kFxTorch && high && particles) {
                    // keep drawing the flat flame until the GPU flame has had 0.3 s to grow: a flame object that appears (a crater
                    // fire, a burning floor patch) used to show nothing for its first fraction of a second
                    const auto age = fxr.torch_age.try_emplace(replace_key, std::make_pair(fxr.now, fxr.frame)).first;
                    age->second.second = fxr.frame;
                    if (fxr.now - age->second.first >= 0.3f) fxr.replaced.insert(replace_key);
                }
                const float tsu = std::clamp(radius * 0.48f, 0.22f, 1.50f);
                const float up[3] = {0, 0.48f * tsu, 0};
                emit(kFxFlame, rate(0x11, high ? 28.0f : 16.0f), 0.16f * tsu, up, 0.15f * tsu, tint, 1.04f, 0.68f * tsu, 0.58f, 0.88f, 1u);
                // no smoke from torches / flame jets / fireballs: lit by the flame's own point light the puffs blew out into a
                // bright white cloud over every flame emitter (Valley flame traps, user 2026-12-02: remove it)
                if (high) { const float ve[3] = {0, 1.45f * tsu, 0}; emit(kFxEmber, rate(0x33, 5.5f), 0.12f * tsu, ve, 1.15f * tsu, tint, 1.0f, 0.052f * tsu, 1.05f, 0.94f, 3u); }
                // living air: subtle moths fluttering around outdoor/hall torches (and fireflies in forest/swamp)
                if (full && base == kFxTorch) {
                    const int rlm = sky_realm_of(ram, f);
                    const bool moth_realm = (rlm == 1 || rlm == 4 || rlm == 5 || rlm == 7 || rlm <= 0);
                    if (moth_realm) {
                        const bool firefly = (rlm == 4);
                        const float mcol[3] = {firefly ? 0.65f : 0.78f, firefly ? 1.0f : 0.64f, firefly ? 0.28f : 0.44f};
                        const float mv[3] = {0.0f, 0.25f * tsu, 0.0f};
                        emit(kFxMoth, rate(0x77, high ? 1.4f : 0.8f), 1.4f * tsu + 0.5f, mv, 0.65f, mcol, firefly ? 1.0f : 0.0f, firefly ? 0.11f : 0.14f, 3.2f, firefly ? 0.85f : 0.68f, 7u);
                    }
                }
                break;
            }
            case kFxFireball: {
                const float fsu = std::clamp(radius * 0.36f, 0.20f, 0.92f);
                const float up[3] = {0, 0.40f * fsu, 0};
                emit(kFxFlame, rate(0x11, high ? 22.0f : 12.0f), 0.16f * fsu, up, 0.18f * fsu, tint, 1.15f, 0.56f * fsu, 0.38f, 0.82f, 1u);
                if (high) { const float ve[3] = {0, 1.2f * fsu, 0}; emit(kFxEmber, rate(0x33, 8.5f), 0.14f * fsu, ve, 1.1f * fsu, tint, 1.0f, 0.048f * fsu, 0.72f, 0.92f, 3u); }
                break;
            }
            case kFxFireHit: {
                // Fire amulet hits and enemy fire deaths (FIRE_HIT, DTH_FIRE): snappy ignition burst + micro-shockwave + sparks
                if (first) {
                    const float hsu = std::clamp(radius * 0.32f, 0.24f, 0.85f);
                    const float zero[3] = {0, 0, 0};
                    const float up[3] = {0, 0.9f * hsu, 0};
                    const float ve[3] = {0, 1.8f * hsu, 0};
                    emit(kFxFlash, 1u, 0.0f, zero, 0.0f, tint, 1.15f, 1.35f * hsu, 0.16f, 0.85f, 11u);
                    emit(kFxFlame, high ? 12u : 6u, 0.28f * hsu, up, 0.75f * hsu, tint, 1.45f, 0.56f * hsu, 0.42f, 0.82f, 4u);
                    emit(kFxEmber, high ? 20u : 10u, 0.30f * hsu, ve, 2.2f * hsu, tint, 1.0f, 0.048f * hsu, 0.72f, 0.94f, 6u);
                    if (want_decals) {
                        DecalDesc d = fx_decal(DecalKind::kScorch, world, std::clamp(radius * 0.45f, 0.55f, 1.40f), fxr.now, seed);
                        d.below = std::clamp(radius * 0.7f, 2.2f, 4.0f);
                        fxr.decals.add(d, fxr.now);
                    }
                }
                break;
            }
            case kFxExplosion: {
                // Deep-pass cinematic explosions: red barrels (big fire), green barrels (big toxic acid),
                // cold/arcane blue blasts, fireballs, generator blasts, and potion explosions!
                const bool is_green_acid = acid && big_cls;
                const bool is_cold_blue = acid && !big_cls;
                const bool big = big_cls || radius > 4.5f;
                const float esu = std::clamp(radius * (big ? 0.34f : 0.28f), big ? 0.58f : 0.30f, big ? 1.75f : 1.15f);
                float blast_rgb[3] = {tint[0], tint[1], tint[2]};
                float flash_rgb[3] = {1.0f, 0.82f, 0.42f};
                if (is_green_acid) {
                    blast_rgb[0] = 0.28f; blast_rgb[1] = 1.00f; blast_rgb[2] = 0.16f;
                    flash_rgb[0] = 0.58f; flash_rgb[1] = 1.00f; flash_rgb[2] = 0.34f;
                } else if (is_cold_blue) {
                    blast_rgb[0] = 0.28f; blast_rgb[1] = 0.78f; blast_rgb[2] = 1.00f;
                    flash_rgb[0] = 0.65f; flash_rgb[1] = 0.92f; flash_rgb[2] = 1.00f;
                } else {
                    // rich fiery red-orange-gold palette
                    blast_rgb[0] = 1.00f; blast_rgb[1] = std::clamp(tint[1], 0.38f, 0.62f); blast_rgb[2] = std::min(tint[2], 0.14f);
                }
                const float zero[3] = {0, 0, 0};
                const float up[3] = {0, (big ? 1.55f : 1.10f) * esu, 0};
                const float smoke_up[3] = {0, (big ? 1.85f : 1.35f) * esu, 0};
                const float spark_up[3] = {0, (big ? 2.80f : 1.90f) * esu, 0};
                if (first) {
                    // 1. Detonation core flash starburst
                    emit(kFxFlash, big ? 2u : 1u, 0.08f * esu, zero, 0.0f, flash_rgb, big ? 1.25f : 1.08f, (big ? 1.95f : 1.35f) * esu, big ? 0.19f : 0.15f, big ? 0.72f : 0.80f, 11u);
                    // 2. Ground-hugging expanding shockwave ring(s) sweeping across the dungeon floor
                    const float floor_pos[3] = {world[0], f.gore.has_floor ? std::min(world[1], f.gore.floor_y + 0.35f) : (world[1] - 0.35f * esu), world[2]};
                    if (particles && full) {
                        const uint32_t sn = big ? 2u : 1u;
                        fx_group(kFxShock, floor_pos, 0.05f, zero, 0.0f, flash_rgb, big ? 1.15f : 1.02f, (big ? 1.90f : 1.25f) * esu, big ? 0.38f : 0.30f, big ? 0.68f : 0.76f, 1u, seed ^ 12u);
                        if (sn > 1u)
                            fx_group(kFxShock, floor_pos, 0.08f, zero, 0.0f, blast_rgb, 0.95f, 2.45f * esu, 0.52f, 0.54f, 1u, seed ^ 13u);
                        spent += sn;
                    }
                    // 3. Superheated fireball eruption
                    emit(kFxFlame, big ? (high ? 22u : 12u) : (high ? 13u : 8u), (big ? 0.65f : 0.46f) * esu, up, (big ? 1.80f : 1.15f) * esu,
                         blast_rgb, big ? 1.50f : 1.35f, (big ? 0.86f : 0.65f) * esu, big ? 0.58f : 0.44f, big ? 0.74f : 0.80f, 14u);
                    // 4. Pyroclastic fire-lit dark smoke column (glows hot inside, rolls into dark soot)
                    emit(kFxSmoke, big ? (high ? 10u : 5u) : (high ? 6u : 3u), (big ? 0.68f : 0.42f) * esu, smoke_up, (big ? 1.10f : 0.68f) * esu,
                         blast_rgb, big ? 0.98f : 0.80f, (big ? 0.82f : 0.58f) * esu, big ? 1.70f : 1.35f, big ? 0.30f : 0.25f, 15u);
                    // 5. High-velocity radial shower of incandescent sparks & bouncing embers
                    emit(kFxEmber, big ? (high ? 28u : 14u) : (high ? 16u : 9u), (big ? 0.52f : 0.38f) * esu, spark_up, (big ? 4.20f : 2.80f) * esu,
                         blast_rgb, 1.18f, (big ? 0.072f : 0.056f) * esu, big ? 1.05f : 0.82f, big ? 0.82f : 0.88f, 16u);
                    if (is_green_acid && high) {
                        // Extra toxic mist wisps bursting out of green barrels
                        emit(kFxWisp, 7u, 0.72f * esu, up, 1.45f * esu, blast_rgb, 0.95f, 0.54f * esu, 0.85f, 0.52f, 17u);
                    }
                }
                // Continuous aftermath while the explosion / acid pool remains active
                if (is_green_acid) {
                    // Bubbling toxic green fumes & popping acid droplets over the shattered green barrel pool
                    const float fume_up[3] = {0, 0.72f * esu, 0};
                    emit(kFxSmoke, rate(0x55, high ? 5.5f : 3.0f), 0.72f * esu, fume_up, 0.38f * esu, blast_rgb, 0.32f, 0.56f * esu, 1.45f, 0.20f, 5u);
                    if (high) {
                        emit(kFxWisp, rate(0x44, 6.0f), 0.80f * esu, fume_up, 0.45f * esu, blast_rgb, 0.85f, 0.38f * esu, 0.68f, 0.45f, 4u);
                        emit(kFxEmber, rate(0x66, 6.0f), 0.72f * esu, up, 1.05f * esu, blast_rgb, 0.92f, 0.048f * esu, 0.62f, 0.72f, 6u);
                    }
                } else {
                    emit(kFxFlame, rate(0x44, big ? (high ? 14.0f : 8.0f) : (high ? 11.0f : 6.0f)), 0.44f * esu, up, 0.90f * esu, blast_rgb, big ? 1.15f : 1.20f, 0.60f * esu, 0.42f, big ? 0.68f : 0.74f, 4u);
                    emit(kFxSmoke, rate(0x55, big ? (high ? 5.5f : 3.0f) : (high ? 4.0f : 2.2f)), 0.44f * esu, smoke_up, 0.52f * esu, blast_rgb, big ? 0.46f : 0.52f, 0.60f * esu, 1.45f, big ? 0.22f : 0.24f, 5u);
                    if (high) emit(kFxEmber, rate(0x66, big ? 14.0f : 10.0f), 0.44f * esu, spark_up, 2.2f * esu, blast_rgb, 1.02f, 0.056f * esu, 0.85f, big ? 0.78f : 0.85f, 6u);
                }
                if (first && want_decals) {
                    if (is_green_acid) {
                        DecalDesc a = fx_decal(DecalKind::kAcid, world, std::clamp(radius * 0.72f, 1.5f, 4.0f), fxr.now, seed);
                        a.below = std::clamp(radius * 0.9f, 2.8f, 5.5f);
                        a.glow = 1.00f;
                        fxr.decals.add(a, fxr.now);
                        DecalDesc c = fx_decal(DecalKind::kCrack, world, std::clamp(radius * 0.45f, 1.0f, 2.6f), fxr.now, seed ^ 0xA5u);
                        c.below = a.below;
                        fxr.decals.add(c, fxr.now);
                    } else if (is_cold_blue) {
                        DecalDesc fr = fx_decal(DecalKind::kFrost, world, std::clamp(radius * 0.65f, 1.2f, 3.4f), fxr.now, seed);
                        fr.below = std::clamp(radius * 0.8f, 2.6f, 5.0f);
                        fxr.decals.add(fr, fxr.now);
                    } else {
                        DecalDesc d = fx_decal(DecalKind::kScorch, world, std::clamp(radius * (big ? 0.74f : 0.60f), big ? 1.3f : 0.85f, big ? 3.8f : 2.8f), fxr.now, seed);
                        d.below = std::clamp(radius * 0.9f, 2.8f, 5.5f);
                        d.glow = big ? 1.20f : 1.05f;
                        fxr.decals.add(d, fxr.now);
                        if (big) {
                            DecalDesc c = fx_decal(DecalKind::kCrack, world, std::clamp(radius * 0.52f, 1.1f, 3.1f), fxr.now, seed ^ 0xA5u);
                            c.below = d.below;
                            fxr.decals.add(c, fxr.now);
                        }
                    }
                }
                break;
            }
            case kFxLava: {
                const float ve[3] = {0, 1.2f * su, 0};
                emit(kFxEmber, rate(0x77, high ? 2.5f : 1.2f), std::min(radius, 8.0f) * 0.5f, ve, 0.9f * su, tint, 1.0f, 0.06f * su, 1.6f, 1.0f, 7u);
                break;
            }
            case kFxSmokeSrc: {
                // fog sources pass (GDL_SCENE_FOG_SOURCES bits 1 / 128): where the living fog draws this card as a lit volumetric
                // plume (it did last frame: FogSmoke::covers), the flat card and its particles give way to it (no double smoke).
                // A card the fog has no slot for (far from the heroes) keeps the card and the particle plume as before.
                if (living_fog_frame(f) && fog_smoke.covers(world, f.state.game_time)) {
                    if (replace_key) fxr.replaced.insert(replace_key);
                    break;
                }
                if (replace_key && particles && (cls & 32u)) fxr.replaced.insert(replace_key);
                world[1] -= 0.35f * radius;                                  // the centre of a smoke column picture is mid-air: start at its foot
                const float rise[3] = {0, 1.0f * su, 0};
                // a chimney plume (the card it replaces) is denser and darker than the generic smoke source: a steady column of black puffs
                const bool plume = (cls & 32u) != 0;
                const float soot[3] = {0.14f, 0.13f, 0.12f};
                const float green[3] = {0.15f, 0.24f, 0.11f};                // fog sources pass: GREENSMOKE is green smoke, not the blue-grey of cold mist
                emit(kFxSmoke, rate(0x99, plume ? (high ? 16.0f : 11.0f) : (high ? 9.0f : 5.0f)), 0.3f * su, rise, 0.25f * su, acid ? (plume ? green : cool) : (plume ? soot : grey), 0.0f,
                     (plume ? 1.0f : 0.8f) * su, plume ? 3.6f : 3.2f, plume ? 0.62f : 0.45f, 9u);
                break;
            }
            case kFxMagic: {
                const float msu = std::clamp(radius * 0.35f, 0.20f, 1.0f);
                const float up[3] = {0, 0.5f * msu, 0};
                if (high) emit(kFxWisp, rate(0xAA, 18.0f), 0.38f * msu, up, 0.55f * msu, tint, 1.0f, 0.34f * msu, 0.55f, 0.68f, 10u);
                if (first && want_decals) {
                    if (acid) fxr.decals.add(fx_decal(DecalKind::kAcid, world, std::clamp(radius * 0.40f, 0.55f, 1.8f), fxr.now, seed), fxr.now);
                    else {
                        DecalDesc d = fx_decal(DecalKind::kRune, world, std::clamp(radius * 0.55f, 0.75f, 2.2f), fxr.now, seed);
                        for (int k = 0; k < 3; ++k) d.rgb[k] = tint[k];
                        d.above = 0.8f;
                        fxr.decals.add(d, fxr.now);
                    }
                }
                break;
            }
            case kFxFuse: {
                // Lit bomb fuse (Jester, Hyena, enemy bombers): real flickering flame + sputtering sparks while keeping the bomb mesh visible
                const float fsu = std::clamp(radius * 0.45f, 0.24f, 0.85f);
                const float up[3] = {0, 0.75f * fsu, 0};
                const float ve[3] = {0, 1.85f * fsu, 0};
                if (acid) {
                    const float icy[3] = {0.42f, 0.88f, 1.00f};
                    emit(kFxWisp, rate(0x11, high ? 20.0f : 11.0f), 0.14f * fsu, up, 0.30f * fsu, icy, 1.05f, 0.36f * fsu, 0.38f, 0.82f, 1u);
                    emit(kFxEmber, rate(0x33, high ? 12.0f : 6.0f), 0.12f * fsu, ve, 1.25f * fsu, icy, 1.0f, 0.036f * fsu, 0.52f, 0.92f, 3u);
                } else if (big_cls) {
                    const float tox[3] = {0.28f, 1.00f, 0.18f};
                    emit(kFxWisp, rate(0x11, high ? 20.0f : 11.0f), 0.16f * fsu, up, 0.32f * fsu, tox, 1.00f, 0.38f * fsu, 0.42f, 0.78f, 1u);
                    emit(kFxEmber, rate(0x33, high ? 12.0f : 6.0f), 0.14f * fsu, ve, 1.15f * fsu, tox, 1.0f, 0.038f * fsu, 0.50f, 0.90f, 3u);
                } else {
                    const float fire_rgb[3] = {1.00f, 0.56f, 0.14f};
                    emit(kFxFlame, rate(0x11, high ? 24.0f : 14.0f), 0.10f * fsu, up, 0.18f * fsu, fire_rgb, 1.22f, 0.44f * fsu, 0.28f, 0.90f, 1u);
                    emit(kFxEmber, rate(0x33, high ? 16.0f : 8.0f), 0.08f * fsu, ve, 1.55f * fsu, fire_rgb, 1.15f, 0.036f * fsu, 0.48f, 0.96f, 3u);
                }
                break;
            }
            case kFxHeldMagic: {
                // Held magic orbs (Wizard/Jackal/Sumner CFGLOW), crystal wands/staves (Sorceress/Medusa/Jackal/Wizard), Ice head glows, Drider whip
                const float msu = std::clamp(radius * 0.45f, 0.22f, 0.90f);
                if (wizard_palette >= 0) {
                    // A small luminous centre stays on CFGLOW. Short-lived
                    // traces peel off in world space as the wrist moves.
                    const float s = std::min(msu, .54f);
                    const float t = fxr.now;
                    const float phase = 2.13f * wizard_palette;
                    const float zero[3] = {};
                    float core[3];
                    for (int k=0;k<3;++k) core[k] = .57f + .43f*tint[k];
                    emit(kFxWisp, rate(0xA1, high ? 32.f : 19.f), .054f*s, zero, .15f*s,
                         tint, 1.1f, .34f*s, .17f, .72f, 21u);
                    // Split the orbit into two independently timed emitters.
                    // Both pass through the normal quality and particle budgets.
                    constexpr float speed[] = {5.7f, -8.4f, 4.2f, 3.3f};
                    for (unsigned arm=0;arm<2;++arm) {
                        const float a = t*speed[wizard_palette] + phase + arm*3.14159265f;
                        const float x = std::cos(a), z = std::sin(a);
                        const float wave = std::sin(2.f*a + 2.3f*arm);
                        const float arc = (.31f + .054f*wave)*s;
                        world[0] += arc*x;
                        world[1] += arc*.56f*wave;
                        world[2] += arc*z;
                        const float drift[3] = {-z*.62f*s, (.43f+.21f*wave)*s, x*.62f*s};
                        const float rise[3] = {x*.26f*s, (1.47f+.36f*wave)*s, z*.26f*s};
                        const auto count = rate(0xB0+arm, high ? 28.f : 14.f);
                        switch (wizard_palette) {
                        case 0: // gold sparks tracing two inclined rings
                            emit(kFxEmber,count,.019f*s,drift,.12f*s,core,1.1f,.037f*s,.32f,.96f,23u+arm);
                            break;
                        case 1: // short electrical discharges
                            emit(kFxTeleportArc,count,.064f*s,drift,.61f*s,core,1.06f,.145f*s,.16f,.79f,23u+arm);
                            break;
                        case 2: // a licking flame and an ascending ember stream
                            emit(arm ? kFxEmber : kFxFlame,count,.095f*s,rise,.42f*s,
                                 arm ? core : tint,1.1f,(arm ? .039f : .29f)*s,arm ? .46f : .26f,.85f,23u+arm);
                            break;
                        case 3: // drifting green veils threaded with luminous seeds
                            emit(arm ? kFxMote : kFxGhostWisp,count,.054f*s,arm ? rise : drift,.23f*s,
                                 arm ? core : tint,1.f,(arm ? .075f : .215f)*s,.44f,.74f,23u+arm);
                            break;
                        }
                        to_world(local_pos, world);
                    }
                    break;
                }
                const float up[3] = {0, 0.42f * msu, 0};
                const float ve[3] = {0, 0.85f * msu, 0};
                const float icy[3] = {0.42f, 0.88f, 1.00f};
                const float* col = acid ? icy : tint;
                emit(kFxWisp, rate(0xAA, high ? 22.0f : 12.0f), 0.22f * msu, up, 0.44f * msu, col, 1.05f, 0.28f * msu, 0.42f, 0.78f, 10u);
                emit(kFxEmber, rate(0xBB, high ? 10.0f : 5.0f), 0.26f * msu, ve, 0.65f * msu, col, 1.05f, 0.032f * msu, 0.62f, 0.92f, 11u);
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
        HeroHeldItem held_items[12];
        const size_t held_count = collect_hero_held_items(ram, held_items);
        for (auto index : f.draw_order) {
            if (sources >= source_cap) break;
            const auto& o = f.objects[index];
            if (o.radius <= 0.0f || o.radius > 60.0f) continue;
            const Mesh* mesh = geo.get(ram, o);
            if (!mesh || mesh->tris.empty()) continue;
            const GpuMesh& gm = gpu_mesh(ram, *mesh);
            // Hero held effects at exact orb / crystal staff tip / bomb fuse position
            bool hero_held_handled = false;
            for (size_t hi = 0; hi < held_count; ++hi) {
                if (held_items[hi].node != o.node) continue;
                if(heroes[held_items[hi].player_idx].ready&&(!opt.particles||spfx.reduced_motion)){
                    hero_held_handled=true;
                    break;
                }
                float local[3], span = 0.8f, hrgb[3];
                if(!hero_held_source(ram,o,*mesh,held_items[hi],v,local,span,hrgb))break;
                if (local[2] >= 1.5f && local[2] <= 140.0f) {
                    const float sx = local[0] / local[2] * v.xscale + v.xcenter;
                    if (sx >= -120.0f && sx <= 640.0f + 2.0f * wide_dx) {
                        const uint8_t hcls = held_items[hi].kind == kHeldBombFuse ? kFxFuse : kFxHeldMagic;
                        const uint64_t key = (static_cast<uint64_t>(o.node) << 24) ^ (static_cast<uint64_t>(o.generation) << 8) ^ 0x7Eu ^ (static_cast<uint64_t>(hcls) << 56);
                        const float world_scale = std::sqrt(o.model_view[0] * o.model_view[0] + o.model_view[1] * o.model_view[1] + o.model_view[2] * o.model_view[2]);
                        const float r = std::clamp(span * (world_scale > 1e-4f ? world_scale : 1.0f), 0.55f, 1.85f);
                        effect(key, hcls, local, r, hrgb, 0, held_items[hi].wizard_palette,heroes[held_items[hi].player_idx].ready);
                        hero_held_handled = true;
                    }
                }
                break;
            }
            if (hero_held_handled) continue;
            // Green-barrel poison explosion (item BARPOI, object 0xA2 of /weapons): massive toxic green detonation + lingering fumes!
            if ((o.obj_id & 0xFFFFu) == kOozeObject && mesh->mesh_type == 9 && ooze_model(ram, *mesh)) {
                const float local[3] = {o.model_view[9], o.model_view[10], o.model_view[11]};
                if (local[2] >= 2.0f && local[2] <= 140.0f) {
                    const float acid_rgb[3] = {0.28f, 1.00f, 0.16f};
                    const uint64_t key = (static_cast<uint64_t>(o.node) << 24) ^ (static_cast<uint64_t>(o.generation) << 8) ^ 0xA2u ^ (static_cast<uint64_t>(kFxExplosion | 16 | 32) << 56);
                    effect(key, kFxExplosion | 16 | 32, local, std::max(o.radius, 6.5f), acid_rgb, 0);
                }
            }
            const bool weapons_pack = ooze_model(ram, *mesh);
            const uint32_t obj_idx = o.obj_id & 0xFFFFu;
            for (size_t b = 0; b < gm.batches.size(); ++b) {
                const Batch& batch = gm.batches[b];
                uint32_t tid = batch.tex;
                if (o.tex_override && tid != kNoTexture && (o.tex_sel < -1 ||
                    (o.tex_sel >= 0 && (tid & 0xffff) == static_cast<unsigned>(o.tex_sel)))) tid = o.tex_override;
                const auto traits = tex_traits(ram, tid);
                if (traits.flags & TexNameTraits::kSpawnerExplosion) {
                    // Suppress the big flat explosion billboard on enemy spawner destruction
                    fxr.replaced.insert((static_cast<uint64_t>(o.node) << 8) | b);
                    continue;
                }
                // Replace basic flat flame/toxic/steam/electric jet sprites on active floor danger emitters
                // while keeping the solid grate/nozzle base mesh intact.
                if (full && particles && trap_fx.any() &&
                    (trap_fx.is_emitter_node(o.node) || (o.parent && trap_fx.is_emitter_node(o.parent)))) {
                    const auto st = object_state(o, *mesh, o.model_view[11], f.state.shade);
                    const bool is_translucent = (st.blend_src != 1 || st.blend_dst != 0);
                    const std::string_view tname = tid != kNoTexture ? audit_tex_name(ram, tid) : std::string_view{};
                    auto has_kw = [&](std::string_view w) { return tname.find(w) != std::string_view::npos; };
                    const bool is_jet_tex = has_kw("FLAME") || has_kw("FIRE") || has_kw("GAS") || has_kw("TOXIC") ||
                                            has_kw("ACID") || has_kw("POIS") || has_kw("STEAM") || has_kw("SMOKE") ||
                                            has_kw("JET") || has_kw("SPRAY") || has_kw("MIST") || has_kw("SLIME") ||
                                            has_kw("ELEC") || has_kw("ARC") || has_kw("SPARK");
                    if (is_translucent || is_jet_tex) {
                        fxr.replaced.insert((static_cast<uint64_t>(o.node) << 8) | b);
                        continue;
                    }
                }
                uint8_t cls = traits.fx_kind;
                // Object-level disambiguation on /weapons where multiple objects share one texture:
                // - 0x51 EXPLOSIONCF (red exploding barrel BAREXP & kamikaze AI 0x12) uses FBALL_EXP -> promote to big explosion
                // - 0x58 FW_SHLD_ACTIVEX, 0x9E MS_FIRENS_SHIEL, 0x00 AAAFIRE use POT_FIRE_EFX -> player fire shields, NOT explosions
                // - 0x9C MS_ACIDNS_SHIEL uses POT_ACID -> player acid shield, NOT an explosion
                if (weapons_pack && (cls & 15u) == kFxExplosion) {
                    if (obj_idx == 0x51u) cls |= 32u;
                    else if (obj_idx == 0x58u || obj_idx == 0x9Eu || obj_idx == 0x00u) cls = kFxTorch;
                    else if (obj_idx == 0x9Cu) cls = kFxMagic | 16;
                }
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
                // The source mesh and batch center live as long as the cached GPU mesh.
                if (batch.effect_extent < 0.0f) {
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
                    batch.effect_extent = extent;
                }
                const float world_scale = std::sqrt(o.model_view[0] * o.model_view[0] + o.model_view[1] * o.model_view[1] + o.model_view[2] * o.model_view[2]);
                const float effect_radius = std::max(o.radius, batch.effect_extent * (world_scale > 1e-4f ? world_scale : 1.0f));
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
        const float su = std::clamp(e.height * 0.24f, 0.25f, 1.0f);
        auto emit = [&](FxKind kind, float per_second, uint64_t salt, float spread_r, const float vel[3], float spread_v,
                        const float rgb[3], float heat, float size, float life, float opacity) {
            uint32_t n = fxr.book.accumulate(key ^ salt, per_second * fade * scale, fxr.dt, fxr.frame);
            n = std::min(n, budget - spent);
            if (!n) return;
            spent += n;
            fx_group(kind, e.position, spread_r, vel, spread_v, rgb, heat, size, life, opacity, n, fx_hash(e.seed, static_cast<uint32_t>(salt), fxr.frame));
        };
        const float up[3] = {0.0f, 0.7f, 0.0f}, drift[3] = {0.0f, 0.4f, 0.0f}, sparks[3] = {0.0f, 1.3f, 0.0f};
        switch (e.element) {
        case 1: {
            const float hot[3] = {1.0f, 0.45f, 0.10f};
            if (age < 0.45f) emit(kFxFlame, 8.0f, 1, su * 0.55f, up, 0.30f, hot, 1.0f, su * 0.48f, 0.42f, 0.65f);
            if (age < 1.10f) emit(kFxEmber, 12.0f, 2, su * 0.75f, sparks, 0.90f, hot, 1.0f, 0.038f, 0.65f, 0.85f);
            // no smoke cloud off a burning kill either (flame emitters lost theirs, user 2026-12-02)
            break;
        }
        case 2: if (age < 0.60f) {
            const float arc[3] = {0.62f, 0.72f, 1.0f}, grey[3] = {0.25f, 0.25f, 0.28f};
            if (age < 0.55f) emit(kFxWisp, 14.0f, 4, su * 0.85f, drift, 1.2f, arc, 1.0f, su * 0.26f, 0.22f, 0.75f);
            emit(kFxSmoke, 3.5f, 5, su * 0.65f, drift, 0.25f, grey, 0.0f, su * 0.55f, 1.1f, 0.26f);
            break;
        }
        case 3: break;   // no white cold mist over frozen kills (user, 2026-11-29: remove the white mist clouds totally)
        case 4: if (age < 1.0f) {
            const float vapour[3] = {0.45f, 0.85f, 0.25f};
            const float low[3] = {e.position[0], e.position[1] - e.height * 0.35f, e.position[2]};
            uint32_t n = fxr.book.accumulate(key ^ 7, 6.0f * fade * scale, fxr.dt, fxr.frame);
            n = std::min(n, budget - spent);
            if (n) { spent += n; fx_group(kFxSmoke, low, su * 0.85f, drift, 0.30f, vapour, 0.0f, su * 0.55f, 1.25f, 0.28f, n, fx_hash(e.seed, 7u, fxr.frame)); }
            break;
        }
        default: break;
        }
    }

    // ---- explosive deep red blood mist on bloody enemy & boss deaths (uses the billowing GPU smoke system):
    // premultiplied alpha volumetric aerosol bursts radially + along the killing blow and hangs low over the severed body parts.
    if (full && particles && opt.gore_level != 0 && f.state.game_state == 0x400fu && !f.gore.bursts.empty()) {
        const unsigned blood_cap = budget + blast_reserve + static_cast<unsigned>((high ? 160u : 80u) * scale);
        const float gl = opt.gore_level >= 4 ? 0.69f : opt.gore_level == 3 ? 0.57f : opt.gore_level == 2 ? 0.43f : 0.31f;
        auto b_emit = [&](uint32_t seed, const float pos[3], float rad, const float vel[3], float spread_v,
                          const float rgb[3], float heat, float size, float life, float opacity, uint32_t n) {
            if (!n || spent >= blood_cap) return;
            n = std::min(n, blood_cap - spent);
            if (!n) return;
            spent += n;
            fx_group(kFxBloodMist, pos, rad, vel, spread_v, rgb, heat, size, life, opacity, n, seed);
        };
        for (const GoreBurst& b : f.gore.bursts) {
            if (b.kind != kGoreMistBurst) continue;
            if (b.material != GoreMaterial::kFlesh && b.material != GoreMaterial::kIchor &&
                b.material != GoreMaterial::kAcid && b.material != GoreMaterial::kEctoplasm &&
                b.material != GoreMaterial::kWood && b.material != GoreMaterial::kIce &&
                b.material != GoreMaterial::kCharred) continue;
            const float age = f.state.game_time - b.born;
            if (age < 0.0f || age > 0.35f) continue;
            uint32_t bt = 0;
            std::memcpy(&bt, &b.born, 4);
            const uint32_t h_pos = fx_hash(static_cast<uint32_t>(std::lround(b.origin[0] * 16.0f)),
                                           static_cast<uint32_t>(std::lround(b.origin[2] * 16.0f)),
                                           static_cast<uint32_t>(std::lround(b.origin[1] * 16.0f)) ^ static_cast<uint32_t>(b.material));
            const uint64_t key = 0xB100D00000000000ull ^ (static_cast<uint64_t>(bt) << 24) ^ h_pos;
            if (!fxr.book.first_sight(key, fxr.frame)) continue;

            const float r = std::clamp(b.radius * 0.38f, 0.42f, 1.45f);
            const float count_scale = gl * std::clamp(r, 0.70f, 1.30f) * scale;
            const bool aimed = (b.dir[0] * b.dir[0] + b.dir[2] * b.dir[2]) > 0.01f;
            const float dx = aimed ? b.dir[0] : 0.0f, dz = aimed ? b.dir[2] : 0.0f;
            // Use the enemy's own blood/fluid or elemental death mist colour (blood, ichor, acid, ectoplasm, sap, ice frost, fire cinder, lightning ozone)
            const float rgb[3] = {
                std::clamp(b.colour[0], 0.005f, 0.96f),
                std::clamp(b.colour[1], 0.005f, 0.96f),
                std::clamp(b.colour[2], 0.005f, 0.96f),
            };
            const uint32_t seed = fx_hash(h_pos, bt, static_cast<uint32_t>(b.material));

            // 1. Explosive directional core blood-mist burst surging out along the killing blow
            const float core_vel[3] = {dx * 4.6f * r, 1.35f * r * b.plume.lift, dz * 4.6f * r};
            const uint32_t core_n = static_cast<uint32_t>(std::clamp(std::lround((high ? 8.0f : 5.0f) * count_scale), 2l, 8l));
            b_emit(seed ^ 0x11u, b.origin, 0.42f * r, core_vel, aimed ? 2.1f * r : 3.2f * r, rgb, 0.0f, 0.40f * r * b.plume.spread, 1.05f * b.plume.duration, 0.26f * b.plume.density, core_n);

            // 2. High-pressure directional arterial blowout plume chasing the flying blood & gibs
            if (aimed) {
                const float exit_pos[3] = {b.origin[0] + dx * 0.24f * r, b.origin[1] + 0.05f * r, b.origin[2] + dz * 0.24f * r};
                const float exit_vel[3] = {dx * 8.8f * r, 1.55f * r * b.plume.lift, dz * 8.8f * r};
                const uint32_t exit_n = static_cast<uint32_t>(std::clamp(std::lround((high ? 5.0f : 3.0f) * count_scale), 1l, 5l));
                b_emit(seed ^ 0x22u, exit_pos, 0.30f * r, exit_vel, 1.6f * r, rgb, 0.0f, 0.32f * r * b.plume.spread, 1.15f * b.plume.duration, 0.24f * b.plume.density, exit_n);
            }

            // 3. Lingering blood mist wake drifting along the flying limbs & blood pool
            const float low_pos[3] = {b.origin[0] + dx * 0.38f * r, b.origin[1] - 0.14f * r, b.origin[2] + dz * 0.38f * r};
            const float low_vel[3] = {dx * 3.2f * r, 0.38f * r * b.plume.lift, dz * 3.2f * r};
            const uint32_t low_n = static_cast<uint32_t>(std::clamp(std::lround((high ? 4.0f : 2.0f) * count_scale), 1l, 4l));
            b_emit(seed ^ 0x33u, low_pos, 0.52f * r, low_vel, aimed ? 1.20f * r : 1.45f * r, rgb, 1.0f, 0.48f * r * b.plume.spread, 1.55f * b.plume.duration, 0.18f * b.plume.density, low_n);
        }
    }

    // ---- Kamikaze barrel-carrier (AI 0x12) detonation:
    // detonation flash, expanding floor shockwaves, fireball eruption, pyroclastic smoke column,
    // radial ember fountain, scorch/crack crater, and (when gore is on) a crimson mist aerosol cloud.
    if (((full && particles) || want_decals) && f.state.game_state == 0x400fu && !f.gore.bursts.empty()) {
        const unsigned kami_cap = budget + blast_reserve + static_cast<unsigned>((high ? 220u : 120u) * scale);
        auto k_emit = [&](FxKind kind, const float pos[3], float rad, const float vel[3], float spread_v,
                          const float rgb[3], float heat, float size, float life, float opacity, uint32_t n, uint32_t seed) {
            if (!full || !particles || !n || spent >= kami_cap) return;
            n = std::min(n, kami_cap - spent);
            if (!n) return;
            spent += n;
            fx_group(kind, pos, rad, vel, spread_v, rgb, heat, size, life, opacity, n, seed);
        };
        for (const GoreBurst& b : f.gore.bursts) {
            if (b.kind != kGoreKamikazeBlast) continue;
            const float age = f.state.game_time - b.born;
            if (age < -0.05f || age > 0.40f) continue;
            uint32_t bt = 0;
            std::memcpy(&bt, &b.born, 4);
            const uint32_t h_pos = fx_hash(static_cast<uint32_t>(std::lround(b.origin[0] * 16.0f)),
                                           static_cast<uint32_t>(std::lround(b.origin[2] * 16.0f)),
                                           static_cast<uint32_t>(std::lround(b.origin[1] * 16.0f)) ^ 0xCA12u);
            const uint64_t key = 0xCA12000000000000ull ^ (static_cast<uint64_t>(bt) << 24) ^ h_pos;
            if (!fxr.book.first_sight(key, fxr.frame)) continue;

            const uint32_t seed = fx_hash(h_pos, bt, fxr.frame);
            const float ksu = std::clamp(b.radius * 0.56f, 1.35f, 2.05f);
            const float zero[3] = {0.0f, 0.0f, 0.0f};
            const float core_flash[3] = {1.00f, 0.92f, 0.58f};
            const float fire_rgb[3] = {1.00f, 0.46f, 0.08f};
            const float deep_fire[3] = {1.00f, 0.24f, 0.04f};
            const float floor_pos[3] = {b.origin[0], f.gore.has_floor ? std::min(b.origin[1], f.gore.floor_y + 0.35f) : (b.origin[1] - 0.55f), b.origin[2]};

            // 1. Detonation flash starburst
            k_emit(kFxFlash, b.origin, 0.12f * ksu, zero, 0.0f, core_flash, 1.45f, 2.45f * ksu, 0.22f, 0.82f, 2u, seed ^ 0x101u);

            // 2. Concentric ground-hugging shockwave rings
            k_emit(kFxShock, floor_pos, 0.05f, zero, 0.0f, core_flash, 1.25f, 2.00f * ksu, 0.32f, 0.76f, 1u, seed ^ 0x102u);
            k_emit(kFxShock, floor_pos, 0.08f, zero, 0.0f, fire_rgb,   1.05f, 2.95f * ksu, 0.48f, 0.62f, 1u, seed ^ 0x103u);

            // 3. Superheated fireball eruption (inner core + outer orange-red blast)
            const float fire_up[3] = {0.0f, 2.05f * ksu, 0.0f};
            k_emit(kFxFlame, b.origin, 0.78f * ksu, fire_up, 2.35f * ksu, fire_rgb, 1.65f, 1.00f * ksu, 0.68f, 0.80f, high ? 28u : 16u, seed ^ 0x105u);
            const float ring_up[3] = {0.0f, 1.15f * ksu, 0.0f};
            k_emit(kFxFlame, floor_pos, 1.00f * ksu, ring_up, 2.75f * ksu, deep_fire, 1.42f, 0.85f * ksu, 0.54f, 0.72f, high ? 12u : 6u, seed ^ 0x106u);

            // 4. Pyroclastic fire-lit dark smoke column
            const float smoke_up[3] = {0.0f, 2.25f * ksu, 0.0f};
            k_emit(kFxSmoke, b.origin, 0.85f * ksu, smoke_up, 1.45f * ksu, fire_rgb, 1.12f, 1.00f * ksu, 2.10f, 0.34f, high ? 14u : 8u, seed ^ 0x107u);

            // 5. Radial fountain of incandescent sparks & bouncing embers
            const float spark_up[3] = {0.0f, 3.40f * ksu, 0.0f};
            k_emit(kFxEmber, b.origin, 0.62f * ksu, spark_up, 5.20f * ksu, core_flash, 1.28f, 0.075f * ksu, 1.25f, 0.88f, high ? 38u : 20u, seed ^ 0x108u);

            // 6. 360-degree crimson mist aerosol & lingering low mist haze over the crater
            if (opt.gore_level != 0 &&
                (b.material == GoreMaterial::kFlesh || b.material == GoreMaterial::kIchor ||
                 b.material == GoreMaterial::kAcid || b.material == GoreMaterial::kEctoplasm)) {
                const float mist_rgb[3] = {
                    b.material == GoreMaterial::kIchor ? 0.18f : b.material == GoreMaterial::kAcid ? 0.24f : b.material == GoreMaterial::kEctoplasm ? 0.22f : 0.62f,
                    b.material == GoreMaterial::kIchor ? 0.42f : b.material == GoreMaterial::kAcid ? 0.64f : b.material == GoreMaterial::kEctoplasm ? 0.56f : 0.03f,
                    b.material == GoreMaterial::kEctoplasm ? 0.72f : 0.025f,
                };
                const float mist_up[3] = {0.0f, 1.40f * ksu, 0.0f};
                k_emit(kFxBloodMist, b.origin, 0.72f * ksu, mist_up, 4.00f * ksu, mist_rgb, 0.0f, 0.62f * ksu, 1.35f, 0.30f, high ? 12u : 6u, seed ^ 0x109u);
                const float low_mist[3] = {0.0f, 0.38f * ksu, 0.0f};
                k_emit(kFxBloodMist, floor_pos, 0.98f * ksu, low_mist, 1.85f * ksu, mist_rgb, 1.0f, 0.78f * ksu, 2.05f, 0.22f, high ? 8u : 4u, seed ^ 0x10Au);
            }

            // 7. Scorch crater + shattered floor cracks + gore splatter ring
            if (want_decals) {
                DecalDesc sc = fx_decal(DecalKind::kScorch, b.origin, std::clamp(ksu * 1.65f, 2.2f, 3.6f), fxr.now, seed);
                sc.below = 5.5f;
                sc.glow = 1.25f;
                fxr.decals.add(sc, fxr.now);
                DecalDesc cr = fx_decal(DecalKind::kCrack, b.origin, std::clamp(ksu * 1.30f, 1.8f, 3.0f), fxr.now, seed ^ 0xA5u);
                cr.below = 5.5f;
                fxr.decals.add(cr, fxr.now);
                if (opt.gore_level != 0 && b.material == GoreMaterial::kFlesh) {
                    DecalDesc bl = fx_decal(DecalKind::kBlood, b.origin, std::clamp(ksu * 1.45f, 2.0f, 3.2f), fxr.now, seed ^ 0x5Au);
                    bl.below = 5.5f;
                    fxr.decals.add(bl, fxr.now);
                }
            }
        }
    }

    // ---- Enemy Death character FX (creature kind 27 only; never player characters):
    // deep pitch-black swirling smoke flying around him + long-lingering trailing black smoke wake,
    // whipping black shadow streaks, and haunting ghostly phantom wisps.
    if (full && particles && death_fx.any()) {
        const unsigned death_cap = budget + blast_reserve + static_cast<unsigned>((high ? 260u : 120u) * scale);
        auto d_emit = [&](uint64_t key, uint64_t salt, FxKind kind, const float pos[3], float rad, const float vel[3],
                          float spread_v, const float rgb[3], float heat, float size, float life, float opacity, uint32_t n) {
            if (!n || spent >= death_cap) return;
            n = std::min(n, death_cap - spent);
            if (!n) return;
            spent += n;
            fx_group(kind, pos, rad, vel, spread_v, rgb, heat, size, life, opacity, n,
                     fx_hash(static_cast<uint32_t>(key), static_cast<uint32_t>(salt), fxr.frame));
        };
        const float smoke_sheen[3] = {0.58f, 0.62f, 0.88f};
        const float streak_rim[3]  = {0.52f, 0.58f, 0.94f};
        const float ghost_col[3]   = {0.66f, 0.80f, 0.98f};
        const float ghost_vio[3]   = {0.70f, 0.56f, 0.96f};
        for (const DeathActor& d : death_fx.actors()) {
            const float h = d.height;
            const float inten = d.intensity;
            const float move_k = std::clamp(d.speed / 9.0f, 0.0f, 1.6f);
            const float inv_sp = d.speed > 0.25f ? (1.0f / d.speed) : 0.0f;
            const float bx = -d.vel[0] * inv_sp, bz = -d.vel[2] * inv_sp;
            const float orbit = fxr.now * 2.8f + static_cast<float>(d.key & 0xFFu) * 1.13f;
            const float ox = std::cos(orbit), oz = std::sin(orbit);
            const float tx = -oz, tz = ox;   // tangent around Death's cloak
            auto d_rate = [&](uint64_t salt, float per_sec) {
                return fxr.book.accumulate(d.key ^ salt, per_sec * inten * scale, fxr.dt, fxr.frame);
            };

            // Banishment / dying burst when enemy Death is vanquished
            if (d.dying_onset) {
                const float zero_up[3] = {0.0f, 1.35f, 0.0f};
                const float streak_up[3] = {0.0f, 2.60f, 0.0f};
                const float ghost_up[3] = {0.0f, 2.20f, 0.0f};
                d_emit(d.key, 0xD01u, kFxDarkSmoke, d.body, 1.45f, zero_up, 2.4f, smoke_sheen, 1.0f, 1.15f, 5.8f, 0.44f, high ? 28u : 14u);
                d_emit(d.key, 0xD02u, kFxDarkStreak, d.body, 1.25f, streak_up, 6.8f, streak_rim, 0.95f, 0.24f, 0.95f, 0.92f, high ? 24u : 12u);
                d_emit(d.key, 0xD03u, kFxGhostWisp, d.body, 1.35f, ghost_up, 3.0f, ghost_col, 1.05f, 0.72f, 2.4f, 0.78f, high ? 14u : 7u);
            }

            // 1. Deep black smoke actively swirling & flying around Death's outer cloak ring (keeps his hood/torso readable!)
            const float cloak_rate = (high ? 14.0f : 8.0f) * (1.0f + 0.50f * move_k);
            for (int side = 0; side < 2; ++side) {
                const float sgn = side == 0 ? 1.0f : -1.0f;
                const float r_ring = 1.35f + 0.25f * side;
                const float cpos[3] = {
                    d.feet[0] + ox * (r_ring * sgn),
                    d.feet[1] + h * (side == 0 ? 0.24f : 0.44f),
                    d.feet[2] + oz * (r_ring * sgn)
                };
                const float cvel[3] = {
                    tx * (3.2f * sgn) + ox * (0.95f * sgn) + bx * (0.35f * d.speed),
                    0.42f + 0.20f * sgn,
                    tz * (3.2f * sgn) + oz * (0.95f * sgn) + bz * (0.35f * d.speed)
                };
                d_emit(d.key, 0xD10u + static_cast<uint64_t>(side), kFxDarkSmoke, cpos, 0.62f, cvel, 1.05f,
                       smoke_sheen, 0.0f, 0.62f + 0.12f * side, 3.2f, 0.36f, d_rate(0xD10u + static_cast<uint64_t>(side), cloak_rate));
            }

            // 2. Heavy lingering black smoke trail left behind him (seamless interpolation along movement step)
            if (d.step_dist > 0.04f && !d.sleeping) {
                const unsigned steps = std::clamp(static_cast<unsigned>(std::ceil(d.step_dist / 0.85f)), 1u, 5u);
                const uint32_t total_trail = d_rate(0xD20u, (high ? 34.0f : 18.0f) * (0.50f + 1.20f * move_k));
                const uint32_t per_step = std::max<uint32_t>(1u, (total_trail + steps - 1u) / steps);
                const uint32_t emit_steps = total_trail > 0 ? steps : (d.step_dist > 0.35f ? 1u : 0u);
                for (unsigned si = 0; si < emit_steps; ++si) {
                    const float frac = (static_cast<float>(si) + 0.5f) / static_cast<float>(std::max(emit_steps, 1u));
                    const float tpos[3] = {
                        d.prev_feet[0] + (d.feet[0] - d.prev_feet[0]) * frac + bx * 0.95f,
                        d.prev_feet[1] + (d.feet[1] - d.prev_feet[1]) * frac + h * 0.24f,
                        d.prev_feet[2] + (d.feet[2] - d.prev_feet[2]) * frac + bz * 0.95f
                    };
                    const float tvel[3] = {bx * 1.25f, 0.22f, bz * 1.25f};
                    d_emit(d.key, 0xD20u + si, kFxDarkSmoke, tpos, 0.95f, tvel, 0.95f,
                           smoke_sheen, 1.0f, 1.06f, 6.2f, 0.43f, total_trail > 0 ? per_step : 1u);
                }
            } else {
                // Stationary / hovering: heavy black smoke coils low around his outer hem & spreads outward without burying his chest
                const float hem[3] = {d.feet[0] - ox * 1.25f, d.feet[1] + h * 0.14f, d.feet[2] - oz * 1.25f};
                const float hvel[3] = {-tx * 1.4f - ox * 0.85f, 0.16f, -tz * 1.4f - oz * 0.85f};
                d_emit(d.key, 0xD28u, kFxDarkSmoke, hem, 0.88f, hvel, 0.78f,
                       smoke_sheen, 1.0f, 0.82f, 4.6f, 0.35f, d_rate(0xD28u, high ? 10.0f : 5.5f));
            }

            // 3. Fierce whipping jet-black shadow streaks orbiting outside his cloak & lashing far into his wake
            const float agg = d.aggressive ? 1.45f : 1.0f;
            const uint32_t orbit_streaks = d_rate(0xD30u, (high ? 28.0f : 14.0f) * agg * (1.0f + 0.65f * move_k));
            if (orbit_streaks) {
                const float spos[3] = {d.feet[0] + ox * 1.55f, d.feet[1] + h * 0.44f, d.feet[2] + oz * 1.55f};
                const float svel[3] = {tx * 9.5f + ox * 3.2f + bx * (0.45f * d.speed), 1.55f, tz * 9.5f + oz * 3.2f + bz * (0.45f * d.speed)};
                d_emit(d.key, 0xD30u, kFxDarkStreak, spos, 1.15f, svel, 4.2f, streak_rim, 0.75f, 0.24f, 0.78f, 0.94f, orbit_streaks);
            }
            if (d.speed > 0.8f && !d.sleeping) {
                const uint32_t wake_streaks = d_rate(0xD34u, (high ? 22.0f : 11.0f) * move_k * agg);
                if (wake_streaks) {
                    const float wpos[3] = {d.feet[0] + bx * 0.85f, d.feet[1] + h * 0.42f, d.feet[2] + bz * 0.85f};
                    const float wvel[3] = {bx * (5.6f + 0.50f * d.speed) + tx * 2.2f, 0.85f, bz * (5.6f + 0.50f * d.speed) + tz * 2.2f};
                    d_emit(d.key, 0xD34u, kFxDarkStreak, wpos, 1.35f, wvel, 3.4f, streak_rim, 0.70f, 0.26f, 0.95f, 0.92f, wake_streaks);
                }
            }

            // 4. Haunting ghost effects: ethereal spectral phantom wisps weaving out of the black smoke & rising from the trail
            const uint32_t ghost_n = d_rate(0xD40u, (high ? 8.5f : 4.2f) * (1.0f + 0.55f * move_k));
            if (ghost_n) {
                const bool alt = ((fxr.frame + static_cast<uint32_t>(d.key)) & 2u) != 0;
                const float gpos[3] = {d.feet[0] - ox * 1.25f, d.feet[1] + h * 0.58f, d.feet[2] - oz * 1.25f};
                const float gvel[3] = {-tx * 2.6f - ox * 0.8f + bx * (0.28f * d.speed), 1.25f, -tz * 2.6f - oz * 0.8f + bz * (0.28f * d.speed)};
                d_emit(d.key, 0xD40u, kFxGhostWisp, gpos, 1.25f, gvel, 1.55f,
                       alt ? ghost_vio : ghost_col, 0.88f, 0.62f, 2.05f, 0.66f, ghost_n);
            }
            if (d.speed > 1.2f && !d.sleeping) {
                const uint32_t trail_ghost_n = d_rate(0xD44u, (high ? 6.0f : 3.0f) * move_k);
                if (trail_ghost_n) {
                    const float tgpos[3] = {d.prev_feet[0] + bx * 1.0f, d.prev_feet[1] + h * 0.34f, d.prev_feet[2] + bz * 1.0f};
                    const float tgvel[3] = {bx * 0.85f, 1.45f, bz * 0.85f};
                    d_emit(d.key, 0xD44u, kFxGhostWisp, tgpos, 1.20f, tgvel, 1.15f,
                           ghost_col, 0.82f, 0.68f, 2.50f, 0.62f, trail_ghost_n);
                }
            }
        }
    }

    // ---- Enhanced hero teleporter & level-exit swirling living-fog vortex FX (scene_teleport_fx.h)
    if (full && particles && teleport_fx.any()) {
        const uint32_t tp_cap = high ? 340u : 170u;
        uint32_t tp_spent = 0;
        auto tp_emit = [&](uint64_t key, uint64_t salt, FxKind kind, const float pos[3], float rad, const float vel[3],
                           float spread_v, const float rgb[3], float heat, float size, float life, float opacity, uint32_t n) {
            if (!n || tp_spent >= tp_cap) return;
            n = std::min(n, tp_cap - tp_spent);
            if (!n) return;
            tp_spent += n;
            fx_group(kind, pos, rad, vel, spread_v, rgb, heat, size, life, opacity, n,
                     fx_hash(static_cast<uint32_t>(key), static_cast<uint32_t>(salt), fxr.frame));
        };
        const float white_mist[3]    = {0.96f, 0.98f, 1.00f};
        const float pearl_mist[3]    = {0.84f, 0.91f, 1.00f};
        const float arcane_flash[3]  = {0.94f, 0.97f, 1.00f};
        const float exit_amethyst[3] = {0.74f, 0.42f, 1.00f};
        const float exit_gold[3]     = {1.00f, 0.84f, 0.50f};
        // Hero-seat arcane recall accents (lifted toward luminous starlight so they stay crisp in dark realms)
        const float recall_seat[4][3] = {
            {1.00f, 0.88f, 0.54f}, // P1 Gold
            {0.56f, 0.80f, 1.00f}, // P2 Sapphire
            {1.00f, 0.54f, 0.48f}, // P3 Crimson
            {0.54f, 0.96f, 0.66f}, // P4 Emerald
        };

        for (const TeleportSite& ts : teleport_fx.sites()) {
            const bool is_idle = (ts.kind == TeleportKind::IdlePad);
            const bool is_exit = (ts.kind == TeleportKind::LevelExit);
            const bool is_bloom = (ts.kind == TeleportKind::Arrival || ts.kind == TeleportKind::DepartAfterglow || ts.kind == TeleportKind::ArriveAfterglow);
            const bool is_pre = (ts.kind == TeleportKind::PreCharge);
            const float inten = ts.intensity;
            const float h = ts.height;
            const float floor_pos[3] = {ts.pos[0], ts.pos[1] + 0.24f, ts.pos[2]};
            const float body_pos[3]  = {ts.pos[0], ts.pos[1] + h * 0.50f, ts.pos[2]};
            auto tp_rate = [&](uint64_t salt, float per_sec) {
                return fxr.book.accumulate(ts.key ^ salt, per_sec * inten * scale, fxr.dt, fxr.frame);
            };

            // 0. Idle transporter pad (before standing on it): graceful white swirling teleporter mist + soft motes
            if (is_idle) {
                const float idle_orbit = fxr.now * 2.6f + static_cast<float>(ts.key & 0xFFu) * 0.47f;
                const int arms = high ? 3 : 2;
                const float idle_rate = high ? 11.0f : 6.0f;
                for (int arm = 0; arm < arms; ++arm) {
                    const float ang = idle_orbit + static_cast<float>(arm) * (6.283185f / static_cast<float>(arms));
                    const float ox = std::cos(ang), oz = std::sin(ang);
                    const float tx = -oz, tz = ox;
                    const float r_swirl = ts.radius * (0.72f + 0.14f * std::sin(fxr.now * 1.9f + static_cast<float>(arm) * 2.1f));
                    const float mpos[3] = {
                        ts.pos[0] + ox * r_swirl,
                        ts.pos[1] + 0.35f + 0.32f * static_cast<float>(arm),
                        ts.pos[2] + oz * r_swirl
                    };
                    const float mvel[3] = {
                        tx * 3.1f - ox * 0.45f,
                        0.95f + 0.20f * static_cast<float>(arm),
                        tz * 3.1f - oz * 0.45f
                    };
                    const uint32_t mn = tp_rate(0xA40u + static_cast<uint64_t>(arm), idle_rate);
                    tp_emit(ts.key, 0xA40u + static_cast<uint64_t>(arm), kFxTeleportMist, mpos, 0.48f, mvel, 0.85f,
                            (arm & 1) ? pearl_mist : white_mist, 0.35f,
                            0.78f + 0.14f * static_cast<float>(arm), 1.35f,
                            0.38f, mn);
                }
                // Rising luminous white motes drifting up from the idle pad
                const uint32_t imote_n = tp_rate(0xA48u, high ? 8.0f : 4.0f);
                const float imvel[3] = {0.0f, 1.55f, 0.0f};
                tp_emit(ts.key, 0xA48u, kFxMote, floor_pos, ts.radius * 0.78f, imvel, 0.9f, white_mist, 1.0f, 0.10f, 1.45f, 0.72f, imote_n);
                continue;
            }

            const bool is_recall = ts.companion_recall;
            const float* seat_col = recall_seat[(ts.hero_slot >= 0 && ts.hero_slot < 4) ? ts.hero_slot : 1];
            const float* mist_col = is_exit ? exit_amethyst : white_mist;
            const float* arc_col  = is_exit ? exit_gold : is_recall ? seat_col : pearl_mist;
            const float* ring_col = is_exit ? exit_amethyst : is_recall ? seat_col : white_mist;
            const float spin_rate = is_exit ? 5.6f
                                  : is_recall && is_pre ? (4.4f + 4.8f * ts.phase)
                                  : (ts.kind == TeleportKind::Departure ? (4.8f + 3.6f * ts.phase) : 5.4f);
            const float orbit = fxr.now * spin_rate + static_cast<float>(ts.key & 0xFFu) * 0.73f;

            // 1. Activation & Transit dramatic bursts: BIG FAST WHITE FOG/MIST CLOUD EXPLOSION right on the hero!
            const bool activate_burst = (ts.onset && ts.kind == TeleportKind::Departure);
            if (ts.transit || activate_burst) {
                const float zero_v[3] = {0.0f, 0.0f, 0.0f};
                const float up_flash[3] = {0.0f, 0.55f, 0.0f};
                // Ground-hugging fast expanding shockwave ring(s)
                tp_emit(ts.key, 0xA01u, kFxShock, floor_pos, 0.06f, zero_v, 0.0f, is_recall ? white_mist : ring_col, 1.45f,
                        ts.radius * (is_recall ? 1.90f : 1.75f), 0.48f, 0.94f, 1u);
                if (ts.kind == TeleportKind::Arrival || activate_burst) {
                    tp_emit(ts.key, 0xA02u, kFxShock, floor_pos, 0.06f, zero_v, 0.0f, is_recall ? seat_col : pearl_mist, 1.32f,
                            ts.radius * (is_recall ? 1.40f : 1.25f), 0.65f, 0.86f, 1u);
                }
                // Bright crisp white core flash at torso height
                tp_emit(ts.key, 0xA03u, kFxFlash, body_pos, 0.30f, up_flash, 0.0f, arcane_flash, 1.55f,
                        ts.radius * (is_recall ? 1.95f : 1.75f), 0.32f, 0.94f, 1u);
                // Big fast billowing luminous mist cloud explosion bursting outward around the hero
                const float fast_up[3] = {0.0f, is_recall ? 2.55f : 2.20f, 0.0f};
                const float low_up[3]  = {0.0f, 0.90f, 0.0f};
                tp_emit(ts.key, 0xA04u, kFxTeleportMist, body_pos, ts.radius * 0.65f, fast_up, 8.4f, white_mist,
                        1.05f, 1.45f, 1.05f, 0.74f, high ? 36u : 18u);
                tp_emit(ts.key, 0xA07u, kFxTeleportMist, floor_pos, ts.radius * 0.55f, low_up, 9.6f, is_recall ? seat_col : pearl_mist,
                        0.90f, 1.30f, 0.95f, 0.66f, high ? 20u : 10u);
                tp_emit(ts.key, 0xA05u, kFxEmber, body_pos, ts.radius * 0.55f, fast_up, 9.2f, is_recall ? seat_col : white_mist,
                        1.15f, 0.16f, 0.72f, 0.96f, high ? (is_recall ? 28u : 20u) : (is_recall ? 14u : 10u));
            } else if (ts.onset && (!is_pre || is_recall)) {
                const float zero_v[3] = {0.0f, 0.0f, 0.0f};
                tp_emit(ts.key, 0xA06u, kFxShock, floor_pos, 0.06f, zero_v, 0.0f, ring_col, is_pre ? 1.25f : 1.15f,
                        ts.radius * (is_exit ? 1.65f : is_pre ? 1.45f : 1.35f), 0.62f, 0.84f, 1u);
            }

            // Periodic pulsing rune ring during Level Exit ascent or Companion Recall pre-charge beacon
            if (is_exit || (is_recall && is_pre)) {
                const uint32_t pulse_n = tp_rate(0xA08u, is_exit ? 2.2f : 2.6f);
                if (pulse_n) {
                    const float zero_v[3] = {0.0f, 0.0f, 0.0f};
                    tp_emit(ts.key, 0xA08u, kFxShock, floor_pos, 0.06f, zero_v, 0.0f, is_exit ? exit_gold : seat_col, 1.20f,
                            ts.radius * (is_pre ? (1.35f - 0.35f * ts.phase) : 1.40f), 0.55f, 0.76f, 1u);
                }
            }

            // 2. Counter-rotating swirling living-fog vortex tendrils wrapping around the hero
            const int arms = (is_pre && !is_recall) ? 2 : 3;
            const float base_r = is_pre ? (ts.radius * (is_recall ? (1.32f - 0.68f * ts.phase) : (1.25f - 0.45f * ts.phase)))
                               : ts.kind == TeleportKind::Departure ? (ts.radius * (1.15f - 0.42f * ts.phase))
                               : ts.kind == TeleportKind::Arrival ? (ts.radius * (0.72f + 0.58f * ts.phase))
                               : (ts.radius * (0.95f + 0.35f * ts.phase));
            const float mist_rate = is_pre ? (is_recall ? (high ? 14.0f : 8.0f) : (high ? 9.0f : 5.0f))
                                  : is_exit ? (high ? 18.0f : 10.0f)
                                  : (high ? 16.0f : 9.0f);
            for (int arm = 0; arm < arms; ++arm) {
                const float ang = orbit + static_cast<float>(arm) * (6.283185f / static_cast<float>(arms));
                const float ox = std::cos(ang), oz = std::sin(ang);
                const float tx = -oz, tz = ox;
                const float y_frac = 0.14f + 0.24f * static_cast<float>(arm);
                const float mpos[3] = {
                    ts.pos[0] + ox * base_r,
                    ts.pos[1] + h * y_frac,
                    ts.pos[2] + oz * base_r
                };
                const float radial_v = is_bloom ? 1.85f : (is_recall && is_pre ? -1.45f : -0.95f);
                const float swirl_sp = is_pre ? (is_recall ? 4.8f : 3.2f) : 5.4f;
                const float mvel[3] = {
                    tx * swirl_sp + ox * radial_v,
                    is_exit ? 2.10f : (is_bloom ? 0.85f : (is_recall && is_pre ? 1.95f : 1.45f)),
                    tz * swirl_sp + oz * radial_v
                };
                const uint32_t mn = tp_rate(0xA10u + static_cast<uint64_t>(arm), mist_rate);
                tp_emit(ts.key, 0xA10u + static_cast<uint64_t>(arm), kFxTeleportMist, mpos, 0.55f, mvel, 1.05f,
                        (arm & 1) ? arc_col : mist_col, is_bloom ? 1.0f : (is_recall ? 0.45f : 0.0f),
                        0.74f + 0.16f * static_cast<float>(arm), is_bloom ? 1.45f : 1.15f,
                        (is_pre && !is_recall ? 0.34f : 0.52f) * std::min(inten, 1.0f), mn);
            }

            // 3. Whirling helical arcane energy ribbons corkscrewing up around the silhouette
            if ((!is_pre || is_recall) && inten > 0.20f) {
                const float arc_rate = is_exit ? (high ? 26.0f : 14.0f)
                                     : is_recall && is_pre ? (high ? 20.0f : 10.0f)
                                     : (high ? (is_recall ? 28.0f : 22.0f) : (is_recall ? 14.0f : 11.0f));
                const int strands = (is_recall && high && !is_pre) ? 3 : 2;
                for (int side = 0; side < strands; ++side) {
                    const float ang = -orbit * 1.35f + static_cast<float>(side) * (6.283185f / static_cast<float>(strands));
                    const float ox = std::cos(ang), oz = std::sin(ang);
                    const float tx = -oz, tz = ox;
                    const float r_arc = base_r * 0.82f;
                    const float apos[3] = {
                        ts.pos[0] + ox * r_arc,
                        ts.pos[1] + h * (0.12f + 0.26f * static_cast<float>(side)),
                        ts.pos[2] + oz * r_arc
                    };
                    const float avel[3] = {
                        tx * 8.2f - ox * (is_pre ? 1.6f : 1.1f),
                        is_exit ? 4.2f : (is_recall ? 3.8f : 3.1f),
                        tz * 8.2f - oz * (is_pre ? 1.6f : 1.1f)
                    };
                    const uint32_t an = tp_rate(0xA20u + static_cast<uint64_t>(side), arc_rate);
                    tp_emit(ts.key, 0xA20u + static_cast<uint64_t>(side), kFxTeleportArc, apos, 0.38f, avel, 1.6f,
                            (side == 0 || (is_recall && side == 2)) ? arc_col : mist_col, 1.20f * inten, 0.24f, 0.64f, 0.90f, an);
                }
            }

            // 4. Rising starlight / arcane motes drifting upward out of the vortex
            const uint32_t mote_n = tp_rate(0xA30u, is_pre ? (is_recall ? (high ? 18.0f : 10.0f) : 8.0f) : (high ? 24.0f : 12.0f));
            if (mote_n) {
                const float mvel[3] = {0.0f, is_exit ? 3.2f : (is_recall ? 2.9f : 2.2f), 0.0f};
                tp_emit(ts.key, 0xA30u, kFxMote, body_pos, ts.radius * (is_pre && is_recall ? 0.62f : 0.95f), mvel, 1.85f,
                        is_exit ? exit_gold : is_recall ? seat_col : arcane_flash, 1.05f, 0.15f, 1.18f, 0.88f * std::min(inten, 1.0f), mote_n);
            }
        }
    }

    // ---- Enhanced floor / wall danger emitter FX (fire, toxic/acid, frost/steam, electric) timed to real damage (scene_trap_fx.h)
    if (full && particles && trap_fx.any()) {
        const uint32_t tr_cap = high ? 320u : 160u;
        uint32_t tr_spent = 0;
        auto tr_emit = [&](uint64_t key, uint64_t salt, FxKind kind, const float pos[3], float rad, const float vel[3],
                           float spread_v, const float rgb[3], float heat, float size, float life, float opacity, uint32_t n) {
            if (!n || tr_spent >= tr_cap) return;
            n = std::min(n, tr_cap - tr_spent);
            if (!n) return;
            tr_spent += n;
            fx_group(kind, pos, rad, vel, spread_v, rgb, heat, size, life, opacity, n,
                     fx_hash(static_cast<uint32_t>(key), static_cast<uint32_t>(salt), fxr.frame));
        };

        const float fire_core[3]  = {1.00f, 0.82f, 0.34f};
        const float fire_outer[3] = {1.00f, 0.40f, 0.08f};
        const float fire_mist[3]  = {0.95f, 0.52f, 0.20f};
        const float toxic_hi[3]   = {0.62f, 1.00f, 0.20f};
        const float toxic_deep[3] = {0.20f, 0.94f, 0.24f};
        const float frost_hi[3]   = {0.88f, 0.96f, 1.00f};
        const float frost_mid[3]  = {0.56f, 0.84f, 1.00f};
        const float elec_hi[3]    = {0.72f, 0.94f, 1.00f};
        const float elec_arc[3]   = {0.42f, 0.72f, 1.00f};

        for (const TrapEmitter& te : trap_fx.emitters()) {
            const float dx = te.dir[0], dy = te.dir[1], dz = te.dir[2];
            const float base_pos[3] = {te.pos[0], te.pos[1] + (te.horizontal ? 0.85f : 0.25f), te.pos[2]};
            const float mid_pos[3]  = {base_pos[0] + dx * 1.4f, base_pos[1] + dy * 1.4f, base_pos[2] + dz * 1.4f};
            const float r_sc = std::clamp(te.radius * 0.45f, 0.75f, 1.65f);
            auto tr_rate = [&](uint64_t salt, float per_sec) {
                return fxr.book.accumulate(te.key ^ salt, per_sec * scale, fxr.dt, fxr.frame);
            };

            if (te.element == TrapElement::Fire) {
                if (te.onset) {
                    // Ignition flash + sudden upward/outward fire jet burst + spark shower right at damage onset
                    const float zero_v[3] = {0.0f, 0.0f, 0.0f};
                    const float jet_v[3]  = {dx * 7.2f, dy * 7.2f + 1.4f, dz * 7.2f};
                    tr_emit(te.key, 0xE01u, kFxFlash, base_pos, 0.18f, zero_v, 0.0f, fire_core, 1.45f, 1.65f * r_sc, 0.22f, 0.88f, 1u);
                    tr_emit(te.key, 0xE02u, kFxFlame, base_pos, 0.42f * r_sc, jet_v, 2.2f, fire_core, 1.50f, 0.92f * r_sc, 0.48f, 0.92f, high ? 14u : 8u);
                    tr_emit(te.key, 0xE03u, kFxEmber, base_pos, 0.38f * r_sc, jet_v, 4.5f, fire_outer, 1.25f, 0.085f * r_sc, 0.85f, 0.96f, high ? 18u : 9u);
                }
                if (te.phase == TrapPhase::Damaging) {
                    // Roaring animated fire column + billowing heated mist/spray + rising incandescent sparks
                    const float jet_fast[3] = {dx * 6.8f, dy * 6.8f + 0.8f, dz * 6.8f};
                    const float jet_mid[3]  = {dx * 4.4f, dy * 4.4f + 0.6f, dz * 4.4f};
                    const float mist_v[3]   = {dx * 5.2f, dy * 5.2f + 1.1f, dz * 5.2f};
                    tr_emit(te.key, 0xE10u, kFxFlame, base_pos, 0.34f * r_sc, jet_fast, 1.15f, fire_core, 1.38f, 0.86f * r_sc, 0.44f, 0.90f, tr_rate(0xE10u, high ? 34.0f : 18.0f));
                    tr_emit(te.key, 0xE11u, kFxFlame, mid_pos,  0.46f * r_sc, jet_mid,  1.55f, fire_outer, 1.18f, 1.05f * r_sc, 0.52f, 0.84f, tr_rate(0xE11u, high ? 28.0f : 14.0f));
                    tr_emit(te.key, 0xE12u, kFxTeleportMist, mid_pos, 0.55f * r_sc, mist_v, 2.35f, fire_mist, 0.85f, 0.92f * r_sc, 0.78f, 0.34f, tr_rate(0xE12u, high ? 14.0f : 7.0f));
                    tr_emit(te.key, 0xE13u, kFxEmber, base_pos, 0.40f * r_sc, jet_fast, 3.60f, fire_core, 1.15f, 0.072f * r_sc, 0.92f, 0.95f, tr_rate(0xE13u, high ? 22.0f : 10.0f));
                } else if (te.phase == TrapPhase::Telegraph) {
                    // Pre-eruption pilot flicker & glowing embers warning the player
                    const float warn_v[3] = {dx * 2.2f, dy * 2.2f + 0.4f, dz * 2.2f};
                    tr_emit(te.key, 0xE14u, kFxFlame, base_pos, 0.25f * r_sc, warn_v, 0.65f, fire_outer, 1.05f, 0.46f * r_sc, 0.32f, 0.68f, tr_rate(0xE14u, high ? 10.0f : 5.0f));
                    tr_emit(te.key, 0xE15u, kFxEmber, base_pos, 0.30f * r_sc, warn_v, 1.80f, fire_core, 1.0f, 0.058f * r_sc, 0.65f, 0.88f, tr_rate(0xE15u, high ? 10.0f : 5.0f));
                } else {
                    // Cooldown residual ember & heat mist dissipation
                    const float cool_v[3] = {dx * 1.4f, dy * 1.4f + 0.8f, dz * 1.4f};
                    tr_emit(te.key, 0xE16u, kFxTeleportMist, base_pos, 0.42f * r_sc, cool_v, 1.10f, fire_mist, 0.45f, 0.72f * r_sc, 0.95f, 0.22f, tr_rate(0xE16u, high ? 6.0f : 3.0f));
                }
            } else if (te.element == TrapElement::Toxic) {
                if (te.onset) {
                    // Pressurized toxic chemical eruption + emerald ground ring + dense mist blast
                    const float zero_v[3] = {0.0f, 0.0f, 0.0f};
                    const float spray_v[3] = {dx * 6.2f, dy * 6.2f + 1.2f, dz * 6.2f};
                    tr_emit(te.key, 0xE20u, kFxShock, base_pos, 0.06f, zero_v, 0.0f, toxic_hi, 1.15f, te.radius * 1.20f, 0.52f, 0.78f, 1u);
                    tr_emit(te.key, 0xE21u, kFxTeleportMist, base_pos, 0.48f * r_sc, spray_v, 3.6f, toxic_deep, 0.75f, 1.12f * r_sc, 1.05f, 0.64f, high ? 18u : 10u);
                    tr_emit(te.key, 0xE22u, kFxWisp, base_pos, 0.42f * r_sc, spray_v, 2.8f, toxic_hi, 1.05f, 0.58f * r_sc, 0.75f, 0.78f, high ? 12u : 6u);
                }
                if (te.phase == TrapPhase::Damaging) {
                    // Animated pressurized toxic spray: billowing venomous fog/mist + luminous acid wisps + sputtering droplets
                    const float jet_v[3]   = {dx * 5.6f, dy * 5.6f + 0.9f, dz * 5.6f};
                    const float cloud_v[3] = {dx * 3.4f, dy * 3.4f + 0.7f, dz * 3.4f};
                    tr_emit(te.key, 0xE23u, kFxTeleportMist, base_pos, 0.44f * r_sc, jet_v,   2.2f, toxic_deep, 0.65f, 1.02f * r_sc, 1.08f, 0.56f, tr_rate(0xE23u, high ? 28.0f : 15.0f));
                    tr_emit(te.key, 0xE24u, kFxTeleportMist, mid_pos,  0.62f * r_sc, cloud_v, 2.8f, toxic_hi,   0.85f, 1.18f * r_sc, 1.25f, 0.44f, tr_rate(0xE24u, high ? 20.0f : 10.0f));
                    tr_emit(te.key, 0xE25u, kFxWisp, base_pos, 0.42f * r_sc, jet_v, 2.1f, toxic_hi, 1.10f, 0.54f * r_sc, 0.72f, 0.76f, tr_rate(0xE25u, high ? 18.0f : 9.0f));
                    tr_emit(te.key, 0xE26u, kFxEmber, base_pos, 0.38f * r_sc, jet_v, 3.4f, toxic_hi, 1.05f, 0.072f * r_sc, 0.80f, 0.88f, tr_rate(0xE26u, high ? 16.0f : 8.0f));
                } else if (te.phase == TrapPhase::Telegraph) {
                    // Bubbling toxic mist seeping out before full eruption
                    const float seep_v[3] = {dx * 1.8f, dy * 1.8f + 0.4f, dz * 1.8f};
                    tr_emit(te.key, 0xE27u, kFxTeleportMist, base_pos, 0.36f * r_sc, seep_v, 1.0f, toxic_deep, 0.50f, 0.65f * r_sc, 0.85f, 0.34f, tr_rate(0xE27u, high ? 9.0f : 5.0f));
                    tr_emit(te.key, 0xE28u, kFxWisp, base_pos, 0.30f * r_sc, seep_v, 1.2f, toxic_hi, 0.90f, 0.34f * r_sc, 0.55f, 0.58f, tr_rate(0xE28u, high ? 7.0f : 4.0f));
                } else {
                    // Lingering toxic fumes dissipating
                    const float drift_v[3] = {dx * 1.1f, dy * 1.1f + 0.6f, dz * 1.1f};
                    tr_emit(te.key, 0xE29u, kFxTeleportMist, base_pos, 0.50f * r_sc, drift_v, 1.3f, toxic_deep, 0.35f, 0.88f * r_sc, 1.15f, 0.28f, tr_rate(0xE29u, high ? 8.0f : 4.0f));
                }
            } else if (te.element == TrapElement::FrostSteam) {
                const float jet_v[3] = {dx * 5.8f, dy * 5.8f + 0.8f, dz * 5.8f};
                if (te.onset) {
                    tr_emit(te.key, 0xE30u, kFxTeleportMist, base_pos, 0.45f * r_sc, jet_v, 3.8f, frost_hi, 0.70f, 1.15f * r_sc, 1.05f, 0.62f, high ? 16u : 8u);
                }
                if (te.phase == TrapPhase::Damaging) {
                    tr_emit(te.key, 0xE31u, kFxTeleportMist, base_pos, 0.45f * r_sc, jet_v, 2.4f, frost_hi,  0.65f, 1.05f * r_sc, 1.00f, 0.54f, tr_rate(0xE31u, high ? 28.0f : 14.0f));
                    tr_emit(te.key, 0xE32u, kFxWisp, mid_pos, 0.50f * r_sc, jet_v, 2.0f, frost_mid, 1.00f, 0.48f * r_sc, 0.75f, 0.72f, tr_rate(0xE32u, high ? 14.0f : 7.0f));
                } else {
                    const float low_v[3] = {dx * 1.5f, dy * 1.5f + 0.5f, dz * 1.5f};
                    tr_emit(te.key, 0xE33u, kFxTeleportMist, base_pos, 0.38f * r_sc, low_v, 1.1f, frost_mid, 0.40f, 0.70f * r_sc, 0.90f, 0.26f, tr_rate(0xE33u, high ? 8.0f : 4.0f));
                }
            } else if (te.element == TrapElement::Electric) {
                const float jet_v[3] = {dx * 5.4f, dy * 5.4f + 1.2f, dz * 5.4f};
                if (te.onset) {
                    const float zero_v[3] = {0.0f, 0.0f, 0.0f};
                    tr_emit(te.key, 0xE40u, kFxFlash, base_pos, 0.15f, zero_v, 0.0f, elec_hi, 1.50f, 1.50f * r_sc, 0.20f, 0.90f, 1u);
                }
                if (te.phase == TrapPhase::Damaging) {
                    tr_emit(te.key, 0xE41u, kFxTeleportArc, base_pos, 0.40f * r_sc, jet_v, 3.2f, elec_arc, 1.25f, 0.26f * r_sc, 0.45f, 0.92f, tr_rate(0xE41u, high ? 26.0f : 14.0f));
                    tr_emit(te.key, 0xE42u, kFxEmber, base_pos, 0.35f * r_sc, jet_v, 4.6f, elec_hi, 1.20f, 0.070f * r_sc, 0.65f, 0.95f, tr_rate(0xE42u, high ? 24.0f : 12.0f));
                    tr_emit(te.key, 0xE43u, kFxTeleportMist, mid_pos, 0.50f * r_sc, jet_v, 2.0f, elec_arc, 0.60f, 0.82f * r_sc, 0.78f, 0.32f, tr_rate(0xE43u, high ? 10.0f : 5.0f));
                } else {
                    const float warn_v[3] = {dx * 1.8f, dy * 1.8f + 0.6f, dz * 1.8f};
                    tr_emit(te.key, 0xE44u, kFxEmber, base_pos, 0.28f * r_sc, warn_v, 2.2f, elec_hi, 1.0f, 0.055f * r_sc, 0.48f, 0.82f, tr_rate(0xE44u, high ? 10.0f : 5.0f));
                }
            }
        }
    }

    // ---- Enhanced Magic Potion Attacks: 4 elements x Blast/Shot/Shield/Cast x all 16 character flourishes (scene_magic_fx.h)
    if (full && particles && magic_fx.any()) {
        const uint32_t mg_cap = high ? 560u : 280u;
        uint32_t mg_spent = 0;
        auto mg_emit = [&](uint64_t key, uint64_t salt, FxKind kind, const float pos[3], float rad, const float vel[3],
                           float spread_v, const float rgb[3], float heat, float size, float life, float opacity, uint32_t n) {
            if (!n || mg_spent >= mg_cap) return;
            n = std::min(n, mg_cap - mg_spent);
            if (!n) return;
            mg_spent += n;
            fx_group(kind, pos, rad, vel, spread_v, rgb, heat, size, life, opacity, n,
                     fx_hash(static_cast<uint32_t>(key), static_cast<uint32_t>(salt), fxr.frame));
        };
        const float zero_v[3] = {0.0f, 0.0f, 0.0f};
        for (const MagicSite& ms : magic_fx.sites()) {
            const uint8_t el = static_cast<uint8_t>(ms.element) & 3u;
            const MagicElementStyle& es = kMagicElementStyle[el];
            const MagicCharStyle& cs = magic_char_style(ms.char_kind);
            const float inten = ms.intensity;
            const float floor_pos[3] = {ms.feet[0], ms.feet[1] + 0.30f, ms.feet[2]};
            const float body_pos[3]  = {ms.pos[0], std::max(ms.pos[1], ms.feet[1] + 2.2f), ms.pos[2]};
            auto mg_rate = [&](uint64_t salt, float per_sec) {
                return fxr.book.accumulate(ms.key ^ salt, per_sec * std::max(inten, 0.25f) * scale, fxr.dt, fxr.frame);
            };
            const float orbit = fxr.now * 5.8f + static_cast<float>(ms.key & 0xFFu) * 0.61f;

            // Blend character accent + element for signature character flourishes
            float char_col[3], twin_col[3];
            for (int k = 0; k < 3; ++k) {
                char_col[k] = 0.55f * cs.accent_rgb[k] + 0.45f * es.primary_rgb[k];
                twin_col[k] = 0.60f * cs.twin_rgb[k] + 0.40f * es.core_rgb[k];
            }

            // ---- A. MAGIC AREA BLAST (Magic button / Thrown potion impact)
            if (ms.mode == MagicMode::Blast) {
                const float r_sc = std::clamp(ms.area_radius / 22.0f, 0.70f, 1.45f);
                if (ms.onset) {
                    // Instant detonation core flash + double expanding ground shockwave rings
                    mg_emit(ms.key, 0x701u, kFxFlash, body_pos, 0.35f, zero_v, 0.0f, es.core_rgb, 1.80f, 5.2f * r_sc, 0.36f, 0.98f, 1u);
                    mg_emit(ms.key, 0x702u, kFxShock, floor_pos, 0.08f, zero_v, 0.0f, es.primary_rgb, 1.65f, 8.8f * r_sc, 0.58f, 0.96f, 1u);
                    mg_emit(ms.key, 0x703u, kFxShock, floor_pos, 0.08f, zero_v, 0.0f, char_col, 1.45f, 6.2f * r_sc, 0.78f, 0.88f, 1u);

                    if (ms.element == MagicElement::Fire) {
                        const float up_v[3] = {0.0f, 5.6f * cs.blast_lift, 0.0f};
                        const float low_v[3] = {0.0f, 1.6f, 0.0f};
                        mg_emit(ms.key, 0x710u, kFxFlame, body_pos, 1.4f * r_sc, up_v, 11.5f, es.primary_rgb, 1.65f, 1.55f * r_sc, 0.95f, 0.96f, high ? 56u : 28u);
                        mg_emit(ms.key, 0x711u, kFxEmber, body_pos, 1.2f * r_sc, up_v, 15.5f, es.core_rgb, 1.55f, 0.14f, 1.35f, 0.98f, high ? 72u : 36u);
                        mg_emit(ms.key, 0x712u, kFxSmoke, body_pos, 1.8f * r_sc, up_v, 7.2f, es.rim_rgb, 0.95f, 1.85f * r_sc, 2.20f, 0.62f, high ? 32u : 16u);
                        mg_emit(ms.key, 0x713u, kFxAsh,   floor_pos, 2.4f * r_sc, low_v, 9.5f, es.rim_rgb, 0.65f, 0.16f, 2.10f, 0.88f, high ? 34u : 18u);
                    } else if (ms.element == MagicElement::Electric) {
                        const float up_v[3] = {0.0f, 4.4f * cs.blast_lift, 0.0f};
                        mg_emit(ms.key, 0x720u, kFxTeleportArc, body_pos, 1.5f * r_sc, up_v, 16.0f, es.core_rgb, 1.85f, 0.34f * r_sc, 0.68f, 0.98f, high ? 58u : 30u);
                        mg_emit(ms.key, 0x721u, kFxEmber, body_pos, 1.2f * r_sc, up_v, 18.5f, es.primary_rgb, 1.70f, 0.13f, 1.05f, 0.98f, high ? 78u : 38u);
                        mg_emit(ms.key, 0x722u, kFxTeleportMist, body_pos, 1.8f * r_sc, up_v, 8.8f, es.rim_rgb, 1.15f, 1.65f * r_sc, 1.45f, 0.56f, high ? 34u : 18u);
                    } else if (ms.element == MagicElement::Light) {
                        const float pillar_v[3] = {0.0f, 7.2f * cs.blast_lift, 0.0f};
                        mg_emit(ms.key, 0x730u, kFxMote, body_pos, 2.6f * r_sc, pillar_v, 11.5f, es.core_rgb, 1.35f, 0.28f, 1.75f, 0.98f, high ? 104u : 52u);
                        mg_emit(ms.key, 0x731u, kFxEmber, body_pos, 1.6f * r_sc, pillar_v, 15.0f, es.primary_rgb, 1.15f, 0.16f, 1.25f, 0.96f, high ? 58u : 30u);
                        mg_emit(ms.key, 0x732u, kFxTeleportMist, floor_pos, 2.8f * r_sc, pillar_v, 7.8f, es.primary_rgb, 1.05f, 1.95f * r_sc, 1.65f, 0.64f, high ? 42u : 22u);
                    } else { // Acid
                        const float boil_v[3] = {0.0f, 3.2f * cs.blast_lift, 0.0f};
                        const float spray_v[3] = {0.0f, 5.2f, 0.0f};
                        mg_emit(ms.key, 0x740u, kFxTeleportMist, floor_pos, 2.4f * r_sc, boil_v, 10.5f, es.primary_rgb, 0.92f, 1.95f * r_sc, 2.15f, 0.74f, high ? 54u : 28u);
                        mg_emit(ms.key, 0x741u, kFxSmoke, floor_pos, 2.2f * r_sc, boil_v, 8.2f, es.rim_rgb, 0.65f, 1.85f * r_sc, 2.45f, 0.58f, high ? 32u : 16u);
                        mg_emit(ms.key, 0x742u, kFxEmber, body_pos, 1.5f * r_sc, spray_v, 14.0f, es.primary_rgb, 0.98f, 0.16f, 1.25f, 0.96f, high ? 68u : 34u);
                        mg_emit(ms.key, 0x743u, kFxMote,  floor_pos, 2.8f * r_sc, boil_v, 6.8f, es.core_rgb, 1.00f, 0.24f, 1.95f, 0.94f, high ? 48u : 24u);
                    }

                    // ---- PER-CHARACTER SIGNATURE FLOURISH ON BLAST ONSET (all 16 characters!)
                    const int cls = (ms.char_kind >= 0) ? (ms.char_kind & 7) : 2;
                    const float rx = std::cos(ms.heading), rz = -std::sin(ms.heading);
                    const float fx = std::sin(ms.heading), fz = std::cos(ms.heading);
                    if (cls == 0) {
                        // Warrior / Minotaur: fierce twin-arc volcanic war-rage spark wave
                        for (int s = -1; s <= 1; s += 2) {
                            const float p[3] = {body_pos[0] + rx * (2.0f * s), body_pos[1], body_pos[2] + rz * (2.0f * s)};
                            const float v[3] = {rx * (9.5f * s) + fx * 3.0f, 4.2f, rz * (9.5f * s) + fz * 3.0f};
                            mg_emit(ms.key, 0x780u + static_cast<uint64_t>(s + 1), kFxEmber, p, 0.7f, v, 5.5f, cs.is_twin ? twin_col : char_col, 1.65f, 0.17f, 1.05f, 0.98f, high ? 22u : 11u);
                        }
                    } else if (cls == 1) {
                        // Valkyrie / Falconess: majestic dual outstretched angelic/falcon wing plumes!
                        for (int s = -1; s <= 1; s += 2) {
                            for (int w = 0; w < 3; ++w) {
                                const float span = 1.6f + 1.4f * static_cast<float>(w);
                                const float p[3] = {body_pos[0] + rx * (span * s), body_pos[1] + 0.7f * static_cast<float>(w), body_pos[2] + rz * (span * s)};
                                const float v[3] = {rx * (4.8f * s), 5.8f + 1.2f * static_cast<float>(w), rz * (4.8f * s)};
                                mg_emit(ms.key, 0x784u + static_cast<uint64_t>((s + 1) * 4 + w), kFxMote, p, 0.45f, v, 2.2f, (w & 1) ? twin_col : char_col, 1.55f, 0.22f, 1.35f, 0.96f, high ? 10u : 5u);
                            }
                        }
                    } else if (cls == 2) {
                        // Wizard / Jackal: ascending triple-helix eldritch arcane spell-ribbons + astral starfield
                        for (int a = 0; a < 3; ++a) {
                            const float ang = ms.heading + static_cast<float>(a) * 2.094395f;
                            const float ox = std::cos(ang), oz = std::sin(ang);
                            const float p[3] = {body_pos[0] + ox * 2.4f, body_pos[1], body_pos[2] + oz * 2.4f};
                            const float v[3] = {-oz * 9.0f + ox * 3.0f, 6.2f, ox * 9.0f + oz * 3.0f};
                            mg_emit(ms.key, 0x790u + static_cast<uint64_t>(a), kFxTeleportArc, p, 0.55f, v, 3.0f, (a & 1) ? twin_col : char_col, 1.65f, 0.30f, 0.92f, 0.96f, high ? 14u : 7u);
                        }
                    } else if (cls == 3) {
                        // Archer / Tigress: whirling 4-spoke sylvan gale / claw vortex spirals
                        for (int a = 0; a < 4; ++a) {
                            const float ang = ms.heading + static_cast<float>(a) * 1.570796f;
                            const float ox = std::cos(ang), oz = std::sin(ang);
                            const float p[3] = {body_pos[0] + ox * 2.2f, body_pos[1] - 0.3f, body_pos[2] + oz * 2.2f};
                            const float v[3] = {-oz * 12.0f + ox * 5.5f, 3.2f, ox * 12.0f + oz * 5.5f};
                            mg_emit(ms.key, 0x796u + static_cast<uint64_t>(a), cs.is_twin ? kFxTeleportArc : kFxMote, p, 0.45f, v, 2.8f, (a & 1) ? twin_col : char_col, 1.55f, 0.22f, 1.05f, 0.96f, high ? 12u : 6u);
                        }
                    } else if (cls == 4) {
                        // Dwarf / Ogre: heavy tectonic forge-shatter shockwave + molten magma anvil sparks
                        mg_emit(ms.key, 0x79Bu, kFxShock, floor_pos, 0.08f, zero_v, 0.0f, cs.accent_rgb, 1.60f, (cs.is_twin ? 10.5f : 8.5f) * r_sc, 0.72f, 0.92f, 1u);
                        const float slam_v[3] = {0.0f, 3.6f, 0.0f};
                        mg_emit(ms.key, 0x79Cu, kFxEmber, floor_pos, 2.6f * r_sc, slam_v, 14.0f, cs.accent_rgb, 1.75f, 0.20f, 1.25f, 0.98f, high ? 40u : 20u);
                    } else if (cls == 5) {
                        // Knight / Unicorn: 4-way chivalric Templar starburst lance rays (prismatic for Unicorn!)
                        for (int a = 0; a < 4; ++a) {
                            const float ang = ms.heading + static_cast<float>(a) * 1.570796f;
                            const float ox = std::cos(ang), oz = std::sin(ang);
                            const float p[3] = {body_pos[0] + ox * 1.5f, body_pos[1] + 0.4f, body_pos[2] + oz * 1.5f};
                            const float v[3] = {ox * 13.5f, 3.8f, oz * 13.5f};
                            mg_emit(ms.key, 0x7A0u + static_cast<uint64_t>(a), kFxEmber, p, 0.35f, v, 2.4f, (a & 1) ? twin_col : char_col, 1.70f, 0.16f, 0.98f, 0.98f, high ? 12u : 6u);
                        }
                    } else if (cls == 6) {
                        // Sorceress / Medusa: coiling twin-serpent double-helix mystic mist & glowing orb spirals rising up!
                        for (int s = 0; s < 2; ++s) {
                            const float ang = ms.heading + static_cast<float>(s) * 3.141593f;
                            const float ox = std::cos(ang), oz = std::sin(ang);
                            const float p[3] = {body_pos[0] + ox * 2.4f, floor_pos[1] + 0.6f, body_pos[2] + oz * 2.4f};
                            const float v[3] = {-oz * 9.0f, 4.8f, ox * 9.0f};
                            mg_emit(ms.key, 0x7A6u + static_cast<uint64_t>(s), kFxMote, p, 0.55f, v, 3.2f, s == 0 ? char_col : twin_col, 1.05f, 0.26f, 1.25f, 0.96f, high ? 20u : 10u);
                            mg_emit(ms.key, 0x7A8u + static_cast<uint64_t>(s), kFxTeleportMist, p, 0.60f, v, 2.8f, s == 0 ? char_col : twin_col, 0.85f, 1.15f, 1.35f, 0.56f, high ? 12u : 6u);
                        }
                    } else {
                        // Jester / Hyena: wild carnival multi-colour firework explosion!
                        static constexpr float kCarnival[4][3] = {
                            {1.00f, 0.24f, 0.78f}, {1.00f, 0.90f, 0.18f}, {0.24f, 0.95f, 1.00f}, {0.58f, 1.00f, 0.24f}
                        };
                        const float pop_v[3] = {0.0f, 6.2f, 0.0f};
                        for (int c = 0; c < 4; ++c) {
                            mg_emit(ms.key, 0x7AAu + static_cast<uint64_t>(c), (c & 1) ? kFxMote : kFxEmber,
                                    body_pos, 1.4f, pop_v, 14.5f, kCarnival[c], 1.65f, 0.18f, 1.15f, 0.98f, high ? 12u : 6u);
                        }
                    }
                }

                // Sustained elemental crackling / boiling / ascending glow during active blast envelope
                if (ms.age < 1.25f) {
                    const float up_v[3] = {0.0f, ms.element == MagicElement::Light ? 5.2f : 3.2f, 0.0f};
                    const float disc_r = std::clamp(ms.area_radius * (0.18f + 0.32f * ms.phase), 2.5f, 9.5f);
                    if (ms.element == MagicElement::Fire) {
                        mg_emit(ms.key, 0x750u, kFxFlame, floor_pos, disc_r, up_v, 4.2f, es.primary_rgb, 1.40f, 1.15f, 0.72f, 0.85f, mg_rate(0x750u, high ? 34.0f : 18.0f));
                        mg_emit(ms.key, 0x751u, kFxEmber, floor_pos, disc_r, up_v, 6.8f, es.core_rgb, 1.45f, 0.11f, 1.05f, 0.92f, mg_rate(0x751u, high ? 38.0f : 20.0f));
                    } else if (ms.element == MagicElement::Electric) {
                        mg_emit(ms.key, 0x752u, kFxTeleportArc, body_pos, disc_r * 0.85f, up_v, 9.0f, es.core_rgb, 1.65f, 0.28f, 0.42f, 0.94f, mg_rate(0x752u, high ? 36.0f : 18.0f));
                        mg_emit(ms.key, 0x753u, kFxEmber, floor_pos, disc_r, up_v, 8.2f, es.primary_rgb, 1.55f, 0.10f, 0.72f, 0.94f, mg_rate(0x753u, high ? 40.0f : 20.0f));
                    } else if (ms.element == MagicElement::Light) {
                        mg_emit(ms.key, 0x754u, kFxMote, floor_pos, disc_r, up_v, 4.0f, es.core_rgb, 1.55f, 0.20f, 1.35f, 0.94f, mg_rate(0x754u, high ? 48.0f : 24.0f));
                        mg_emit(ms.key, 0x755u, kFxTeleportMist, floor_pos, disc_r * 0.75f, up_v, 3.2f, es.primary_rgb, 1.20f, 1.25f, 1.05f, 0.48f, mg_rate(0x755u, high ? 16.0f : 8.0f));
                    } else {
                        const float low_v[3] = {0.0f, 1.8f, 0.0f};
                        mg_emit(ms.key, 0x756u, kFxTeleportMist, floor_pos, disc_r, low_v, 3.8f, es.primary_rgb, 1.05f, 1.35f, 1.35f, 0.58f, mg_rate(0x756u, high ? 28.0f : 14.0f));
                        mg_emit(ms.key, 0x757u, kFxEmber, floor_pos, disc_r, up_v, 5.5f, es.core_rgb, 1.35f, 0.12f, 0.95f, 0.90f, mg_rate(0x757u, high ? 32.0f : 16.0f));
                    }
                }
            } else if (ms.mode == MagicMode::Shot) {
                // ---- B. THROWN MAGIC SHOT: streaking elemental comet trail + helical ribbons!
                const float trail_v[3] = {-ms.vel[0] * 0.18f, 1.2f, -ms.vel[2] * 0.18f};
                const FxKind core_k = (ms.element == MagicElement::Fire) ? kFxFlame
                                    : (ms.element == MagicElement::Electric) ? kFxTeleportArc
                                    : (ms.element == MagicElement::Light) ? kFxMote : kFxTeleportMist;
                mg_emit(ms.key, 0x760u, core_k, ms.pos, 0.65f, trail_v, 3.4f, es.primary_rgb, 1.55f,
                        ms.element == MagicElement::Electric ? 0.28f : (ms.element == MagicElement::Light ? 0.20f : 0.95f),
                        0.68f, 0.90f, mg_rate(0x760u, high ? 46.0f : 24.0f));
                mg_emit(ms.key, 0x761u, kFxEmber, ms.pos, 0.55f, trail_v, 5.8f, es.core_rgb, 1.50f, 0.11f, 0.72f, 0.96f, mg_rate(0x761u, high ? 42.0f : 22.0f));
                mg_emit(ms.key, 0x762u, kFxTeleportArc, ms.pos, 0.45f, trail_v, 4.2f, char_col, 1.35f, 0.22f, 0.42f, 0.88f, mg_rate(0x762u, high ? 22.0f : 12.0f));
            } else if (ms.mode == MagicMode::Shield) {
                // ---- C. TURBO + MAGIC SHIELD RING: swirling 3-arm elemental storm vortex orbiting the hero!
                if (ms.onset) {
                    mg_emit(ms.key, 0x770u, kFxShock, floor_pos, 0.08f, zero_v, 0.0f, es.primary_rgb, 1.55f, 5.6f, 0.52f, 0.94f, 1u);
                    mg_emit(ms.key, 0x771u, kFxFlash, body_pos, 0.30f, zero_v, 0.0f, es.core_rgb, 1.50f, 3.6f, 0.28f, 0.90f, 1u);
                }
                const float r_ring = std::clamp(ms.radius * 0.78f, 3.4f, 6.2f);
                const int arms = high ? 3 : 2;
                for (int arm = 0; arm < arms; ++arm) {
                    const float ang = orbit + static_cast<float>(arm) * (6.283185f / static_cast<float>(arms));
                    const float ox = std::cos(ang), oz = std::sin(ang);
                    const float tx = -oz, tz = ox;
                    const float apos[3] = {ms.feet[0] + ox * r_ring, ms.feet[1] + 0.55f + 0.65f * static_cast<float>(arm), ms.feet[2] + oz * r_ring};
                    const float avel[3] = {tx * 8.4f, 1.65f, tz * 8.4f};
                    const FxKind pk = (ms.element == MagicElement::Fire) ? kFxFlame
                                    : (ms.element == MagicElement::Electric) ? kFxTeleportArc
                                    : (ms.element == MagicElement::Light) ? kFxMote : kFxTeleportMist;
                    mg_emit(ms.key, 0x772u + static_cast<uint64_t>(arm), pk, apos, 0.45f, avel, 2.2f,
                            (arm == 2) ? char_col : es.primary_rgb, 1.45f,
                            ms.element == MagicElement::Electric ? 0.26f : (ms.element == MagicElement::Light ? 0.19f : 0.82f),
                            0.62f, 0.88f, mg_rate(0x772u + static_cast<uint64_t>(arm), high ? 20.0f : 11.0f));
                }
                const float up_m[3] = {0.0f, 2.4f, 0.0f};
                mg_emit(ms.key, 0x778u, kFxEmber, floor_pos, r_ring, up_m, 3.8f, es.core_rgb, 1.40f, 0.10f, 0.78f, 0.90f, mg_rate(0x778u, high ? 24.0f : 12.0f));
            } else if (ms.mode == MagicMode::Cast) {
                // ---- D. CAST FLASH / WIND-UP: converging arcane swirl around the casting hero!
                if (ms.onset) {
                    mg_emit(ms.key, 0x7B0u, kFxShock, floor_pos, 0.06f, zero_v, 0.0f, char_col, 1.45f, 4.2f, 0.42f, 0.90f, 1u);
                    const float up_c[3] = {0.0f, 4.6f, 0.0f};
                    mg_emit(ms.key, 0x7B1u, kFxMote, floor_pos, 2.4f, up_c, 4.5f, char_col, 1.50f, 0.16f, 0.85f, 0.94f, high ? 24u : 12u);
                }
            } else if (ms.mode == MagicMode::Orbit) {
                // ---- E. LIGHT BLAST ORBITING ORBS (MP_LIGHTREVOLVE)
                const float up_o[3] = {0.0f, 2.2f, 0.0f};
                mg_emit(ms.key, 0x7B8u, kFxMote, ms.pos, 0.85f, up_o, 2.6f, es.core_rgb, 1.55f, 0.18f, 0.95f, 0.94f, mg_rate(0x7B8u, high ? 28.0f : 14.0f));
            }
        }
    }

    // ---- Enhanced Turbo, Team Combo, Rage Aura & Power-Up Attacks: all 16 characters x 23 special kinds (scene_turbo_fx.h)
    if (full && particles && turbo_fx.any()) {
        const uint32_t tb_cap = high ? 520u : 260u;
        uint32_t tb_spent = 0;
        auto tb_emit = [&](uint64_t key, uint64_t salt, FxKind kind, const float pos[3], float rad, const float vel[3],
                           float spread_v, const float rgb[3], float heat, float size, float life, float opacity, uint32_t n) {
            if (!n || tb_spent >= tb_cap) return;
            n = std::min(n, tb_cap - tb_spent);
            if (!n) return;
            tb_spent += n;
            fx_group(kind, pos, rad, vel, spread_v, rgb, heat, size, life, opacity, n,
                     fx_hash(static_cast<uint32_t>(key), static_cast<uint32_t>(salt), fxr.frame));
        };
        const float zero_v[3] = {0.0f, 0.0f, 0.0f};
        static constexpr float kCarnivalPal[4][3] = {
            {1.00f, 0.84f, 0.22f}, // antique gold
            {0.96f, 0.24f, 0.72f}, // carnival magenta
            {0.24f, 0.92f, 1.00f}, // arcane cyan
            {0.58f, 1.00f, 0.34f}, // jester chartreuse
        };
        for (const TurboSite& ts : turbo_fx.sites()) {
            const TurboCharStyle& cs = turbo_char_style(ts.char_kind);
            const int cls = cs.base_class & 7;
            const float inten = std::clamp(ts.intensity, 0.05f, 1.5f);
            const float floor_pos[3] = {ts.feet[0], ts.feet[1] + 0.28f, ts.feet[2]};
            const float body_pos[3]  = {ts.pos[0], std::max(ts.pos[1], ts.feet[1] + 2.2f), ts.pos[2]};
            const float fx = std::sin(ts.heading), fz = std::cos(ts.heading);
            const float rx = std::cos(ts.heading), rz = -std::sin(ts.heading);
            const float front_pos[3] = {body_pos[0] + fx * 2.4f, body_pos[1], body_pos[2] + fz * 2.4f};
            const float orbit = fxr.now * (4.6f + std::fabs(cs.spin_rate) * 1.4f) + static_cast<float>(ts.key & 0xFFu) * 0.53f;
            auto tb_rate = [&](uint64_t salt, float per_sec) {
                return fxr.book.accumulate(ts.key ^ salt, per_sec * std::max(inten, 0.20f) * scale, fxr.dt, fxr.frame);
            };
            const float* c_prim = cs.primary_rgb;
            const float* c_acc  = cs.is_twin ? cs.twin_rgb : cs.accent_rgb;

            // ---- 1. TURBO A / B / C & COMBO FINISHER (class-signature dark-gothic bursts + sustained arcs!)
            if (ts.kind == TurboKind::TurboA || ts.kind == TurboKind::TurboB ||
                ts.kind == TurboKind::TurboC || ts.kind == TurboKind::ComboFinisher) {
                const bool is_a = (ts.kind == TurboKind::TurboA);
                const bool is_c = (ts.kind == TurboKind::TurboC || ts.kind == TurboKind::ComboFinisher);
                const float tier_sc = is_c ? 1.35f : (is_a ? 0.68f : 1.00f);
                const uint32_t mul = is_c ? (high ? 3u : 2u) : (is_a ? 1u : (high ? 2u : 1u));

                if (ts.onset) {
                    tb_emit(ts.key, 0x901u, kFxFlash, is_a ? front_pos : body_pos, 0.25f, zero_v, 0.0f,
                            cs.core_rgb, is_c ? 1.55f : 1.35f, (is_c ? 4.4f : is_a ? 2.2f : 3.2f) * cs.scale, is_c ? 0.32f : 0.22f, 0.92f, 1u);
                    tb_emit(ts.key, 0x902u, kFxShock, floor_pos, 0.08f, zero_v, 0.0f,
                            c_prim, 1.40f, (is_c ? 8.2f : is_a ? 3.8f : 5.8f) * cs.scale, is_c ? 0.56f : 0.36f, 0.92f, 1u);
                    if (is_c || cs.is_twin) {
                        tb_emit(ts.key, 0x903u, kFxShock, floor_pos, 0.08f, zero_v, 0.0f,
                                c_acc, 1.30f, (is_c ? 6.4f : 4.2f) * cs.scale, is_c ? 0.74f : 0.48f, 0.82f, 1u);
                    }

                    // Class-tailored dark-gothic onset spectacle (all 8 classes + 8 twin variants!)
                    if (cls == 0) {
                        // Warrior / Minotaur: forged molten axe cleave flames, sparks & volcanic ash
                        const float v_arc[3] = {fx * 8.5f, 4.4f * cs.plume_lift, fz * 8.5f};
                        tb_emit(ts.key, 0x910u, kFxFlame, front_pos, 1.3f * tier_sc, v_arc, 9.5f * tier_sc, c_prim, 1.55f, 1.35f * tier_sc, 0.85f, 0.94f, 14u * mul);
                        tb_emit(ts.key, 0x911u, kFxEmber, front_pos, 1.1f * tier_sc, v_arc, 14.5f * tier_sc, cs.core_rgb, 1.55f, 0.14f, 1.25f, 0.98f, 20u * mul);
                        if (!is_a) tb_emit(ts.key, 0x912u, kFxAsh, floor_pos, 2.2f * tier_sc, zero_v, 8.5f, c_acc, 0.72f, 0.16f, 1.85f, 0.86f, 12u * mul);
                    } else if (cls == 1) {
                        // Valkyrie / Falconess: glacial frost shards + sweeping dual-wing ascending feather motes
                        for (int s = -1; s <= 1; s += 2) {
                            const float wp[3] = {body_pos[0] + rx * (2.2f * s) + fx * 1.0f, body_pos[1] + 0.5f, body_pos[2] + rz * (2.2f * s) + fz * 1.0f};
                            const float wv[3] = {rx * (6.2f * s) + fx * 4.0f, 5.4f * cs.plume_lift, rz * (6.2f * s) + fz * 4.0f};
                            tb_emit(ts.key, 0x914u + static_cast<uint64_t>(s + 1), kFxMote, wp, 0.65f * tier_sc, wv, 4.2f, (s > 0) ? c_acc : c_prim, 1.30f, 0.24f, 1.30f, 0.96f, 10u * mul);
                        }
                        const float ice_v[3] = {fx * 6.5f, 3.8f, fz * 6.5f};
                        tb_emit(ts.key, 0x917u, kFxTeleportMist, front_pos, 1.6f * tier_sc, ice_v, 7.2f, c_prim, 1.05f, 1.45f * tier_sc, 1.35f, 0.58f, 10u * mul);
                        tb_emit(ts.key, 0x918u, kFxEmber, front_pos, 1.2f * tier_sc, ice_v, 13.0f, cs.core_rgb, 1.35f, 0.13f, 1.05f, 0.96f, 14u * mul);
                    } else if (cls == 2) {
                        // Wizard / Jackal: rising triple-helix gilded arcane arcs & mystic gold-violet stardust
                        for (int a = 0; a < 3; ++a) {
                            const float ang = ts.heading + static_cast<float>(a) * 2.094395f;
                            const float ox = std::cos(ang), oz = std::sin(ang);
                            const float hp[3] = {body_pos[0] + ox * (1.8f * tier_sc), body_pos[1], body_pos[2] + oz * (1.8f * tier_sc)};
                            const float hv[3] = {-oz * 8.5f + ox * 3.0f, 5.8f * cs.plume_lift, ox * 8.5f + oz * 3.0f};
                            tb_emit(ts.key, 0x91Au + static_cast<uint64_t>(a), kFxTeleportArc, hp, 0.55f, hv, 3.5f, (a & 1) ? c_acc : c_prim, 1.40f, 0.28f * tier_sc, 0.85f, 0.95f, 7u * mul);
                        }
                        const float up_m[3] = {0.0f, 5.2f, 0.0f};
                        tb_emit(ts.key, 0x91Eu, kFxMote, body_pos, 2.0f * tier_sc, up_m, 9.5f, cs.core_rgb, 1.25f, 0.22f, 1.45f, 0.96f, 16u * mul);
                    } else if (cls == 3) {
                        // Archer / Tigress: whirling 4-spoke sylvan emerald-gold wind vortex / claw streaks
                        for (int a = 0; a < 4; ++a) {
                            const float ang = ts.heading + static_cast<float>(a) * 1.570796f;
                            const float ox = std::cos(ang), oz = std::sin(ang);
                            const float vp[3] = {body_pos[0] + ox * (1.8f * tier_sc), body_pos[1] - 0.2f, body_pos[2] + oz * (1.8f * tier_sc)};
                            const float vv[3] = {-oz * 11.0f + ox * 5.0f, 3.4f * cs.plume_lift, ox * 11.0f + oz * 5.0f};
                            tb_emit(ts.key, 0x920u + static_cast<uint64_t>(a), cs.is_twin ? kFxTeleportArc : kFxMote, vp, 0.45f, vv, 2.8f, (a & 1) ? c_acc : c_prim, 1.30f, 0.22f, 1.05f, 0.96f, 6u * mul);
                        }
                        const float g_v[3] = {fx * 5.0f, 2.8f, fz * 5.0f};
                        tb_emit(ts.key, 0x925u, kFxTeleportMist, floor_pos, 2.0f * tier_sc, g_v, 7.5f, c_prim, 0.95f, 1.35f * tier_sc, 1.35f, 0.56f, 10u * mul);
                    } else if (cls == 4) {
                        // Dwarf / Ogre: seismic tectonic lava-crack quake, heavy molten sparks & volcanic dust
                        const float q_v[3] = {fx * 4.5f, 4.8f * cs.plume_lift, fz * 4.5f};
                        tb_emit(ts.key, 0x928u, kFxEmber, floor_pos, 2.2f * tier_sc, q_v, 14.5f * tier_sc, c_prim, 1.65f, 0.20f, 1.35f, 0.98f, 22u * mul);
                        tb_emit(ts.key, 0x929u, kFxFlame, floor_pos, 1.8f * tier_sc, q_v, 8.5f, c_acc, 1.45f, 1.25f * tier_sc, 0.90f, 0.92f, 12u * mul);
                        tb_emit(ts.key, 0x92Au, kFxSmoke, floor_pos, 2.4f * tier_sc, q_v, 7.2f, cs.smoke_rgb, 0.65f, 1.75f * tier_sc, 1.95f, 0.62f, 10u * mul);
                    } else if (cls == 5) {
                        // Knight / Unicorn: razor-sharp metallic chrome spark showers & 4-way Templar lance rays
                        for (int a = 0; a < 4; ++a) {
                            const float ang = ts.heading + static_cast<float>(a) * 1.570796f;
                            const float ox = std::cos(ang), oz = std::sin(ang);
                            const float lp[3] = {body_pos[0] + ox * 1.4f, body_pos[1] + 0.3f, body_pos[2] + oz * 1.4f};
                            const float lv[3] = {ox * (13.0f * tier_sc), 3.6f, oz * (13.0f * tier_sc)};
                            tb_emit(ts.key, 0x930u + static_cast<uint64_t>(a), kFxEmber, lp, 0.35f, lv, 2.8f, (a & 1) ? c_acc : cs.core_rgb, 1.50f, 0.16f, 0.95f, 0.98f, 8u * mul);
                        }
                        const float sp_v[3] = {fx * 7.5f, 4.0f, fz * 7.5f};
                        tb_emit(ts.key, 0x935u, kFxTeleportArc, front_pos, 1.4f * tier_sc, sp_v, 12.0f, c_prim, 1.45f, 0.26f * tier_sc, 0.62f, 0.96f, 10u * mul);
                    } else if (cls == 6) {
                        // Sorceress / Medusa: coiling twin-serpent toxic emerald-amethyst mist & venom spores
                        for (int s = 0; s < 2; ++s) {
                            const float ang = ts.heading + static_cast<float>(s) * 3.141593f;
                            const float ox = std::cos(ang), oz = std::sin(ang);
                            const float sp[3] = {body_pos[0] + ox * (2.1f * tier_sc), floor_pos[1] + 0.6f, body_pos[2] + oz * (2.1f * tier_sc)};
                            const float sv[3] = {-oz * 8.8f, 4.4f * cs.plume_lift, ox * 8.8f};
                            tb_emit(ts.key, 0x938u + static_cast<uint64_t>(s), kFxMote, sp, 0.55f, sv, 3.2f, s == 0 ? c_prim : c_acc, 1.05f, 0.25f, 1.25f, 0.96f, 11u * mul);
                            tb_emit(ts.key, 0x93Au + static_cast<uint64_t>(s), kFxTeleportMist, sp, 0.75f * tier_sc, sv, 3.6f, s == 0 ? c_prim : c_acc, 0.88f, 1.35f * tier_sc, 1.55f, 0.66f, 9u * mul);
                        }
                        const float v_up[3] = {0.0f, 4.2f, 0.0f};
                        tb_emit(ts.key, 0x93Cu, kFxEmber, body_pos, 1.5f * tier_sc, v_up, 12.0f, cs.core_rgb, 1.02f, 0.14f, 1.15f, 0.96f, 14u * mul);
                    } else {
                        // Jester / Hyena: stylised dark-carnival 4-colour comic fireworks & cel puffs (ZERO gritty fire!)
                        const float pop_v[3] = {0.0f, 5.8f * cs.plume_lift, 0.0f};
                        for (int c = 0; c < 4; ++c) {
                            tb_emit(ts.key, 0x940u + static_cast<uint64_t>(c), (c & 1) ? kFxMote : kFxEmber,
                                    body_pos, 1.2f * tier_sc, pop_v, 14.0f * tier_sc, kCarnivalPal[c], 1.35f, (c & 1) ? 0.24f : 0.16f, 1.15f, 0.98f, 7u * mul);
                        }
                        tb_emit(ts.key, 0x945u, kFxTeleportMist, body_pos, 1.5f * tier_sc, pop_v, 7.5f, cs.primary_rgb, 1.05f, 1.25f * tier_sc, 1.15f, 0.54f, 8u * mul);
                    }
                }

                // Sustained trail / crackling aura during active Turbo B/C & Finisher window
                if (!is_a && ts.age < (is_c ? 1.05f : 0.62f)) {
                    const float disc_r = std::clamp(ts.radius * (0.28f + 0.35f * ts.phase), 1.8f, 7.2f);
                    const float up_s[3] = {fx * 2.5f, 3.4f * cs.plume_lift, fz * 2.5f};
                    const FxKind sust_k = (cls == 0 || cls == 4) ? kFxFlame
                                        : (cls == 2 || cls == 5) ? kFxTeleportArc
                                        : (cls == 6) ? kFxTeleportMist : kFxMote;
                    const float sust_sz = (sust_k == kFxFlame || sust_k == kFxTeleportMist) ? 1.05f : (sust_k == kFxTeleportArc ? 0.24f : 0.20f);
                    tb_emit(ts.key, 0x950u, sust_k, floor_pos, disc_r, up_s, 5.2f, c_prim, 1.25f, sust_sz, 0.78f, 0.88f,
                            tb_rate(0x950u, is_c ? (high ? 34.0f : 18.0f) : (high ? 22.0f : 12.0f)));
                    tb_emit(ts.key, 0x951u, kFxEmber, floor_pos, disc_r, up_s, 7.0f, c_acc, 1.30f, 0.11f, 0.88f, 0.92f,
                            tb_rate(0x951u, is_c ? (high ? 30.0f : 16.0f) : (high ? 18.0f : 10.0f)));
                }
            } else if (ts.kind == TurboKind::RageAura) {
                // ---- 2. RAGE AURA (30 / 60 / 100 + threshold crossing burst!)
                if (ts.onset) {
                    tb_emit(ts.key, 0x960u, kFxShock, floor_pos, 0.06f, zero_v, 0.0f, c_prim, 1.35f, 3.2f + 1.2f * static_cast<float>(ts.tier), 0.42f, 0.90f, 1u);
                    const float burst_v[3] = {0.0f, 4.8f, 0.0f};
                    tb_emit(ts.key, 0x961u, kFxMote, floor_pos, 1.6f, burst_v, 4.8f, c_acc, 1.35f, 0.18f, 0.85f, 0.94f, high ? 18u : 10u);
                }
                const float r_aura = 1.45f + 0.40f * static_cast<float>(ts.tier);
                const float ox = std::cos(orbit), oz = std::sin(orbit);
                const float ap[3] = {ts.feet[0] + ox * r_aura, ts.feet[1] + 0.45f, ts.feet[2] + oz * r_aura};
                const float av[3] = {-oz * 3.8f, 2.2f + 0.8f * static_cast<float>(ts.tier), ox * 3.8f};
                const float rate_r = (ts.tier >= 3u ? 22.0f : ts.tier == 2u ? 12.0f : 6.0f) * (high ? 1.35f : 0.80f);
                const FxKind rk = (cls == 0 || cls == 4) ? kFxEmber : (cls == 2 || cls == 5) ? kFxTeleportArc : kFxMote;
                tb_emit(ts.key, 0x962u, rk, ap, 0.42f, av, 1.6f, (ts.tier >= 3u && cs.is_twin) ? c_acc : c_prim,
                        1.30f, rk == kFxTeleportArc ? 0.18f : (rk == kFxMote ? 0.15f : 0.11f), 0.72f, 0.88f, tb_rate(0x962u, rate_r));
            } else if (ts.kind == TurboKind::ComboSetup || ts.kind == TurboKind::ComboActive) {
                // ---- 3. TEAM COMBOS: glowing tether stream between initiator & partner + carry wake!
                if (ts.onset) {
                    tb_emit(ts.key, 0x970u, kFxShock, floor_pos, 0.08f, zero_v, 0.0f, c_prim, 1.45f, 5.2f, 0.48f, 0.92f, 1u);
                }
                const float dx = ts.partner_pos[0] - body_pos[0], dy = ts.partner_pos[1] - body_pos[1], dz = ts.partner_pos[2] - body_pos[2];
                const float d2 = dx * dx + dy * dy + dz * dz;
                if (ts.partner_slot >= 0 && d2 > 0.25f && d2 < 2500.0f) {
                    const float t_frac = std::fmod(fxr.now * 2.4f + static_cast<float>(ts.key & 31u) * 0.13f, 1.0f);
                    const float tp[3] = {body_pos[0] + dx * t_frac, body_pos[1] + dy * t_frac + 0.5f, body_pos[2] + dz * t_frac};
                    const float tv[3] = {dx * 0.9f, 2.2f, dz * 0.9f};
                    tb_emit(ts.key, 0x971u, kFxMote, tp, 0.45f, tv, 2.6f, c_prim, 1.40f, 0.22f, 0.55f, 0.96f, tb_rate(0x971u, high ? 28.0f : 16.0f));
                    tb_emit(ts.key, 0x972u, kFxTeleportArc, tp, 0.35f, tv, 3.2f, c_acc, 1.45f, 0.24f, 0.38f, 0.92f, tb_rate(0x972u, high ? 18.0f : 10.0f));
                }
                const float wv[3] = {-ts.vel[0] * 0.20f, 2.8f, -ts.vel[2] * 0.20f};
                tb_emit(ts.key, 0x973u, (cls == 0 || cls == 4) ? kFxFlame : (cls == 6 ? kFxTeleportMist : kFxMote),
                        body_pos, 1.1f, wv, 4.5f, c_prim, 1.35f, (cls == 0 || cls == 4 || cls == 6) ? 0.95f : 0.22f, 0.72f, 0.90f,
                        tb_rate(0x973u, high ? 28.0f : 16.0f));
            } else if (ts.kind == TurboKind::BreathFire || ts.kind == TurboKind::BreathElec || ts.kind == TurboKind::BreathAcid) {
                // ---- 4. ELEMENTAL BREATHS: roaring forward-streaming 3D particle cone along heading!
                const float mouth[3] = {body_pos[0] + fx * 1.4f, body_pos[1] + 0.4f, body_pos[2] + fz * 1.4f};
                const float jet_v[3] = {fx * 18.5f, 0.8f, fz * 18.5f};
                if (ts.kind == TurboKind::BreathFire) {
                    const float rgb_f[3] = {1.00f, 0.44f, 0.08f}, rgb_c[3] = {1.00f, 0.90f, 0.55f};
                    tb_emit(ts.key, 0x980u, kFxFlame, mouth, 0.75f, jet_v, 4.6f, rgb_f, 1.60f, 1.35f, 0.68f, 0.95f, tb_rate(0x980u, high ? 56.0f : 30.0f));
                    tb_emit(ts.key, 0x981u, kFxEmber, mouth, 0.65f, jet_v, 7.2f, rgb_c, 1.55f, 0.13f, 0.78f, 0.98f, tb_rate(0x981u, high ? 48.0f : 26.0f));
                } else if (ts.kind == TurboKind::BreathElec) {
                    const float rgb_e[3] = {0.36f, 0.84f, 1.00f}, rgb_c[3] = {0.88f, 0.98f, 1.00f};
                    tb_emit(ts.key, 0x982u, kFxTeleportArc, mouth, 0.75f, jet_v, 6.4f, rgb_c, 1.70f, 0.34f, 0.44f, 0.98f, tb_rate(0x982u, high ? 52.0f : 28.0f));
                    tb_emit(ts.key, 0x983u, kFxEmber, mouth, 0.65f, jet_v, 9.0f, rgb_e, 1.60f, 0.12f, 0.62f, 0.98f, tb_rate(0x983u, high ? 48.0f : 26.0f));
                } else {
                    const float rgb_a[3] = {0.34f, 1.00f, 0.20f}, rgb_c[3] = {0.84f, 1.00f, 0.52f};
                    tb_emit(ts.key, 0x984u, kFxTeleportMist, mouth, 0.85f, jet_v, 4.8f, rgb_a, 1.02f, 1.45f, 0.92f, 0.78f, tb_rate(0x984u, high ? 46.0f : 24.0f));
                    tb_emit(ts.key, 0x985u, kFxMote, mouth, 0.70f, jet_v, 6.2f, rgb_c, 1.08f, 0.20f, 0.82f, 0.96f, tb_rate(0x985u, high ? 40.0f : 22.0f));
                }
            } else if (ts.kind == TurboKind::HammerChop) {
                // ---- 5. HAMMER CHOP: earth-shattering volcanic quake & flying forged rock sparks!
                const float impact[3] = {ts.feet[0] + fx * 2.8f, ts.feet[1] + 0.35f, ts.feet[2] + fz * 2.8f};
                const float rgb_h[3] = {1.00f, 0.54f, 0.12f}, rgb_c[3] = {1.00f, 0.92f, 0.62f};
                if (ts.onset) {
                    tb_emit(ts.key, 0x990u, kFxShock, impact, 0.08f, zero_v, 0.0f, rgb_h, 1.60f, 7.6f, 0.55f, 0.96f, 1u);
                    tb_emit(ts.key, 0x991u, kFxFlash, impact, 0.30f, zero_v, 0.0f, rgb_c, 1.60f, 3.8f, 0.28f, 0.94f, 1u);
                    const float up_h[3] = {fx * 3.5f, 6.2f, fz * 3.5f};
                    tb_emit(ts.key, 0x992u, kFxEmber, impact, 1.6f, up_h, 15.5f, rgb_h, 1.65f, 0.20f, 1.35f, 0.98f, high ? 56u : 28u);
                    tb_emit(ts.key, 0x993u, kFxSmoke, impact, 2.0f, up_h, 8.2f, cs.smoke_rgb, 0.72f, 1.75f, 1.85f, 0.68f, high ? 28u : 14u);
                }
            } else if (ts.kind == TurboKind::SuperShot || ts.kind == TurboKind::GauntletElec || ts.kind == TurboKind::GauntletAcid) {
                // ---- 6. SUPER SHOT & BOSS GAUNTLETS: sonic launch cone + elemental bolt surge!
                const float rgb_s[3] = {
                    ts.kind == TurboKind::GauntletElec ? 0.42f : (ts.kind == TurboKind::GauntletAcid ? 0.36f : 0.76f),
                    ts.kind == TurboKind::GauntletElec ? 0.86f : 1.00f,
                    ts.kind == TurboKind::GauntletElec ? 1.00f : (ts.kind == TurboKind::GauntletAcid ? 0.22f : 0.42f)
                };
                const float sv[3] = {fx * 16.0f, 1.2f, fz * 16.0f};
                if (ts.onset) {
                    tb_emit(ts.key, 0x9A0u, kFxFlash, front_pos, 0.25f, zero_v, 0.0f, rgb_s, 1.55f, 2.8f, 0.22f, 0.94f, 1u);
                    tb_emit(ts.key, 0x9A1u, ts.kind == TurboKind::GauntletAcid ? kFxTeleportMist : kFxTeleportArc,
                            front_pos, 0.55f, sv, 5.0f, rgb_s, 1.50f, ts.kind == TurboKind::GauntletAcid ? 0.95f : 0.28f, 0.52f, 0.96f, high ? 24u : 12u);
                }
                tb_emit(ts.key, 0x9A2u, kFxEmber, front_pos, 0.50f, sv, 5.5f, rgb_s, 1.45f, 0.13f, 0.58f, 0.94f, tb_rate(0x9A2u, high ? 28.0f : 14.0f));
            } else if (ts.kind == TurboKind::FireShield || ts.kind == TurboKind::LightShield) {
                // ---- 7. FIRE SHIELD & LIGHTNING SHIELD: orbiting elemental vortex + impact burst on hit absorb!
                const bool fire = (ts.kind == TurboKind::FireShield);
                const float rgb_sh[3] = {fire ? 1.00f : 0.36f, fire ? 0.44f : 0.82f, fire ? 0.08f : 1.00f};
                if (ts.onset) {
                    tb_emit(ts.key, 0x9B0u, kFxShock, floor_pos, 0.08f, zero_v, 0.0f, rgb_sh, 1.55f, 5.4f, 0.46f, 0.94f, 1u);
                    tb_emit(ts.key, 0x9B1u, kFxEmber, body_pos, 1.2f, zero_v, 13.5f, rgb_sh, 1.60f, 0.14f, 0.95f, 0.98f, high ? 32u : 16u);
                }
                const float r_s = 2.6f;
                for (int arm = 0; arm < 2; ++arm) {
                    const float ang = orbit + static_cast<float>(arm) * 3.141593f;
                    const float ox = std::cos(ang), oz = std::sin(ang);
                    const float sp[3] = {ts.feet[0] + ox * r_s, ts.feet[1] + 1.0f + 0.7f * static_cast<float>(arm), ts.feet[2] + oz * r_s};
                    const float sv[3] = {-oz * 7.2f, 1.5f, ox * 7.2f};
                    tb_emit(ts.key, 0x9B2u + static_cast<uint64_t>(arm), fire ? kFxFlame : kFxTeleportArc, sp, 0.35f, sv, 2.0f,
                            rgb_sh, 1.45f, fire ? 0.72f : 0.24f, 0.52f, 0.88f, tb_rate(0x9B2u + static_cast<uint64_t>(arm), high ? 16.0f : 9.0f));
                }
            } else if (ts.kind == TurboKind::AntiDeathRevive) {
                // ---- 8. ANTI-DEATH REVIVE: majestic ascending cathedral golden resurrection pillar!
                const float rgb_g[3] = {1.00f, 0.92f, 0.46f}, rgb_w[3] = {1.00f, 0.98f, 0.86f};
                const float up_r[3] = {0.0f, 7.6f, 0.0f};
                if (ts.onset) {
                    tb_emit(ts.key, 0x9C0u, kFxShock, floor_pos, 0.08f, zero_v, 0.0f, rgb_g, 1.60f, 8.4f, 0.64f, 0.96f, 1u);
                    tb_emit(ts.key, 0x9C1u, kFxFlash, body_pos, 0.35f, zero_v, 0.0f, rgb_w, 1.70f, 4.8f, 0.38f, 0.96f, 1u);
                    tb_emit(ts.key, 0x9C2u, kFxMote, floor_pos, 2.4f, up_r, 8.5f, rgb_w, 1.45f, 0.28f, 1.75f, 0.98f, high ? 64u : 32u);
                }
                tb_emit(ts.key, 0x9C3u, kFxMote, floor_pos, 2.0f, up_r, 4.5f, rgb_g, 1.40f, 0.22f, 1.35f, 0.94f, tb_rate(0x9C3u, high ? 36.0f : 18.0f));
            } else {
                // ---- 9. INVULNERABILITY, REFLECT ARMOR, PHOENIX, SPEED, TRANSFORM BURST
                const float rgb_p[3] = {
                    (ts.kind == TurboKind::InvulnGold || ts.kind == TurboKind::Phoenix) ? 1.00f : (ts.kind == TurboKind::TransformBurst ? c_prim[0] : 0.82f),
                    (ts.kind == TurboKind::InvulnGold) ? 0.88f : (ts.kind == TurboKind::Phoenix ? 0.48f : (ts.kind == TurboKind::TransformBurst ? c_prim[1] : 0.92f)),
                    (ts.kind == TurboKind::InvulnGold) ? 0.36f : (ts.kind == TurboKind::Phoenix ? 0.12f : (ts.kind == TurboKind::TransformBurst ? c_prim[2] : 1.00f))
                };
                if (ts.onset && ts.kind == TurboKind::TransformBurst) {
                    const float up_t[3] = {0.0f, 4.2f, 0.0f};
                    tb_emit(ts.key, 0x9D0u, kFxShock, floor_pos, 0.08f, zero_v, 0.0f, rgb_p, 1.35f, 4.6f, 0.46f, 0.90f, 1u);
                    tb_emit(ts.key, 0x9D1u, kFxMote, body_pos, 1.6f, up_t, 7.2f, rgb_p, 1.35f, 0.22f, 1.05f, 0.96f, high ? 32u : 16u);
                }
                const float up_a[3] = {-ts.vel[0] * 0.22f, 2.0f, -ts.vel[2] * 0.22f};
                tb_emit(ts.key, 0x9D2u, (ts.kind == TurboKind::Phoenix) ? kFxEmber : kFxMote,
                        body_pos, 1.4f, up_a, 2.8f, rgb_p, 1.35f, 0.16f, 0.72f, 0.88f, tb_rate(0x9D2u, high ? 14.0f : 8.0f));
            }
        }
    }

    // ---- living air & dynamic realm weather (scene_weather.h)
    if ((full || weather_level > 0) && fxr.gpu->has_particles() && (f.state.game_state == 0x400fu || f.state.game_state == 0x400bu)) {
        static const float air_scale = [] {
            const char* e = std::getenv("GDL_SCENE_LIVING_AIR");
            return (e && *e) ? std::clamp(static_cast<float>(std::atof(e)), 0.0f, 3.0f) : 1.0f;
        }();
        const int realm = sky_realm_of(ram, f);
        const int level = static_cast<int>(ram.u32(0x8021CBE8u) & 255u);
        // focus point: camera target (playfield center), falling back to 28 units in front of camera
        float focus[3] = {f.camera.target[0], f.camera.target[1], f.camera.target[2]};
        if (focus[0] == 0.0f && focus[1] == 0.0f && focus[2] == 0.0f) {
            const float local_fwd[3] = {0.0f, 0.0f, 28.0f};
            to_world(local_fwd, focus);
        }
        const float floor_y = f.gore.has_floor ? f.gore.floor_y : (focus[1] - 4.0f);
        scene_wind_ensure_realm(realm, f.state.game_time, focus[0], focus[2]);
        const SceneWind& w = scene_wind();
        const float gust = scene_wind_gust(f.state.game_time, focus[0], focus[2]);
        const float wx = w.dir[0] * w.speed * (0.55f + 0.95f * gust);
        const float wz = w.dir[1] * w.speed * (0.55f + 0.95f * gust);
        if (cur_weather.kind != weather::kDry && cur_weather.intensity > 0.05f) {
            const bool prime = fxr.reset_pool || fxr.last_weather != cur_weather.kind;
            const bool detailed = weather_level >= 2;
            const float sweep = w.speed * (0.62f + 1.15f * cur_weather.gust);
            const float density = cur_weather.intensity * std::clamp(adaptive_scale_, 0.55f, 1.0f);
            // Start upwind of the action. Independent vertical spread keeps spray and spindrift low.
            auto wx_emit = [&](uint32_t salt, FxKind kind, float rate, float radius, float height, float half_height,
                               float wind, float rise, float spread, const float rgb[3], float heat, float size, float life, float opacity) {
                if (fxr.groups.size() >= GpuFx::kMaxGroups || (!prime && fxr.dt <= 0.0f)) return;
                rate *= density;
                const uint32_t n = prime ? static_cast<uint32_t>(rate * life + 0.5f)
                    : fxr.book.accumulate(0x5745415400000000ull ^ salt, rate, fxr.dt, fxr.frame);
                if (!n) return;
                const float vel[3] = {w.dir[0] * sweep * wind, rise, w.dir[1] * sweep * wind};
                const float lead = std::min(1.35f, 0.42f * life);
                const float pos[3] = {focus[0] - vel[0] * lead, floor_y + height, focus[2] - vel[2] * lead};
                fx_group(kind, pos, radius, vel, spread, rgb, heat, size, life, opacity, n, fx_hash(fxr.frame, salt, 0x77A1u));
                FxGroup& g = fxr.groups.back();
                g.extra[1] = prime ? 1.0f : 0.0f;
                g.extra[2] = half_height;
                g.extra[3] = static_cast<float>(cur_weather.kind);
            };
            if (cur_weather.kind == weather::kRain) {
                // Fine silver rain behind the action and heavier, faster drops crossing torchlight.
                const float fine[3] = {0.49f, 0.64f, 0.83f}, heavy[3] = {0.68f, 0.79f, 0.96f};
                const float veil[3] = {0.47f, 0.55f, 0.70f};
                wx_emit(1, kFxRain, detailed ? 620.f : 440.f, 32.f, 24.f, 4.f, 2.15f, -16.f, 0.95f, fine, 1.f, 0.044f, 1.32f, 0.19f);
                wx_emit(2, kFxRain, detailed ? 360.f : 210.f, 18.f, 17.f, 3.f, 1.65f, -20.f, 0.80f, heavy, 1.f, 0.056f, 0.89f, 0.23f);
                wx_emit(8, kFxMote, detailed ? 140.f : 70.f, 18.f, 0.11f, 0.06f, 0.35f, 1.65f, 0.78f, heavy, 0.f, 0.052f, 0.28f, 0.34f);
                if (detailed)
                    wx_emit(9, kFxSmoke, 9.f, 26.f, 1.f, 0.52f, 1.7f, 0.11f, 0.28f, veil, 0.f, 1.75f, 2.8f, 0.065f);
            } else if (cur_weather.kind == weather::kBlizzard) {
                const float frost[3] = {0.84f, 0.92f, 1.0f}, powder[3] = {0.61f, 0.76f, 0.95f};
                wx_emit(3, kFxRain, detailed ? 210.f : 145.f, 28.f, 12.f, 6.f, 1.55f, -2.6f, 1.2f, frost, 0.f, 0.084f, 4.2f, 0.34f);
                wx_emit(10, kFxRain, detailed ? 195.f : 105.f, 24.f, 5.f, 3.5f, 2.6f, -0.8f, 1.1f, powder, 0.f, 0.046f, 2.3f, 0.26f);
                if (detailed)
                    wx_emit(12, kFxSmoke, 8.f, 28.f, 1.35f, 0.85f, 2.1f, 0.15f, 0.35f, powder, 0.f, 2.1f, 2.7f, 0.075f);
            } else if (cur_weather.kind == weather::kEmbers) {
                const float gold[3] = {1.f, 0.46f, 0.10f}, coal[3] = {1.f, 0.18f, 0.036f};
                const float ash[3] = {0.19f, 0.15f, 0.16f};
                wx_emit(4, kFxEmber, 85.f, 25.f, 2.7f, 2.2f, 1.45f, 3.2f, 1.7f, gold, 1.f, 0.064f, 3.0f, 0.52f);
                if (detailed)
                    wx_emit(11, kFxEmber, 62.f, 20.f, 1.2f, 1.f, 1.85f, 2.1f, 1.6f, coal, 1.f, 0.045f, 2.5f, 0.48f);
                wx_emit(5, kFxAsh, 88.f, 30.f, 9.f, 6.f, 1.20f, -1.3f, 0.85f, ash, 0.85f, 0.135f, 4.5f, 0.40f);
            } else if (cur_weather.kind == weather::kSandstorm) {
                const float dust[3] = {0.71f, 0.46f, 0.29f}, grit[3] = {0.93f, 0.70f, 0.42f};
                wx_emit(6, kFxSmoke, detailed ? 18.f : 12.f, 31.f, 2.1f, 1.6f, 2.55f, 0.15f, 0.54f, dust, 0.f, 2.20f, 3.1f, 0.085f);
                wx_emit(7, kFxRain, detailed ? 220.f : 145.f, 27.f, 4.8f, 4.f, 3.1f, -0.35f, 1.3f, grit, 0.35f, 0.052f, 2.4f, 0.20f);
            }
        }
        if (full && air_scale > 0.001f && fxr.dt > 0.0f) {
            const float qual = (high ? 1.0f : 0.55f) * air_scale * std::clamp(adaptive_scale_, 0.35f, 1.0f);
            const bool outdoor = cur_weather.kind != weather::kDry;
            auto air_emit = [&](uint64_t salt, FxKind kind, float per_sec, float cx, float cy, float cz, float rad,
                                const float vel[3], float spread, const float rgb[3], float heat, float size, float life, float opacity) {
                // Windblown debris shares the weather tag and shelter test. Dust, moths, spores and
                // torch sparks have local sources and can still appear indoors.
                const bool debris = kind == kFxAsh || kind == kFxEmber;
                if ((debris && !outdoor) || fxr.groups.size() >= GpuFx::kMaxGroups) return;
                const uint32_t n = fxr.book.accumulate(0x4149520000000000ull ^ salt, per_sec * qual, fxr.dt, fxr.frame);
                if (!n) return;
                const float pos[3] = {cx, cy, cz};
                fx_group(kind, pos, rad, vel, spread, rgb, heat, size, life, opacity, std::min(n, 48u), fx_hash(fxr.frame, static_cast<uint32_t>(salt), 0xA17u));
                if (debris) {
                    fxr.groups.back().extra[2] = kind == kFxAsh ? 8.0f : 3.0f;
                    fxr.groups.back().extra[3] = static_cast<float>(cur_weather.kind);
                }
            };
            const float drift_v[3] = {wx * 0.45f, 0.10f, wz * 0.45f};
            const float fall_v[3]  = {wx * 0.95f, -0.55f, wz * 0.95f};
            const float rise_v[3]  = {wx * 0.70f, 1.85f,  wz * 0.70f};
            switch (realm) {
            case 1: { // Castle & Dungeon: warm cathedral dust motes
                const float dust[3] = {1.00f, 0.86f, 0.64f};
                air_emit(1, kFxMote, 46.0f, focus[0], floor_y + 9.0f, focus[2], 42.0f, drift_v, 0.35f, dust, 0.0f, 0.16f, 5.2f, 0.72f);
                break;
            }
            case 2: { // Mountain: cliff dust and cave motes. Volcanic ash comes from the weather layer.
                if (level >= 4) break;
                if (level == 3) {
                    const float mote[3] = {0.72f, 0.82f, 0.92f};
                    air_emit(1, kFxMote, 42.0f, focus[0], floor_y + 10.0f, focus[2], 44.0f, drift_v, 0.35f, mote, 0.0f, 0.16f, 5.5f, 0.68f);
                } else {
                    const float dust[3] = {0.86f, 0.88f, 0.94f};
                    const float leaf[3] = {0.26f, 0.24f, 0.20f};
                    air_emit(1, kFxMote, 34.0f, focus[0], floor_y + 11.0f, focus[2], 48.0f, drift_v, 0.55f, dust, 0.0f, 0.15f, 4.5f, 0.62f);
                    air_emit(2, kFxAsh, 24.0f, focus[0], floor_y + 17.0f, focus[2], 50.0f, fall_v, 0.75f, leaf, 0.0f, 0.19f, 4.8f, 0.58f);
                }
                break;
            }
            case 3: { // Desert: shimmering sunlit dust motes
                const float mote[3] = {1.00f, 0.90f, 0.68f};
                air_emit(2, kFxMote, 36.0f, focus[0], floor_y + 9.0f, focus[2], 46.0f, drift_v, 0.45f, mote, 0.0f, 0.16f, 4.8f, 0.65f);
                break;
            }
            case 4: { // Forest & Swamp: bioluminescent spores, fireflies, falling autumn/moss leaves
                const bool swamp = (level == 0 || level == 3);
                const float spore[3] = {swamp ? 0.52f : 0.80f, swamp ? 0.98f : 0.96f, swamp ? 0.38f : 0.52f};
                const float firefly[3] = {0.72f, 1.00f, 0.34f};
                const float leaf[3] = {0.28f, 0.22f, 0.14f};
                air_emit(1, kFxMote, swamp ? 52.0f : 38.0f, focus[0], floor_y + 8.0f, focus[2], 44.0f, drift_v, 0.40f, spore, 0.85f, 0.16f, 5.4f, 0.72f);
                air_emit(2, kFxMoth, swamp ? 14.0f : 10.0f, focus[0], floor_y + 5.5f, focus[2], 38.0f, drift_v, 0.55f, firefly, 1.0f, 0.14f, 4.8f, 0.86f);
                air_emit(3, kFxAsh, swamp ? 16.0f : 30.0f, focus[0], floor_y + 18.0f, focus[2], 48.0f, fall_v, 0.55f, leaf, 0.0f, 0.21f, 5.6f, 0.64f);
                break;
            }
            case 5: { // Temple / Cathedral: dense golden sunlit dust motes
                const float gold[3] = {1.00f, 0.86f, 0.54f};
                air_emit(1, kFxMote, 62.0f, focus[0], floor_y + 11.0f, focus[2], 44.0f, drift_v, 0.25f, gold, 0.0f, 0.17f, 6.2f, 0.78f);
                break;
            }
            case 6: break; // Hell: ash and cinders come from the weather layer.
            case 7: { // Town / Sewers / Graveyard: blowing dead leaves, grave wisps
                const bool grave = (level == 2);
                const float mote[3] = {grave ? 0.68f : 0.90f, grave ? 0.82f : 0.84f, grave ? 1.00f : 0.72f};
                air_emit(1, kFxMote, grave ? 48.0f : 34.0f, focus[0], floor_y + 8.5f, focus[2], 44.0f, drift_v, 0.38f, mote, grave ? 0.75f : 0.0f, 0.16f, 5.4f, 0.72f);
                if (outdoor) {
                    const float leaf[3] = {0.26f, 0.18f, 0.12f};
                    air_emit(2, kFxAsh, grave ? 34.0f : 26.0f, focus[0], floor_y + 17.0f, focus[2], 48.0f, fall_v, 0.65f, leaf, 0.0f, 0.21f, 5.2f, 0.64f);
                }
                break;
            }
            case 8: { // Battlefield: thick gothic war-ashfall + wind-swept glowing embers
                const float ash[3] = {0.16f, 0.14f, 0.13f};
                const float emb[3] = {1.00f, 0.48f, 0.12f};
                air_emit(1, kFxAsh, 68.0f, focus[0], floor_y + 18.0f, focus[2], 50.0f, fall_v, 0.80f, ash, 0.65f, 0.23f, 4.8f, 0.76f);
                air_emit(2, kFxEmber, 32.0f, focus[0], floor_y + 5.0f, focus[2], 48.0f, rise_v, 1.5f, emb, 1.0f, 0.09f, 3.0f, 0.88f);
                break;
            }
            case 9: { // Ice: glittering ice-crystal motes
                const float glint[3] = {0.72f, 0.92f, 1.00f};
                air_emit(2, kFxMote, 42.0f, focus[0], floor_y + 9.0f, focus[2], 44.0f, drift_v, 0.45f, glint, 0.0f, 0.14f, 4.6f, 0.74f);
                break;
            }
            case 10: { // Dream: ethereal violet & silver floating arcane motes
                const float vio[3] = {0.78f, 0.56f, 1.00f};
                const float sil[3] = {0.92f, 0.88f, 1.00f};
                air_emit(1, kFxMote, 48.0f, focus[0], floor_y + 10.0f, focus[2], 46.0f, drift_v, 0.40f, vio, 0.90f, 0.18f, 6.0f, 0.76f);
                air_emit(2, kFxMote, 22.0f, focus[0], floor_y + 12.0f, focus[2], 46.0f, drift_v, 0.35f, sil, 0.75f, 0.13f, 5.5f, 0.65f);
                break;
            }
            case 11: break; // Sky realm has no precipitation profile.
            default: { // Tower hub & others: regal cathedral dust motes catching warm torchlight
                const float dust[3] = {1.00f, 0.88f, 0.68f};
                air_emit(1, kFxMote, 44.0f, focus[0], floor_y + 10.0f, focus[2], 42.0f, drift_v, 0.30f, dust, 0.0f, 0.16f, 5.6f, 0.74f);
                break;
            }
            }
        }
    }

    const auto t_sources = std::chrono::steady_clock::now();
    // ---- marks of the battle-marks enhancement become projected decals (the floor polygons are not drawn then)
    if (want_decals) {
        for (const GorePool& mark : f.gore.marks) {
            const uint64_t key = (uint64_t(mark.seed) << 32) ^ uint32_t(int32_t(mark.center[0] * 32.0f)) * 31u ^ uint32_t(int32_t(mark.center[2] * 32.0f));   // via int32: negative float to uint32 is undefined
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
            float tint[3] = {0.34f, 0.06f, 0.05f};
            bool has_tint = false;
            for (const GorePool& pool : f.gore.pools) {
                const bool liquid = pool.material == GoreMaterial::kFlesh || pool.material == GoreMaterial::kIchor ||
                                    pool.material == GoreMaterial::kAcid || pool.material == GoreMaterial::kEctoplasm;
                if (!liquid) continue;
                const float dx = w[0] - pool.center[0], dz = w[2] - pool.center[2];
                const float rx = pool.radius_x * 0.78f, rz = pool.radius_z * 0.78f;
                if (dx * dx / (rx * rx) + dz * dz / (rz * rz) < 1.0f && std::fabs(w[1] - pool.center[1]) < 1.5f) {
                    const float pwet = std::min(1.0f, pool.alpha);
                    if (pwet >= wet) {
                        wet = pwet;
                        for (int k = 0; k < 3; ++k) tint[k] = std::clamp(pool.colour[k] * 0.95f + 0.02f, 0.02f, 0.90f);
                        has_tint = true;
                    }
                }
            }
            const FootprintOut step = fxr.feet.update(node, w[0], w[1], w[2], wet, fxr.now, has_tint ? tint : nullptr);
            if (step.emit) {
                const float pos[3] = {step.x, step.y, step.z};
                DecalDesc d = fx_decal(DecalKind::kFootprint, pos, 0.36f, fxr.now, fx_hash(node, fxr.frame));
                d.yaw = step.yaw; d.flip = step.flip; d.opacity = 0.86f * std::clamp(step.wet, 0.25f, 1.0f);
                for (int k = 0; k < 3; ++k) d.rgb[k] = step.rgb[k];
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
    gore_fx_lights(f, v, lights, 16);   // destruction lights (gore_fx_lights.h)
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
    const SceneWind& w = scene_wind();
    const float gust = scene_wind_gust(f.state.game_time, f.camera.target[0], f.camera.target[2]);
    const float wmag = w.speed * (0.50f + 0.95f * gust);
    c.simp[0] = w.dir[0] * wmag; c.simp[1] = 0.0f; c.simp[2] = w.dir[1] * wmag; c.simp[3] = opt.gpu_fx >= 2 ? 1.35f : 1.1f;
    c.misc[0] = rt_frame && gbuf && material ? 1.0f : 0.0f;
    c.misc[2] = opt.gpu_fx >= 2 ? 0.22f : 0.16f;
    c.misc[3] = static_cast<float>(std::max(opt.gpu_fx, 1u));
    c.upv[0] = rows[0][1]; c.upv[1] = rows[1][1]; c.upv[2] = rows[2][1];
    c.upv[3] = f.gore.has_floor ? f.gore.floor_y : -1.0e9f;
    const float ambient = std::clamp(f.state.shade[1] / 255.0f, 0.14f, 0.55f);
    c.amb[0] = c.amb[1] = c.amb[2] = ambient; c.amb[3] = 1.0f;
    std::memcpy(c.lights, fxr.lights, sizeof c.lights);
    c.storm[0] = static_cast<float>(cur_weather.kind);
    c.storm[1] = cur_weather.gust;
    c.storm[2] = cur_lightning;
    c.storm[3] = cur_weather.intensity;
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
    if (!fx_active() || !fxr.gpu->has_particles()) return;
    const bool active = !fxr.groups.empty() || fxr.now < fxr.live_until;
    if (!fxr.groups.empty()) fxr.live_until = fxr.now + 7.5f;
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
