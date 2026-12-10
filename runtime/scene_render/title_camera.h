#pragma once
// Cinematic title camera (settings key title_cinematic_camera, GDL_SCENE_TITLE_CAMERA): while the port's title screen is
// shown over the running attract sequence, the displayed 3D frame gets a slow host-side camera drift (a gentle push-in,
// a little lateral parallax around the middle of the scene, a faint sway) on top of the attract camera. Presentation
// only: it rewrites the camera-space data of the frame the renderer draws (view and model-view matrices, sprite and
// light positions, focal scale); the guest, its input and its culling are never touched. The HUD, logo, text and menus
// are screen-space 2D layers and do not move.
//
// No reveal: the drifted view frustum is kept strictly inside the one the frame was culled for (the arcade's 4:3 cull, or
// the port-side wide cull, which is larger still): the new eye stays inside the old viewing cone, and the focal scale is
// raised just enough that the four rotated corner rays of the new window stay inside the old window (with a margin). A
// cone is convex and a ray from a point inside it towards a direction inside it never leaves it, so nothing the game
// culled can come into view.
//
// Cuts: a jump or turn of the attract camera between displayed frames (or a driver cut / history reset) restarts the
// drift from zero offset and lets it grow back over a few seconds, so a new shot starts at the arcade framing.
// Ease: in over about 1.4 s when the title appears, out over 0.5 s (Start Game, title hidden, any other screen).
// Header only; deterministic given the times passed in (tests: tests/test_title_camera.cpp).

#include "scene_capture.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace gdl::scene_render {

struct TitleCameraTuning {
    float ease_in_s = 1.4f, ease_out_s = 0.5f;   // weight ramps (smoothstep of a linear ramp)
    float shot_ramp_s = 2.5f;                    // drift growth after a cut / at the first frame
    float dolly = 0.012f, dolly_swing = 0.008f;  // push-in, fraction of the scene depth (0.4..2.0 %)
    float lateral = 0.55f, vertical = 0.35f;     // eye offset as a fraction of what the old cone allows at the dolly depth
    float sway_yaw_deg = 0.20f, sway_pitch_deg = 0.12f, sway_roll_deg = 0.12f;
    float margin = 0.992f;                       // the new window stays inside this share of the old one
    float max_zoom = 1.15f;
    float cut_turn_deg = 8.0f, cut_step = 0.15f; // per displayed frame: turn, or step as a fraction of the scene depth
    float cut_gap_s = 0.25f;                     // no frame for this long: restart as after a cut
};

// The drift pose in the old camera's space: new camera at `eye`, rotated by yaw (about y), pitch (about x), roll (about z),
// window scaled by `zoom` (focal length multiplier).
struct TitlePose { float eye[3] = {0, 0, 0}; float yaw = 0, pitch = 0, roll = 0; float zoom = 1; };

// The presented window in tangent space of the camera: x = (screen_x - xcenter) / xscale over [x0, x1], same for y.
struct TitleWindow { float x0 = -1, x1 = 1, y0 = -0.75f, y1 = 0.75f; };

inline float title_smoothstep(float x) { x = std::clamp(x, 0.0f, 1.0f); return x * x * (3.0f - 2.0f * x); }

// New-camera-to-old rotation (columns = new basis vectors in old coordinates): Ry(yaw) Rx(pitch) Rz(roll).
inline void title_rotation(const TitlePose& p, float r[9]) {
    const float cy = std::cos(p.yaw), sy = std::sin(p.yaw), cp = std::cos(p.pitch), sp = std::sin(p.pitch);
    const float cr = std::cos(p.roll), sr = std::sin(p.roll);
    // row-major m[row][col] of Ry*Rx*Rz
    const float ry[3][3] = {{cy, 0, sy}, {0, 1, 0}, {-sy, 0, cy}};
    const float rx[3][3] = {{1, 0, 0}, {0, cp, -sp}, {0, sp, cp}};
    const float rz[3][3] = {{cr, -sr, 0}, {sr, cr, 0}, {0, 0, 1}};
    float a[3][3], m[3][3];
    for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j) { a[i][j] = 0; for (int k = 0; k < 3; ++k) a[i][j] += ry[i][k] * rx[k][j]; }
    for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j) { m[i][j] = 0; for (int k = 0; k < 3; ++k) m[i][j] += a[i][k] * rz[k][j]; }
    for (int c = 0; c < 3; ++c) for (int rr = 0; rr < 3; ++rr) r[3 * c + rr] = m[rr][c];   // Mat34 column layout
}

