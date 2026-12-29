#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <vector>

namespace gdl {
// Combat feedback (projectile feedback) and the landing sounds of Blood & Guts remains, one bit each. Landing sounds
// are timed by the remains' closed-form contact times (scene_gore.cpp): bone clatters on every hop, wood knocks, stone
// thuds, meat slaps, slime splats, ice shards shatter.
enum CombatSound : unsigned {
    BowSnap = 1, SurfaceTick = 2, CreatureThud = 4,
    BoneClatter = 8, WoodKnock = 16, StoneThud = 32, MeatSlap = 64, SlimeSplat = 128, IceShatter = 256,
    GoreBurstSplat = 512,
    KillConfirm = 1024,
    SpawnerKill = 2048,
};
inline constexpr unsigned kCombatVoices = 12;
inline constexpr unsigned kSyntheticGoreMask =
    BoneClatter | WoodKnock | StoneThud | MeatSlap | SlimeSplat | IceShatter | GoreBurstSplat;

// Toggleable via Options > Audio > Kill sound (default on; off in stock arcade view).
inline std::atomic<bool> kill_sound_enabled{true};

// When HD Sound is active, 3D spatialized gore/gib foley plays via SoundEngine ("GORE/*") and the synthetic
// sine-wave gore beeps above are muted. Switching Settings > Audio > HD sound to Original clears this flag.
inline std::atomic<bool> hd_gore_audio_active{false};

struct PendingGoreCue {
    const char *name = nullptr;  // static literal under bank "GORE"
    float pos[3] = {0.f, 0.f, 0.f};
    float game_time = 0.f;
    // Destruction layers (destruction_audio.h) only; plain gore cues keep the defaults and play exactly as before.
    bool layer = false;                // shaped host layer: seeded clip/pitch pick, never steals or delays game voices
    const char *bank = nullptr;        // nullptr = "GORE"
    const char *fallback = nullptr;    // played instead when the map has no rule for bank/name (static literal)
    const char *fallback_bank = nullptr;
    uint32_t seed = 0;
    float pitch = 1.f, gain = 1.f, delay = 0.f;
};

inline std::mutex &gore_cue_mutex() { static std::mutex m; return m; }
inline std::vector<PendingGoreCue> &gore_cue_queue() { static std::vector<PendingGoreCue> q; return q; }

inline void push_gore_cue(const char *name, const float pos[3], float game_time) {
    if (!name || !hd_gore_audio_active.load(std::memory_order_relaxed)) return;
    std::lock_guard<std::mutex> lock(gore_cue_mutex());
    auto &q = gore_cue_queue();
    if (q.size() >= 64) return;
    PendingGoreCue c;
    c.name = name;
    if (pos) { c.pos[0] = pos[0]; c.pos[1] = pos[1]; c.pos[2] = pos[2]; }
    c.game_time = game_time;
    q.push_back(c);
}

// Destruction layer (destruction_audio.h); same queue and bound as push_gore_cue. Returns whether it was queued.
inline bool push_gore_layer(const PendingGoreCue &c) {
    if (!c.name || !hd_gore_audio_active.load(std::memory_order_relaxed)) return false;
    std::lock_guard<std::mutex> lock(gore_cue_mutex());
    auto &q = gore_cue_queue();
    if (q.size() >= 64) return false;
    q.push_back(c);
    q.back().layer = true;
    return true;
}

inline void drain_gore_cues(std::vector<PendingGoreCue> &out) {
    out.clear();
    std::lock_guard<std::mutex> lock(gore_cue_mutex());
    auto &q = gore_cue_queue();
    if (!q.empty()) out.swap(q);
}

inline const char *gore_landing_cue_name(unsigned material, bool first) {
    // order of gdl::scene::GoreMaterial: flesh, ichor, bone, wood, stone, ice, ectoplasm, acid, charred, glow
    // Zero squishy/flesh/slime landing cues; keep only crisp dry materials.
    switch (material) {
        case 0: return nullptr;
        case 1: case 7: return nullptr;
        case 2: return nullptr; // bone landing clatter removed
        case 3: return "GIB_WOOD_CLACK";
        case 4: case 8: return first ? "GIB_STONE_CRUMBLE" : nullptr;
        case 5: return first ? "GIB_ICE_SHATTER" : nullptr;
        case 6: return first ? "GIB_ECTO_WISP" : nullptr;
        default: return nullptr;
    }
}

// Capture and PCM playback run on different threads. Coalesce simultaneous
// contacts so a volley cannot stack dozens of transients into one audio block.
inline std::atomic<unsigned> pending_combat_sounds{};
struct CombatVoices {
    std::array<float, kCombatVoices> remaining{};
    std::array<float, kCombatVoices> low{};      // one-pole low-pass state (thuds, slaps)
    std::array<float, kCombatVoices> last_l{}, last_r{};
    float declick_l = 0.f, declick_r = 0.f;      // smooth residual decay when an active voice retriggers
    uint32_t noise = 5489u;
    uint32_t kill_step = 0u;                     // subtle pitch variation across consecutive kills
    float kill_pitch = 1.0f;
    void mix(std::vector<float>& stereo, double rate, unsigned events) {
        constexpr float durations[kCombatVoices] = {
            .036f, .022f, .065f, .030f, .048f, .095f, .085f, .105f, .155f, .165f,
            .195f, // 10: KillConfirm (crisp dark gothic kill confirmation)
            .580f  // 11: SpawnerKill (resonant dark gothic cathedral bell + obsidian shatter)
        };
        if (events & KillConfirm) {
            constexpr float kSteps[4] = {1.000f, 1.028f, 0.986f, 1.045f};
            kill_pitch = kSteps[(kill_step++) & 3u];
        }
        for (unsigned i = 0; i < kCombatVoices; ++i)
            if (events & (1u << i)) {
                if (remaining[i] > 0.f) {
                    declick_l += last_l[i];
                    declick_r += last_r[i];
                }
                remaining[i] = durations[i];
                low[i] = 0.f;
                last_l[i] = last_r[i] = 0.f;
            }
        const float step = 1.f / static_cast<float>(std::max(rate, 8000.0));
        const float declick_decay = std::exp(-step / 0.0025f);
        constexpr float tau = 6.2831853f;
        for (size_t n = 0; n < stereo.size(); n += 2) {
            const bool has_declick = std::fabs(declick_l) > 1e-6f || std::fabs(declick_r) > 1e-6f;
            if (!has_declick && std::all_of(remaining.begin(), remaining.end(), [](float r) { return r <= 0; })) {
                declick_l = declick_r = 0.f;
                break;
            }
            noise = noise * 1664525u + 1013904223u;
            const float hiss = float(noise >> 8) / 8388608.f - 1.f;
            declick_l *= declick_decay;
            declick_r *= declick_decay;
            float sample_l = declick_l, sample_r = declick_r;
            for (unsigned i = 0; i < kCombatVoices; ++i) {
                if (remaining[i] <= 0) { last_l[i] = last_r[i] = 0.f; continue; }
                const float t = durations[i] - remaining[i];
                const float env = remaining[i] / durations[i];
                const float atk = std::min(1.f, t / 0.0015f);  // 1.5 ms attack ramp: no onset step / white-noise click
                float vl = 0.f, vr = 0.f;
                switch (i) {
                case 0: case 1: case 2: {        // bow snap, surface tick, creature thud
                    const float hz = i == 0 ? 740.f : i == 1 ? 2450.f : 105.f;
                    vl = vr = atk * env * env * (.007f * std::sin(tau * hz * t) + (i == 2 ? .001f : .004f) * hiss);
                    break;
                }
                case 3:                          // bone: a hard, dry click with a ringing partial
                    vl = vr = atk * env * env * env * (.006f * std::sin(tau * 1900.f * t) + .004f * std::sin(tau * 3150.f * t) + .003f * hiss);
                    break;
                case 4:                          // wood: a hollow knock
                    vl = vr = atk * env * env * (.007f * std::sin(tau * 420.f * t) + .003f * std::sin(tau * 930.f * t) + .0012f * hiss);
                    break;
                case 5:                          // stone: a low thud with crumbling grit
                    low[i] += .08f * (hiss - low[i]);
                    vl = vr = atk * env * env * (.009f * std::sin(tau * 92.f * t) + .010f * low[i]);
                    break;
                case 6:                          // meat: a wet, chunky slap with low thump
                    low[i] += .24f * (hiss - low[i]);
                    vl = vr = atk * env * env * (.016f * low[i] + .0075f * env * std::sin(tau * (175.f - 650.f * t) * t) + .003f * env * env * hiss);
                    break;
                case 7: {                        // slime: a juicy squelch, pitch falling
                    low[i] += .32f * (hiss - low[i]);
                    const float hz = 460.f - 2800.f * t;
                    vl = vr = atk * env * env * (.007f * std::sin(tau * std::max(hz, 115.f) * t) + .009f * low[i]);
                    break;
                }
                case 8:                          // ice: glassy tinkle
                    vl = vr = atk * env * std::sqrt(env) * (.0032f * std::sin(tau * 3400.f * t) + .0025f * std::sin(tau * 4730.f * t) * env +
                                                            .0018f * std::sin(tau * 6120.f * t) * env * env + .0018f * hiss * env * env);
                    break;
                case 9: {                        // gore burst: visceral wet rupture + sub-thump + bone crunch transient
                    low[i] += .20f * (hiss - low[i]);
                    const float thump = std::sin(tau * std::max(55.f, 190.f - 950.f * t) * t);
                    const float crunch = t < 0.035f ? (1.f - t / 0.035f) * (.008f * hiss + .006f * std::sin(tau * 1350.f * t)) : 0.f;
                    vl = vr = atk * (env * env * (.014f * low[i] + .011f * env * thump) + crunch);
                    break;
                }
                case 10: {                       // KillConfirm: crisp, subtle, catchy dark-gothic kill confirmation
                    const float p = kill_pitch;
                    // 1) Ultra-tight steel/bone hit-confirm click (0..18 ms)
                    const float click_env = t < 0.018f ? (1.f - t / 0.018f) : 0.f;
                    const float click = atk * click_env * click_env * (
                        0.052f * std::sin(tau * 2680.f * p * t) +
                        0.034f * std::sin(tau * 4120.f * p * t) +
                        0.018f * hiss);
                    // 2) Subtle chesty sub-thump (0..45 ms)
                    const float thump_env = atk * std::exp(-t * 58.f);
                    const float thump = thump_env * 0.044f * std::sin(tau * (128.f - 62.f * std::min(t / 0.045f, 1.f)) * t);
                    // 3) Dark gothic obsidian minor-fifth chime (D5 + A5 + faint F6 harmonic shimmer, gentle stereo width)
                    const float attack = std::min(1.f, t / 0.005f);
                    const float bell_env = attack * std::exp(-t * 17.5f);
                    const float shim_env = attack * std::exp(-t * 26.0f);
                    const float f1 = 587.33f * p;  // D5
                    const float f2 = 880.00f * p;  // A5 (dark gothic fifth)
                    const float f3 = 1396.9f * p;  // F6 (minor third shimmer)
                    const float bl = bell_env * (0.046f * std::sin(tau * f1 * t) + 0.030f * std::sin(tau * (f2 * 1.003f) * t))
                                   + shim_env * 0.016f * std::sin(tau * f3 * t);
                    const float br = bell_env * (0.046f * std::sin(tau * (f1 * 0.998f) * t) + 0.030f * std::sin(tau * f2 * t))
                                   + shim_env * 0.016f * std::sin(tau * (f3 * 1.004f) * t);
                    // Scaled to match the DCS unity stream so default +9 dB makeup places KillConfirm cleanly in the combat mix
                    const float tail = std::min(1.f, remaining[i] / 0.010f);
                    vl = 0.38f * tail * (click + thump + bl);
                    vr = 0.38f * tail * (click + thump + br);
                    break;
                }
                case 11: {                       // SpawnerKill: distinct dark gothic cathedral seal-shatter & resonant bell chord
                    low[i] += .16f * (hiss - low[i]);
                    // 1) Heavy obsidian shatter + deep sub-bass drop (0..110 ms)
                    const float drop_env = atk * std::exp(-t * 24.f);
                    const float sub_hz = 148.f - 104.f * std::min(t / 0.11f, 1.f);
                    const float drop = drop_env * (0.095f * std::sin(tau * sub_hz * t) + 0.038f * low[i]);
                    const float crack_env = t < 0.042f ? (1.f - t / 0.042f) : 0.f;
                    const float crack = atk * crack_env * crack_env * (
                        0.055f * std::sin(tau * 1820.f * t) +
                        0.036f * std::sin(tau * 3240.f * t) +
                        0.026f * hiss);
                    // 2) Resonant dark gothic minor cathedral toll (D4 + A4 + F5 + shimmering E6 overtone)
                    const float bell_atk = std::min(1.f, t / 0.012f);
                    const float ch_env = bell_atk * std::exp(-t * 5.6f);
                    const float hi_env = bell_atk * std::exp(-t * 9.5f);
                    const float tl = ch_env * (0.068f * std::sin(tau * 293.66f * t) + 0.050f * std::sin(tau * 441.2f * t) + 0.034f * std::sin(tau * 698.46f * t))
                                   + hi_env * (0.022f * std::sin(tau * 1174.66f * t) + 0.014f * std::sin(tau * 1318.51f * t));
                    const float tr = ch_env * (0.068f * std::sin(tau * 294.40f * t) + 0.050f * std::sin(tau * 440.0f * t) + 0.034f * std::sin(tau * 700.20f * t))
                                   + hi_env * (0.022f * std::sin(tau * 1178.00f * t) + 0.014f * std::sin(tau * 1315.20f * t));
                    // Scaled to match the DCS unity stream so default +9 dB makeup places SpawnerKill cleanly in the combat mix
                    const float tail = std::min(1.f, remaining[i] / 0.010f);
                    vl = 0.35f * tail * (drop + crack + tl);
                    vr = 0.35f * tail * (drop + crack + tr);
                    break;
                }
                }
                last_l[i] = vl;
                last_r[i] = vr;
                sample_l += vl;
                sample_r += vr;
                remaining[i] -= step;
            }
            // Keep full float headroom: downstream look-ahead limiters (AudioEnhancer / host_pcm_to_stereo / MasterBus)
            // prevent clipping cleanly without hard-clamping here.
            stereo[n]     += sample_l;
            stereo[n + 1] += sample_r;
        }
    }
};

// Read-only per-frame tracker over player kill (P_KILLS +0x1CC) and spawner kill (P_GENERATORS +0x1D0) counters.
// Fires KillConfirm / SpawnerKill on the exact frame a player kills an enemy or destroys a monster spawner.
struct KillSoundTracker {
    struct Slot {
        bool valid = false;
        uint32_t kills = 0;
        uint32_t gens = 0;
    };
    std::array<Slot, 4> slots{};
    bool was_play = false;

