// SPDX-License-Identifier: BSD-3-Clause
#pragma once
// Player camera (settings camera_smoothing, camera_stick): a host-side rig on top of the game's own gameplay camera.
//
//  * Smoothing: the displayed camera follows the game's camera through a critically damped spring (no overshoot), so
//    starts, stops and the 30 Hz steps of the arcade camera ease instead of snapping. The distance along the view axis
//    (the game pulling back when players spread out) follows more slowly than the pan. Turns pivot about the
//    game's focus point. The lag is softly limited to a small share of the picture, and a camera cut snaps.
//  * Right stick: forward / back dollies the camera closer / further along the view axis while keeping the game's
//    default FOV unchanged (the level stays where the stick left it); left / right slides the view sideways and returns
//    to the centre when the stick is released. The slide is a lens shift (the projection centre moves, as for a split
//    pane), not a camera move: the camera can never enter a wall beside it, the perspective and the screen directions of
//    the controls stay the game's.
//  * Field of view (setting camera_fov): scales the displayed FOV independently (default 1.0 = game's own FOV).
//
// Presentation only, as the title camera (title_camera.h): the pose is applied to the displayed frame with
// TitleCamera::transform; the guest, its input, its enemy spawning, its culling and what every other PC of an online
// party sees are never touched. One state per player: split screen and online give every player their own; the standard
// game's one shared camera is moved by one player (camera_rig_signal.h g_shared_player).
//
// A zoomed-out or panned view shows more than the game culled for: cull_need() is the factor the port-side cull has to
// widen the view by (scene_source.cpp). Header only; deterministic given the times and sticks passed in
// (tests: player_camera_tests.cpp).

#include "scene_capture.h"
#include "scene_interp.h"

#include <algorithm>
#include <cmath>

namespace gdl::scene_render {

struct CameraRigTuning {
    // ---- stick
    float deadzone = 0.20f, outer = 0.94f;      // radial dead zone and full deflection
    float cross = 0.40f;                         // the weaker axis gives way by this share of the stronger (no zoom while panning)
    float zoom_in = 1.60f, zoom_out = 0.40f;     // focal multiplier limits
    float stick_ease_s = 0.075f;                 // the stick itself is eased (no jerk when it is pushed or let go; a short glide out)
    float zoom_rate = 0.90f;                     // octaves per second at full deflection
    float zoom_soft = 0.16f;                     // octaves before a limit over which the rate fades (the zoom lands on its limits)
    float zoom_omega = 9.0f;                     // spring of the shown zoom towards the chosen one (1/s)
    float zoom_detent = 0.035f, detent_rate = 0.12f;   // |log2 zoom| below which a released stick settles on 1x; its speed
    float pan_max = 0.46f;                       // sideways travel as a share of half the visible width
    float pan_omega_out = 9.0f, pan_omega_back = 4.6f; // spring of the pan while pushed / while returning (1/s)
    float ease_in_s = 0.45f, ease_out_s = 0.30f; // the rig fades with gameplay (level play <-> movies, boss camera, menus)
    // ---- smoothing, per level (index 1 subtle, 2 smooth)
    float follow_omega[3] = {0.0f, 17.0f, 9.5f};     // sideways / vertical follow (lag at constant speed = 2 / omega seconds)
    float dolly_omega[3] = {0.0f, 7.5f, 4.5f};       // along the view axis
    float turn_omega[3] = {0.0f, 14.0f, 8.0f};       // rotation (first order)
    float lag_limit[3] = {0.0f, 0.045f, 0.07f};       // lateral lag as a share of half the visible width (soft limit)
    float dolly_limit[3] = {0.0f, 0.06f, 0.10f};     // lag along the view axis as a share of the distance to the players
    // ---- cuts
    float cut_turn_deg = 9.0f, cut_step = 0.30f;     // per displayed frame: turn, or step as a share of the distance
    float cut_gap_s = 0.25f;
    float landing_s = 0.55f; // settle camera 2 into the live follow view
};

struct RigPose {
    gdl::scene::Mat34 cn{{1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0}};   // rig camera -> game camera (TitleCamera::transform)
    float zoom = 1.0f;        // focal multiplier from the FOV slider only (1.0 = default game FOV; right-stick zoom dollies cn instead)
    float dolly_zoom = 1.0f;  // current right-stick dolly zoom factor (1.0 = default distance, >1 closer, <1 further)
    float shift = 0.0f;       // lens shift to the right, as a share of half the visible width (the caller moves xcenter left by it)
    bool identity = true;
};

class PlayerCameraRig {
public:
    CameraRigTuning tuning;

