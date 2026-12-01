// Member definitions of SceneRenderer::Impl (included inside the struct): living slime enemies.
// Option: environment GDL_SCENE_SLIME (off|on|0|1; unset = on) or RenderOptions::slime_enemies; never in the exact arcade path.
//
// The small floor slimes of the sky realm (creature type 21, "ACID" in scene_gore.cpp) are drawn by the arcade as one
// camera-facing card (mesh type 9, node billboard mode 4, blend src-alpha / 1 - src-alpha, depth write) carrying a green blob
// picture. With the option on the card becomes the screen footprint of a ray-marched slime dome: the batch is moved towards the
// camera and enlarged on the host (same projection, so the arcade screen position is kept) and its own pixel shader variant
// (GDL_SLIME, scene_slime_shaders.h) intersects the eye ray with a low height-field dome sitting on the floor at the creature's
// position, writes the depth of that hit (SV_Depth) and shades it as wet translucent goo. Nothing else changes: no
// extra pass, no game state is written. The nearest slimes (at most kSlimeGlowMax) also tint the lit surfaces around them
// (GDL_SLIME_GLOW in the main pixel shader).
//
// Animation (scene_slime_motion.h): one continuous slime clock (the presenter's game time, interpolated between logic ticks,
// still while the game pauses, with jumps such as a reload or a hitch folded into at most 1/30 s; plus GDL_SCENE_FX_TEST_DT per
// rendered frame offline). Each slime carries a small spring state integrated on a fixed 720 Hz grid of that clock from the
// drawn (interpolated) card position: smooth velocity / heading, a crawl cycle advanced by the distance travelled, body swing on
// turns, jelly lean and squash from the acceleration, a hit ring, lunge (the game's contact attack, action 0xC / 0x10), emerge (a new creature) and death
// collapse (health at zero). The same motion gives the same state at any frame rate. The shader only reads that state; every
// pattern stays in world-anchored coordinates round the slime.

