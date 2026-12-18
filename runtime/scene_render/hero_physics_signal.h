// SPDX-License-Identifier: BSD-3-Clause
// Cloth and hair physics of the fitted HD heroes (settings hero_physics, GDL_SCENE_HERO_PHYSICS): what the host tells the
// presenter thread. Live: scene_source_apply() stores a new value, the renderer reads it at every hero animation.
#pragma once
#include <atomic>
#include <cstdlib>
#include <cstring>

namespace gdl::scene_render::herophys {
// true (default): capes, skirts, hair and beards are simulated. false: they follow the body rigidly (no simulation).
inline std::atomic<bool> g_on{true};
// "0" / "off" switch it off; anything else (and unset) leaves it on.
inline bool on_of(const char* value) {
    if (!value || !*value) return true;
    return std::strcmp(value, "0") != 0 && std::strcmp(value, "off") != 0;
}
// Game seconds between full hero solves (joint filter, fitting, cloth solver, skinning, normals). The arcade animates its
// rigs at 30 Hz. The picture blends two solves, each carried to the shown rig by its bones (scene_hero.inl hero_advance).
inline constexpr float kSolveInterval = 1.f / 30.f;
// GDL_HERO_SOLVE_HZ overrides the solve rate (diagnostics and benchmarks; 0 = every rendered frame).
inline float solve_interval() {
    static const float interval = [] {
        const char* v = std::getenv("GDL_HERO_SOLVE_HZ");
        if (!v || !*v) return kSolveInterval;
        const float hz = static_cast<float>(std::atof(v));
        return hz > 0 ? 1.f / hz : 0.f;
    }();
    return interval;
}
}