// Old window shrunk about its middle by `margin`.
inline TitleWindow title_inner(const TitleWindow& w, float margin) {
    const float mx = 0.5f * (w.x0 + w.x1), my = 0.5f * (w.y0 + w.y1), hx = 0.5f * (w.x1 - w.x0) * margin, hy = 0.5f * (w.y1 - w.y0) * margin;
    return {mx - hx, mx + hx, my - hy, my + hy};
}

// True when every corner ray of the new window (rotation r, focal multiplier zoom) points inside `inner`.
inline bool title_corners_inside(const float r[9], float zoom, const TitleWindow& w, const TitleWindow& inner) {
    const float us[2] = {w.x0 / zoom, w.x1 / zoom}, vs[2] = {w.y0 / zoom, w.y1 / zoom};
    for (float u : us) for (float v : vs) {
        const float d[3] = {r[0] * u + r[3] * v + r[6], r[1] * u + r[4] * v + r[7], r[2] * u + r[5] * v + r[8]};
        if (!(d[2] > 1e-4f)) return false;
        const float tx = d[0] / d[2], ty = d[1] / d[2];
        if (tx < inner.x0 || tx > inner.x1 || ty < inner.y0 || ty > inner.y1) return false;
    }
    return true;
}

// Whether the pose's frustum lies inside the old one (eye inside the inner cone, corner rays inside): the safety rule.
inline bool title_pose_contained(const TitlePose& p, const TitleWindow& w, float margin) {
    const TitleWindow in = title_inner(w, margin);
    if (p.eye[0] != 0.0f || p.eye[1] != 0.0f || p.eye[2] != 0.0f) {
        if (!(p.eye[2] > 0.0f)) return false;
        const float tx = p.eye[0] / p.eye[2], ty = p.eye[1] / p.eye[2];
        if (tx < in.x0 || tx > in.x1 || ty < in.y0 || ty > in.y1) return false;
    }
    float r[9]; title_rotation(p, r);
    return title_corners_inside(r, p.zoom, w, in);
}