    void set_smoothing(int level) { smoothing_ = std::clamp(level, 0, 2); }
    void set_stick_enabled(bool on) { stick_enabled_ = on; }
    void set_fov_scale(float scale) {
        fov_scale_ = (std::isfinite(scale) && scale > 0.0f) ? std::clamp(scale, 0.70f, 1.30f) : 1.0f;
    }
    float fov_scale() const { return fov_scale_; }

    // Once per displayed frame, before any pose(): host time in seconds (monotonic), the players' right sticks (raw,
    // x right, y down). cut: the driver reset its history (a level change, a gap).
    void begin_frame(double now, const float sx[4], const float sy[4], bool cut, bool in_level = true) {
        // Keep each hero's chosen distance across loads, but no pan, follow
        // velocity or half-finished zoom from the previous level. A direct
        // spawn (no fly-in) starts at full weight in every pane.
        if (in_level != in_level_) {
            for (auto& p : pl_) {
                const float chosen = p.zt;
                p = Player{};
                p.zs = p.zt = chosen;
                p.opening = in_level;
            }
            shared_ = -1;
            in_level_ = in_level;
        }
        const double gap = have_time_ ? now - last_now_ : 1e9;
        const bool continuous = gap >= 0 && gap <= tuning.cut_gap_s;
        dt_ = static_cast<float>(std::clamp(gap, 0.0, 0.1));
        snap_ = cut || !continuous;
        last_now_ = now; have_time_ = true;
        moved_ = false; need_ = 1.0f;
        last_shared_ = shared_; shared_ = -1;
        for (int k = 0; k < 4; ++k) {
            Player& p = pl_[k];
            if (!continuous || !p.posed) p.landing = 0;
            p.prev = p.cur; p.cur = RigPose(); p.posed = false;
            float x = 0.0f, y = 0.0f;
            if (stick_enabled_ && p.gameplay) shape(sx[k], sy[k], x, y);
            if(!p.gameplay)p.have=false;
            if (!stick_enabled_) { p.zt = 0.0f; p.pt = 0.0f; }
            if (!stick_enabled_ || snap_ || !p.gameplay) p.fx=p.fy=0.0f;
            {   // ease the stick: a first-order lag, so every response below starts and ends without a jerk
                const float a = 1.0f - std::exp(-dt_ / tuning.stick_ease_s);
                p.fx += (x - p.fx) * a; p.fy += (y - p.fy) * a;
                if (x == 0.0f && std::fabs(p.fx) < 2e-3f) p.fx = 0.0f;
                if (y == 0.0f && std::fabs(p.fy) < 2e-3f) p.fy = 0.0f;
                x = p.fx; y = p.fy;
            }
            p.gameplay = false;                         // set again by this frame's pose()
            // zoom: the stick is a rate; the chosen level stays
            const float lo = std::log2(tuning.zoom_out), hi = std::log2(tuning.zoom_in);
            if (y != 0.0f) {
                // the rate fades over the last stretch before the limit it is heading for
                const float room = y < 0.0f ? hi - p.zt : p.zt - lo;
                const float fade = std::clamp(room / tuning.zoom_soft, 0.0f, 1.0f);
                p.zt = std::clamp(p.zt - y * tuning.zoom_rate * (0.12f + 0.88f * fade * (2.0f - fade)) * dt_, lo, hi);
            }
            else if (std::fabs(p.zt) < tuning.zoom_detent) {        // next to 1x: settle on it
                const float step = tuning.detent_rate * dt_;
                p.zt = p.zt > 0.0f ? std::max(0.0f, p.zt - step) : std::min(0.0f, p.zt + step);
            }
            spring(p.zs, p.zv, p.zt, tuning.zoom_omega, dt_);
            // pan: the stick is a position; it comes back on its own
            if (stick_enabled_) p.pt = x;
            const bool out = std::fabs(p.pt) > std::fabs(p.ps) && p.pt * p.ps >= 0.0f;
            spring(p.ps, p.pv, p.pt, out ? tuning.pan_omega_out : tuning.pan_omega_back, dt_);
            if (std::fabs(p.ps) < 1e-5f && std::fabs(p.pv) < 1e-5f && p.pt == 0.0f) p.ps = p.pv = 0.0f;
            if (std::fabs(p.zs - p.zt) < 1e-5f && std::fabs(p.zv) < 1e-5f) { p.zs = p.zt; p.zv = 0.0f; }
            if (x != 0.0f || y != 0.0f || p.zv != 0.0f || p.pv != 0.0f || p.ps != 0.0f) p.busy = true; else p.busy = false;
        }
    }

