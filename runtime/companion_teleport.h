#pragma once
// Failsafe teleport for AI companions that get genuinely stuck far from their human leader.
//
// Architecture:
//   - Policy + SlotTracker (pure, deterministic, no guest RAM): tracks separation distance and lack of
//     progress in guest logic frames (30 fps). Triggers only when a companion is far enough away AND stuck
//     long enough without progress (required stuck time scales down smoothly with distance), with a long
//     per-companion cooldown so warps remain rare.
//   - Request (UI thread -> simulation thread via CompanionActions): carries up to 4 pre-validated static-floor
//     landing spots near the human leader plus the desired arrival heading.
//   - Executor (simulation thread in main.cpp): runs a 3-stage teleport sequence in offline play:
//       1. PreCharge (~0.35 s): landing vortex & rune ring gather near the player while the companion holds still;
//          live-checks landing candidates against moving players before committing.
//       2. Depart (guest EN_PL_FADE 60 -> 30, ~0.25 s): drives the game's own PlayerTransportStep (0x800328BC)
//          so the hero model fades smoothly to transparent (both native Scene Renderer and Stock Voodoo) and snaps
//          cleanly onto the probed floor while suppressing the transporter tutorial popup (HelpMessage 9).
//       3. Arrive (EN_PL_FADE 29 -> 0, ~0.25 s): hero materializes inside a dramatic burst, clears any stale
//          moving-platform attachment, verifies snap completion, and faces forward toward the leader/action.
//   - Visual/Audio hand-off: header-only C++17 inline globals (same pattern as surface_hints.h) read by
//     TeleportFxTracker (scene_teleport_fx.h), SoundEngine (sound_engine.cpp), and Bot (autoplay.cpp).

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <vector>

namespace gdl::companion_teleport {

struct Policy {
    // Hard minimum separation before a failsafe teleport is ever considered.
    float min_eff_dist = 22.0f;       // hypot(dx,dz) + 2*|dy|
    float min_flat_dist = 18.0f;      // horizontal separation (unless vertically separated)
    float min_vert_dist = 6.0f;       // vertical floor separation that also qualifies at >= min_eff_dist
    float far_eff_dist = 55.0f;       // distance at which stuck wait reaches its shortest bound

    // Required stuck duration (in 30 fps logic frames): rare at medium distance, faster when very far.
    unsigned stuck_at_min = 420;      // 14.0 s at min_eff_dist (lets 4 s unstick + 10 s footsteps finish first)
    unsigned stuck_at_far = 180;      // 6.0 s at far_eff_dist+
    unsigned lift_extra = 180;        // +6.0 s extra patience while waiting on or riding a moving platform

    // Progress thresholds that reset the stuck timer.
    float close_progress = 3.5f;      // effective distance closed since best_gap
    float travel_progress = 7.5f;     // horizontal displacement from anchor while leader is moving (defeats 2-5u pacing)
    float vert_progress = 2.5f;       // vertical displacement from anchor while leader is moving

    // Rarity & anti-spam guards.
    unsigned cooldown = 900;          // 30.0 s per companion after a teleport
    unsigned global_stagger = 18;     // 0.6 s minimum spacing between two companions starting a warp
};

struct Sample {
    unsigned frame = 0;
    unsigned dt = 1;                  // guest logic frames elapsed since previous sample (typically 1..4)
    float self_x = 0, self_y = 0, self_z = 0;
    float leader_x = 0, leader_y = 0, leader_z = 0;
    bool eligible = false;            // in play, offline, not fighting/roving/knocked-down/grabbed/attached/teleporting
    bool leader_still = false;        // true once the human leader has stood still for >= 2 s
    bool on_lift = false;             // companion is riding or waiting for a moving platform
    int leader = -1;
};

struct SlotTracker {
    bool tracking = false;
    int leader = -1;
    float anchor_x = 0, anchor_y = 0, anchor_z = 0;
    float best_gap = 1e9f;
    unsigned stuck_frames = 0;
    unsigned cooldown_until = 0;      // guest frame until which this companion may not failsafe-teleport again

