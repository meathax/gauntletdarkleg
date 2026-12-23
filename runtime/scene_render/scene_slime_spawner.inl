// Member definitions of SceneRenderer::Impl: living slime spawners (scene_slime_spawner.h). Included from
// scene_renderer.cpp after scene_delit.inl. Renderer side only: the guest RAM is read, never written.
//
// Per frame (ssp_scan, after fx_begin_frame): the slime generators of G_ITEMS are listed with their variant, level,
// spawn / hit timing; up to kSlimeSpawnerGlowMax of them near the view go into the Frame constants for the wet,
// green-lit floor around their base. Per object draw (ssp_object): a generator mesh gets its variant in DrawCB
// rtpad1 bits 24..31 and its world box / timing in summon_origin / summon_up (unused by the summoning code since the
// generator glow was retired, 2026-11-26). The shading is one function in the main pixel shader (no extra pass).

struct SspTarget {
    uint32_t node = 0;
    uint8_t variant = 0, level = 0, active = 0;     // active 0..7 (the spawn timer is counting)
    float spawn_age = 99.0f, charge = 0.0f, hit_age = 99.0f;
};
struct SspTrack {
    uint32_t item = 0, node = 0;
    int16_t timer = 0, peak = 1;
    int8_t spawned = 0, level = 0;
    uint8_t variant = 0;
    float pos[3] = {};
    float counting_at = -1e9f, spawned_at = -1e9f, hit_at = -1e9f, active = 0.0f;
    bool seen = false;
};
struct SspState {
    bool init = false, on = false, debug = false, log = false;
    float time_offset = 0.0f, last_time = -1e9f, force_spawn = -1.0f, force_hit = -1.0f;
    std::vector<SspTarget> targets;                  // sorted by node
    std::vector<SspTrack> tracks;
    uint32_t level_key = 0;
    unsigned frame = 0;
} ssp;

bool ssp_enabled() {
    if (!ssp.init) {
        ssp.init = true;
        const char* e = std::getenv("GDL_SCENE_SLIME_SPAWNERS");
        ssp.on = !(e && (*e == '0' || std::strcmp(e, "off") == 0));
        ssp.debug = std::getenv("GDL_SCENE_SLIME_SPAWNER_DEBUG") && std::atoi(std::getenv("GDL_SCENE_SLIME_SPAWNER_DEBUG")) != 0;
        ssp.log = std::getenv("GDL_SCENE_SLIME_SPAWNER_LOG") != nullptr;
        if (const char* t = std::getenv("GDL_SCENE_SLIME_SPAWNER_T")) ssp.time_offset = std::strtof(t, nullptr);
        // offline checks of one snapshot: pretend every spawner spawned / was hit this many seconds ago
        if (const char* t = std::getenv("GDL_SCENE_SLIME_SPAWNER_SPAWN")) ssp.force_spawn = std::strtof(t, nullptr);
        if (const char* t = std::getenv("GDL_SCENE_SLIME_SPAWNER_HIT")) ssp.force_hit = std::strtof(t, nullptr);
    }
    return ssp.on && !opt.exact565;
}

// HLSL spliced in front of shade_pixel (the hook in scene_shaders.h is compiled only with GDL_SLIME_SPAWNER).
std::string ssp_source(std::string source) {
    if (!ssp_enabled()) return source;
    static const char* const anchor = "PsOut shade_pixel(VsOut i, out float3 base) {";
    const size_t at = source.find(anchor);
    if (at == std::string::npos) { std::fprintf(stderr, "scene renderer: slime spawners not available: shade_pixel anchor not found\n"); ssp.on = false; return source; }
    source.insert(at, std::string("#define GDL_SLIME_SPAWNER 1\n") + kSlimeSpawnerHlsl);
    return source;
}