// The pose at `shot_time` seconds into the current shot, scaled by `amount` (0..1: ease and shot ramp), for scene depth
// `depth` (world units in front of the camera). Always contained (title_pose_contained) for amount in [0, 1].
inline TitlePose title_drift_pose(double shot_time, float amount, float depth, const TitleWindow& w,
                                  const TitleCameraTuning& k = TitleCameraTuning()) {
    TitlePose p;
    if (!(amount > 0.0f) || !(depth > 0.0f)) return p;
    amount = std::min(amount, 1.0f);
    const double t = shot_time;
    constexpr double tau = 6.283185307179586;
    auto wave = [&](double period, double phase) { return static_cast<float>(std::sin(tau * t / period + phase)); };
    // the safety margin grows with the amount, so the focal scale leaves 1 continuously (no step at the start or end)
    const TitleWindow in = title_inner(w, 1.0f - (1.0f - k.margin) * amount);
    // push-in: never negative, so the eye never backs out of the old cone
    const float ez = amount * depth * (k.dolly + k.dolly_swing * wave(13.7, -1.5707963) * 0.5f + k.dolly_swing * 0.5f);
    const float sx = wave(10.3, 0.0), sy = wave(16.9, 0.7);
    p.eye[2] = ez;
    p.eye[0] = ez * k.lateral * (sx >= 0.0f ? in.x1 : -in.x0) * sx;
    p.eye[1] = ez * k.vertical * (sy >= 0.0f ? in.y1 : -in.y0) * sy;
    // parallax: look back towards the middle of the scene, plus a faint free sway
    const float focus = std::max(depth - ez, 1e-3f);
    constexpr float deg = 0.017453292f;
    p.yaw = std::atan2(-p.eye[0], focus) + amount * k.sway_yaw_deg * deg * wave(9.1, 1.1);
    p.pitch = std::atan2(p.eye[1], focus) + amount * k.sway_pitch_deg * deg * wave(12.3, 2.3);
    p.roll = amount * k.sway_roll_deg * deg * wave(15.1, 0.4);
    // focal scale: the least that keeps the rotated corners inside (bisection; monotone for these small angles)
    float r[9]; title_rotation(p, r);
    if (!title_corners_inside(r, 1.0f, w, in)) {
        float lo = 1.0f, hi = k.max_zoom;
        if (!title_corners_inside(r, hi, w, in)) { p = TitlePose(); return p; }   // cannot be made safe: no drift
        for (int i = 0; i < 24; ++i) { const float mid = 0.5f * (lo + hi); (title_corners_inside(r, mid, w, in) ? hi : lo) = mid; }
        p.zoom = hi;
    }
    return p;
}

class TitleCamera {
public:
    TitleCameraTuning tuning;

    void set_enabled(bool on) { enabled_ = on; }           // the setting
    void set_target(bool on) { target_ = on; }             // the host: title shown over the attract sequence
    bool enabled() const { return enabled_; }
    // Applied weight 0..1 after the last advance().
    float weight() const { return title_smoothstep(w_); }
    // Still has an effect or is easing: the picture changes from refresh to refresh even on the same capture.
    bool moving() const { return w_ > 0.0f || (enabled_ && target_); }
    bool last_was_cut() const { return last_cut_; }
    const TitlePose& last_pose() const { return pose_; }
    uint32_t cuts() const { return cuts_; }
    // Diagnostics: camera step (world units) and turn (degrees) since the previous frame, the scene depth used.
    float last_step() const { return last_step_; }
    float last_turn() const { return last_turn_; }
    float depth() const { return depth_; }

    // Advance the ease to host time `now` (seconds, monotonic). Returns the weight.
    float advance(double now) {
        const bool on = enabled_ && target_;
        if (have_time_) {
            const float dt = static_cast<float>(std::clamp(now - last_now_, 0.0, 0.25));
            w_ = on ? std::min(1.0f, w_ + dt / tuning.ease_in_s) : std::max(0.0f, w_ - dt / tuning.ease_out_s);
        } else if (!on) w_ = 0.0f;
        last_now_ = now; have_time_ = true;
        return weight();
    }

