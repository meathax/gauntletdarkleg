// SPDX-License-Identifier: BSD-3-Clause
// Split screen (experimental, branch `splitscreen`; runtime/splitscreen.h): the panes of a split frame.
//
// Every pane is the scene rendered again into the same output targets with one player's own game camera
// (SceneFrame::split_cam, posed relative to the drawn view), its focal length scaled by the pane's zoom
// (split_layout.h: 0.5, so half the output each way holds exactly the normal view; 1/sqrt(2) for two players side by
// side) and its projection centre moved (Pane::cx, cy) so that the part around the normal view's centre lands on the
// pane's own rectangle. The renderer rasterises only that rectangle (SceneRenderer::set_pane_window), so the panes of
// a frame share one colour, depth and motion target: the picture an upscaler or frame generator takes as it is. The rectangles (2 players side by side or top / bottom, 3 players, 4 quadrants) and the black dividers are
// split_layout.h's, shared with the split HUD.
#pragma once
#include "scene_capture.h"
#include "scene_interp.h"
#include "split_layout.h"
#include "split_signal.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace gdl::scene_render::split {

// Players of a split frame this PC shows (split_signal.h view_mask: online, its own seats only), in screen order
// (lowest number first).
inline int players(const gdl::scene::SceneFrame& f, int out[4]) {
    int n = 0;
    const uint32_t m = f.split_mask & view_mask();
    for (int k = 0; k < 4; ++k) if (m >> k & 1u) out[n++] = k;
    return n;
}
// Panes are drawn: two or more players, or (online) this PC's one player when the drawn view is another player's.
// One player whose camera is the drawn view needs no pane: the standard frame is already theirs.
inline bool active(const gdl::scene::SceneFrame& f) {
    int p[4];
    const int n = players(f, p);
    return n >= 2 || (n == 1 && g_view_mask.load(std::memory_order_relaxed) != 0 && uint32_t(p[0]) != f.split_owner);
}

// Player k's camera in the drawn view's camera space: maps k's camera space to the drawn camera space.
inline gdl::scene::Mat34 relative(const gdl::scene::SceneFrame& f, int k) {
    return gdl::scene::mat_concat(gdl::scene::mat_rigid_inverse(f.split_cam[std::min<uint32_t>(f.split_owner, 3u)]), f.split_cam[std::clamp(k, 0, 3)]);
}

// Player k's own camera cut between two displayed frames (a transporter, a respawn).
inline bool pane_jumped(const gdl::scene::SceneFrame& a, const gdl::scene::SceneFrame& b, int k, float distance, float degrees) {
    if (!(a.split_mask & b.split_mask & (1u << k))) return false;
    const auto &ca = a.split_cam[k], &cb = b.split_cam[k];
    return std::hypot(cb[9] - ca[9], cb[10] - ca[10], cb[11] - ca[11]) > distance || gdl::scene::mat_rotation_angle_deg(ca, cb) > degrees;
}

// The point player k's own camera follows: CameraState::target is the drawn camera's, one player's only. false: not known.
inline bool follow_target(const gdl::scene::SceneFrame& f, int k, float out[3]) {
    if (k < 0 || k > 3 || !(f.split_mask >> k & 1u) || !(f.split_depth[k] > 0.0f)) return false;
    for (int i = 0; i < 3; ++i) out[i] = f.split_cam[k][9 + i] + f.split_cam[k][6 + i] * f.split_depth[k];
    return true;
}

struct Pane {
    int player = 0;
    uint32_t x = 0, y = 0, w = 0, h = 0;     // rectangle in the composed picture (W x H)
    uint32_t sx = 0, sy = 0;                 // its top-left corner in the player's render: the same place (x, y)
    float zoom = kZoom;                      // focal length scale of the player's render (TitleCamera::transform)
    float cx = 0.0f, cy = 0.0f;              // added to the view's xcenter / ycenter (game pixels, y up)
};

// Panes of a W x H picture; game_w is the renderer's game-space width (SceneRenderer::game_width()).
inline int layout(const gdl::scene::SceneFrame& f, uint32_t W, uint32_t H, float game_w, Pane out[4]) {
    int p[4];
    const int n = players(f, p);
    if (!active(f) || W < 16 || H < 16) return 0;
    if (n == 1) {   // online, one own player: their camera over the whole picture at the normal view's scale
        Pane& q = out[0];
        q = Pane{}; q.player = p[0]; q.w = W; q.h = H; q.zoom = 1.0f;
        return 1;
    }
    Rect<uint32_t> r[4];
    const bool side = side_by_side(n, float(W) / float(H));
    rects<uint32_t>(n, W, H, float(W) / float(H), r, side ? 1 : 0);
    const float z = zoom_for(n, side);
    // The normal view is the zW x zH window of the render around (1 - z) times the projection centre: the zoom scales
    // the focal length about the projection centre, which stays at (fx W, fy H).
    const float wide_dx = std::max(0.0f, 0.5f * (game_w - 512.0f));
    const float fx = game_w > 0.0f ? std::clamp((f.view.xcenter + wide_dx) / game_w, 0.0f, 1.0f) : 0.5f;
    const float fy = std::clamp(f.view.ycenter / 384.0f, 0.0f, 1.0f);
    for (int k = 0; k < n; ++k) {
        Pane& q = out[k];
        q = Pane{}; q.player = p[k]; q.x = r[k].x; q.y = r[k].y; q.w = r[k].w; q.h = r[k].h; q.zoom = z;
        // where the pane's part would be with the projection centre left alone, and the move that puts it on (x, y)
        const float sx = fx * W * (1.0f - z) + 0.5f * z * W - 0.5f * q.w;
        const float sy = fy * H * (1.0f - z) + 0.5f * z * H - 0.5f * q.h;
        q.sx = q.x; q.sy = q.y;
        q.cx = (float(q.x) - sx) * game_w / float(W);
        q.cy = -(float(q.y) - sy) * 384.0f / float(H);
    }
    return n;
}

} // namespace gdl::scene_render::split
