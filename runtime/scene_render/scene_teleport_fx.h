#pragma once
// Hero teleporter & level-exit vortex tracking for the native scene renderer:
//   - In-level transporters (EN_PL_FADE +0x8D8: 60..30 departure, 29..0 arrival; EN_PL_DEST +0x8DC: destination)
//   - Level-exit portals (exit_timer +0x1AE: 50..0 ascending/descending exit)
// Read-only over SceneFrame::heroes; feeds Living Fog (volumetric swirling warp mist + ripple blast),
// GPU FX (helical living-fog vortex tendrils, arcane energy ribbons, rune shockwaves, starburst flash & motes),
// and dynamic arcane portal lighting (scene_emitters.inl).

#include "companion_teleport.h"
#include "scene/scene_capture.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <vector>

namespace gdl::scene_render {

enum class TeleportKind : uint8_t {
    Departure = 0,       // fading out on source transporter pad (fade 60..30)
    Arrival = 1,         // materializing on destination pad (fade 29..0)
    PreCharge = 2,       // destination pad gathering mist right before arrival (fade 46..30)
    DepartAfterglow = 3, // lingering swirling mist dissipating at source pad after vanish
    ArriveAfterglow = 4, // lingering mist unwinding around hero after materialization finishes
    LevelExit = 5,       // ascending/descending level-exit portal vortex (exit_timer 50..0)
    IdlePad = 6,         // idle transporter pad in the level emitting swirling white mist before activation
};

struct TeleportSite {
    uint64_t key = 0;            // stable emitter key across frames
    int8_t hero_slot = -1;       // 0..3
    TeleportKind kind = TeleportKind::Departure;
    bool onset = false;          // true on the first frame this phase begins
    bool transit = false;        // true on the exact frame of teleport snap (depart vanish / arrive appear)
    bool companion_recall = false; // true for an AI companion stuck-failsafe warp (seat-tinted arcane vortex)
    float pos[3] = {};           // world floor/feet position of the vortex
    float height = 5.4f;         // hero world height
    float radius = 2.0f;         // vortex base radius
    float phase = 0.0f;          // 0..1 progress through this stage
    float intensity = 1.0f;      // 0..1.25 visual/light strength
};

class TeleportFxTracker {
public:
    // Diagnostic switch for offline visual verification only (default 0 = off):
    //   1 = simulate active Departure swirl on player 0
    //   2 = simulate active Arrival materialization burst on player 0
    //   3 = simulate LevelExit ascending portal vortex on player 0
    //   4 = simulate AI companion failsafe PreCharge gathering beacon (seat 1 sapphire) beside player 0
    //   5 = simulate AI companion failsafe Arrival materialization burst (seat 1 sapphire) on player 0
    static int force_mode() {
        static const int m = [] {
            const char* e = std::getenv("GDL_SCENE_TELEPORT_FX_FORCE");
            return (e && *e) ? std::atoi(e) : 0;
        }();
        return m;
    }

    void clear() {
        sites_.clear();
        linger_.clear();
        hero_state_ = {};
        hero_active_ = {};
        last_time_ = -1.0e9f;
        frame_ = 0;
    }