    void reset(bool keep_cooldown = false) {
        const unsigned cd = keep_cooldown ? cooldown_until : 0u;
        *this = SlotTracker{};
        cooldown_until = cd;
    }

    void note_teleported(unsigned frame, const Policy& p = {}) {
        reset(false);
        cooldown_until = frame + p.cooldown;
    }

    static float effective_dist(const Sample& s, float& flat_out, float& dy_out) {
        flat_out = std::hypot(s.leader_x - s.self_x, s.leader_z - s.self_z);
        dy_out = std::fabs(s.leader_y - s.self_y);
        return flat_out + 2.0f * dy_out;
    }

    static unsigned required_frames(float eff, bool on_lift, const Policy& p = {}) {
        const float span = std::max(1.0f, p.far_eff_dist - p.min_eff_dist);
        const float t = std::clamp((eff - p.min_eff_dist) / span, 0.0f, 1.0f);
        const float base = float(p.stuck_at_min) + (float(p.stuck_at_far) - float(p.stuck_at_min)) * t;
        return unsigned(std::lround(base)) + (on_lift ? p.lift_extra : 0u);
    }

    // Advances stuck state by one sample. Returns true when this companion is ready for a failsafe teleport.
    bool update(const Sample& s, unsigned last_any_frame, bool has_any_prior, const Policy& p = {}) {
        if (!s.eligible || !std::isfinite(s.self_x + s.self_y + s.self_z + s.leader_x + s.leader_y + s.leader_z)) {
            tracking = false;
            stuck_frames = 0;
            return false;
        }
        float flat = 0, dy = 0;
        const float eff = effective_dist(s, flat, dy);
        const bool far_enough = eff >= p.min_eff_dist && (flat >= p.min_flat_dist || dy >= p.min_vert_dist);
        if (!far_enough) {
            tracking = false;
            stuck_frames = 0;
            return false;
        }
        if (!tracking || leader != s.leader) {
            tracking = true;
            leader = s.leader;
            anchor_x = s.self_x; anchor_y = s.self_y; anchor_z = s.self_z;
            best_gap = eff;
            stuck_frames = 0;
            return false;
        }
        // Check meaningful progress:
        //  1) Getting substantially closer to the leader always counts.
        //  2) While the leader is walking away, covering real ground (> travel_progress) counts too so
        //     a companion legitimately chasing down a hallway never triggers; pacing in a small notch does not.
        //  3) Once the leader stands still, only actually closing the gap counts as progress.
        const float moved_xz = std::hypot(s.self_x - anchor_x, s.self_z - anchor_z);
        const float moved_y = std::fabs(s.self_y - anchor_y);
        const bool closed = eff < best_gap - p.close_progress;
        const bool traveled = !s.leader_still && !s.on_lift &&
                              (moved_xz >= p.travel_progress || moved_y >= p.vert_progress);
        if (closed || traveled) {
            anchor_x = s.self_x; anchor_y = s.self_y; anchor_z = s.self_z;
            best_gap = closed ? std::min(best_gap, eff) : eff;
            stuck_frames = 0;
            return false;
        }
        // Keep the checkpoint fixed between resets. Updating it on every
        // footstep makes a normal walk look like a stall forever.
        stuck_frames += std::clamp(s.dt, 0u, 15u);
        if (s.frame < cooldown_until) return false;
        if (has_any_prior && s.frame >= last_any_frame && s.frame - last_any_frame < p.global_stagger) return false;
        return stuck_frames >= required_frames(eff, s.on_lift, p);
    }
};

struct Request {
    static constexpr unsigned kMaxDests = 4;
    uint8_t seat = 0;                 // 0..3
    uint8_t leader = 0;               // 0..3 human slot
    uint8_t dest_count = 0;           // 1..kMaxDests
    uint32_t level_id = 0;            // G_LEVEL when queued
    float from[3] = {};               // companion position when requested
    float dest[kMaxDests][3] = {};    // ranked safe static-floor landing spots
    float dest_yaw = 0.0f;            // heading to apply upon arrival (radians, atan2(dx, dz))
    bool has_yaw = false;
};

enum class VisualStage : uint8_t {
    Idle = 0,
    PreCharge = 1,   // landing circle & beam gathering before EN_PL_FADE begins
    Depart = 2,      // EN_PL_FADE 60..30 (hero fading out, landing portal intensifying)
    Arrive = 3,      // EN_PL_FADE 29..0 (hero materializing in burst at destination)
};

struct VisualSlot {
    VisualStage stage = VisualStage::Idle;
    uint32_t seq = 0;                 // monotonically increases per teleport event
    float phase = 0.0f;               // 0..1 progress within current stage
    float from[3] = {};
    float dest[3] = {};
};

struct VisualSnapshot {
    uint32_t level_id = 0;
    std::array<VisualSlot, 4> slots{};
};

struct AudioCue {
    uint8_t seat = 0;
    bool arrival = false;             // false = pre-charge whoosh, true = arrival burst chime
    float pos[3] = {};
    float game_time = 0.0f;
    uint32_t seed = 0;
};

// Cross-thread header-only channels (C++17 inline globals; same pattern as surface_hints.h).
inline std::mutex g_visual_mutex;
inline VisualSnapshot g_visual;
inline std::atomic<uint8_t> g_active_mask{0};

inline std::mutex g_audio_mutex;
inline std::vector<AudioCue> g_audio_cues;

inline uint8_t active_mask() {
    return g_active_mask.load(std::memory_order_acquire);
}
inline bool slot_active(unsigned seat) {
    return seat < 4u && ((active_mask() >> seat) & 1u) != 0;
}
inline void publish_visual(const VisualSnapshot& snap, uint8_t mask) {
    {
        std::lock_guard<std::mutex> lock(g_visual_mutex);
        g_visual = snap;
    }
    g_active_mask.store(mask, std::memory_order_release);
}
inline VisualSnapshot read_visual() {
    std::lock_guard<std::mutex> lock(g_visual_mutex);
    return g_visual;
}
inline void push_audio_cue(const AudioCue& cue) {
    std::lock_guard<std::mutex> lock(g_audio_mutex);
    if (g_audio_cues.size() >= 16u) g_audio_cues.erase(g_audio_cues.begin());
    g_audio_cues.push_back(cue);
}
inline void drain_audio_cues(std::vector<AudioCue>& out) {
    std::lock_guard<std::mutex> lock(g_audio_mutex);
    if (g_audio_cues.empty()) return;
    out.insert(out.end(), g_audio_cues.begin(), g_audio_cues.end());
    g_audio_cues.clear();
}
inline void clear_shared() {
    publish_visual(VisualSnapshot{}, 0u);
    std::lock_guard<std::mutex> lock(g_audio_mutex);
    g_audio_cues.clear();
}

// Simulation-thread executor: drives PreCharge -> guest PlayerTransportStep (EN_PL_FADE) -> Arrival cleanup.
class Executor {
public:
    // Guest addresses (src/game/player_action.h, enemy.h, player.h, missiles.h).
    static constexpr uint32_t kGameState     = 0x8021CC00u;
    static constexpr uint32_t kExitMode      = 0x8021CC08u;
    static constexpr uint32_t kLevel         = 0x8021CBE8u;
    static constexpr uint32_t kPlayersInGame = 0x8021CC44u;
    static constexpr uint32_t kMovieCamera   = 0x8021CC4Cu;
    static constexpr uint32_t kPlayersNode   = 0x8021CD10u;
    static constexpr uint32_t kCameraFreeze  = 0x8021CF40u;
    static constexpr uint32_t kGameTime      = 0x8021CF58u;
    static constexpr uint32_t kPaused        = 0x8021CBB4u;
    static constexpr uint32_t kHelpPause     = 0x8021D0C4u;
    static constexpr uint32_t kHelpShown9    = 0x80234B10u + 9u * 4u;
    static constexpr uint32_t kPlayers       = 0x8021E3F0u;
    static constexpr uint32_t kStride        = 0x964u;

