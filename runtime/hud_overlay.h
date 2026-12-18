// SPDX-License-Identifier: BSD-3-Clause
#pragma once
// HD HUD textures over the arcade (Voodoo) picture: the SDL presenter's path (Linux, and Windows without Direct3D 12).
// The game's 2D blits (bottom HUD, boss bars, text) are drawn by the host at output resolution with the HD HUD pack;
// the software rasteriser runs those triangles without storing colour (runtime/hud_overlay_hook.h). Guest state,
// timing and the deterministic simulation are unchanged. docs/HD_HUD_TEXTURES.md "Arcade renderer".
// Implementation: runtime/hud_overlay.cpp (linked into the game only; the platform reaches it through draw_hook).

#include <atomic>

struct SDL_Renderer;

namespace gdl::hud_overlay {

// The platform, every presented frame: the SDL presenter is showing the arcade picture (not the stock arcade view).
inline std::atomic<bool> presenting{false};
// The platform, on SDL_EVENT_RENDER_DEVICE_RESET: the renderer's textures lost their contents; draw() makes them again.
inline std::atomic<bool> device_reset{false};
// Draws the 2D layer of the frame on screen into the arcade picture's rectangle (render pixels); frame_w x frame_h is
// the arcade picture's size in Voodoo pixels. Null without the game.
inline void (*draw_hook)(SDL_Renderer* renderer, float x, float y, float w, float h, int frame_w, int frame_h) = nullptr;

} // namespace gdl::hud_overlay