// Once per frame, before the object loop. fc receives the floor glows (sspawn_*); world rows are set if nobody did.
void ssp_scan(const GuestRam& ram, const SceneFrame& f, const ViewState& v, FrameCB& fc) {
    ssp.targets.clear();
    fc.sspawn_n[0] = 0.0f;
    if (!ssp_enabled() || f.state.game_state != 0x400fu) { ssp.tracks.clear(); return; }
    constexpr uint32_t G_ITEMS = 0x8021CDA8u, G_ITEM_COUNT = 0x8021CDA0u, kItemSize = 0xD8u;
    const float now = f.state.game_time;
    // a level change or a jump in time: start over without effects for what vanished
    const uint32_t level_key = ram.u32(0x8021CBE8u) ^ (ram.u32(G_ITEMS) * 2654435761u);
    if (level_key != ssp.level_key || now < ssp.last_time - 0.5f || now > ssp.last_time + 2.0f) { ssp.tracks.clear(); ssp.level_key = level_key; }
    // since the last picture; 0 for the later panes of a split screen (f.state.dt is the game's tick, not the picture's)
    const float dt = std::clamp(now - ssp.last_time, 0.0f, 0.1f);
    ssp.last_time = now;
    ++ssp.frame;
    for (SspTrack& t : ssp.tracks) t.seen = false;
    const uint32_t base = ram.u32(G_ITEMS), n = ram.u32(G_ITEM_COUNT);
    if (ram.ok(base, kItemSize) && n > 0 && n <= 4096) {
        for (uint32_t i = 0; i < n; ++i) {
            const uint32_t it = base + i * kItemSize;
            if (!ram.ok(it, kItemSize)) break;
            if (ram.u16(it + 0xACu) == 0xFFFFu) continue;                  // free slot
            const uint32_t def = ram.u32(it);
            if (!ram.ok(def, 0x50u) || ram.i32(def) != 3) continue;        // class 3: creature generator
            const int8_t level = ram.s8(it + 0xCAu);
            const SlimeSpawnerVariant variant = slime_spawner_variant(ram.s16(it + 0xC4u), level);
            if (variant == SlimeSpawnerVariant::kNone) continue;
            const uint32_t node = ram.u32(it + 4u);
            if (level <= 0 || !node || ram.u8(it + 0xB7u) == 0xFFu) continue;
            float pos[3];
            ram.floats(it + 0x2Cu, pos, 3);
            if (!std::isfinite(pos[0]) || !std::isfinite(pos[1]) || !std::isfinite(pos[2])) continue;
            const int16_t timer = ram.s16(it + 0xCCu);
            const int8_t spawned = ram.s8(it + 0xC6u);
            auto tr = std::find_if(ssp.tracks.begin(), ssp.tracks.end(), [&](const SspTrack& t) { return t.item == it && t.node == node; });
            if (tr == ssp.tracks.end()) {
                if (ssp.tracks.size() >= 512) continue;
                SspTrack t;
                t.item = it; t.node = node; t.timer = timer; t.peak = std::max<int16_t>(timer, 1); t.spawned = spawned; t.level = level;
                ssp.tracks.push_back(t);
                tr = ssp.tracks.end() - 1;
            } else {
                // same rules as GoreTracker::observe_generators (scene_gore.cpp): the timer counts down while a creature
                // may spawn; a spawn raises the count or restarts the timer
                if (timer < tr->timer) tr->counting_at = now;
                if (spawned > tr->spawned || (timer > tr->timer + 1 && tr->timer <= 1)) tr->spawned_at = now;
                if (timer > tr->timer) tr->peak = std::max<int16_t>(timer, 1);
                else tr->peak = std::max(tr->peak, timer);
                if (level < tr->level) {                                   // a hit lowered the level: goo flash + splash
                    tr->hit_at = now;
                    ssp_splash(tr->pos, 0.6f, node ^ ssp.frame);
                }
            }
            tr->timer = timer; tr->spawned = spawned; tr->level = level; tr->variant = static_cast<uint8_t>(variant);
            std::copy_n(pos, 3, tr->pos);
            tr->seen = true;
            const float target = now - tr->counting_at < 0.30f ? 1.0f : 0.0f;
            tr->active += (target - tr->active) * std::clamp(dt * (target > tr->active ? 5.0f : 2.5f), 0.0f, 1.0f);
            SspTarget s;
            s.node = node;
            s.variant = static_cast<uint8_t>(variant);
            s.level = static_cast<uint8_t>(std::clamp<int>(level, 1, 3));
            s.active = static_cast<uint8_t>(std::clamp(tr->active, 0.0f, 1.0f) * 7.0f + 0.5f);
            s.spawn_age = std::clamp(now - tr->spawned_at, 0.0f, 99.0f);
            s.hit_age = std::clamp(now - tr->hit_at, 0.0f, 99.0f);
            if (ssp.force_spawn >= 0.0f) s.spawn_age = ssp.force_spawn;
            if (ssp.force_hit >= 0.0f) s.hit_age = ssp.force_hit;
            s.charge = std::clamp(1.0f - static_cast<float>(timer) / static_cast<float>(std::max<int16_t>(tr->peak, 1)), 0.0f, 1.0f);
            ssp.targets.push_back(s);
        }
    }
    // destroyed: a generator that was there last frame and is gone now (not a level change: several at once are a reload)
    unsigned gone = 0;
    for (const SspTrack& t : ssp.tracks) gone += t.seen ? 0u : 1u;
    if (gone && gone <= 3)
        for (const SspTrack& t : ssp.tracks) if (!t.seen) ssp_splash(t.pos, 1.0f, t.node ^ 0x9E3779B9u);
    std::erase_if(ssp.tracks, [](const SspTrack& t) { return !t.seen; });
    // GDL_SCENE_SLIME_SPAWNER_SPLASH=AGE (offline checks only): every generator broke AGE seconds before the first rendered frame
    static const float force_splash = [] { const char* e = std::getenv("GDL_SCENE_SLIME_SPAWNER_SPLASH"); return e ? std::strtof(e, nullptr) : -1.0f; }();
    if (force_splash >= 0.0f && ssp.frame == 1 && slime_level) {
        static constexpr float goo_rgb[3] = {0.42f, 1.0f, 0.16f};
        for (const SspTrack& t : ssp.tracks) slime_add_splat(t.pos, 2.9f, goo_rgb, 1.0f, t.node, force_splash);
    }
    std::sort(ssp.targets.begin(), ssp.targets.end(), [](const SspTarget& a, const SspTarget& b) { return a.node < b.node; });

    // the floor glows: the generators nearest the middle of the view, in front of the camera
    struct Near { float key; const SspTrack* t; };
    std::array<Near, kSlimeSpawnerGlowMax> best{};
    unsigned count = 0;
    const float near_z = v.near_z > 0.0f ? v.near_z : 1.0f;
    for (const SspTrack& t : ssp.tracks) {
        float p[3];
        mat_xform(v.view_matrix, t.pos, p);
        if (p[2] < near_z || std::abs(p[0]) > p[2] * 1.4f + 6.0f || std::abs(p[1]) > p[2] * 1.1f + 6.0f) continue;
        const float key = p[2] + 2.0f * std::abs(p[0]);
        if (count < best.size()) best[count++] = {key, &t};
        else {
            auto worst = std::max_element(best.begin(), best.end(), [](const Near& a, const Near& b) { return a.key < b.key; });
            if (key < worst->key) *worst = {key, &t};
        }
    }
    const float clock = now + ssp.time_offset;
    for (unsigned k = 0; k < count; ++k) {
        const SspTrack& t = *best[k].t;
        const float seed = static_cast<float>((t.node * 2654435761u) >> 8) / 16777216.0f;
        const float health = slime_spawner_health(t.level);
        const float charge = std::clamp(1.0f - static_cast<float>(t.timer) / static_cast<float>(std::max<int16_t>(t.peak, 1)), 0.0f, 1.0f);
        const float spawn = std::max(0.0f, 1.0f - (now - t.spawned_at) / kSlimeSpawnerSpawnLife);
        const float strength = health * (0.45f + 0.30f * slime_spawner_breath(clock, seed) + 0.55f * t.active * slime_spawner_pulse(charge)) + 0.9f * spawn;
        fc.sspawn[2 * k][0] = t.pos[0]; fc.sspawn[2 * k][1] = t.pos[1]; fc.sspawn[2 * k][2] = t.pos[2];
        fc.sspawn[2 * k][3] = t.variant == static_cast<uint8_t>(SlimeSpawnerVariant::kMound) ? 2.4f : 2.0f;   // world radius of the base
        fc.sspawn[2 * k + 1][0] = 0.26f * strength; fc.sspawn[2 * k + 1][1] = 1.00f * strength; fc.sspawn[2 * k + 1][2] = 0.07f * strength;
        fc.sspawn[2 * k + 1][3] = health;
    }
    fc.sspawn_n[0] = static_cast<float>(count);
    fc.sspawn_n[1] = ssp.time_offset;
    fc.sspawn_n[2] = ssp.debug ? 1.0f : 0.0f;
    if (fc.world_y[0] == 0.0f && fc.world_y[1] == 0.0f && fc.world_y[2] == 0.0f) {   // the shading works in world space
        float rows[3][4];
        rows_from(v.cam_matrix, rows);
        std::copy_n(rows[0], 4, fc.world_x);
        std::copy_n(rows[1], 4, fc.world_y);
        std::copy_n(rows[2], 4, fc.world_z);
    }
    if (ssp.log && (ssp.frame % 30) == 1)
        std::fprintf(stderr, "slime spawners: %zu listed, %u floor glows (t %.2f)\n", ssp.targets.size(), count, now);
}