    // When a human joins or leaves, the same shared camera can pass to another
    // controller. Carry its motion across and ease towards the new player's zoom.
    // A previous split frame has no shared owner, so panes retain their own rigs.
    const RigPose& pose_shared(int k, const gdl::scene::Mat34& cam, float depth, float half_width, bool gameplay, bool smooth_ok,
                               float landing_depth = 0) {
        k = std::clamp(k, 0, 3);
        if (gameplay && !snap_ && last_shared_ >= 0 && last_shared_ != k && !pl_[k].posed) {
            Player& next = pl_[k];
            const float chosen = next.zt;
            next = pl_[last_shared_];
            next.zt = chosen;
            next.fx = next.fy = next.pt = next.zv = next.pv = 0;
            next.busy = true;
        }
        if (gameplay) shared_ = k;
        return pose(k, cam, depth, half_width, gameplay, smooth_ok, landing_depth);
    }

    // The rig pose of player k for this displayed frame. game_cam: that player's game camera (camera -> world);
    // depth: distance from the camera to what it looks at (<= 0: unknown, no lag limit); half_width: tangent
    // of half the visible width; gameplay: level play with the gameplay camera (the rig fades out otherwise);
    // smooth_ok: the picture is interpolated (smoothing a camera that steps with the captures would judder).
    const RigPose& pose(int k, const gdl::scene::Mat34& game_cam, float depth, float half_width, bool gameplay, bool smooth_ok = true,
                        float landing_depth = 0) {
        using namespace gdl::scene;
        Player& p = pl_[std::clamp(k, 0, 3)];
        if (p.posed) return p.cur;
        p.posed = true; p.gameplay = gameplay;
        const bool arriving = landing_depth > 0 && std::isfinite(landing_depth) && depth > 0 && std::isfinite(depth);
        if (arriving || (gameplay && p.opening)) p.w = 1;
        else p.w = gameplay ? std::min(1.0f, p.w + dt_ / tuning.ease_in_s) : std::max(0.0f, p.w - dt_ / tuning.ease_out_s);
        p.opening = false;
        const float w = p.w * p.w * (3.0f - 2.0f * p.w);
        float norm = 0; for (int i = 0; i < 9; ++i) norm += game_cam[i] * game_cam[i];
        const bool valid = std::fabs(norm - 3.0f) < 0.05f;
        RigPose r;
        // ---- smoothing
        const int level = gameplay && smooth_ok && valid ? smoothing_ : 0;
        if (level > 0) {
            const bool sized = depth > 0.0f && half_width > 0.0f && std::isfinite(depth) && std::isfinite(half_width);
            if (!sized) depth = 0;
            const float lat = sized ? tuning.lag_limit[level] * depth * half_width : 0.0f, dol = sized ? tuning.dolly_limit[level] * depth : 0.0f;
            bool snap = snap_ || !p.have || (p.depth > 0) != sized;
            if (!snap) {
                const float dx = game_cam[9] - p.last[9], dy = game_cam[10] - p.last[10], dz = game_cam[11] - p.last[11];
                float tr = 0; for (int i = 0; i < 9; ++i) tr += game_cam[i] * p.last[i];
                const float turn = std::acos(std::clamp(0.5f * (tr - 1.0f), -1.0f, 1.0f)) * 57.29578f;
                if (turn > tuning.cut_turn_deg || (depth > 0.0f && std::sqrt(dx * dx + dy * dy + dz * dz) > tuning.cut_step * depth)) snap = true;
            }
            if (snap) {
                for (int i = 0; i < 3; ++i) p.lag[i] = p.vel[i] = 0;
                p.dolly = p.dolly_v = 0;
                for (int i = 0; i < 9; ++i) p.rot[i] = game_cam[i];
            } else {
                // Separate the eye's travel around the focus from translation of
                // the focus itself. A pure orbit should drive neither spring.
                float travel[3], forward[3], step = 0, norm2 = 0;
                for (int i = 0; i < 3; ++i) {
                    forward[i] = 0.5f * (game_cam[6+i] + p.last[6+i]);
                    travel[i] = game_cam[9+i] - p.last[9+i] + 0.5f * (depth+p.depth) * (game_cam[6+i]-p.last[6+i]);
                    step += travel[i] * forward[i];
                    norm2 += forward[i] * forward[i];
                }
                step /= std::max(norm2, 1e-6f);
                float d2 = 0;
                for (int i = 0; i < 3; ++i) {
                    travel[i] -= step * forward[i];
                    const float d = p.lag[i] - travel[i];
                    d2 += d*d;
                }
                const float dz = p.dolly - step;
                const float kf = lat > 0 ? std::min(8.f, 1.f + d2/(lat*lat)) : 1.f;
                const float kd = dol > 0 ? std::min(8.f, 1.f + dz*dz/(dol*dol)) : 1.f;
                for (int i = 0; i < 3; ++i)
                    follow_step(p.lag[i], p.vel[i], travel[i], tuning.follow_omega[level]*kf, dt_);
                follow_step(p.dolly, p.dolly_v, step, tuning.dolly_omega[level]*kd, dt_);
                // Integrate the turn over the interval between the two samples.
                const float u = tuning.turn_omega[level] * dt_;
                const float a = -std::expm1(-u), b = u > 1e-5f ? 1.f - a/u : 0.5f*u;
                float rd = 0;
                for (int i = 0; i < 9; ++i) {
                    p.rot[i] += (p.last[i] - p.rot[i])*a + (game_cam[i] - p.last[i])*b;
                    rd = std::max(rd, std::fabs(game_cam[i] - p.rot[i]));
                }
                if (rd < 1e-6f) for (int i = 0; i < 9; ++i) p.rot[i] = game_cam[i];
                else orthonormalise(p.rot);
            }
            p.last = game_cam; p.depth = depth; p.have = true;
            // Work in offsets so small motions stay precise far from the map origin.
            Mat34 s{}, axes = game_cam;
            axes[9] = axes[10] = axes[11] = 0;
            for (int i = 0; i < 9; ++i) s[i] = p.rot[i];
            for (int i = 0; i < 3; ++i) s[9 + i] = p.lag[i];
            r.cn = mat_concat(mat_rigid_inverse(axes), s);
            r.cn[11] = p.dolly;
            if (sized) {
                const float l2 = 2.0f * lat, z2 = 2.0f * dol;
                r.cn[9] = l2 * std::tanh(r.cn[9] / l2); r.cn[10] = l2 * std::tanh(r.cn[10] / l2);
                r.cn[11] = z2 * std::tanh(r.cn[11] / z2);
            }
            for (int i = 9; i < 12; ++i) r.cn[i] *= w;
            // Limit how far a softened turn can move the eye, then pivot the
            // eye around the focus at the eased distance, keeping it centred.
            const float angle = std::hypot(r.cn[6], r.cn[7]);
            const float cap = sized ? lat/depth : 0.0f;
            const float mix = w * (cap > 0 && angle > 1e-6f ? std::tanh(angle/cap)*cap/angle : 1.f);
            for (int i = 0; i < 9; ++i) {
                const float identity = (i%4 == 0) ? 1.f : 0.f;
                r.cn[i] = identity + mix * (r.cn[i] - identity);
            }
            orthonormalise(r.cn.data());
            const float radius = sized ? depth - r.cn[11] : 0.f;
            r.cn[9] -= radius*r.cn[6];
            r.cn[10] -= radius*r.cn[7];
            r.cn[11] += radius*(1.f-r.cn[8]);
            need_ = std::max(need_, 1.0f + 4.0f * tuning.lag_limit[level]);
        } else p.have = false;
        // ---- stick: physical dolly along the view axis (constant FOV), slide along the camera's right axis
        float dolly_scale = std::exp2(w * p.zs);
        if (arriving) {
            // CameraTitleHold drives camera 2 to camera 0's eye and target.
            // Join the wide shot (unit slope) to the chosen distance (zero
            // slope) with a cubic Hermite curve. Even at 0.4x the final
            // distance stays inside the approach, so there is no second pullback.
            const float end = landing_depth / dolly_scale;
            const float span = std::max(landing_depth, 2.f * (end - landing_depth));
            const float t = std::clamp((depth - landing_depth) / span, 0.f, 1.f);
            const float distance = end + (landing_depth + span - end)*t*t*(3 - 2*t) + span*t*t*(t - 1);
            if (depth >= landing_depth + span) dolly_scale = 1;
            // Hold the endpoint if the title camera overshoots its target.
            else dolly_scale = depth / distance;
        }
        r.dolly_zoom = dolly_scale;
        if (std::fabs(dolly_scale - 1.0f) > 1e-6f) {
            const float ref_depth = (depth > 0.0f && std::isfinite(depth)) ? depth : 100.0f;
            const float dolly_step = ref_depth * (1.0f - 1.0f / dolly_scale);
            r.cn[9]  += r.cn[6] * dolly_step;
            r.cn[10] += r.cn[7] * dolly_step;
            r.cn[11] += r.cn[8] * dolly_step;
        }
        // ---- FOV slider: independent focal multiplier (1.0 = exact game default FOV)
        const float fov_mult = 1.0f + w * (fov_scale_ - 1.0f);
        r.zoom = 1.0f / std::max(0.5f, fov_mult);
        r.shift = w * p.ps * tuning.pan_max;
        // The camera index change resets renderer history even when the two
        // shots are neighbours. Keep the actual displayed eye (including the
        // saved dolly) and orientation across this one expected cut.
        if (arriving && valid) {
            p.eye = mat_concat(game_cam, r.cn);
            p.landing = tuning.landing_s;
        } else if (p.landing > 0) {
            const float left = p.landing;
            p.landing = 0;
            if (gameplay && valid && depth > 0 && std::isfinite(depth) &&
                (!snap_ || left == tuning.landing_s) && left > dt_) {
                const Mat34 from = mat_concat(mat_rigid_inverse(game_cam), p.eye);
                float step = 0;
                for (int i = 9; i < 12; ++i) step += (from[i]-r.cn[i])*(from[i]-r.cn[i]);
                const float limit = tuning.cut_step * depth / dolly_scale;
                if (step <= limit*limit && mat_rotation_angle_deg(from, r.cn) <= tuning.cut_turn_deg*2) {
                    p.landing = left - dt_;
                    // Consume a fraction of the remaining smoothstep each
                    // frame so early follow corrections also ease into view.
                    auto remaining = [](float t) { return t*t*(3.f-2.f*t); };
                    const float mix = 1.f - remaining(p.landing/tuning.landing_s)/remaining(left/tuning.landing_s);
                    r.cn = mat_interpolate(from, r.cn, mix);
                    p.eye = mat_concat(game_cam, r.cn);
                    need_ = std::max(need_, 1.5f / dolly_scale * std::max(1.f, fov_mult));
                }
            }
        }
        {   // what the cull must keep: the widest this view can get before the next captures arrive
            const float pan = std::max(std::fabs(p.ps), std::fabs(p.pt)) * tuning.pan_max * w;
            const float dolly_min = std::min(1.0f, std::exp2(w * std::min(p.zs, p.zt) - 0.06f * (p.zt < p.zs ? 1.0f : 0.0f)));
            const float fov_need = std::max(1.0f, fov_mult);
            if (pan > 0.0f || dolly_min < 1.0f || fov_need > 1.0f) need_ = std::max(need_, ((1.0f + pan) * fov_need) / dolly_min);
        }
        static const Mat34 kIdentity{{1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0}};
        float diff = std::max(std::fabs(r.zoom - 1.0f), std::fabs(r.shift)), change = std::max(std::fabs(r.zoom - p.prev.zoom), std::fabs(r.shift - p.prev.shift));
        for (int i = 0; i < 12; ++i) { diff = std::max(diff, std::fabs(r.cn[i] - kIdentity[i])); change = std::max(change, std::fabs(r.cn[i] - p.prev.cn[i])); }
        r.identity = diff < 1e-6f;
        if (r.identity) r = RigPose();
        if (change > 1e-6f || p.busy || (p.w > 0.0f && p.w < 1.0f && !r.identity)) moved_ = true;
        p.cur = r;
        return p.cur;
    }
    // Player k's pose of the previous displayed frame (motion vectors of a split pane).
    const RigPose& previous(int k) const { return pl_[std::clamp(k, 0, 3)].prev; }