    void update(const gdl::scene::GuestRam& ram, const gdl::scene::SceneFrame& f, float now, bool allow) {
        sites_.clear();
        hero_active_ = {};
        ++frame_;
        if (!allow || (f.state.game_state != 0x400Fu && f.state.game_state != 0x400Bu) || !f.heroes_valid) {
            if (!allow || f.state.game_state != 0x400Fu) {
                linger_.clear();
                hero_state_ = {};
            }
            return;
        }

        const bool cut = (last_time_ < -1.0e8f) || (now < last_time_ - 0.25f) || (now - last_time_ > 1.5f);
        const float dt = cut ? 0.0f : std::clamp(now - last_time_, 0.0f, 0.1f);
        last_time_ = now;
        if (cut) {
            linger_.clear();
            hero_state_ = {};
        }

        // Advance and prune lingering afterglow vortices
        for (size_t i = 0; i < linger_.size();) {
            Linger& lg = linger_[i];
            lg.age += dt;
            if (lg.age >= lg.life) {
                linger_.erase(linger_.begin() + static_cast<std::ptrdiff_t>(i));
                continue;
            }
            const float t = std::clamp(lg.age / lg.life, 0.0f, 1.0f);
            TeleportSite s;
            s.key = lg.key;
            s.hero_slot = lg.hero_slot;
            s.kind = lg.kind;
            s.onset = (lg.frames == 0);
            s.transit = (lg.frames == 0 && lg.kind == TeleportKind::DepartAfterglow);
            s.companion_recall = lg.companion_recall;
            for (int k = 0; k < 3; ++k) s.pos[k] = lg.pos[k];
            s.height = lg.height;
            s.radius = lg.radius;
            s.phase = t;
            // Smooth ease-out curve so mist & light dissipate organically
            const float fade_out = (1.0f - t) * (1.0f - t);
            s.intensity = lg.base_intensity * fade_out;
            sites_.push_back(s);
            ++lg.frames;
            ++i;
        }

        const int fmode = force_mode();
        const uint32_t cur_level = ram.ok(0x8021CBE8u, 4u) ? ram.u32(0x8021CBE8u) : 0u;
        const auto recall = (f.state.game_state == 0x400Fu)
            ? gdl::companion_teleport::read_visual()
            : gdl::companion_teleport::VisualSnapshot{};
        const bool recall_level_ok = (recall.level_id != 0u && recall.level_id == cur_level);
        for (int p = 0; p < 4; ++p) {
            const gdl::scene::SceneHero& h = f.heroes[p];
            HeroTrack& tr = hero_state_[p];
            if (!h.present || !std::isfinite(h.feet[0]) || !std::isfinite(h.feet[1]) || !std::isfinite(h.feet[2])) {
                tr = HeroTrack{};
                continue;
            }

            const float height = std::clamp(h.height > 1.0f ? h.height : 5.4f, 3.6f, 8.2f);
            int32_t fade = h.transport_fade;
            int16_t exit_t = h.exit_timer;
            gdl::companion_teleport::VisualSlot vs{};
            if (recall_level_ok) vs = recall.slots[static_cast<size_t>(p)];
            bool is_recall = (vs.stage != gdl::companion_teleport::VisualStage::Idle);
            int8_t visual_slot = static_cast<int8_t>(p);

            // Offline diagnostic synthetic trigger on hero 0
            if (fmode > 0 && p == 0) {
                if (fmode == 1) {
                    fade = 44; // mid-departure swirl
                    if (frame_ == 1) tr.prev_fade = 0;
                } else if (fmode == 2) {
                    fade = 22; // just materialized
                    if (frame_ == 1) tr.prev_fade = 32;
                } else if (fmode == 3) {
                    exit_t = 28; // mid level-exit vortex
                    if (frame_ == 1) tr.prev_exit = 0;
                } else if (fmode == 4) {
                    vs.stage = gdl::companion_teleport::VisualStage::PreCharge;
                    vs.seq = 1u;
                    vs.phase = 0.65f;
                    vs.from[0] = h.feet[0] - 24.0f; vs.from[1] = h.feet[1]; vs.from[2] = h.feet[2];
                    vs.dest[0] = h.feet[0] + 3.2f;  vs.dest[1] = h.feet[1]; vs.dest[2] = h.feet[2] + 1.0f;
                    is_recall = true;
                    visual_slot = 1; // sapphire companion preview
                } else if (fmode == 5) {
                    fade = 26; // freshly materialized companion recall burst
                    if (frame_ == 1) tr.prev_fade = 32;
                    vs.stage = gdl::companion_teleport::VisualStage::Arrive;
                    vs.seq = 1u;
                    vs.phase = 0.14f;
                    is_recall = true;
                    visual_slot = 1;
                }
            }

            // 0. AI Companion failsafe PreCharge (before EN_PL_FADE begins): gather portal circle & beam at landing spot
            if (vs.stage == gdl::companion_teleport::VisualStage::PreCharge && fade <= 0) {
                hero_active_[p] = true;
                // Ease in from a small glimmer and meet the guest fade's
                // first frame at the same radius, phase and brightness.
                const float t = std::clamp(vs.phase, 0.0f, 1.0f);
                const float gather = t * t * (3.0f - 2.0f * t);
                const bool pre_onset = (tr.prev_recall_stage != gdl::companion_teleport::VisualStage::PreCharge) ||
                                       (tr.prev_recall_seq != vs.seq);
                if (std::isfinite(vs.dest[0] + vs.dest[1] + vs.dest[2])) {
                    TeleportSite pre;
                    pre.key = 0x54454C00u + static_cast<uint64_t>(p) * 16u + 2u;
                    pre.hero_slot = visual_slot;
                    pre.kind = TeleportKind::PreCharge;
                    pre.onset = pre_onset;
                    pre.transit = false;
                    pre.companion_recall = true;
                    for (int k = 0; k < 3; ++k) pre.pos[k] = vs.dest[k];
                    pre.height = height;
                    pre.radius = 1.1f + 0.8f * gather;
                    pre.phase = 0.55f * gather;
                    pre.intensity = 0.12f + 0.60f * gather;
                    sites_.push_back(pre);
                }
                if (std::isfinite(vs.from[0] + vs.from[1] + vs.from[2])) {
                    TeleportSite dep;
                    dep.key = 0x54454C00u + static_cast<uint64_t>(p) * 16u + 1u;
                    dep.hero_slot = visual_slot;
                    dep.kind = TeleportKind::Departure;
                    dep.onset = pre_onset;
                    dep.transit = false;
                    dep.companion_recall = true;
                    for (int k = 0; k < 3; ++k) dep.pos[k] = vs.from[k];
                    dep.height = height;
                    dep.radius = 1.55f + 0.60f * gather;
                    dep.phase = 0.35f * gather;
                    dep.intensity = 0.12f + 0.46f * gather;
                    sites_.push_back(dep);
                }
            }

            // 1. In-level Transporter & Companion Failsafe Warp (EN_PL_FADE: 60..30 depart, 29..0 arrive)
            if (fade > 0 && fade <= 64) {
                hero_active_[p] = true;
                if (fade >= 30) {
                    const float p_out = std::clamp((60.0f - static_cast<float>(fade)) / 30.0f, 0.0f, 1.0f);
                    TeleportSite s;
                    s.key = 0x54454C00u + static_cast<uint64_t>(p) * 16u + 1u;
                    s.hero_slot = visual_slot;
                    s.kind = TeleportKind::Departure;
                    s.onset = (tr.prev_fade <= 0 && !is_recall);
                    s.transit = false;
                    s.companion_recall = is_recall;
                    for (int k = 0; k < 3; ++k) s.pos[k] = h.feet[k];
                    s.height = height;
                    s.radius = 2.15f;
                    s.phase = is_recall ? (0.35f + 0.65f * p_out) : p_out;
                    s.intensity = 0.58f + 0.48f * p_out;
                    sites_.push_back(s);

                    // Remember departure pad for lingering afterglow when player vanishes
                    for (int k = 0; k < 3; ++k) tr.depart_pos[k] = h.feet[k];
                    tr.have_depart = true;
                    tr.depart_recall = is_recall;
                    tr.depart_slot = visual_slot;

                    // Pre-charge the destination spot as departure nears completion (full depart window for companion recall)
                    if (is_recall || fade <= 46) {
                        const float* dest = (is_recall && std::isfinite(vs.dest[0] + vs.dest[1] + vs.dest[2]) &&
                                             (vs.dest[0] != 0.0f || vs.dest[1] != 0.0f || vs.dest[2] != 0.0f))
                                            ? vs.dest : h.transport_dest;
                        const float dx = dest[0] - h.feet[0];
                        const float dy = dest[1] - h.feet[1];
                        const float dz = dest[2] - h.feet[2];
                        const float d2 = dx * dx + dy * dy + dz * dz;
                        if (d2 > 16.0f && d2 < 250000.0f) {
                            const float p_pre = is_recall
                                ? (0.55f + 0.45f * p_out)
                                : std::clamp((46.0f - static_cast<float>(fade)) / 16.0f, 0.0f, 1.0f);
                            TeleportSite pre;
                            pre.key = 0x54454C00u + static_cast<uint64_t>(p) * 16u + 2u;
                            pre.hero_slot = visual_slot;
                            pre.kind = TeleportKind::PreCharge;
                            pre.onset = !is_recall && (tr.prev_fade > 46 || tr.prev_fade <= 0);
                            pre.transit = false;
                            pre.companion_recall = is_recall;
                            for (int k = 0; k < 3; ++k) pre.pos[k] = dest[k];
                            pre.height = height;
                            pre.radius = is_recall ? 1.90f : 2.0f;
                            pre.phase = p_pre;
                            pre.intensity = is_recall ? (0.72f + 0.28f * p_out) : (0.18f + 0.52f * p_pre);
                            sites_.push_back(pre);
                        }
                    }
                } else {
                    const float p_in = std::clamp((30.0f - static_cast<float>(fade)) / 30.0f, 0.0f, 1.0f);
                    const bool just_arrived = (tr.prev_fade >= 30) || (tr.prev_fade <= 0);
                    const bool arrive_recall = is_recall || tr.depart_recall;
                    const int8_t arrive_slot = arrive_recall ? (is_recall ? visual_slot : tr.depart_slot) : visual_slot;

                    // Spawn lingering implosion vortex at the departure spot
                    if (just_arrived && tr.have_depart) {
                        const float dx = tr.depart_pos[0] - h.feet[0];
                        const float dz = tr.depart_pos[2] - h.feet[2];
                        if (dx * dx + dz * dz > 9.0f) {
                            push_linger(TeleportKind::DepartAfterglow, arrive_slot, tr.depart_pos, height, 2.25f, 1.15f, 0.92f, arrive_recall);
                        }
                        tr.have_depart = false;
                    }
                    tr.arrive_recall = arrive_recall;
                    tr.arrive_slot = arrive_slot;

                    TeleportSite s;
                    s.key = 0x54454C00u + static_cast<uint64_t>(p) * 16u + 3u;
                    s.hero_slot = arrive_slot;
                    s.kind = TeleportKind::Arrival;
                    s.onset = just_arrived;
                    s.transit = just_arrived;
                    s.companion_recall = arrive_recall;
                    for (int k = 0; k < 3; ++k) s.pos[k] = h.feet[k];
                    s.height = height;
                    s.radius = arrive_recall ? 1.90f : 2.35f;
                    s.phase = p_in;
                    s.intensity = (arrive_recall ? 1.00f : 1.12f) - 0.42f * p_in;
                    sites_.push_back(s);
                }
            } else if (tr.prev_fade > 0 && tr.prev_fade < 30) {
                // Hero just finished materializing: smoothly unwind the vortex over ~0.95 s
                push_linger(TeleportKind::ArriveAfterglow, tr.arrive_recall ? tr.arrive_slot : visual_slot,
                            h.feet, height, tr.arrive_recall ? 1.90f : 2.20f, tr.arrive_recall ? 0.65f : 0.95f,
                            tr.arrive_recall ? 0.58f : 0.72f, tr.arrive_recall);
                tr.have_depart = false;
                tr.depart_recall = false;
                tr.arrive_recall = false;
            }

            // 2. Level-Exit Portal (exit_timer: 50..0)
            if (exit_t > 0 && exit_t <= 60) {
                hero_active_[p] = true;
                const float p_ex = std::clamp((50.0f - static_cast<float>(exit_t)) / 50.0f, 0.0f, 1.0f);
                TeleportSite s;
                s.key = 0x54454C00u + static_cast<uint64_t>(p) * 16u + 5u;
                s.hero_slot = static_cast<int8_t>(p);
                s.kind = TeleportKind::LevelExit;
                s.onset = (tr.prev_exit <= 0);
                s.transit = false;
                for (int k = 0; k < 3; ++k) s.pos[k] = h.feet[k];
                s.height = height * 1.15f;
                s.radius = 2.55f;
                s.phase = p_ex;
                s.intensity = 0.72f + 0.50f * std::sin(p_ex * 2.4f);
                sites_.push_back(s);
            }

            tr.prev_fade = fade;
            tr.prev_exit = exit_t;
            tr.prev_recall_stage = vs.stage;
            tr.prev_recall_seq = vs.seq;
        }

        // 3. Idle transporter pads in the level (G_ITEMS class 11: transporters) emitting swirling white mist
        if (f.state.game_state == 0x400Fu && ram.ok(0x8021CDA0u, 12u)) {
            const uint32_t item_count = std::min<uint32_t>(ram.u32(0x8021CDA0u), 1024u);
            const uint32_t items_base = ram.u32(0x8021CDA8u);
            if (items_base && item_count > 0) {
                uint32_t idle_added = 0;
                for (uint32_t i = 0; i < item_count && idle_added < 16u; ++i) {
                    const uint32_t it = items_base + i * 0xD8u;
                    if (!ram.ok(it, 0xD8u)) break;
                    const uint16_t flags = ram.u16(it + 0xACu);
                    if (flags == 0xFFFFu) continue;
                    const uint32_t def = ram.u32(it);
                    if (!def || !ram.ok(def, 0x50u) || ram.i32(def) != 11) continue; // class 11: transporter
                    const uint32_t node = ram.u32(it + 0x04u);
                    if (!node) continue;
                    float pos[3] = {};
                    ram.floats(it + 0x2Cu, pos, 3);
                    if (!std::isfinite(pos[0]) || !std::isfinite(pos[1]) || !std::isfinite(pos[2])) continue;
                    // Distance cull to nearby camera focus so distant rooms don't spend particles
                    const float dx = pos[0] - f.camera.target[0];
                    const float dz = pos[2] - f.camera.target[2];
                    if (dx * dx + dz * dz > 75.0f * 75.0f) continue;
                    // Skip if an active departure/arrival vortex is already right on top of this pad
                    bool covered = false;
                    for (const TeleportSite& active : sites_) {
                        if (active.kind == TeleportKind::IdlePad) continue;
                        const float ax = active.pos[0] - pos[0], az = active.pos[2] - pos[2];
                        if (ax * ax + az * az < 16.0f) { covered = true; break; }
                    }
                    if (covered) continue;
                    const float rad = std::clamp(ram.f32(it + 0xBCu), 1.6f, 3.6f);
                    TeleportSite pad;
                    pad.key = 0x54455000ull + (static_cast<uint64_t>(i) << 12) + (node & 0xFFFu);
                    pad.hero_slot = -1;
                    pad.kind = TeleportKind::IdlePad;
                    pad.onset = false;
                    pad.transit = false;
                    for (int k = 0; k < 3; ++k) pad.pos[k] = pos[k];
                    pad.height = 3.8f;
                    pad.radius = std::isfinite(rad) ? rad : 2.2f;
                    pad.phase = 0.0f;
                    pad.intensity = 0.72f;
                    sites_.push_back(pad);
                    ++idle_added;
                }
            }
        }
    }

