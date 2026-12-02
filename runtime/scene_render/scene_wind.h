#pragma once
// One wind for the native scene renderer (the living fog today; anything else that sways or drifts): a global wind vector
// and a gust function.

#include <cmath>

namespace gdl::scene_render {

struct SceneWind {
    float dir[2] = {0.83f, 0.56f};   // unit direction in the ground plane (world x, z)
    float speed = 1.0f;              // world units per second
};
// The wind of the scene: set per frame by whoever knows the realm, read by everything that sways or drifts.
inline SceneWind& scene_wind() { static SceneWind w; return w; }
// Gust factor 0..1 at a time (seconds of game time) and place (world x, z): slow swells that travel with the wind.
inline float scene_wind_gust(float time, float x = 0.0f, float z = 0.0f) {
    const SceneWind& w = scene_wind();
    const float along = x * w.dir[0] + z * w.dir[1];
    const float a = std::sin(time * 0.37f - along * 0.045f), b = std::sin(time * 0.83f - along * 0.11f + 1.7f);
    return std::fmin(1.0f, std::fmax(0.0f, 0.5f + 0.32f * a + 0.18f * b));
}

} // namespace gdl::scene_render