    // Rewrites the camera-space data of `f` for host time `now`. game_w: width of the presented window in arcade pixels
    // (512 at 4:3, wider with widescreen); band: the widescreen side fill shows rows down to the bottom of the screen.
    // driver_cut: the driver did not interpolate across this frame or reset history. No effect at weight 0.
    void apply(gdl::scene::SceneFrame& f, double now, bool driver_cut, float game_w = 512.0f, bool band = false) {
        const double gap = have_time_ ? now - last_now_ : 1e9;
        advance(now);
        last_cut_ = false;
        const float w = weight();
        gdl::scene::ViewState& v = f.view;
        // no 3D view (2D screens and movies carry a zero camera), or a new shot with nothing drawn yet: leave the frame alone.
        // A frame of a running shot without objects keeps the drift (and its depth), so the picture cannot snap.
        float norm = 0; for (int k = 0; k < 9; ++k) norm += v.cam_matrix[k] * v.cam_matrix[k];
        if (w <= 0.0f || !(v.xscale > 0.0f) || !(v.yscale > 0.0f) || std::fabs(norm - 3.0f) > 0.05f || (f.objects.empty() && !have_cam_)) {
            have_cam_ = false; pose_ = TitlePose(); return;
        }
        // ---- cut: a discontinuity of the attract camera restarts the drift
        const TitleWindow win = window(v, game_w, band);
        const float depth_now = scene_depth(f, win);
        bool cut = driver_cut || !have_cam_ || gap > tuning.cut_gap_s || gap < 0.0;   // a stall or a clock reset restarts it
        if (!cut) {
            const float dx = v.cam_matrix[9] - last_cam_[9], dy = v.cam_matrix[10] - last_cam_[10], dz = v.cam_matrix[11] - last_cam_[11];
            const float step = std::sqrt(dx * dx + dy * dy + dz * dz);
            float tr = 0; for (int c = 0; c < 3; ++c) for (int r = 0; r < 3; ++r) tr += v.cam_matrix[3 * c + r] * last_cam_[3 * c + r];
            const float turn = std::acos(std::clamp(0.5f * (tr - 1.0f), -1.0f, 1.0f)) * 57.29578f;
            last_step_ = step; last_turn_ = turn;
            if (turn > tuning.cut_turn_deg || step > tuning.cut_step * std::max(depth_, 1.0f)) cut = true;
        }
        if (cut) {
            if (have_cam_) ++cuts_;
            last_cut_ = have_cam_;
            shot_start_ = now; depth_ = depth_now > 0.0f ? depth_now : 40.0f * (v.near_z > 0.0f ? v.near_z : 1.0f);
        } else if (depth_now > 0.0f) {
            // follow the scene depth slowly (a second), so the amplitude does not jitter with objects
            const float a = static_cast<float>(1.0 - std::exp(-std::max(0.0, now - prev_apply_) / 1.0));
            depth_ += (depth_now - depth_) * a;
        }
        prev_apply_ = now;
        last_cam_ = v.cam_matrix; have_cam_ = true;
        const float amount = w * title_smoothstep(static_cast<float>((now - shot_start_) / tuning.shot_ramp_s));
        pose_ = title_drift_pose(now - shot_start_, amount, depth_, win, tuning);
        transform(f, pose_);
    }

    // Applies a pose to a frame (also used by the tests).
    static void transform(gdl::scene::SceneFrame& f, const TitlePose& p) {
        using gdl::scene::Mat34;
        float r[9]; title_rotation(p, r);
        Mat34 cn{};                                    // new camera -> old camera
        for (int k = 0; k < 9; ++k) cn[k] = r[k];
        for (int k = 0; k < 3; ++k) cn[9 + k] = p.eye[k];
        transform(f, cn, p.zoom);
    }
    // The same with the new camera given directly: cn maps new-camera space to old-camera space (columns, translation
    // = new eye); split screen poses each player's camera so.
    static void transform(gdl::scene::SceneFrame& f, const gdl::scene::Mat34& cn, float zoom) {
        using gdl::scene::Mat34;
        struct { float zoom; } p{zoom};
        const Mat34 d = gdl::scene::mat_rigid_inverse(cn);   // old camera -> new camera
        gdl::scene::ViewState& v = f.view;
        v.view_matrix = gdl::scene::mat_concat(d, v.view_matrix);
        v.cam_matrix = gdl::scene::mat_concat(v.cam_matrix, cn);
        if (p.zoom != 1.0f) {
            v.xscale *= p.zoom; v.yscale *= p.zoom;
            if (v.tan_h > 0.0f) { const float a0 = std::atan(v.tan_h); v.tan_h /= p.zoom; v.cos_h = std::cos(std::atan(v.tan_h)); if (a0 > 0) v.hfov *= std::atan(v.tan_h) / a0; }
            if (v.tan_v > 0.0f) { const float a0 = std::atan(v.tan_v); v.tan_v /= p.zoom; v.cos_v = std::cos(std::atan(v.tan_v)); if (a0 > 0) v.vfov *= std::atan(v.tan_v) / a0; }
        }
        for (auto& o : f.objects) { o.model_view = gdl::scene::mat_concat(d, o.model_view); o.mv_raw = gdl::scene::mat_concat(d, o.mv_raw); }
        for (auto& e : f.alpha_entries) e.matrix = gdl::scene::mat_concat(d, e.matrix);
        for (auto& s : f.sprites) { float q[3]; gdl::scene::mat_xform(d, s.view_pos, q); for (int k = 0; k < 3; ++k) s.view_pos[k] = q[k]; }
        for (auto& l : f.lights) {
            float q[3]; gdl::scene::mat_xform(d, l.pos_local, q);
            for (int k = 0; k < 3; ++k) l.pos_local[k] = q[k];
            for (int k = 0; k < 3; ++k) q[k] = d[k] * l.dir_local[0] + d[3 + k] * l.dir_local[1] + d[6 + k] * l.dir_local[2];
            for (int k = 0; k < 3; ++k) l.dir_local[k] = q[k];
        }
    }