    static constexpr uint32_t kOffNode       = 0x00Cu;
    static constexpr uint32_t kOffPos        = 0x034u;
    static constexpr uint32_t kOffTracePos   = 0x050u;
    static constexpr uint32_t kOffHeading    = 0x0A8u;
    static constexpr uint32_t kOffPrevB0     = 0x0B0u;
    static constexpr uint32_t kOffState      = 0x0C8u;
    static constexpr uint32_t kOffPartner    = 0x610u;
    static constexpr uint32_t kOffRadius     = 0x7E0u;
    static constexpr uint32_t kOffPrevPos    = 0x80Cu;
    static constexpr uint32_t kOffGoal       = 0x824u;
    static constexpr uint32_t kOffFloorY     = 0x840u;
    static constexpr uint32_t kOffSurface    = 0x850u;
    static constexpr uint32_t kOffFloorY2    = 0x858u;
    static constexpr uint32_t kOffWait       = 0x8D4u;
    static constexpr uint32_t kOffFade       = 0x8D8u;
    static constexpr uint32_t kOffDest       = 0x8DCu;
    static constexpr uint32_t kOffFlags8FC   = 0x8FCu; // upper 16 bits = PA_FLAGS_8FE (+0x8FE)

    static constexpr uint64_t kPreChargeCycles = 87500000ull;  // 0.35 s at 250 MHz guest clock
    static constexpr uint64_t kPhaseTimeout    = 3ull * 250000000ull; // 3.0 s watchdog per stage