    // The picture changed since the previous displayed frame, or will at the next (a spring still settling).
    bool moving() const { return moved_; }
    // Factor by which the port-side cull has to widen the view for this frame's poses (1: the game's own cull is enough).
    float cull_need() const { return need_; }
    float zoom(int k) const { return std::exp2(pl_[k & 3].zs); }      // diagnostics
    float target_zoom(int k) const { return std::exp2(pl_[k & 3].zt); }
    float pan(int k) const { return pl_[k & 3].ps; }
    // Seed player k's chosen zoom (e.g. from the hero's save file) without touching gameplay ease or pan.
    void set_zoom(int k, float zoom) {
        Player& p = pl_[k & 3];
        const float z = (std::isfinite(zoom) && zoom > 0.0f) ? zoom : 1.0f;
        const float lo = std::log2(tuning.zoom_out), hi = std::log2(tuning.zoom_in);
        p.zt = p.zs = std::clamp(std::log2(z), lo, hi);
        p.zv = 0.0f;
    }
    // Tests and tools: put player k's stick state where a held stick would have left it.
    void force(int k, float zoom, float pan) { Player& p = pl_[k & 3]; p.zt = p.zs = std::log2(zoom); p.zv = 0; p.pt = p.ps = pan; p.pv = 0; p.w = 1.0f; p.gameplay = true; }
    void reset() { *this = PlayerCameraRig(); }