#include "scene_slime_motion.h"

    static constexpr uint32_t kSlimeCreatures = 0x80220BB0u, kSlimeCreatureCount = 0x8021CD28u, kSlimeCreatureSize = 0x368u;
    static constexpr uint32_t kSlimeDrawBit = 1u << 21;      // DrawCB::rtpad[2] bit 21: the draw uses the slime pixel shader
    static constexpr unsigned kSlimeGlowMax = 12;            // nearest slimes that light their surroundings
    static constexpr unsigned kSlimeSlots = 64;

    int slime_level = [this] {
        if (opt.exact565) return 0;
        if (opt.slime_enemies >= 0) return std::min(opt.slime_enemies, 1);
        const char* e = std::getenv("GDL_SCENE_SLIME");
        if (!e || !*e) return 1;                             // default on
        return choice_level(-1, e, {"off", "on"});
    }();
    const bool slime_log = std::getenv("GDL_SCENE_SLIME_LOG") != nullptr;
    float slime_test_dt = [] { const char* e = std::getenv("GDL_SCENE_FX_TEST_DT"); return e ? std::clamp(static_cast<float>(std::atof(e)), 0.0f, 0.05f) : 0.0f; }();
    uint32_t slime_frame_no = 0;
    float slime_time = 0.0f;
    bool slime_draw = false;                                 // the draw being submitted uses the slime shader (submit / pso)
    Com<ID3DBlob> ps_slime, ps_rt_slime;

    // creature types drawn as a floor slime card (the arcade's type table; only the sky realm slime is known so far)
    static bool slime_kind(uint32_t kind) { return kind == 21; }

    struct SlimeSlot {
        uint32_t node = 0, kind = 0;
        bool live = false;
        float pos[3] = {};                // creature record +0x2C (world; y is its floor)
        SlimeMotion m;                    // animation state (scene_slime_motion.h)
        double lunge_ready = -1.0e9;      // slime clock from which it may lunge again
        bool attacking = false;           // its current / requested action was a contact attack (0xC / 0x10) last frame
        uint16_t hit_count = 0;           // creature record +0x2AA (players struck so far) last frame
        float health = 0.0f;
        bool dead = false;                // its health reached zero (collapsing)
        float anim_disp[2] = {};          // offline scripted motion: world x, z displacement of the drawn body
        bool hidden = false;              // offline scripted death: the record is gone, the body is not drawn
        float colour[3] = {0.40f, 1.0f, 0.22f};   // hue of the slime's own texture (seen on its last draw)
        float seed = 0.0f;
        float R = 1.7f;                   // goo radius of its last draw (world units)
        bool splatted = false;            // its death splat was laid
        // slime trail: world floor points where it was (xyz) and the slime clock when it left them (w), newest at trail_head - 1
        std::array<std::array<float, 4>, 8> trail{};
        uint8_t trail_n = 0, trail_head = 0;
    };
    // goo left on the floor by a dying slime (kind 0) or a broken / hit generator (kind 1): soaks in over kSplatLife seconds
    struct SlimeSplat { float pos[3] = {}; float R = 0.0f; float born = -1.0e9f; float seed = 0.0f; float colour[3] = {}; float kind = 0.0f; };
    static constexpr unsigned kSplatMax = 8, kTrailMax = 6, kTrailPts = 8;
    static constexpr float kSplatLife = 10.0f, kTrailLife = 4.5f;
    std::array<SlimeSplat, kSplatMax> slime_splats{};
    unsigned slime_splat_next = 0;
    const float slime_death_test = [] { const char* e = std::getenv("GDL_SCENE_SLIME_DEATH"); return e ? static_cast<float>(std::atof(e)) : -1.0f; }();
    void slime_add_splat(const float pos[3], float R, const float colour[3], float kind, uint32_t seed_bits, float age = 0.0f) {
        SlimeSplat& p = slime_splats[slime_splat_next++ % kSplatMax];
        std::copy_n(pos, 3, p.pos);
        p.R = R; p.born = slime_time - age; p.kind = kind;
        std::copy_n(colour, 3, p.colour);
        uint32_t h = seed_bits * 0x9E3779B1u; h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12;
        p.seed = static_cast<float>(h & 0xFFFFu) / 65536.0f;
    }
    void slime_trail_push(SlimeSlot& s, const float p[3]) {
        auto& t = s.trail[s.trail_head];
        t = {p[0], p[1], p[2], slime_time};
        s.trail_head = static_cast<uint8_t>((s.trail_head + 1) % kTrailPts);
        s.trail_n = static_cast<uint8_t>(std::min<unsigned>(s.trail_n + 1u, kTrailPts));
    }
    std::array<SlimeSlot, kSlimeSlots> slime_slots{};
    std::vector<std::pair<uint32_t, uint32_t>> slime_roots;  // (scene node, slot), sorted
    Mat34 slime_view{};                                      // world to view of this frame
    struct SlimeCard { uint32_t node, object; };
    std::vector<SlimeCard> slime_cards;
    Mat34 slime_cam{};                                       // view to world of this frame
    double slime_prev_time = -1.0;                           // game time of the last frame
    double slime_clock = 0.0, slime_clock_off = 0.0;         // the slime clock and its offset from the game time
    // GDL_SCENE_SLIME_ANIM=KIND,T[,FPS] (offline only): every slime plays scripted motion KIND (SlimeScript: idle, crawl,
    // startstop, turn, hit, lunge, emerge, death) rendered at FPS (default 60) and is shown at scenario time T seconds
    struct SlimeAnimTest { int kind = -1; double t = 0.0; int fps = 60; };
    const SlimeAnimTest slime_anim = [] {
        SlimeAnimTest a;
        if (const char* e = std::getenv("GDL_SCENE_SLIME_ANIM")) {
            a.kind = SlimeScript::parse(e);
            if (const char* c = std::strchr(e, ',')) { double t = 0.0; int fps = 60; const int n = std::sscanf(c + 1, "%lf,%d", &t, &fps); if (n >= 1) a.t = t; if (n >= 2 && fps > 0) a.fps = fps; }
        }
        return a;
    }();
    struct SlimeGlow { float p[4]; float foot[4]; float d2; unsigned slot; };   // view position, packed rgb (8 bits each in a float); world floor centre, goo radius
    std::vector<SlimeGlow> slime_glows;
    uint32_t slime_draws = 0;

    void slime_frame_begin(const GuestRam& ram, const SceneFrame& f, const ViewState& v) {
        slime_roots.clear();
        slime_glows.clear();
        if (!slime_level) return;
        if (slime_log && slime_draws) std::fprintf(stderr, "slime: %u slime draws last frame\n", slime_draws);
        slime_draws = 0;
        ++slime_frame_no;
        slime_view = v.view_matrix;
        slime_cam = v.cam_matrix;
        slime_near = v.near_z > 0.0f ? v.near_z : 1.0f;
        const double now = static_cast<double>(f.state.game_time);
        const bool new_scene = slime_prev_time >= 0.0 && (now < slime_prev_time - 1.0 || now > slime_prev_time + 2.0);
        // the slime clock: locked to the (interpolated) game time; a step back or a jump of more than 0.25 s (reload, hitch,
        // debugger) advances it by at most 1/30 s and moves the offset instead, so no animation ever jumps
        const double prev_slime_clock = slime_clock;
        if (slime_prev_time >= 0.0) {
            const double d = now - slime_prev_time;
            if (d < 0.0 || d > 0.25) slime_clock_off += slime_prev_time - now + std::clamp(d, 0.0, 1.0 / 30.0);
        } else {
            slime_clock_off = 0.0;
        }
        slime_clock = now + slime_clock_off + static_cast<double>(slime_test_dt) * slime_frame_no;
        if (slime_anim.kind >= 0) slime_clock = now + slime_anim.t;     // offline scripted motion: the scenario's own time
        slime_time = static_cast<float>(slime_clock);
        slime_prev_time = now;
        // heroes (for the lunge): world x, z of the living players
        float heroes[4][3];
        unsigned n_heroes = 0;
        for (unsigned p = 0; p < 4; ++p) {
            const uint32_t pl = 0x8021E3F0u + p * 0x964u;
            if (!ram.ok(pl, 0xCCu) || ram.u32(pl + 0xC8u) != 1u) continue;
            const float hx = ram.f32(pl + 0x34u), hy = ram.f32(pl + 0x38u), hz = ram.f32(pl + 0x3Cu);
            if (std::isfinite(hx) && std::isfinite(hy) && std::isfinite(hz)) { heroes[n_heroes][0] = hx; heroes[n_heroes][1] = hy; heroes[n_heroes][2] = hz; ++n_heroes; }
        }
        unsigned born[4], n_born = 0;
        if (new_scene) {                                     // a reload or a jump: nothing left on the floor carries over
            for (SlimeSplat& p : slime_splats) p.born = -1.0e9f;
            for (SlimeSlot& s : slime_slots) s.trail_n = 0;
        }
        if (!ram.ok(kSlimeCreatureCount)) return;
        const uint32_t count = std::min<uint32_t>(ram.u32(kSlimeCreatureCount), kSlimeSlots);
        unsigned died[4], n_died = 0, n_vanished = 0;
        // where the cards are drawn (world x, z of mesh-type-9 objects by node and parent): the floor marks sit under the body that
        // is seen, which can be a little off the creature record's position
        slime_cards.clear();
        for (const SceneObject& o : f.objects)
            if (o.mesh_type == 9) {
                const uint32_t idx = static_cast<uint32_t>(&o - f.objects.data());
                slime_cards.push_back({o.node, idx});
                if (o.parent) slime_cards.push_back({o.parent, idx});
            }
        std::sort(slime_cards.begin(), slime_cards.end(), [](const SlimeCard& a, const SlimeCard& b) { return a.node < b.node; });
        for (unsigned i = 0; i < kSlimeSlots; ++i) {
            SlimeSlot& s = slime_slots[i];
            const uint32_t cr = kSlimeCreatures + i * kSlimeCreatureSize;
            const bool active = i < count && ram.ok(cr, 0x220u) && ram.u32(cr + 0x9Cu) != 0 && slime_kind(ram.u32(cr));
            if (!active) {
                // a slime that was there and is gone (not a reload: several at once are ignored below) leaves its goo
                if (s.live && !new_scene && !s.splatted) { ++n_vanished; if (n_died < 4) died[n_died++] = i; }
                s.live = false;
                continue;
            }
            const uint32_t node = ram.u32(cr + 4u), kind = ram.u32(cr);
            float p[3];
            for (unsigned k = 0; k < 3; ++k) p[k] = ram.f32(cr + 0x2Cu + 4u * k);
            const float health = ram.f32(cr + 0x1E4u);
            if (!std::isfinite(p[0]) || !std::isfinite(p[1]) || !std::isfinite(p[2]) || !node) { s.live = false; continue; }
            float pd[3] = {p[0], p[1], p[2]};                // drawn position (card x, z; record floor y)
            const auto card = std::lower_bound(slime_cards.begin(), slime_cards.end(), node, [](const SlimeCard& a, uint32_t n) { return a.node < n; });
            if (card != slime_cards.end() && card->node == node) {
                // the centre of the drawn card (its mesh bounds through its world matrix), dropped to the record's floor
                const SceneObject& o = f.objects[card->object];
                if (const Mesh* g = geo.get(ram, o); g && g->pos.size() >= 9) {
                    float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
                    for (size_t k = 0; k < g->pos.size(); ++k) { lo[k % 3] = std::min(lo[k % 3], g->pos[k]); hi[k % 3] = std::max(hi[k % 3], g->pos[k]); }
                    const float c[3] = {0.5f * (lo[0] + hi[0]), 0.5f * (lo[1] + hi[1]), 0.5f * (lo[2] + hi[2])};
                    float w[3];
                    mat_xform(o.world, c, w);
                    if (std::abs(w[0] - p[0]) < 3.0f && std::abs(w[2] - p[2]) < 3.0f) { pd[0] = w[0]; pd[2] = w[2]; }
                }
            }
            const bool same = s.live && s.node == node && s.kind == kind && !new_scene;
            if (!same) {
                const float c[3] = {s.colour[0], s.colour[1], s.colour[2]};     // the hue of the texture: kept until the next draw sees it
                s = SlimeSlot{};
                std::copy_n(c, 3, s.colour);
                s.node = node; s.kind = kind;
                s.health = health;
                uint32_t h = node * 0x9E3779B1u ^ (i + 1) * 0x85EBCA6Bu;
                h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12;
                s.seed = static_cast<float>(h & 0xFFFFu) / 65536.0f;
                const float fp[2] = {pd[0], pd[2]};
                s.m.reset(fp, slime_clock, s.R, false);
                // a creature that appears in a running scene (not the first frame or a reload) rises out of the floor
                if (slime_frame_no > 1 && !new_scene && n_born < 4) born[n_born++] = i;
                slime_trail_push(s, pd);
            } else {
                // trail: a floor point each time it has slid a bit (its own goo radius / 2) or every 0.5 s while it creeps
                const auto& last = s.trail[(s.trail_head + kTrailPts - 1) % kTrailPts];
                const float tx = pd[0] - last[0], tz = pd[2] - last[2], moved = std::sqrt(tx * tx + tz * tz);
                if (s.trail_n == 0 || moved > std::max(0.5f * s.R, 0.4f) || (moved > 0.08f && slime_time - last[3] > 0.5f) || std::abs(p[1] - last[1]) > 1.5f) {
                    if (s.trail_n && (moved > 12.0f || std::abs(p[1] - last[1]) > 1.5f)) s.trail_n = 0;   // a teleport or a drop: no streak
                    slime_trail_push(s, pd);
                }
                if (std::isfinite(health) && health <= 0.0f && s.health > 0.0f && !s.splatted && n_died < 4) { died[n_died++] = i; ++n_vanished; }
                // events of this frame happened since the last one: they start at its clock (the first grid step of this frame)
                const double ev_t = std::min(prev_slime_clock, slime_clock);
                // nearest living hero (push direction of a hit, target of a lunge)
                float hd[2] = {0.0f, 0.0f}, hdist = 1e9f;
                for (unsigned k = 0; k < n_heroes; ++k) {
                    const float ax = heroes[k][0] - pd[0], az = heroes[k][2] - pd[2], dd = std::sqrt(ax * ax + az * az);
                    if (dd < hdist && std::abs(heroes[k][1] - p[1]) < 3.0f) { hdist = dd; hd[0] = ax; hd[1] = az; }
                }
                if (std::isfinite(health) && health < s.health - 1e-3f && health > 0.0f) {
                    // hit: an impulse into the ring / squash / lean springs, pushed away from the hero who struck
                    const float k = std::clamp((s.health - health) / std::max(s.health, 1.0f) * 1.5f + 0.4f, 0.4f, 1.0f);
                    const float l = hdist < 1e8f && hdist > 1e-3f ? -1.0f / hdist : 0.0f;
                    s.m.kick_hit(ev_t, k, hd[0] * l, hd[1] * l);
                }
                if (std::isfinite(health) && health <= 0.0f && !s.dead) { s.dead = true; s.m.start_death(ev_t); }
                // lunge: the game's own contact attack. CreatureContact (0x8002F64C, src/game/enemy_move.c) runs when the slime
                // touches its player: it notes the struck player (+0x2A8), raises the hit count (+0x2AA) and requests action 0xC
                // (0x10 on every eighth hit); the current / requested action is +0xB4 / +0xB8. A new attack (the action turning
                // to 0xC / 0x10, or the hit count rising) surges towards the struck hero (else the nearest one).
                if (ram.ok(cr, 0x2B0u)) {
                    const uint32_t act = ram.u32(cr + 0xB4u), want = ram.u32(cr + 0xB8u);
                    const bool attacking = act == 0xCu || act == 0x10u || want == 0xCu || want == 0x10u;
                    const uint16_t hits = ram.u16(cr + 0x2AAu);   // raised by the sleeping dead's contact; harmless for the slime
                    const bool strike = (attacking && !s.attacking) || hits != s.hit_count;
                    if (strike && !s.dead && slime_clock >= s.lunge_ready && s.m.emerge > 0.9f) {
                        float td[2] = {hd[0], hd[1]};
                        const uint32_t who = ram.u16(cr + 0x2A8u);   // EN_CR_HIT_PLAYER: u16, the player struck
                        if (who < 4u) {
                            const uint32_t pl = 0x8021E3F0u + who * 0x964u;
                            if (ram.ok(pl, 0xCCu)) {
                                const float ax = ram.f32(pl + 0x34u) - pd[0], az = ram.f32(pl + 0x3Cu) - pd[2];
                                if (std::isfinite(ax) && std::isfinite(az) && ax * ax + az * az < 400.0f) { td[0] = ax; td[1] = az; }
                            }
                        }
                        if (td[0] * td[0] + td[1] * td[1] > 1e-6f) {
                            s.m.start_lunge(ev_t, td[0], td[1]);
                            s.lunge_ready = slime_clock + 0.45;      // one surge per blow, not one per frame of the attack action
                        }
                    }
                    s.attacking = attacking;
                    s.hit_count = hits;
                }
                if (std::isfinite(health)) s.health = health;
                const float fp[2] = {pd[0], pd[2]};
                s.m.R = s.R;
                s.m.advance(fp, slime_clock);
            }
            std::copy_n(pd, 3, s.pos);
            s.live = true;
            slime_roots.emplace_back(node, i);
            // glow light at the body centre (view space), nearest first
            float c[3];
            mat_xform(slime_view, pd, c);
            if (c[2] > -8.0f && slime_death_test < 0.0f) {      // (the offline death check hides the body, its glow too)
                SlimeGlow g{};
                const float up[3] = {slime_view[3], slime_view[4], slime_view[5]};
                for (unsigned k = 0; k < 3; ++k) g.p[k] = c[k] + up[k] * 0.35f;
                const float pulse = (0.85f + 0.15f * std::sin(slime_time * 1.7f + s.seed * 9.0f)) * std::clamp(s.m.emerge, 0.0f, 1.0f) * (1.0f - 0.7f * s.m.death);
                float packed = 0.0f, scale = 1.0f;
                for (unsigned k = 0; k < 3; ++k, scale *= 256.0f) packed += std::floor(std::clamp(s.colour[k] * pulse, 0.0f, 1.0f) * 255.0f + 0.5f) * scale;
                g.p[3] = packed;
                g.foot[0] = pd[0]; g.foot[1] = pd[1]; g.foot[2] = pd[2]; g.foot[3] = s.R;
                g.d2 = c[0] * c[0] + c[1] * c[1] + c[2] * c[2];
                g.slot = i;
                slime_glows.push_back(g);
            }
        }
        std::sort(slime_roots.begin(), slime_roots.end());
        // new creatures in a running scene rise out of the floor (more than three at once is a level start: they just stand)
        if (n_born <= 3)
            for (unsigned k = 0; k < n_born; ++k) { slime_slots[born[k]].m.emerge = 0.0f; slime_slots[born[k]].m.emergev = 0.0f; }
        // deaths: the goo spreads into a puddle and soaks into the floor (no more than three at once: more is a reload); a slime
        // that collapsed first leaves a puddle as wide as its spread body
        if (n_vanished <= 3)
            for (unsigned k = 0; k < n_died; ++k) {
                SlimeSlot& s = slime_slots[died[k]];
                s.splatted = true;
                const float at[3] = {s.pos[0], s.pos[1], s.pos[2]};
                slime_add_splat(at, s.R * 1.1f * (1.0f + 0.5f * std::max(s.m.death, 0.6f * static_cast<float>(s.dead))), s.colour, 0.0f, s.node ^ slime_frame_no);
            }
        if (slime_anim.kind >= 0) slime_anim_frame();
        // GDL_SCENE_SLIME_DEATH=AGE (offline checks only): every slime died AGE seconds before the first rendered frame (its body is hidden)
        if (slime_death_test >= 0.0f && slime_frame_no == 1)
            for (const auto& r : slime_roots) {
                const SlimeSlot& s = slime_slots[r.second];
                slime_add_splat(s.pos, s.R * 1.1f, s.colour, 0.0f, s.node, slime_death_test);
            }
        if (slime_glows.size() > kSlimeGlowMax) {
            std::nth_element(slime_glows.begin(), slime_glows.begin() + kSlimeGlowMax, slime_glows.end(), [](const SlimeGlow& a, const SlimeGlow& b) { return a.d2 < b.d2; });
            slime_glows.resize(kSlimeGlowMax);
        }
        // GDL_SCENE_SLIME_GLOW_FILL=1 (performance tests only): repeat the glows until all kSlimeGlowMax slots are in use
        if (slime_glow_fill && !slime_glows.empty())
            for (size_t k = 0; slime_glows.size() < kSlimeGlowMax; ++k) slime_glows.push_back(slime_glows[k]);
    }
    const bool slime_glow_fill = std::getenv("GDL_SCENE_SLIME_GLOW_FILL") != nullptr;
    // GDL_SCENE_SLIME_TEST=VX,VZ[,HIT_AGE] (offline checks only): every slime slides with this world velocity (units per second) and,
    // with HIT_AGE >= 0, was hit that many seconds before the first rendered frame
    std::array<float, 3> slime_test = [] {
        std::array<float, 3> t{0.0f, 0.0f, -1.0f};
        if (const char* e = std::getenv("GDL_SCENE_SLIME_TEST")) std::sscanf(e, "%f,%f,%f", &t[0], &t[1], &t[2]);
        return t;
    }();

    // GDL_SCENE_SLIME_ANIM (offline): replay the scripted scenario from its start to time T at the chosen frame rate through the
    // same motion code, then move each slime's body, floor marks and trail by the scripted displacement (screen right / camera
    // forward on the floor). Deterministic: every rendered frame recomputes it from the scenario start.
    void slime_anim_frame() {
        float rt[2] = {slime_view[0], slime_view[6]}, fw[2] = {slime_view[2], slime_view[8]};
        for (float* a : {rt, fw}) { const float l = std::sqrt(a[0] * a[0] + a[1] * a[1]); if (l > 1e-5f) { a[0] /= l; a[1] /= l; } else { a[0] = 1.0f; a[1] = 0.0f; } }
        const int kind = slime_anim.kind;
        const double T = slime_anim.t, t0 = std::min(SlimeScript::start(kind), T);
        for (const auto& r : slime_roots) {
            SlimeSlot& s = slime_slots[r.second];
            const float base[3] = {s.pos[0], s.pos[1], s.pos[2]};
            float d[2];
            SlimeScript::disp(kind, t0, rt, fw, d);
            float p[2] = {base[0] + d[0], base[2] + d[1]};
            SlimeMotion m;
            m.reset(p, t0, s.R, kind == SlimeScript::kEmerge);
            SlimeScript::events(kind, m, rt);
            s.trail_n = 0; s.trail_head = 0;
            auto stamp = [&](const float q[2], double t) {
                auto& tp = s.trail[s.trail_head];
                tp = {q[0], base[1], q[1], slime_time - static_cast<float>(T - t)};
                s.trail_head = static_cast<uint8_t>((s.trail_head + 1) % kTrailPts);
                s.trail_n = static_cast<uint8_t>(std::min<unsigned>(s.trail_n + 1u, kTrailPts));
            };
            stamp(p, t0);
            const int64_t f0 = static_cast<int64_t>(std::ceil(t0 * slime_anim.fps - 1e-9));
            for (int64_t fi = f0 + 1;; ++fi) {
                double t = static_cast<double>(fi) / slime_anim.fps;
                const bool last = t >= T - 1e-9;
                if (last) t = T;
                SlimeScript::disp(kind, t, rt, fw, d);
                p[0] = base[0] + d[0]; p[1] = base[2] + d[1];
                m.advance(p, t);
                const auto& lt = s.trail[(s.trail_head + kTrailPts - 1) % kTrailPts];
                const float mx = p[0] - lt[0], mz = p[1] - lt[2], moved = std::sqrt(mx * mx + mz * mz);
                if (moved > std::max(0.5f * s.R, 0.4f) || (moved > 0.08f && (slime_time - static_cast<float>(T - t)) - lt[3] > 0.5f)) stamp(p, t);
                if (last) break;
            }
            s.m = m;
            s.anim_disp[0] = d[0]; s.anim_disp[1] = d[1];
            s.pos[0] = base[0] + d[0]; s.pos[2] = base[2] + d[1];
            s.dead = kind == SlimeScript::kDeath && T >= SlimeScript::kEventAt;
            s.hidden = kind == SlimeScript::kDeath && T >= SlimeScript::kVanishAt;
            if (s.dead && slime_frame_no == 1)
                slime_add_splat(s.pos, s.R * 1.1f * 1.3f, s.colour, 0.0f, s.node, static_cast<float>(T - SlimeScript::kEventAt));
            for (SlimeGlow& g : slime_glows)
                if (g.slot == r.second) {
                    g.foot[0] = s.pos[0]; g.foot[2] = s.pos[2];
                    for (unsigned k = 0; k < 3; ++k) g.p[k] += slime_view[k] * d[0] + slime_view[6 + k] * d[1];
                    if (s.hidden) g.foot[3] = 0.0f, g.p[3] = 0.0f;
                }
        }
    }

    void slime_fill_frame(FrameCB& fc) {
        fc.slime_n[0] = static_cast<float>(slime_glows.size());
        fc.slime_n[1] = 0.75f;                               // strength of the light thrown on the surroundings
        fc.slime_n[2] = 6.5f;                                // its reach (world units)
        for (size_t k = 0; k < slime_glows.size(); ++k) {
            std::copy_n(slime_glows[k].p, 4, fc.slime_glow[k]);
            std::copy_n(slime_glows[k].foot, 4, fc.slime_foot[k]);      // contact shadow, wet halo (world floor centre, goo radius)
        }
        fc.slime_m[2] = slime_time;
        // the floor marks work in world space
        if (fc.world_y[0] == 0.0f && fc.world_y[1] == 0.0f && fc.world_y[2] == 0.0f) {
            float rows[3][4];
            rows_from(slime_cam, rows);
            std::copy_n(rows[0], 4, fc.world_x);
            std::copy_n(rows[1], 4, fc.world_y);
            std::copy_n(rows[2], 4, fc.world_z);
        }
        const float cam_pos[3] = {fc.world_x[3], fc.world_y[3], fc.world_z[3]};
        auto dist2 = [&](const float* p) { const float a = p[0] - cam_pos[0], b = p[1] - cam_pos[1], c = p[2] - cam_pos[2]; return a * a + b * b + c * c; };
        // trails: the kTrailMax slimes nearest the camera with a wet streak younger than kTrailLife
        struct Cand { float d2; unsigned slot; };
        std::array<Cand, kSlimeSlots> cand{};
        unsigned nc = 0;
        const bool test_slide = slime_test[0] != 0.0f || slime_test[1] != 0.0f;
        for (unsigned i = 0; i < kSlimeSlots; ++i) {
            const SlimeSlot& s = slime_slots[i];
            if (!s.node || (!s.live && !s.trail_n)) continue;
            if (!test_slide) {
                if (s.trail_n < 1) continue;
                const auto& newest = s.trail[(s.trail_head + kTrailPts - 1) % kTrailPts];
                if (slime_time - newest[3] > kTrailLife && !s.live) continue;
                if (s.trail_n < 2 && !s.live) continue;
            } else if (!s.live) continue;
            cand[nc++] = {dist2(s.pos), i};
        }
        std::sort(cand.begin(), cand.begin() + nc, [](const Cand& a, const Cand& b) { return a.d2 < b.d2; });
        unsigned groups = 0;
        for (unsigned c = 0; c < nc && groups < kTrailMax; ++c) {
            const SlimeSlot& s = slime_slots[cand[c].slot];
            float pts[kTrailPts][4];
            unsigned np = 0;
            if (test_slide) {
                // GDL_SCENE_SLIME_TEST: the slime has been sliding at that velocity: its streak lies behind it
                for (; np < kTrailPts; ++np) {
                    const float age = 0.65f * static_cast<float>(np);
                    pts[np][0] = s.pos[0] - slime_test[0] * age; pts[np][1] = s.pos[1]; pts[np][2] = s.pos[2] - slime_test[1] * age; pts[np][3] = age;
                }
            } else {
                if (s.live) { pts[0][0] = s.pos[0]; pts[0][1] = s.pos[1]; pts[0][2] = s.pos[2]; pts[0][3] = 0.0f; np = 1; }
                for (unsigned k = 0; k < s.trail_n && np < kTrailPts; ++k) {
                    const auto& t = s.trail[(s.trail_head + kTrailPts - 1 - k) % kTrailPts];
                    const float age = std::max(slime_time - t[3], 0.0f);
                    pts[np][0] = t[0]; pts[np][1] = t[1]; pts[np][2] = t[2]; pts[np][3] = age;
                    ++np;
                    if (age > kTrailLife) break;                     // this one closes the oldest segment
                }
            }
            if (np < 2) continue;
            const float width = std::clamp(s.R * 0.62f, 0.4f, 3.0f);
            const float code = 8.0f * std::floor(width * 20.0f + 0.5f);
            float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
            for (unsigned k = 0; k < kTrailPts; ++k) {
                float* o = fc.slime_trail[groups * kTrailPts + k];
                if (k >= np) { o[0] = o[1] = o[2] = 0.0f; o[3] = -1.0f; continue; }
                std::copy_n(pts[k], 3, o);
                o[3] = code + std::min(pts[k][3], 7.9f);
                for (unsigned a = 0; a < 3; ++a) { lo[a] = std::min(lo[a], pts[k][a]); hi[a] = std::max(hi[a], pts[k][a]); }
            }
            float* b = fc.slime_trail_b[groups];
            for (unsigned a = 0; a < 3; ++a) b[a] = 0.5f * (lo[a] + hi[a]);
            b[3] = 0.5f * std::sqrt((hi[0] - lo[0]) * (hi[0] - lo[0]) + (hi[1] - lo[1]) * (hi[1] - lo[1]) + (hi[2] - lo[2]) * (hi[2] - lo[2])) + width * 1.5f;
            ++groups;
        }
        // splats younger than kSplatLife, nearest first
        unsigned ns = 0;
        std::array<Cand, kSplatMax> sc{};
        for (unsigned k = 0; k < kSplatMax; ++k)
            if (slime_time - slime_splats[k].born < kSplatLife && slime_time >= slime_splats[k].born - 0.01f) sc[ns++] = {dist2(slime_splats[k].pos), k};
        std::sort(sc.begin(), sc.begin() + ns, [](const Cand& a, const Cand& b) { return a.d2 < b.d2; });
        for (unsigned k = 0; k < ns; ++k) {
            const SlimeSplat& p = slime_splats[sc[k].slot];
            std::copy_n(p.pos, 3, fc.slime_splat[k]);
            fc.slime_splat[k][3] = p.R;
            float packed = 0.0f, scale = 1.0f;
            for (unsigned a = 0; a < 3; ++a, scale *= 256.0f) packed += std::floor(std::clamp(p.colour[a], 0.0f, 1.0f) * 255.0f + 0.5f) * scale;
            fc.slime_splat_p[k][0] = slime_time - p.born; fc.slime_splat_p[k][1] = p.seed; fc.slime_splat_p[k][2] = p.kind; fc.slime_splat_p[k][3] = packed;
        }
        // GDL_SCENE_SLIME_GLOW_FILL=1 (performance tests only): every trail and splat slot in use too
        if (slime_glow_fill) {
            for (unsigned g = groups; g > 0 && g < kTrailMax; ++g) {
                std::copy_n(fc.slime_trail_b[g % groups], 4, fc.slime_trail_b[g]);
                for (unsigned k = 0; k < kTrailPts; ++k) std::copy_n(fc.slime_trail[(g % groups) * kTrailPts + k], 4, fc.slime_trail[g * kTrailPts + k]);
            }
            if (groups) groups = kTrailMax;
            for (unsigned k = ns; k > 0 && k < kSplatMax; ++k) { std::copy_n(fc.slime_splat[k % ns], 4, fc.slime_splat[k]); std::copy_n(fc.slime_splat_p[k % ns], 4, fc.slime_splat_p[k]); }
            if (ns) ns = kSplatMax;
            for (size_t k = slime_glows.size(); k < kSlimeGlowMax && !slime_glows.empty(); ++k) std::copy_n(fc.slime_foot[k % slime_glows.size()], 4, fc.slime_foot[k]);
        }
        fc.slime_m[0] = static_cast<float>(groups);
        fc.slime_m[1] = static_cast<float>(ns);
        if (slime_log)
            std::fprintf(stderr, "slime: %u trails (first %.1f %.1f %.1f w %.2f .. %.1f %.1f %.1f w %.2f, bound r %.1f), %u splats, clock %.2f\n", groups,
                         fc.slime_trail[0][0], fc.slime_trail[0][1], fc.slime_trail[0][2], fc.slime_trail[0][3], fc.slime_trail[7][0], fc.slime_trail[7][1],
                         fc.slime_trail[7][2], fc.slime_trail[7][3], fc.slime_trail_b[0][3], ns, slime_time);
    }

    // Before submit of an object batch: a slime card becomes the footprint of the slime dome (constants, rtpad bit, enlarged card).
    void slime_batch(const GuestRam& ram, const SceneObject& o, const Mesh& g, const DrawState& ds, DrawCB& cb, const Tex* t0) {
        if (!slime_level || slime_roots.empty() || g.mesh_type != 9 || !ds.zwrite || g.pos.size() < 9 || (cb.flags & (F_SCREEN | F_EXACT))) return;
        uint32_t node = o.node, slot = ~0u;
        for (unsigned depth = 0; node && depth < 8; ++depth) {
            const auto it = std::lower_bound(slime_roots.begin(), slime_roots.end(), std::make_pair(node, 0u));
            if (it != slime_roots.end() && it->first == node) { slot = it->second; break; }
            if (!ram.ok(node, 0x1Cu)) break;
            node = depth == 0 ? o.parent : ram.u32(node + 0x18u);
        }
        if (slot == ~0u) return;
        SlimeSlot& s = slime_slots[slot];
        // card extent (object space) and its uv rectangle (Glide units)
        float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f}, ulo[2] = {1e30f, 1e30f}, uhi[2] = {-1e30f, -1e30f};
        const size_t nv = g.pos.size() / 3;
        for (size_t k = 0; k < nv; ++k) {
            for (unsigned a = 0; a < 3; ++a) { lo[a] = std::min(lo[a], g.pos[k * 3 + a]); hi[a] = std::max(hi[a], g.pos[k * 3 + a]); }
            if (g.uv.size() >= (k + 1) * 2) for (unsigned a = 0; a < 2; ++a) { ulo[a] = std::min(ulo[a], g.uv[k * 2 + a]); uhi[a] = std::max(uhi[a], g.uv[k * 2 + a]); }
        }
        const Mat34& m = o.model_view;
        const float sx = std::sqrt(m[0] * m[0] + m[1] * m[1] + m[2] * m[2]), sy = std::sqrt(m[3] * m[3] + m[4] * m[4] + m[5] * m[5]);
        const float half_w = 0.5f * (hi[0] - lo[0]) * sx, half_h = 0.5f * (hi[1] - lo[1]) * sy;
        const float card_half = std::max(half_w, half_h);
        if (!(card_half > 0.05f) || !(card_half < 60.0f)) return;
        // floor centre of the slime: the card's own centre (it follows the drawn creature), dropped to the record's floor height
        float centre_obj[3] = {0.5f * (lo[0] + hi[0]), 0.5f * (lo[1] + hi[1]), 0.5f * (lo[2] + hi[2])}, card_c[3];
        mat_xform(m, centre_obj, card_c);
        const float up[3] = {slime_view[3], slime_view[4], slime_view[5]};
        float floor_v[3];
        mat_xform(slime_view, s.pos, floor_v);
        const float above = (card_c[0] - floor_v[0]) * up[0] + (card_c[1] - floor_v[1]) * up[1] + (card_c[2] - floor_v[2]) * up[2];
        const float lift = std::clamp(above, 0.0f, card_half * 1.5f);
        float C[3];
        for (unsigned a = 0; a < 3; ++a) C[a] = card_c[a] - up[a] * lift;
        // the goo spreads wider and flatter than the arcade's picture: a low, lobed puddle reads as floor slime from the play camera
        const float R = std::min(half_w, half_h * 1.6f) * 0.92f * 1.25f;
        const float H = R * 0.24f;
        s.R = R;
        // move the card towards the camera (scale about the eye: same projection) so the whole dome lies behind its plane, and enlarge
        // it about its centre until it covers the dome's footprint on the screen
        if (s.hidden) { cb.rtpad[2] |= kSlimeDrawBit; cb.slime[6][3] = 0.0f; cb.slime[0][3] = R; cb.slime[1][3] = H; return; }   // (shader clips it)
        SlimeMotion& mo = s.m;
        if (slime_test[0] != 0.0f || slime_test[1] != 0.0f) {   // GDL_SCENE_SLIME_TEST: a steady slide at that velocity
            mo.v[0] = slime_test[0]; mo.v[1] = slime_test[1];
            const float l = std::sqrt(mo.v[0] * mo.v[0] + mo.v[1] * mo.v[1]);
            mo.head[0] = mo.v[0] / l; mo.head[1] = mo.v[1] / l;
            mo.amp = std::clamp((l / std::max(R, 0.3f) - 0.05f) / 0.75f, 0.0f, 1.0f);
            mo.phase = static_cast<float>(std::fmod(slime_clock * l / std::max(R, 0.3f) / 1.7, 1.0));
        }
        if (slime_test[2] >= 0.0f && slime_frame_no == 1 && mo.hit == 0.0f && mo.hitv == 0.0f) {   // ... hit HIT_AGE seconds ago
            const float p2[2] = {mo.x[0], mo.x[1]};
            mo.reset(p2, 0.0, R, false);
            mo.kick_hit(0.0, 1.0f, 1.0f, 0.0f);
            mo.advance(p2, slime_test[2]);
        }
        const float sn = mo.stretch();
        const float jl = std::sqrt(mo.j[0] * mo.j[0] + mo.j[1] * mo.j[1]);
        float Rb, Hb;
        SlimeMotion::bounds(R, H, sn, mo.hit, mo.amp, jl, mo.bend, mo.sq, mo.lunge, mo.emerge, mo.death, Rb, Hb);   // = slime_shade
        // offline scripted motion: the body is drawn displaced by the scenario
        if (s.anim_disp[0] != 0.0f || s.anim_disp[1] != 0.0f) {
            float dv[3];
            for (unsigned k = 0; k < 3; ++k) dv[k] = slime_view[k] * s.anim_disp[0] + slime_view[6 + k] * s.anim_disp[1];
            for (unsigned k = 0; k < 3; ++k) { card_c[k] += dv[k]; C[k] += dv[k]; cb.mv[k][3] += dv[k]; cb.pmv[k][3] += dv[k]; }
        }
        const float reach = std::sqrt(Rb * Rb + Hb * Hb);
        const float zc = card_c[2];
        const float near_z = slime_near > 0.0f ? slime_near : 1.0f;
        const float z_card = std::max(zc - reach - lift, near_z * 1.05f);
        if (zc <= near_z * 1.2f || z_card >= zc) return;
        const float fz = z_card / zc;
        const float off = std::sqrt((C[0] - card_c[0]) * (C[0] - card_c[0]) + (C[1] - card_c[1]) * (C[1] - card_c[1]));
        const float need = (off + reach) * zc / std::max(zc - reach, near_z);
        const float kx = std::clamp(need / std::max(half_w, 1e-3f), 1.0f, 6.0f), ky = std::clamp(need / std::max(half_h, 1e-3f), 1.0f, 6.0f);
        for (auto* rows : {&cb.mv, &cb.pmv}) {
            float (&r)[3][4] = *rows;
            // object space: card centre c; v = M (c + K (p - c)) = M K p + M (I - K) c, then everything times fz
            const float cx = centre_obj[0], cy = centre_obj[1];
            for (unsigned k = 0; k < 3; ++k) {
                r[k][3] += r[k][0] * (1.0f - kx) * cx + r[k][1] * (1.0f - ky) * cy;
                r[k][0] *= kx; r[k][1] *= ky;
                for (unsigned a = 0; a < 4; ++a) r[k][a] *= fz;
            }
        }
        // the texture's own hue (variant identity), kept at full saturation and brightness
        // (a grey texture is the game's hit-flash override: the slime keeps the hue it had)
        if (t0 && t0->valid) {
            const float mx = std::max({t0->avg[0], t0->avg[1], t0->avg[2], 1e-3f}), mn = std::min({t0->avg[0], t0->avg[1], t0->avg[2]});
            if ((mx - mn) > 0.25f * mx)
                for (unsigned a = 0; a < 3; ++a) s.colour[a] = std::clamp(t0->avg[a] / mx, 0.0f, 1.0f);
        }
        const float X[3] = {slime_view[0], slime_view[1], slime_view[2]}, Z[3] = {slime_view[6], slime_view[7], slime_view[8]};
        const float cr[3] = {X[1] * up[2] - X[2] * up[1], X[2] * up[0] - X[0] * up[2], X[0] * up[1] - X[1] * up[0]};
        const float hand = cr[0] * Z[0] + cr[1] * Z[1] + cr[2] * Z[2] >= 0.0f ? 1.0f : -1.0f;
        const float s0[4] = {C[0], C[1], C[2], R}, s1[4] = {up[0], up[1], up[2], H}, s2[4] = {X[0], X[1], X[2], slime_time},
                    s3[4] = {mo.head[0], mo.head[1], sn, mo.hit},
                    s4[4] = {0.5f * (ulo[0] + uhi[0]), 0.5f * (ulo[1] + uhi[1]), 0.5f * (uhi[0] - ulo[0]), 0.5f * (uhi[1] - ulo[1])},
                    s5[4] = {s.colour[0], s.colour[1], s.colour[2], s.seed}, s6[4] = {mo.death, 1.0f, hand, slime_death_test >= 0.0f ? 0.0f : 1.0f},
                    s7[4] = {mo.phase, mo.amp, mo.j[0], mo.j[1]}, s8[4] = {mo.sq, mo.bend, mo.lunge, mo.emerge};
        const float* src[9] = {s0, s1, s2, s3, s4, s5, s6, s7, s8};
        for (unsigned k = 0; k < 9; ++k) std::copy_n(src[k], 4, cb.slime[k]);
        cb.rtpad[2] |= kSlimeDrawBit;
        cb.rtmaterial[3] = std::max(cb.rtmaterial[3], 0.35f);     // the goo glows: an emitter for the ray-traced light
        ++slime_draws;
        if (slime_log)
            std::fprintf(stderr, "slime: slot %u node %08X obj %08X card %.2fx%.2f lift %.2f R %.2f view %.1f %.1f %.1f k %.2f/%.2f fz %.3f uv %.0f..%.0f %.0f..%.0f vel %.2f %.2f hit %.2f tex %ux%u avg %.2f %.2f %.2f\n",
                         slot, o.node, o.obj_id, half_w * 2, half_h * 2, lift, R, C[0], C[1], C[2], kx, ky, fz, ulo[0], uhi[0], ulo[1], uhi[1],
                         mo.v[0], mo.v[1], mo.hit, t0 ? t0->w : 0u, t0 ? t0->h : 0u, t0 ? t0->avg[0] : 0.f, t0 ? t0->avg[1] : 0.f, t0 ? t0->avg[2] : 0.f);
    }
    float slime_near = 1.0f;

    // Acid trap pools: the green-barrel poison cloud laid on the floor (ooze_world, scene_renderer.cpp) gets the wet goo surface of
    // the slimes in the main pixel shader (slime_pool_shade, rtpad[2] bit 22): slime[0] = world centre at the pool's top, radius;
    // slime[1] = seed, -, -, -. The clock is the slime clock of the Frame constants (slime_m.z).
    static constexpr uint32_t kSlimePoolBit = 1u << 22;
    void slime_pool_object(const SceneObject& o, const GpuMesh& gm, DrawCB& cb) {
        if (!slime_level) return;
        float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
        for (unsigned c = 0; c < 8; ++c) {
            const float p[3] = {(c & 1) ? gm.bmax[0] : gm.bmin[0], (c & 2) ? gm.bmax[1] : gm.bmin[1], (c & 4) ? gm.bmax[2] : gm.bmin[2]};
            float w[3];
            mat_xform(o.world, p, w);
            for (unsigned k = 0; k < 3; ++k) { lo[k] = std::min(lo[k], w[k]); hi[k] = std::max(hi[k], w[k]); }
        }
        const float R = 0.5f * std::max(hi[0] - lo[0], hi[2] - lo[2]);
        if (!(R > 0.2f) || !(R < 40.0f)) return;
        uint32_t h = o.node * 0x9E3779B1u; h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12;
        cb.slime[0][0] = 0.5f * (lo[0] + hi[0]); cb.slime[0][1] = hi[1]; cb.slime[0][2] = 0.5f * (lo[2] + hi[2]); cb.slime[0][3] = R;
        cb.slime[1][0] = static_cast<float>(h & 0xFFFFu) / 65536.0f;
        cb.rtpad[2] |= kSlimePoolBit;
        if (slime_log) std::fprintf(stderr, "slime: acid pool node %08X obj %08X centre %.1f %.1f %.1f R %.2f\n", o.node, o.obj_id, cb.slime[0][0], hi[1], cb.slime[0][2], R);
    }

    // shader text: the slime code spliced in front of shade_pixel (GDL_SLIME variant and GDL_SLIME_GLOW use it)
    std::string slime_shader_source(std::string source) const {
        if (!slime_level) return source;
        static const char* const anchor = "PsOut shade_pixel(VsOut i, out float3 base) {";
        const size_t at = source.find(anchor);
        if (at == std::string::npos) throw std::runtime_error("slime: shade_pixel anchor not found in the scene shader");
        source.insert(at, kSlimeHlsl);
        return source;
    }