    template<class Read, class Write>
    void reset(Read read, Write write) {
        for (unsigned p = 0; p < 4u; ++p) {
            if (slots_[p].stage == VisualStage::Depart &&
                read(kGameState) == 0x400Fu && read(rec(p) + kOffFade) >= 30u) {
                write(rec(p) + kOffFade, 1u);
            }
            slots_[p] = Slot{};
        }
        restore_help9(write);
        publish_current(0u);
    }

    void reset_no_ram() {
        saved_help9_ = false;
        for (auto& s : slots_) s = Slot{};
        clear_shared();
    }

    // Accepts a new failsafe teleport request for one companion seat. Ignored if seat is invalid or busy.
    bool enqueue(const Request& req, uint64_t cycle) {
        if (req.seat >= 4u || req.leader >= 4u || req.seat == req.leader || req.dest_count == 0u) return false;
        auto& s = slots_[req.seat];
        if (s.stage != VisualStage::Idle) return false;
        s = Slot{};
        s.req = req;
        s.req.dest_count = std::min<uint8_t>(req.dest_count, Request::kMaxDests);
        s.chosen = 0;
        s.stage = VisualStage::PreCharge;
        s.stage_start_cycle = cycle;
        s.seq = ++seq_;
        return true;
    }

    bool any_active() const {
        for (const auto& s : slots_) if (s.stage != VisualStage::Idle) return true;
        return false;
    }