    // Radial dead zone, rescaled; the weaker axis gives way to the stronger; a gentle curve near the centre.
    void shape(float sx, float sy, float& x, float& y) const {
        x = y = 0.0f;
        const float m = std::sqrt(sx * sx + sy * sy);
        if (!(m > tuning.deadzone)) return;
        const float g = std::min(1.0f, (m - tuning.deadzone) / (tuning.outer - tuning.deadzone)) / m;
        float ax = sx * g, ay = sy * g;
        const float fx = std::fabs(ax), fy = std::fabs(ay);
        const float nx = std::max(0.0f, fx - tuning.cross * fy), ny = std::max(0.0f, fy - tuning.cross * fx);
        ax = std::copysign(nx, ax); ay = std::copysign(ny, ay);
        x = ax * (0.45f + 0.55f * std::fabs(ax)); y = ay * (0.45f + 0.55f * std::fabs(ay));
    }

    // Critically damped spring, exact for a constant target over dt (stable at any frame time).
    static void spring(float& x, float& v, float target, float omega, float dt) {
        if (!(dt > 0.0f) || !(omega > 0.0f)) return;
        const float d = x - target, t = (v + omega * d) * dt, e = std::exp(-omega * dt);
        v = (v - omega * t) * e;
        x = target + (d + t) * e;
    }

private:
    static void follow_step(float& lag, float& v, float step, float omega, float dt) {
        follow(lag, v, 0, step, omega, dt);
        lag -= step;
        if (step == 0 && std::fabs(lag) < 1e-5f && std::fabs(v) < 1e-4f) lag = v = 0;
    }
    // The interpolated camera travels between samples. Integrate the spring
    // against that ramp so its lag does not depend on the presentation rate.
    static void follow(float& x,float& v,float from,float to,float omega,float dt) {
        if(dt<=0.f || omega<=0.f)return;
        if(from==to){spring(x,v,to,omega,dt);return;}
        const double speed=(double(to)-from)/dt, w=omega;
        const double d=double(x)-from+2*speed/w, t=(v-speed+w*d)*dt;
        const double decay=std::exp(-w*dt);
        x=float(to-2*speed/w+(d+t)*decay);
        v=float(speed+(v-speed-w*t)*decay);
    }
    static void orthonormalise(float r[9]) {
        auto norm = [](float* a) { const float l = std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]); if (l > 0) { a[0] /= l; a[1] /= l; a[2] /= l; } };
        float *x = r, *y = r + 3, *z = r + 6;
        norm(z);
        float d = x[0] * z[0] + x[1] * z[1] + x[2] * z[2];
        for (int i = 0; i < 3; ++i) x[i] -= d * z[i];
        norm(x);
        const float d1 = y[0] * z[0] + y[1] * z[1] + y[2] * z[2], d2 = y[0] * x[0] + y[1] * x[1] + y[2] * x[2];
        for (int i = 0; i < 3; ++i) y[i] -= d1 * z[i] + d2 * x[i];
        norm(y);
    }
    struct Player {
        float zt = 0, zs = 0, zv = 0;      // log2 zoom: chosen, shown, speed
        float pt = 0, ps = 0, pv = 0;      // pan -1..1: wanted, shown, speed
        float fx = 0, fy = 0;              // the eased stick
        float w = 0;                       // gameplay ease 0..1 (linear)
        bool gameplay = false, posed = false, busy = false, have = false, opening = false;
        float lag[3] = {}, vel[3] = {}, rot[9] = {};
        float dolly = 0, dolly_v = 0, depth = 0;
        gdl::scene::Mat34 last{};
        gdl::scene::Mat34 eye{};
        float landing = 0;
        RigPose cur, prev;
    };
    Player pl_[4];
    int shared_ = -1, last_shared_ = -1;
    int smoothing_ = 1;
    float fov_scale_ = 1.0f;
    bool stick_enabled_ = true, have_time_ = false, snap_ = true, moved_ = false, in_level_ = false;
    double last_now_ = 0;
    float dt_ = 0, need_ = 1.0f;
};