    // Presented window of the frame in tangent space (as the renderer's projection and window rectangle).
    static TitleWindow window(const gdl::scene::ViewState& v, float game_w, bool band) {
        const float wide_dx = std::max(0.0f, 0.5f * (game_w - 512.0f));
        const float xc = v.xcenter + wide_dx;
        const float x0 = std::max(0.0f, v.clip_xmin), x1 = std::min(512.0f, v.clip_xmax) + 2.0f * wide_dx;
        const float y0 = (band && wide_dx > 0.0f) ? 0.0f : std::max(0.0f, v.clip_ymin), y1 = std::min(384.0f, v.clip_ymax);
        TitleWindow w{(x0 - xc) / v.xscale, (x1 - xc) / v.xscale, (y0 - v.ycenter) / v.yscale, (y1 - v.ycenter) / v.yscale};
        if (!(w.x1 > w.x0) || !(w.y1 > w.y0)) w = TitleWindow{-0.5f * game_w / v.xscale, 0.5f * game_w / v.xscale, -192.0f / v.yscale, 192.0f / v.yscale};
        return w;
    }

    void reset() { have_cam_ = false; have_time_ = false; w_ = 0.0f; pose_ = TitlePose(); }

private:
    // Median depth of the objects whose centre is in view (the drift's length scale). Objects only a wide cull kept lie
    // outside the window, so the value does not depend on the cull margin.
    float scene_depth(const gdl::scene::SceneFrame& f, const TitleWindow& w) {
        const float nz = f.view.near_z > 0.0f ? f.view.near_z : 1.0f;
        depths_.clear();
        for (const auto& o : f.objects) {
            const float z = o.model_view[11];
            if (!(z > nz)) continue;
            const float tx = o.model_view[9] / z, ty = o.model_view[10] / z;
            if (tx >= w.x0 && tx <= w.x1 && ty >= w.y0 && ty <= w.y1) depths_.push_back(z);
        }
        if (depths_.empty()) return -1.0f;      // nothing in view: the caller keeps its depth
        float d = 0.0f;
        {
            auto mid = depths_.begin() + static_cast<std::ptrdiff_t>(depths_.size() / 2);
            std::nth_element(depths_.begin(), mid, depths_.end());
            d = *mid;
        }
        return std::clamp(d, 8.0f * nz, 400.0f * nz);
    }
    bool enabled_ = true, target_ = false;
    float w_ = 0.0f;                 // linear ease 0..1
    bool have_time_ = false, have_cam_ = false, last_cut_ = false;
    double last_now_ = 0, shot_start_ = 0, prev_apply_ = 0;
    float depth_ = 0.0f;
    gdl::scene::Mat34 last_cam_{};
    TitlePose pose_;
    uint32_t cuts_ = 0;
    float last_step_ = 0, last_turn_ = 0;
    std::vector<float> depths_;
};

} // namespace gdl::scene_render