    // Steps all active companion failsafe teleports on the simulation thread.
    // ai_seats: bitmask of slots currently owned by AI companions.
    template<class Read, class Write>
    void step(uint64_t cycle, unsigned ai_seats, bool allow_offline, Read read, Write write) {
        if (!any_active()) {
            if (saved_help9_) restore_help9(write);
            if (active_mask() != 0u) publish_current(0u);
            return;
        }
        const uint32_t gs = read(kGameState);
        const uint32_t level = read(kLevel);
        const uint32_t in_game = read(kPlayersInGame) & 15u;
        const bool paused = read(kPaused) != 0u || read(kHelpPause) != 0u;
        const bool valid_world = allow_offline && gs == 0x400Fu && read(kExitMode) == 0u &&
                                 read(kMovieCamera) == 0u && read(kCameraFreeze) == 0u;
        if (!valid_world) {
            last_cycle_ = cycle;
            reset(read, write);
            return;
        }
        const uint64_t cycle_dt = (last_cycle_ != 0ull && cycle > last_cycle_) ? (cycle - last_cycle_) : 0ull;
        last_cycle_ = cycle;
        const float gt = read_f32(read, kGameTime);
        bool need_help9_suppress = false;
        bool human_crossing_30 = false;
        for (unsigned p = 0; p < 4u; ++p) {
            if ((ai_seats & (1u << p)) || !(in_game & (1u << p))) continue;
            const int32_t hf = int32_t(read(rec(p) + kOffFade));
            if (hf >= 30 && hf <= 60) human_crossing_30 = true;
        }

        for (unsigned p = 0; p < 4u; ++p) {
            auto& s = slots_[p];
            if (s.stage == VisualStage::Idle) continue;
            const uint32_t base = rec(p);
            const uint32_t pstate = read(base + kOffState);
            const uint16_t f8fe = uint16_t((read(base + kOffFlags8FC) >> 16) & 0xFFFFu);
            const uint32_t partner = read(base + kOffPartner);
            const bool alive_ai = ((ai_seats & in_game) & (1u << p)) != 0u && pstate == 1u;
            if (!alive_ai || level != s.req.level_id || (f8fe & 0x20u) != 0u || partner != 0u) {
                if (s.stage == VisualStage::Depart && read(base + kOffFade) >= 30u) write(base + kOffFade, 1u);
                s = Slot{};
                continue;
            }
            if (paused) {
                // Keep timers frozen while paused so pre-charge and watchdogs do not skip.
                s.stage_start_cycle += cycle_dt;
                if (s.stage == VisualStage::Depart) need_help9_suppress = true;
                continue;
            }
            const float self_pos[3] = {
                read_f32(read, base + kOffPos),
                read_f32(read, base + kOffPos + 4u),
                read_f32(read, base + kOffPos + 8u)
            };

            if (s.stage == VisualStage::PreCharge) {
                // Up to the first fade the recall is still optional. Don't
                // strand a hero at a spot the player has since left behind.
                const auto leader = rec(s.req.leader);
                const auto state = read(leader + kOffState);
                const float hx = read_f32(read, leader + kOffPos);
                const float hy = read_f32(read, leader + kOffPos + 4u);
                const float hz = read_f32(read, leader + kOffPos + 8u);
                const float gap = std::hypot(hx-self_pos[0], hz-self_pos[2]) + 2.f*std::fabs(hy-self_pos[1]);
                if (!(in_game & ~ai_seats & (1u << s.req.leader)) || (state != 1 && state != 6) ||
                    read(leader + kOffFade) || read(leader + kOffWait) ||
                    read(base + kOffFade) || read(base + kOffWait) ||
                    !std::isfinite(gap) || gap < Policy{}.min_eff_dist) { s = Slot{}; continue; }
                const int pick = pick_clear_dest(p, s.req, s.chosen, in_game, read);
                if (pick < 0) {
                    // All pre-validated spots are momentarily occupied by players; hold briefly or cancel.
                    if (cycle >= s.stage_start_cycle + kPreChargeCycles * 2ull) s = Slot{};
                    continue;
                }
                s.chosen = uint8_t(pick);
                const auto& spot = s.req.dest[s.chosen];
                if (std::hypot(hx-spot[0], hz-spot[2]) > 12.f || std::fabs(hy-spot[1]) > 3.f) {
                    s = Slot{}; continue;
                }
                if (std::isfinite(self_pos[0] + self_pos[1] + self_pos[2])) {
                    for (int k = 0; k < 3; ++k) s.req.from[k] = self_pos[k];
                }
                if (!s.pre_sound_sent) {
                    s.pre_sound_sent = true;
                    AudioCue cue;
                    cue.seat = uint8_t(p);
                    cue.arrival = false;
                    for (int k = 0; k < 3; ++k) cue.pos[k] = s.req.dest[s.chosen][k];
                    cue.game_time = gt;
                    cue.seed = s.seq * 0x9E3779B9u + p;
                    push_audio_cue(cue);
                }
                const uint64_t elapsed = cycle >= s.stage_start_cycle ? cycle - s.stage_start_cycle : 0ull;
                s.phase = std::clamp(float(double(elapsed) / double(kPreChargeCycles)), 0.0f, 1.0f);
                if (elapsed >= kPreChargeCycles) {
                    // Launch the guest engine's own transporter fade (60 -> 0).
                    const float* d = s.req.dest[s.chosen];
                    write_f32(write, base + kOffDest, d[0]);
                    write_f32(write, base + kOffDest + 4u, d[1]);
                    write_f32(write, base + kOffDest + 8u, d[2]);
                    write(base + kOffFade, 60u);
                    s.stage = VisualStage::Depart;
                    s.stage_start_cycle = cycle;
                    s.phase = 0.0f;
                    s.last_fade = 60;
                    need_help9_suppress = true;
                }
            } else if (s.stage == VisualStage::Depart) {
                const int32_t fade = int32_t(read(base + kOffFade));
                if (fade >= 30 && fade <= 60) {
                    s.last_fade = fade;
                    s.phase = std::clamp((60.0f - float(fade)) / 30.0f, 0.0f, 1.0f);
                    // Keep EN_PL_DEST clear if a player steps onto our chosen spot before the snap frame.
                    const int pick = pick_clear_dest(p, s.req, s.chosen, in_game, read);
                    if (pick < 0 && fade <= 34) {
                        write(base + kOffFade, 1u);
                        s = Slot{};
                        continue;
                    }
                    if (pick >= 0 && uint8_t(pick) != s.chosen) {
                        s.chosen = uint8_t(pick);
                        const float* d = s.req.dest[s.chosen];
                        write_f32(write, base + kOffDest, d[0]);
                        write_f32(write, base + kOffDest + 4u, d[1]);
                        write_f32(write, base + kOffDest + 8u, d[2]);
                    }
                    need_help9_suppress = true;
                    if (cycle >= s.stage_start_cycle + kPhaseTimeout) {
                        if (read(base + kOffFade) >= 30u) write(base + kOffFade, 1u);
                        s = Slot{};
                    }
                } else {
                    // Fade just crossed below 30 (or finished): the snap frame ran!
                    const float* d = s.req.dest[s.chosen];
                    // Verify the snap succeeded (probe_players or a critter can cancel mv on the snap frame).
                    const float dx = self_pos[0] - d[0], dz = self_pos[2] - d[2], dy = std::fabs(self_pos[1] - d[1]);
                    const bool missed = !std::isfinite(dx + dz + dy) || dx * dx + dz * dz > 16.0f || dy > 4.5f;
                    // This can run in the middle of the snap frame: the counter drops first, and the offset to the
                    // landing is added to the position later in the same player update. Placing the hero in between
                    // moves them twice, as far beyond the leader as they were behind. Judge it in a later frame.
                    if (missed && !s.settling) { s.settling = true; s.settle_time = gt; }
                    if (missed && gt == s.settle_time && cycle < s.stage_start_cycle + kPhaseTimeout) {
                        need_help9_suppress = true;
                        continue;
                    }
                    if (missed) {
                        // Respect a player who stepped onto the landing during
                        // the snap. Never force the two bodies into each other.
                        const int pick = pick_clear_dest(p, s.req, s.chosen, in_game, read);
                        if (pick < 0) {
                            s = Slot{};
                            continue;
                        }
                        s.chosen = uint8_t(pick);
                        d = s.req.dest[s.chosen];
                    }
                    // Detach only after a successful snap or a clear fallback.
                    if (read(base + kOffSurface)) write(base + kOffSurface, 0u);
                    if (missed) force_place(base, d, read, write);
                    if (s.req.has_yaw && std::isfinite(s.req.dest_yaw)) {
                        // The player can run past us, or occupy the first choice
                        // and make the backup spot face the opposite direction.
                        const auto leader = rec(s.req.leader);
                        const float x = read_f32(read, leader + kOffPos) - d[0];
                        const float z = read_f32(read, leader + kOffPos + 8u) - d[2];
                        const bool present = (in_game & ~ai_seats & (1u << s.req.leader)) &&
                                             std::isfinite(x+z) && x*x+z*z > 0.25f;
                        const float yaw = present ? std::atan2(x,z) : s.req.dest_yaw;
                        write_f32(write, base + kOffHeading, yaw);
                        write_f32(write, base + kOffGoal, yaw);
                    }
                    if (!s.arrive_sound_sent) {
                        s.arrive_sound_sent = true;
                        AudioCue cue;
                        cue.seat = uint8_t(p);
                        cue.arrival = true;
                        for (int k = 0; k < 3; ++k) cue.pos[k] = d[k];
                        cue.game_time = gt;
                        cue.seed = s.seq * 0x85EBCA6Bu + p + 17u;
                        push_audio_cue(cue);
                    }
                    if (fade > 0 && fade < 30) {
                        s.stage = VisualStage::Arrive;
                        s.stage_start_cycle = cycle;
                        s.phase = std::clamp((30.0f - float(fade)) / 30.0f, 0.0f, 1.0f);
                        s.last_fade = fade;
                    } else {
                        s = Slot{};
                    }
                }
            } else if (s.stage == VisualStage::Arrive) {
                const int32_t fade = int32_t(read(base + kOffFade));
                if (fade > 0 && fade < 30 && cycle < s.stage_start_cycle + kPhaseTimeout) {
                    s.phase = std::clamp((30.0f - float(fade)) / 30.0f, 0.0f, 1.0f);
                    s.last_fade = fade;
                } else {
                    s = Slot{};
                }
            }
        }

        // Temporarily suppress HelpMessage 9 ("Transporter" tutorial scroll + voice) across our snap frame
        // without permanently marking it shown for human players.
        if (need_help9_suppress && !human_crossing_30) {
            if (!saved_help9_) {
                const uint32_t cur = read(kHelpShown9);
                if (cur == 0u) {
                    saved_help9_ = true;
                    write(kHelpShown9, 1u);
                }
            }
        } else if (saved_help9_) {
            restore_help9(write);
        }

        publish_current(level);
    }

private:
    struct Slot {
        Request req{};
        uint8_t chosen = 0;
        VisualStage stage = VisualStage::Idle;
        uint64_t stage_start_cycle = 0;
        uint32_t seq = 0;
        float phase = 0.0f;
        int32_t last_fade = 0;
        bool pre_sound_sent = false;
        bool arrive_sound_sent = false;
        bool settling = false;
        float settle_time = 0.0f;
    };

