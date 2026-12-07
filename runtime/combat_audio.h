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
};
inline constexpr unsigned kCombatVoices = 10;
inline constexpr unsigned kSyntheticGoreMask =
    BoneClatter | WoodKnock | StoneThud | MeatSlap | SlimeSplat | IceShatter | GoreBurstSplat;

// When HD Sound is active, 3D spatialized gore/gib foley plays via SoundEngine ("GORE/*") and the synthetic
// sine-wave gore beeps above are muted. Switching Settings > Audio > HD sound to Original clears this flag.
inline std::atomic<bool> hd_gore_audio_active{false};

struct PendingGoreCue {
    const char *name = nullptr;  // static literal under bank "GORE"
    float pos[3] = {0.f, 0.f, 0.f};
    float game_time = 0.f;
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

inline void drain_gore_cues(std::vector<PendingGoreCue> &out) {
    out.clear();
    std::lock_guard<std::mutex> lock(gore_cue_mutex());
    auto &q = gore_cue_queue();
    if (!q.empty()) out.swap(q);
}

inline const char *gore_landing_cue_name(unsigned material, bool first) {
    // order of gdl::scene::GoreMaterial: flesh, ichor, bone, wood, stone, ice, ectoplasm, acid, charred, glow
    switch (material) {
        case 0: return first ? "GIB_FLESH_LAND" : nullptr;
        case 1: case 7: return first ? "GIB_SLIME_SPLAT" : nullptr;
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
    uint32_t noise = 5489u;
    void mix(std::vector<float>& stereo, double rate, unsigned events) {
        constexpr float durations[kCombatVoices] = {.036f, .022f, .065f, .030f, .048f, .095f, .085f, .105f, .155f, .165f};
        for (unsigned i = 0; i < kCombatVoices; ++i)
            if (events & (1u << i)) { remaining[i] = durations[i]; low[i] = 0.f; }
        const float step = 1.f / static_cast<float>(rate);
        constexpr float tau = 6.2831853f;
        for (size_t n = 0; n < stereo.size(); n += 2) {
            if (std::all_of(remaining.begin(), remaining.end(), [](float r) { return r <= 0; })) break;
            noise = noise * 1664525u + 1013904223u;
            const float hiss = float(noise >> 8) / 8388608.f - 1.f;
            float sample = 0;
            for (unsigned i = 0; i < kCombatVoices; ++i) {
                if (remaining[i] <= 0) continue;
                const float t = durations[i] - remaining[i];
                const float env = remaining[i] / durations[i];
                switch (i) {
                case 0: case 1: case 2: {        // bow snap, surface tick, creature thud
                    const float hz = i == 0 ? 740.f : i == 1 ? 2450.f : 105.f;
                    sample += env * env * (.007f * std::sin(tau * hz * t) + (i == 2 ? .001f : .004f) * hiss);
                    break;
                }
                case 3:                          // bone: a hard, dry click with a ringing partial
                    sample += env * env * env * (.006f * std::sin(tau * 1900.f * t) + .004f * std::sin(tau * 3150.f * t) + .003f * hiss);
                    break;
                case 4:                          // wood: a hollow knock
                    sample += env * env * (.007f * std::sin(tau * 420.f * t) + .003f * std::sin(tau * 930.f * t) + .0012f * hiss);
                    break;
                case 5:                          // stone: a low thud with crumbling grit
                    low[i] += .08f * (hiss - low[i]);
                    sample += env * env * (.009f * std::sin(tau * 92.f * t) + .010f * low[i]);
                    break;
                case 6:                          // meat: a wet, chunky slap with low thump
                    low[i] += .24f * (hiss - low[i]);
                    sample += env * env * (.016f * low[i] + .0075f * env * std::sin(tau * (175.f - 650.f * t) * t) + .003f * env * env * hiss);
                    break;
                case 7: {                        // slime: a juicy squelch, pitch falling
                    low[i] += .32f * (hiss - low[i]);
                    const float hz = 460.f - 2800.f * t;
                    sample += env * env * (.007f * std::sin(tau * std::max(hz, 115.f) * t) + .009f * low[i]);
                    break;
                }
                case 8:                          // ice: glassy tinkle
                    sample += env * std::sqrt(env) * (.0032f * std::sin(tau * 3400.f * t) + .0025f * std::sin(tau * 4730.f * t) * env +
                                                      .0018f * std::sin(tau * 6120.f * t) * env * env + .0018f * hiss * env * env);
                    break;
                case 9: {                        // gore burst: visceral wet rupture + sub-thump + bone crunch transient
                    low[i] += .20f * (hiss - low[i]);
                    const float thump = std::sin(tau * std::max(55.f, 190.f - 950.f * t) * t);
                    const float crunch = t < 0.035f ? (1.f - t / 0.035f) * (.008f * hiss + .006f * std::sin(tau * 1350.f * t)) : 0.f;
                    sample += env * env * (.014f * low[i] + .011f * env * thump) + crunch;
                    break;
                }
                }
                remaining[i] -= step;
            }
            for (unsigned ch = 0; ch < 2; ++ch)
                stereo[n+ch] = std::clamp(stereo[n+ch] + sample, -1.f, 1.f);
        }
    }
};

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
