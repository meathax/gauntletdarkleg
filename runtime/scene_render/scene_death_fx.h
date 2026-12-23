#pragma once
// Shared enemy Death character detection & motion tracking for the native scene renderer:
//   - Enemy Death / Grim Reaper ONLY (creature kind 27 = 0x1B in G_CREATURES 0x80220BB0); never applies to player characters.
// Read-only over GuestRam + SceneFrame; feeds GPU FX (deep black smoke, dark shadow streaks, ghost wisps),
// Living Fog (volumetric black shroud + lingering smoke trail), and SpfxEchoLayer (spectral shadow afterimages).

#include "scene/scene_capture.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace gdl::scene_render {

struct DeathActor {
    uint64_t key = 0;                // stable per-actor identity across frames
    uint32_t node = 0;               // root MBNode of this Death character
    int8_t hero_slot = -1;           // -1 for enemy Death (kind 27); 0 only when GDL_SCENE_DEATH_FX_FORCE > 0
    bool is_enemy = false;
    bool sleeping = false;           // enemy Death crouched/dormant (state 8)
    bool dying = false;              // enemy Death banishing (state 10)
    bool dying_onset = false;        // true on the first frame dying begins
    bool aggressive = false;         // attacking, turbo, or actively hunting
    bool visible = false;            // at least one drawn SceneObject under `node` this frame
    float feet[3] = {};              // world feet / cloak hem position
    float body[3] = {};              // world torso / mid-cloak centre
    float prev_feet[3] = {};         // feet position on the previous frame (for seamless trail ribbons)
    float vel[3] = {};               // smoothed world velocity (units / s)
    float speed = 0.0f;              // horizontal speed (units / s)
    float step_dist = 0.0f;          // world distance moved since previous frame
    float height = 5.4f;             // world height feet -> crown
    float radius = 1.6f;             // approximate body radius
    float intensity = 1.0f;          // 0.42 sleeping, 1.0 active
};

class DeathFxTracker {
public:
    static constexpr uint32_t kPlayers = 0x8021E3F0u, kPlayerStride = 0x964u;
    static constexpr uint32_t kCreatures = 0x80220BB0u, kCreatureCount = 0x8021CD28u, kCreatureStride = 0x368u;
    static constexpr uint32_t kEnemyDeathKind = 27u;   // 0x1B: DEATH (Grim Reaper)

    // Diagnostic switch for offline visual verification only (default 0 = off):
    //   1 = treat player 0 as Death (stationary/in-place)
    //   2 = treat player 0 as Death and synthesize a moving glide path across warmed-up frames
    static int force_mode() {
        static const int m = [] {
            const char* e = std::getenv("GDL_SCENE_DEATH_FX_FORCE");
            return (e && *e) ? std::atoi(e) : 0;
        }();
        return m;
    }

    void clear() {
        actors_.clear();
        nodes_.clear();
        tracks_.clear();
        last_time_ = -1.0e9f;
        frame_ = 0;
    }