    std::array<Slot, 4> slots_{};
    uint32_t seq_ = 0;
    uint64_t last_cycle_ = 0;
    bool saved_help9_ = false;

    static uint32_t rec(unsigned p) { return kPlayers + p * kStride; }

    template<class Read>
    static float read_f32(Read& read, uint32_t addr) {
        const uint32_t bits = read(addr);
        float v = 0.0f;
        std::memcpy(&v, &bits, 4);
        return v;
    }
    template<class Write>
    static void write_f32(Write& write, uint32_t addr, float v) {
        uint32_t bits = 0;
        std::memcpy(&bits, &v, 4);
        write(addr, bits);
    }

    template<class Write>
    void restore_help9(Write& write) {
        if (!saved_help9_) return;
        write(kHelpShown9, 0u);
        saved_help9_ = false;
    }

    template<class Read>
    int pick_clear_dest(unsigned self_seat, const Request& req, uint8_t preferred, uint32_t in_game, Read& read) const {
        const float self_r = std::clamp(read_f32(read, rec(self_seat) + kOffRadius), 0.5f, 1.8f);
        auto clear_at = [&](const float cand[3]) {
            if (!std::isfinite(cand[0]+cand[1]+cand[2])) return false;
            for (unsigned j = 0; j < 4u; ++j) {
                if (j == self_seat || !(in_game & (1u << j))) continue;
                const uint32_t jb = rec(j);
                const uint32_t jst = read(jb + kOffState);
                if (jst != 1u && jst != 6u) continue;
                const float jx = read_f32(read, jb + kOffPos);
                const float jy = read_f32(read, jb + kOffPos + 4u);
                const float jz = read_f32(read, jb + kOffPos + 8u);
                const float jr = std::clamp(read_f32(read, jb + kOffRadius), 0.5f, 1.8f);
                const float min_d = self_r + jr + 0.55f;
                if (std::fabs(jy - cand[1]) < 3.0f &&
                    (jx - cand[0]) * (jx - cand[0]) + (jz - cand[2]) * (jz - cand[2]) < min_d * min_d) {
                    return false;
                }
            }
            for (unsigned j = 0; j < 4u; ++j) {
                if (j == self_seat || slots_[j].stage == VisualStage::Idle) continue;
                const float* od = slots_[j].req.dest[slots_[j].chosen];
                const float dx = od[0] - cand[0], dz = od[2] - cand[2];
                if (std::fabs(od[1] - cand[1]) < 3.0f && dx * dx + dz * dz < 2.25f) return false;
            }
            return true;
        };
        if (preferred < req.dest_count && clear_at(req.dest[preferred])) return int(preferred);
        for (uint8_t k = 0; k < req.dest_count; ++k) {
            if (k == preferred) continue;
            if (clear_at(req.dest[k])) return int(k);
        }
        return -1;
    }