    template <class ReadU32>
    void poll(ReadU32 &&read_u32) {
        constexpr uint32_t kGameState = 0x8021CC00u;
        constexpr uint32_t kPlayers = 0x8021E3F0u, kStride = 0x964u;
        constexpr uint32_t kState = 0xC8u, kKills = 0x1CCu, kGens = 0x1D0u;
        const bool in_play = (read_u32(kGameState) == 0x400Fu);
        if (!in_play) {
            if (was_play) { for (auto &s : slots) s.valid = false; was_play = false; }
            return;
        }
        was_play = true;
        const bool enabled = kill_sound_enabled.load(std::memory_order_relaxed);
        unsigned fire_mask = 0u;
        for (uint32_t p = 0; p < 4u; ++p) {
            const uint32_t rec = kPlayers + p * kStride;
            const bool active = (read_u32(rec + kState) == 1u);
            auto &s = slots[p];
            if (!active) { s.valid = false; continue; }
            const uint32_t k = read_u32(rec + kKills);
            const uint32_t g = read_u32(rec + kGens);
            if (!s.valid) {
                s.valid = true; s.kills = k; s.gens = g;
                continue;
            }
            if (enabled) {
                // Guard against profile load / reset jumps (> 20 kills or > 8 spawners in a single frame)
                if (k > s.kills && (k - s.kills) <= 20u) fire_mask |= KillConfirm;
                if (g > s.gens && (g - s.gens) <= 8u) fire_mask |= SpawnerKill;
            }
            s.kills = k;
            s.gens = g;
        }
        if (fire_mask) pending_combat_sounds.fetch_or(fire_mask, std::memory_order_relaxed);
    }
};

inline KillSoundTracker &kill_sound_tracker() {
    static KillSoundTracker t;
    return t;
}

// Sound of a chunk of `material` (gdl::scene::GoreMaterial as an integer) touching the floor; 0 = silent.
// first: the first contact (later hops of bone and wood clatter again, the rest only sound once).
inline unsigned landing_sound(unsigned material, bool first) {
    // order of gdl::scene::GoreMaterial: flesh, ichor, bone, wood, stone, ice, ectoplasm, acid, charred, glow
    switch (material) {
        case 0: return first ? MeatSlap : 0u;
        case 1: case 7: return first ? SlimeSplat : 0u;
        case 2: return 0u; // bone landing clatter removed
        case 3: return WoodKnock;
        case 4: case 8: return first ? StoneThud : 0u;
        case 5: return first ? IceShatter : 0u;
        default: return 0u;
    }
}
}