    void update(const gdl::scene::GuestRam& ram, const gdl::scene::SceneFrame& f, float now, bool allow) {
        actors_.clear();
        nodes_.clear();
        ++frame_;
        if (!allow || (f.state.game_state != 0x400Fu && f.state.game_state != 0x400Bu)) {
            if (now < last_time_ - 1.0f || now > last_time_ + 2.0f) tracks_.clear();
            last_time_ = now;
            return;
        }
        float dt = 0.0f;
        if (last_time_ > -1.0e8f) {
            const float d = now - last_time_;
            if (d < -1.0f || d > 2.0f) tracks_.clear();
            else dt = std::clamp(d, 0.0f, 0.1f);
        }
        last_time_ = now;

        struct Candidate {
            uint64_t key = 0;
            uint32_t node = 0;
            int8_t hero_slot = -1;
            bool is_enemy = false;
            bool sleeping = false;
            bool dying = false;
            bool aggressive = false;
            float feet[3] = {};
            float height = 5.4f;
            float radius = 1.6f;
            float intensity = 1.0f;
            bool has_drawn = false;
            uint16_t min_depth = 0xFFFFu;
            float root_world[3] = {};
            float sum_x = 0.0f, sum_z = 0.0f, min_y = 1.0e9f, max_y = -1.0e9f;
            uint32_t part_count = 0;
        };
        static thread_local std::vector<Candidate> cands;   // scratch: no allocation per frame
        cands.clear();
        const int force = force_mode();

        // 1. Diagnostic offline preview only (GDL_SCENE_DEATH_FX_FORCE > 0); never applies to player characters in normal play.
        if (force > 0) {
            constexpr int p = 0;
            const uint32_t rec = kPlayers + static_cast<uint32_t>(p) * kPlayerStride;
            uint32_t node = 0;
            float feet[3] = {}, centre[3] = {};
            bool have_hero = false;
            if (f.heroes_valid && f.heroes[p].present && f.heroes[p].node) {
                node = f.heroes[p].node;
                for (int k = 0; k < 3; ++k) { feet[k] = f.heroes[p].feet[k]; centre[k] = f.heroes[p].centre[k]; }
                have_hero = true;
            } else if (ram.ok(rec, 0xCCu)) {
                node = ram.u32(rec + 0x0Cu);
                ram.floats(rec + 0x34u, feet, 3);
                ram.floats(rec + 0x44u, centre, 3);
                have_hero = (node != 0);
            }
            if (have_hero && node && std::isfinite(feet[0]) && std::isfinite(feet[1]) && std::isfinite(feet[2])) {
                Candidate c;
                c.key = 0xD0000000ull;
                c.node = node;
                c.hero_slot = 0;
                c.is_enemy = false;
                c.intensity = 1.0f;
                c.radius = 1.55f;
                if (std::isfinite(centre[1]) && centre[1] > feet[1] + 1.0f && centre[1] < feet[1] + 9.0f)
                    c.height = std::clamp((centre[1] - feet[1]) * 1.24f, 4.4f, 7.2f);
                if (f.heroes_valid && f.heroes[p].present)
                    c.aggressive = f.heroes[p].action_class != 0 || f.heroes[p].action >= 0x10;
                for (int k = 0; k < 3; ++k) c.feet[k] = feet[k];
                cands.push_back(c);
                nodes_.insert(node);
            }
        }

        // 2. Enemy Death (creature kind 27 = 0x1B)
        if (ram.ok(kCreatureCount)) {
            const uint32_t count = std::min<uint32_t>(ram.u32(kCreatureCount), 64u);
            for (uint32_t i = 0; i < count; ++i) {
                const uint32_t cr = kCreatures + i * kCreatureStride;
                if (!ram.ok(cr, 0x220u)) continue;
                if (ram.u32(cr) != kEnemyDeathKind) continue;
                const uint32_t cstate = ram.u32(cr + 0x9Cu);
                if (cstate == 0u) continue;
                const uint32_t node = ram.u32(cr + 0x04u);
                if (!node) continue;
                float pos[3] = {};
                ram.floats(cr + 0x2Cu, pos, 3);
                if (!std::isfinite(pos[0]) || !std::isfinite(pos[1]) || !std::isfinite(pos[2])) continue;
                Candidate c;
                c.key = 0xD1000000ull | (static_cast<uint64_t>(i) << 16) | (node & 0xFFFFu);
                c.node = node;
                c.hero_slot = -1;
                c.is_enemy = true;
                c.sleeping = (cstate == 8u);
                c.dying = (cstate == 10u);
                c.aggressive = (!c.sleeping && !c.dying);
                c.intensity = c.dying ? 1.15f : (c.sleeping ? 0.42f : 1.05f);
                c.height = 5.8f;
                c.radius = 1.75f;
                for (int k = 0; k < 3; ++k) c.feet[k] = pos[k];
                cands.push_back(c);
                nodes_.insert(node);
            }
        }

        if (cands.empty()) return;

        // Resolve drawn SceneObjects under each Death root node for exact interpolated pose & visibility
        for (const gdl::scene::SceneObject& o : f.objects) {
            uint32_t cur = o.node;
            int hit = -1;
            for (unsigned depth = 0; cur && depth < 16; ++depth) {
                if (nodes_.count(cur)) {
                    for (size_t ci = 0; ci < cands.size(); ++ci)
                        if (cands[ci].node == cur) { hit = static_cast<int>(ci); break; }
                    break;
                }
                if (!ram.ok(cur, 0x1Cu)) break;
                cur = (depth == 0) ? o.parent : ram.u32(cur + 0x18u);
            }
            if (hit < 0) continue;
            Candidate& c = cands[static_cast<size_t>(hit)];
            const float wx = o.world[9], wy = o.world[10], wz = o.world[11];
            if (!std::isfinite(wx) || !std::isfinite(wy) || !std::isfinite(wz)) continue;
            c.has_drawn = true;
            if (o.depth < c.min_depth) {
                c.min_depth = o.depth;
                c.root_world[0] = wx; c.root_world[1] = wy; c.root_world[2] = wz;
            }
            c.sum_x += wx; c.sum_z += wz;
            c.min_y = std::min(c.min_y, wy);
            c.max_y = std::max(c.max_y, wy);
            ++c.part_count;
            nodes_.insert(o.node);
        }

        // Build final DeathActor records and update smooth per-actor velocity history
        for (const Candidate& c : cands) {
            // Skip distant off-screen enemies so they don't consume particles out of view
            if (!c.has_drawn && c.is_enemy) {
                const float dx = c.feet[0] - f.camera.target[0], dz = c.feet[2] - f.camera.target[2];
                if (dx * dx + dz * dz > 65.0f * 65.0f) continue;
            }
            DeathActor a;
            a.key = c.key;
            a.node = c.node;
            a.hero_slot = c.hero_slot;
            a.is_enemy = c.is_enemy;
            a.sleeping = c.sleeping;
            a.dying = c.dying;
            a.aggressive = c.aggressive;
            a.visible = c.has_drawn;
            a.height = c.height;
            a.radius = c.radius;
            a.intensity = c.intensity;
            for (int k = 0; k < 3; ++k) a.feet[k] = c.feet[k];

            // For enemy Death, adopt interpolated horizontal world coords from its drawn skeleton when close to RAM pos
            if (c.is_enemy && c.has_drawn && c.part_count > 0) {
                const float rx = c.root_world[0], rz = c.root_world[2];
                const float d2 = (rx - c.feet[0]) * (rx - c.feet[0]) + (rz - c.feet[2]) * (rz - c.feet[2]);
                if (d2 < 36.0f) {
                    a.feet[0] = rx;
                    a.feet[2] = rz;
                    if (c.max_y > c.min_y + 0.5f)
                        a.height = std::clamp((c.max_y - a.feet[1]) + 1.4f, 4.8f, 7.4f);
                }
            }

            // Diagnostic offline glide path (GDL_SCENE_DEATH_FX_FORCE=2 only) to preview moving smoke trails on a static snapshot
            if (force >= 2 && c.hero_slot == 0) {
                const float s = std::max(0.0f, static_cast<float>(frame_) - 1.0f) * 0.033f;
                const float trail_len = 14.0f;
                const float prog = std::min(s * 5.0f, trail_len);
                // Move from (-trail_len, 0, -trail_len*0.4) into the hero's real position at frame 90
                const float rem = std::max(0.0f, trail_len - prog);
                a.feet[0] -= rem * 0.90f;
                a.feet[2] -= rem * 0.42f;
            }

            a.body[0] = a.feet[0];
            a.body[1] = a.feet[1] + a.height * 0.52f;
            a.body[2] = a.feet[2];

            Track& tr = tracks_[a.key];
            tr.last_frame = frame_;
            if (tr.seen && dt > 1e-4f) {
                const float dx = a.feet[0] - tr.feet[0];
                const float dy = a.feet[1] - tr.feet[1];
                const float dz = a.feet[2] - tr.feet[2];
                const float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
                if (dist < 10.0f) {
                    for (int k = 0; k < 3; ++k) a.prev_feet[k] = tr.feet[k];
                    a.step_dist = dist;
                    const float iv[3] = {dx / dt, dy / dt, dz / dt};
                    const float alpha = std::min(1.0f, dt / 0.10f);
                    for (int k = 0; k < 3; ++k) tr.vel[k] += (iv[k] - tr.vel[k]) * alpha;
                } else {
                    for (int k = 0; k < 3; ++k) { a.prev_feet[k] = a.feet[k]; tr.vel[k] = 0.0f; }
                }
            } else {   // first sight; or no time passed (pause, later split-screen pane): the speed stays
                for (int k = 0; k < 3; ++k) a.prev_feet[k] = a.feet[k];
            }
            a.dying_onset = a.dying && !tr.dying;
            tr.dying = a.dying;
            tr.seen = true;
            for (int k = 0; k < 3; ++k) { tr.feet[k] = a.feet[k]; a.vel[k] = tr.vel[k]; }
            a.speed = std::sqrt(a.vel[0] * a.vel[0] + a.vel[2] * a.vel[2]);
            actors_.push_back(a);
        }

        // Prune departed tracks
        if (tracks_.size() > 16) {
            for (auto it = tracks_.begin(); it != tracks_.end();)
                it = (frame_ - it->second.last_frame > 30u) ? tracks_.erase(it) : std::next(it);
        }
    }

    const std::vector<DeathActor>& actors() const { return actors_; }
    bool any() const { return !actors_.empty(); }
    bool is_death_node(uint32_t node) const { return !nodes_.empty() && nodes_.count(node) != 0; }

private:
    struct Track {
        bool seen = false, dying = false;
        uint32_t last_frame = 0;
        float feet[3] = {};
        float vel[3] = {};
    };
    std::vector<DeathActor> actors_;
    std::unordered_set<uint32_t> nodes_;
    std::unordered_map<uint64_t, Track> tracks_;
    float last_time_ = -1.0e9f;
    uint32_t frame_ = 0;
};

} // namespace gdl::scene_render