    template<class Read, class Write>
    static void force_place(uint32_t base, const float d[3], Read& read, Write& write) {
        for (const uint32_t off : {kOffPos, kOffPrevB0, kOffPrevPos}) {
            write_f32(write, base + off, d[0]);
            write_f32(write, base + off + 4u, d[1]);
            write_f32(write, base + off + 8u, d[2]);
        }
        write_f32(write, base + kOffTracePos, d[0]);
        write_f32(write, base + kOffTracePos + 4u, d[1] + 2.5f);
        write_f32(write, base + kOffTracePos + 8u, d[2]);
        write_f32(write, base + kOffFloorY, d[1]);
        write_f32(write, base + kOffFloorY2, d[1]);
        write(base + kOffSurface, 0u);
        const uint32_t node = read(base + kOffNode);
        const uint32_t players_node = read(kPlayersNode);
        if (node >= 0x80000000u && players_node >= 0x80000000u && read(node + 0x18u) == players_node) {
            write_f32(write, node + 0x60u, d[0]);
            write_f32(write, node + 0x64u, d[1]);
            write_f32(write, node + 0x68u, d[2]);
        }
    }

    void publish_current(uint32_t level_id) const {
        VisualSnapshot snap;
        snap.level_id = level_id;
        uint8_t mask = 0u;
        for (unsigned p = 0; p < 4u; ++p) {
            const auto& s = slots_[p];
            if (s.stage == VisualStage::Idle) continue;
            mask |= uint8_t(1u << p);
            auto& v = snap.slots[p];
            v.stage = s.stage;
            v.seq = s.seq;
            v.phase = s.phase;
            for (int k = 0; k < 3; ++k) {
                v.from[k] = s.req.from[k];
                v.dest[k] = s.req.dest[s.chosen][k];
            }
        }
        publish_visual(snap, mask);
    }
};

} // namespace gdl::companion_teleport