// Distance from the drawn camera to what the game's camera looks at, along the view axis (<= 0: unknown).
inline float camera_focus_depth(const gdl::scene::SceneFrame& f) {
    const gdl::scene::Mat34& c = f.view.cam_matrix;
    float d = 0; for (int i = 0; i < 3; ++i) d += (f.camera.target[i] - c[9 + i]) * c[6 + i];
    const float nz = f.view.near_z > 0.0f ? f.view.near_z : 1.0f;
    return d > 4.0f * nz && std::isfinite(d) ? d : 0.0f;
}
// CameraTitleHold runs on camera 2 before switching to the follow camera.
inline bool camera_flying_in(const gdl::scene::SceneFrame& f) {
    const auto state = f.state.game_state & 0xFFFFu;
    return (state == 0x400Bu || state == 0x400Fu) && f.camera.index == 2 && f.camera.mode == 2;
}
// Level play seen through the game's gameplay camera (runtime/splitscreen.h: state 0x400F, camera 0 in mode 3).
inline bool camera_in_gameplay(const gdl::scene::SceneFrame& f) {
    return (f.state.game_state & 0xFFFFu) == 0x400Fu && f.camera.index == 0 && f.camera.mode == 3 && f.view.xscale > 0.0f;
}

} // namespace gdl::scene_render