    const std::vector<TeleportSite>& sites() const { return sites_; }
    bool any() const { return !sites_.empty(); }
    bool is_hero_teleporting(int slot) const { return slot >= 0 && slot < 4 && hero_active_[slot]; }

private:
    struct HeroTrack {
        int32_t prev_fade = 0;
        int16_t prev_exit = 0;
        bool have_depart = false;
        bool depart_recall = false;
        bool arrive_recall = false;
        int8_t depart_slot = 0;
        int8_t arrive_slot = 0;
        gdl::companion_teleport::VisualStage prev_recall_stage = gdl::companion_teleport::VisualStage::Idle;
        uint32_t prev_recall_seq = 0;
        float depart_pos[3] = {};
    };
    struct Linger {
        uint64_t key = 0;
        int8_t hero_slot = -1;
        TeleportKind kind = TeleportKind::DepartAfterglow;
        bool companion_recall = false;
        float pos[3] = {};
        float height = 5.4f;
        float radius = 2.2f;
        float age = 0.0f;
        float life = 1.0f;
        float base_intensity = 0.8f;
        uint32_t frames = 0;
    };

    void push_linger(TeleportKind kind, int8_t slot, const float pos[3], float height, float radius, float life, float intensity, bool companion_recall = false) {
        if (linger_.size() >= 8u) linger_.erase(linger_.begin());
        Linger lg;
        lg.key = 0x54454D00u + (++linger_seq_) * 31u;
        lg.hero_slot = slot;
        lg.kind = kind;
        lg.companion_recall = companion_recall;
        for (int k = 0; k < 3; ++k) lg.pos[k] = pos[k];
        lg.height = height;
        lg.radius = radius;
        lg.life = life;
        lg.base_intensity = intensity;
        linger_.push_back(lg);
    }

    std::vector<TeleportSite> sites_;
    std::vector<Linger> linger_;
    std::array<HeroTrack, 4> hero_state_{};
    std::array<bool, 4> hero_active_{};
    float last_time_ = -1.0e9f;
    uint32_t frame_ = 0;
    uint64_t linger_seq_ = 0;
};

} // namespace gdl::scene_render
