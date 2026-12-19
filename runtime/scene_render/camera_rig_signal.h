// SPDX-License-Identifier: BSD-3-Clause
// Player camera (player_camera.h): what the host (runtime/platform.cpp) tells the presenter thread, and what the presenter
// tells the preparation thread's cull.
#pragma once
#include <atomic>
#include <cstdint>

namespace gdl::scene_render::camrig {
// Right stick of the controller that plays guest player k, -1..1 raw (x right, y down as SDL); 0 while a menu or another
// screen has the controller, and for players who may not move the view (shared camera: everyone but g_shared_player).
inline std::atomic<float> g_stick_x[4], g_stick_y[4];
// The lowest-numbered human in play moves the shared camera.
inline std::atomic<int> g_shared_player{0};
inline std::atomic<int> g_smoothing{1};          // settings camera_smoothing: 0 off, 1 subtle, 2 smooth
inline std::atomic<bool> g_stick_enabled{true};  // settings camera_stick
inline std::atomic<float> g_fov{1.0f};           // settings camera_fov / 100.0f: 0.70..1.30 (1.0 = game default FOV)
// The port-side cull keeps what a view widened by this factor sees (1 = the game's own view): a pulled-back or panned
// camera shows more than the game culled for. Written by the presenter, read by the preparation thread.
inline std::atomic<float> g_cull_need{1.0f};
// Per-hero zoom persistence: the host seeds slot k when a hero is seated, moved or cleared; the presenter publishes
// slot k's chosen zoom whenever the right stick changes it.
inline std::atomic<float> g_seed_zoom[4] = {1.0f, 1.0f, 1.0f, 1.0f};
inline std::atomic<uint32_t> g_seed_gen[4] = {0, 0, 0, 0};
inline std::atomic<float> g_zoom[4] = {1.0f, 1.0f, 1.0f, 1.0f};
inline std::atomic<uint32_t> g_zoom_gen[4] = {0, 0, 0, 0};
inline void seed_zoom(int slot, float zoom) {
    if (slot < 0 || slot > 3) return;
    g_seed_zoom[slot].store(zoom, std::memory_order_relaxed);
    g_seed_gen[slot].fetch_add(1, std::memory_order_release);
}
}