// A goo splash where a spawner was hit or broke: a green acid mark and a burst of droplets / vapour through the GPU
// effects (only when those are on; nothing is drawn otherwise).
void ssp_splash(const float pos[3], float size, uint32_t seed) {
    // with default settings too: a puddle of goo that soaks into the floor (the living slimes' floor marks, scene_slime.inl)
    if (slime_level) {
        static constexpr float goo_rgb[3] = {0.42f, 1.0f, 0.16f};
        slime_add_splat(pos, 1.3f + 1.6f * size, goo_rgb, 1.0f, seed);
    }
    if (!fx_active()) return;
    const float at[3] = {pos[0], pos[1] + 0.4f, pos[2]};
    if (opt.decals > 0 && fxr.gpu->has_decals())
        fxr.decals.add(fx_decal(DecalKind::kAcid, pos, std::clamp(1.4f * size + 0.6f, 0.8f, 2.4f), fxr.now, seed), fxr.now);
    if (opt.gpu_fx > 0 && fxr.gpu->has_particles()) {
        const float goo[3] = {0.36f, 0.85f, 0.12f}, vapour[3] = {0.30f, 0.52f, 0.16f};
        const float up[3] = {0.0f, 2.6f * size, 0.0f}, drift[3] = {0.0f, 0.5f, 0.0f};
        fx_group(kFxEmber, at, 0.6f * size, up, 1.6f, goo, 0.15f, 0.06f, 0.9f, 1.0f, static_cast<uint32_t>(10 + 12 * size), seed);
        fx_group(kFxSmoke, at, 0.5f * size, drift, 0.3f, vapour, 0.0f, 0.8f * size, 1.6f, 0.4f, static_cast<uint32_t>(2 + 3 * size), seed ^ 0x5bd1e995u);
    }
}

