#pragma once
// One wind for the native scene renderer (living fog, GPU particles, living air, breathing torches, and ambient audio):
// a global wind vector, a gust function, and a per-realm fallback so wind stays active even when volumetric fog is off.

#include <atomic>
#include <cmath>

namespace gdl::scene_render {

struct SceneWind {
    float dir[2] = {0.83f, 0.56f};   // unit direction in the ground plane (world x, z)
    float speed = 1.0f;              // world units per second
};
// The wind of the scene: set per frame by whoever knows the realm, read by everything that sways or drifts.
inline SceneWind& scene_wind() { static SceneWind w; return w; }
// Thread-safe live gust snapshot (0..1) updated on the render thread and readable by the audio thread.
inline std::atomic<float>& scene_wind_gust_live() { static std::atomic<float> g{0.5f}; return g; }
inline std::atomic<float>& scene_wind_speed_live() { static std::atomic<float> s{1.0f}; return s; }

// Gust factor 0..1 at a time (seconds of game time) and place (world x, z): slow swells that travel with the wind.
inline float scene_wind_gust(float time, float x = 0.0f, float z = 0.0f) {
    const SceneWind& w = scene_wind();
    const float along = x * w.dir[0] + z * w.dir[1];
    const float a = std::sin(time * 0.37f - along * 0.045f), b = std::sin(time * 0.83f - along * 0.11f + 1.7f);
    return std::fmin(1.0f, std::fmax(0.0f, 0.5f + 0.32f * a + 0.18f * b));
}

// Per-realm default wind vector so living air, torches, and audio still feel realm-tuned when volumetric fog is off.
inline void scene_wind_ensure_realm(int realm, float time, float focus_x = 0.0f, float focus_z = 0.0f) {
    float ang = 0.6f, spd = 1.1f;
    switch (realm) {
    case 1:  ang = 0.75f; spd = 1.4f; break;  // castle: chilly courtyard gusts
    case 2:  ang = 0.45f; spd = 2.4f; break;  // mountain: crisp ridge wind
    case 3:  ang = 1.10f; spd = 2.6f; break;  // desert: sweeping sand wind
    case 4:  ang = 0.35f; spd = 0.9f; break;  // forest / swamp: slow damp drift
    case 5:  ang = 0.85f; spd = 0.5f; break;  // temple: hushed cathedral draft
    case 6:  ang = 1.35f; spd = 1.7f; break;  // hell: furnace updrafts & surges
    case 7:  ang = 0.95f; spd = 1.6f; break;  // town / graveyard: autumn night wind
    case 8:  ang = 0.55f; spd = 2.2f; break;  // battlefield: smoke & ash gale
    case 9:  ang = 0.25f; spd = 3.1f; break;  // ice: biting blizzard wind
    case 10: ang = 1.65f; spd = 0.7f; break;  // dream: languid ethereal drift
    case 11: ang = 0.15f; spd = 3.4f; break;  // sky: high-altitude trade wind
    default: ang = 0.60f; spd = 0.8f; break;  // hub / default: gentle draft
    }
    SceneWind& w = scene_wind();
    w.dir[0] = std::cos(ang);
    w.dir[1] = std::sin(ang);
    w.speed = spd;
    scene_wind_gust_live().store(scene_wind_gust(time, focus_x, focus_z), std::memory_order_relaxed);
    scene_wind_speed_live().store(spd, std::memory_order_relaxed);
}

} // namespace gdl::scene_render
