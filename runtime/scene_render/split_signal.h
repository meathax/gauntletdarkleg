// SPDX-License-Identifier: BSD-3-Clause
// Split screen (experimental): what the scene source tells the UI thread about the split picture it presents
// (runtime/ui/split_hud.h places each player's HUD strip with it).
#pragma once
#include <atomic>
#include <chrono>
#include <cstdint>

namespace gdl::scene_render::split {
inline std::atomic<float> g_picture_aspect{0.0f};   // width / height of the split picture
inline std::atomic<uint64_t> g_last_split_ms{0};    // steady_ms() of the last split frame
// false from the moment split screen is switched off (runtime/splitscreen.cpp set_enabled), before the game thread
// applies it at its next camera update: the render side (aspect, culling) is standard at once
inline std::atomic<bool> g_split_wanted{true};
inline std::atomic<bool> g_minimal_hud{false};    // option minimal_hud: the split HUD strips in the standard game
inline std::atomic<float> g_hud_opacity{1.0f};    // settings hud_opacity (0.4..1): the split HUD strips too
inline uint64_t steady_ms() {
    return uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}
}