// Per object draw: a slime generator mesh (the drawn node is the item node; a parent is accepted for safety).
void ssp_object(const GuestRam& ram, const SceneObject& o, const GpuMesh& gm, DrawCB& cb, bool summon_owned) {
    if (ssp.targets.empty() || summon_owned) return;
    const SspTarget* hit = nullptr;
    uint32_t node = o.node;
    for (unsigned depth = 0; node && depth < 4 && !hit; ++depth) {
        const auto it = std::lower_bound(ssp.targets.begin(), ssp.targets.end(), node, [](const SspTarget& t, uint32_t n) { return t.node < n; });
        if (it != ssp.targets.end() && it->node == node) hit = &*it;
        else if (!ram.ok(node, 0x1Cu)) break;
        else node = depth == 0 ? o.parent : ram.u32(node + 0x18u);
    }
    if (!hit) return;
    // world box of the drawn mesh: base centre, radius and the top (the rim of a bowl, the crown of a pod)
    float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
    for (unsigned c = 0; c < 8; ++c) {
        const float p[3] = {(c & 1) ? gm.bmax[0] : gm.bmin[0], (c & 2) ? gm.bmax[1] : gm.bmin[1], (c & 4) ? gm.bmax[2] : gm.bmin[2]};
        float w[3];
        mat_xform(o.world, p, w);
        for (unsigned k = 0; k < 3; ++k) { lo[k] = std::min(lo[k], w[k]); hi[k] = std::max(hi[k], w[k]); }
    }
    if (!(hi[0] > lo[0]) || !(hi[1] > lo[1]) || !(hi[2] > lo[2]) || hi[0] - lo[0] > 200.0f) return;
    cb.rtpad[1] |= (static_cast<uint32_t>(hit->variant & 3u) << 24) | (static_cast<uint32_t>(hit->level & 3u) << 26) |
                   (ssp.debug ? (1u << 28) : 0u) | (static_cast<uint32_t>(hit->active & 7u) << 29);
    cb.summon_origin[0] = 0.5f * (lo[0] + hi[0]);
    cb.summon_origin[1] = lo[1];
    cb.summon_origin[2] = 0.5f * (lo[2] + hi[2]);
    cb.summon_origin[3] = std::max(0.25f, 0.5f * std::max(hi[0] - lo[0], hi[2] - lo[2]));
    cb.summon_up[0] = hit->spawn_age;
    cb.summon_up[1] = hit->charge;
    cb.summon_up[2] = hit->hit_age;
    cb.summon_up[3] = hi[1];
    if (ssp.log && (ssp.frame % 30) == 1)
        std::fprintf(stderr, "  spawner %08X obj %08X variant %u level %u box %.1f..%.1f r %.2f spawn %.2f charge %.2f\n", hit->node, o.obj_id,
                     hit->variant, hit->level, lo[1], hi[1], cb.summon_origin[3], hit->spawn_age, hit->charge);
}
