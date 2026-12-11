// SPDX-License-Identifier: BSD-3-Clause
// Split screen (experimental): the pane rectangles, shared by the renderer (split_view.h) and the HUD (ui/split_hud.h)
// so both always agree. No renderer types here: the UI thread includes it too.
//
//   2 players: side by side (each pane half the width, full height) or top and bottom (full width, half height).
//              Setting splitscreen_2p_layout = auto | side | stacked (Platform publishes it to g_layout_mode);
//              GDL_SPLITSCREEN_LAYOUT=auto|side|stacked overrides it (tests). Auto: side by side below a 2.0 picture
//              aspect (4:3, 16:10, 16:9), top and bottom at 2.0 and wider (21:9, 32:9).
//   3 players: the first two side by side in the top half, the third the full-width bottom half.
//   4 players: quadrants.
// Panes are separated by black lines d = max(1, round(H / 540)) pixels (2 at 1080 lines).
#pragma once
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace gdl::scene_render::split {

enum : int { kLayoutAuto = 0, kLayoutSide = 1, kLayoutStacked = 2 };
inline std::atomic<int> g_layout_mode{kLayoutAuto};   // the player's setting (Platform)
inline std::atomic<float> g_hud_scale{1.0f};          // splitscreen_hud_size: small 0.8, normal 1, large 1.25 (Platform)
inline float hud_scale_of(const char* s) {
    return s && !std::strcmp(s, "small") ? 0.8f : s && !std::strcmp(s, "large") ? 1.25f : 1.0f;
}

inline int layout_mode_of(const char* s) {
    if (!s) return -1;
    if (!std::strcmp(s, "side")) return kLayoutSide;
    if (!std::strcmp(s, "stacked")) return kLayoutStacked;
    if (!std::strcmp(s, "auto")) return kLayoutAuto;
    return -1;
}
inline int layout_mode() {
    static const int env = layout_mode_of(std::getenv("GDL_SPLITSCREEN_LAYOUT"));
    return env >= 0 ? env : g_layout_mode.load(std::memory_order_relaxed);
}
// Two players side by side in a picture of this aspect (width / height)?
inline bool side_by_side(int players, float aspect) {
    if (players != 2) return false;
    const int m = layout_mode();
    return m == kLayoutSide || (m == kLayoutAuto && aspect < 2.0f);
}

// Each pane is a full-size render with the focal length scaled by its zoom, cropped around the normal view's centre.
// The render then shows 1/zoom times the normal view each way, so a pane of pw x ph shows (pw / W) / zoom of the normal
// width and (ph / H) / zoom of the normal height:
//   quadrants and the stacked halves: 0.5 (a quadrant shows the normal view; a stacked half twice its width)
//   side by side: 1/sqrt(2): 0.71 of the normal width and 1.41 of its height, the same world area as the normal view
//   (and a quadrant) with the hero 1.41 times a quadrant's size; at 0.5 the tall pane showed twice the normal height
//   (mostly far floor and sky above the heroes) with quadrant-sized heroes, at 1.0 only half the normal width.
constexpr float kZoom = 0.5f;
constexpr float kSideZoom = 0.70710678f;
inline float zoom_for(int players, bool side) { return players == 1 ? 1.0f : players == 2 && side ? kSideZoom : kZoom; }   // 1: online own view (split_view.h)

// How much of the normal view's width and height the widest / tallest pane shows (at least 1; the culling bound).
inline void reach(int players, bool side, float& ex, float& ey) {
    const float z = zoom_for(players, side);
    ex = std::max(1.0f, (players == 3 || (players == 2 && !side) ? 1.0f : 0.5f) / z);   // 3: the full-width bottom pane
    ey = std::max(1.0f, (players == 2 && side ? 1.0f : 0.5f) / z);
}

template <class T> struct Rect { T x, y, w, h; };

// The n (2..4) pane rectangles of a W x H picture in screen order; T = uint32_t (pixels) or float (UI).
// side: two players side by side (-1: side_by_side(); pass the value the caller used for its zoom, so a setting
// applied on another thread in between cannot mix two layouts in one frame).
template <class T> inline int rects(int n, T W, T H, float aspect, Rect<T> out[4], int side = -1) {
    if (n < 2) return 0;
    n = std::min(n, 4);
    const T d = static_cast<T>(std::max(1.0, std::round(static_cast<double>(H) / 540.0)));
    const T w0 = (W - d) / 2, w1 = W - d - w0, h0 = (H - d) / 2, h1 = H - d - h0;
    if (n == 2) {
        if (side < 0 ? side_by_side(2, aspect) : side != 0) { out[0] = {0, 0, w0, H}; out[1] = {w0 + d, 0, w1, H}; }
        else { out[0] = {0, 0, W, h0}; out[1] = {0, h0 + d, W, h1}; }
    } else if (n == 3) {
        out[0] = {0, 0, w0, h0}; out[1] = {w0 + d, 0, w1, h0}; out[2] = {0, h0 + d, W, h1};
    } else {
        out[0] = {0, 0, w0, h0}; out[1] = {w0 + d, 0, w1, h0}; out[2] = {0, h0 + d, w0, h1}; out[3] = {w0 + d, h0 + d, w1, h1};
    }
    return n;
}

} // namespace gdl::scene_render::split
