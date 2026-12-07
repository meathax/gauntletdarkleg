#pragma once
// Dynamic realm weather (`dynamic_weather`, GDL_SCENE_WEATHER = off | standard | high):
//   * Per-realm gothic weather profiles with automatic indoor suppression (castle dungeons/barracks/armory/treasury and
//     town catacombs stay dry; open courtyards, rooftops, villages, forests, sieged battlefields, frozen peaks, volcanic
//     caverns and desert canyons get rich realm-tailored weather!).
//   * Feeds:
//       1) Surface weathering & water shaders (raindrop ripples in puddles/water, glistening downward wall water rivulets,
//          storm wetness boost, blowing snow/sand drift accent).
//       2) GPU FX precipitation curtains (torch-lit wind-slanted rain, alpine blizzard spindrift, sand sheets, ember/ash
//          squalls, with frame-1 pre-warm so weather is alive immediately on entry).
//       3) Periodic distant gothic storm lightning pulses feeding Living Fog (lf_flash) & subtle sky/rim flicker.

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace gdl::scene_render::weather {

enum Kind : uint32_t {
    kDry = 0,
    kRain = 1,       // Town, Battlefield, Forest Swamp, Castle Courtyard/Rooftop
    kBlizzard = 2,   // Ice outdoor, Mountain Peaks
    kEmbers = 3,     // Underworld / Hell, Mount Lava Caverns
    kSandstorm = 4,  // Desert Canyons / Ruins
};

struct Profile {
    Kind kind = kDry;
    float intensity = 0.0f;      // 0..1 precipitation & wind drive
    float rain_ripples = 0.0f;   // 0..1 puddle/water raindrop ripple rate
    float wall_rivulets = 0.0f;  // 0..1 downward water streaks on exterior walls
    float wetness_boost = 0.0f;  // 0..0.45 extra damp/puddle coverage
    float lightning = 0.0f;      // 0..1 storm lightning probability / peak strength
    float snow_drift = 0.0f;     // 0..1 surface frost/snow highlight boost
    float sand_veil = 0.0f;      // 0..1 low desert sand sheet strength
};

inline int parse_level(int explicit_level, const char* env) {
    if (explicit_level >= 0) return std::clamp(explicit_level, 0, 2);
    if (!env || !*env) return 0;
    if (!std::strcmp(env, "standard") || !std::strcmp(env, "1") || !std::strcmp(env, "on")) return 1;
    if (!std::strcmp(env, "high") || !std::strcmp(env, "2")) return 2;
    return 0;
}

// Authoritative indoor/sheltered level check (matches scene_relight.h & tools/audio/ambience/levels.py).
// Ensures neither visual weather nor weather audio ever plays inside enclosed dungeons, halls, tombs, caves, or mines.
inline bool is_indoor(int realm, int level_idx) {
    switch (realm) {
    case 1: return level_idx >= 1 && level_idx <= 4; // Castle A6 dungeon, A2 barracks, A3 armory, A4 treasury
    case 2: return level_idx == 2;                   // Mountain B3 subterranean caverns
    case 3: return level_idx == 3;                   // Desert C4 sunken tomb
    case 4: return level_idx == 3;                   // Forest D4 hollow trunk interior
    case 5: return true;                             // Temple E1/E2 crypt & cathedral interior
    case 7: return level_idx == 3;                   // Town G4 plague catacombs / sewers
    case 8: return level_idx == 2;                   // Battlefield H3 dark citadel / war hall
    case 9: return level_idx == 2 || level_idx == 3; // Ice I3 crystal mine & I4 frozen waterfall cave
    default: return false;
    }
}

inline Profile profile_for(int realm, int level_idx, int weather_level) {
    Profile p{};
    if (weather_level <= 0 || is_indoor(realm, level_idx)) return p;
    const float q = weather_level >= 2 ? 1.0f : 0.68f;
    switch (realm) {
    case 1: // Castle: Courtyard (0) & Chimera Rooftop (5) storm; interior (1..4) suppressed above
        if (level_idx == 0 || level_idx == 5) {
            const bool roof = (level_idx == 5);
            p.kind = kRain;
            p.intensity = (roof ? 1.0f : 0.72f) * q;
            p.rain_ripples = (roof ? 1.0f : 0.80f) * q;
            p.wall_rivulets = (roof ? 0.95f : 0.72f) * q;
            p.wetness_boost = (roof ? 0.38f : 0.26f) * q;
            p.lightning = (roof ? 1.0f : 0.55f) * q;
        }
        break;
    case 2: // Mountain: Valley/Cliffs (0..1) snowy alpine gusts; Lava caverns (3..5) ember/ash squalls
        if (level_idx >= 3) {
            p.kind = kEmbers;
            p.intensity = (level_idx >= 4 ? 0.95f : 0.65f) * q;
        } else if (level_idx <= 1) {
            p.kind = kBlizzard;
            p.intensity = 0.62f * q;
            p.snow_drift = 0.45f * q;
        }
        break;
    case 3: // Desert: outdoor canyons/ruins (0..2, 4) get blowing golden sand sheets; sunken tomb (3) suppressed above
        p.kind = kSandstorm;
        p.intensity = 0.82f * q;
        p.sand_veil = 0.80f * q;
        break;
    case 4: // Forest: dark misty Mirkwood rainfall on clearing/swamp/canopy; hollow trunk (3) suppressed above
        p.kind = kRain;
        p.intensity = (level_idx == 0 ? 0.86f : 0.74f) * q;
        p.rain_ripples = 0.88f * q;
        p.wall_rivulets = 0.65f * q;
        p.wetness_boost = 0.30f * q;
        p.lightning = (level_idx == 2 || level_idx == 4 ? 0.65f : 0.35f) * q;
        break;
    case 6: // Underworld / Hell: roaring volcanic ember & charred ash squalls
        p.kind = kEmbers;
        p.intensity = 1.0f * q;
        break;
    case 7: // Town / Forsaken Province: gothic horror rainstorm; catacombs/sewers (3) suppressed above
        p.kind = kRain;
        p.intensity = (level_idx == 4 ? 1.0f : 0.90f) * q;
        p.rain_ripples = 1.0f * q;
        p.wall_rivulets = 0.92f * q;
        p.wetness_boost = 0.38f * q;
        p.lightning = (level_idx == 4 ? 1.0f : 0.80f) * q;
        break;
    case 8: // Battlefield: grim night siege rain + war-storm lightning; war hall (2) suppressed above
        p.kind = kRain;
        p.intensity = (level_idx == 3 ? 1.0f : 0.85f) * q;
        p.rain_ripples = 0.85f * q;
        p.wall_rivulets = 0.80f * q;
        p.wetness_boost = 0.34f * q;
        p.lightning = (level_idx == 3 ? 1.0f : 0.75f) * q;
        break;
    case 9: // Ice: outdoor frozen docks/camp & Yeti peak get alpine blizzard; mine (2) & waterfall cave (3) suppressed above
        p.kind = kBlizzard;
        p.intensity = (level_idx == 4 ? 1.0f : 0.85f) * q;
        p.snow_drift = 0.90f * q;
        break;
    default:
        break;
    }
    return p;
}

// Live visual weather state published by scene_renderer each frame so sound_engine only plays weather audio
// when the visual effect is genuinely active (never in stock view, menus, off mode, or indoors).
struct LiveChannel {
    std::atomic<uint32_t> kind{0};
    std::atomic<float> intensity{0.0f};
    std::atomic<float> lightning{0.0f};
    std::atomic<uint64_t> stamp_ms{0};
};

inline LiveChannel& live_channel() {
    static LiveChannel ch{};
    return ch;
}

inline uint64_t now_steady_ms() {
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}

inline void publish_live(Kind kind, float intensity, float lightning) {
    auto& ch = live_channel();
    const bool active = (kind != kDry && intensity > 0.05f);
    ch.kind.store(active ? static_cast<uint32_t>(kind) : 0u, std::memory_order_relaxed);
    ch.intensity.store(active ? std::clamp(intensity, 0.0f, 1.0f) : 0.0f, std::memory_order_relaxed);
    ch.lightning.store(active ? std::clamp(lightning, 0.0f, 1.0f) : 0.0f, std::memory_order_relaxed);
    ch.stamp_ms.store(now_steady_ms(), std::memory_order_release);
}

inline void clear_live() {
    auto& ch = live_channel();
    ch.kind.store(0u, std::memory_order_relaxed);
    ch.intensity.store(0.0f, std::memory_order_relaxed);
    ch.lightning.store(0.0f, std::memory_order_relaxed);
    ch.stamp_ms.store(0u, std::memory_order_release);
}

inline bool read_live(Kind& out_kind, float& out_intensity, float& out_lightning, uint64_t max_age_ms = 1200u) {
    auto& ch = live_channel();
    const uint64_t stamp = ch.stamp_ms.load(std::memory_order_acquire);
    const uint64_t now = now_steady_ms();
    if (stamp == 0u || now < stamp || (now - stamp) > max_age_ms) {
        out_kind = kDry;
        out_intensity = 0.0f;
        out_lightning = 0.0f;
        return false;
    }
    const uint32_t k = ch.kind.load(std::memory_order_relaxed);
    const float inten = ch.intensity.load(std::memory_order_relaxed);
    if (k == 0u || k > static_cast<uint32_t>(kSandstorm) || inten <= 0.05f) {
        out_kind = kDry;
        out_intensity = 0.0f;
        out_lightning = 0.0f;
        return false;
    }
    out_kind = static_cast<Kind>(k);
    out_intensity = inten;
    out_lightning = ch.lightning.load(std::memory_order_relaxed);
    return true;
}

// Deterministic periodic distant gothic lightning flash [0..1] (double-flicker envelope every ~14s)
inline float lightning_pulse(float time_s, float strength) {
    if (strength <= 0.01f) return 0.0f;
    const float period = 14.5f;
    const float cycle = std::floor(time_s / period);
    const float ph = time_s - cycle * period;
    // Slight deterministic offset per cycle so lightning never feels metronomic
    const float jitter = std::fmod(std::sin(cycle * 12.9898f + 4.1414f) * 43758.5453f, 1.0f);
    const float onset = 3.0f + std::fabs(jitter) * 6.0f;
    const float dt = ph - onset;
    if (dt < 0.0f || dt > 0.65f) return 0.0f;
    const float f1 = std::exp(-std::pow((dt - 0.05f) / 0.045f, 2.0f));
    const float f2 = 0.78f * std::exp(-std::pow((dt - 0.22f) / 0.085f, 2.0f));
    return std::clamp((f1 + f2) * strength, 0.0f, 1.0f);
}

} // namespace gdl::scene_render::weather
