// SPDX-License-Identifier: BSD-3-Clause
// Source B live (runtime/gpu/scene_source.cpp). No Direct3D or Windows types.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>
namespace gdl::gpu {
// ---- Display clock of the scene source's interpolation (scene_source.cpp take() / frame()); plain arithmetic, testable.
//
// Maps host seconds to guest fields (vertical blanks) from the captures' (capture time, vbl count) pairs. Until 2026-12-17
// the clock was `fields = offset + seconds * 60.386` with the offset following the captures through an exponential average:
// the slope was the arcade's real-time rate, so whenever the game ran slower than real time (simulation-bound, measured at
// 80% speed on the four-player Ice replay) the offset lagged a ramp, the display ran 6-11 fields past the newest capture
// and the interpolator held every capture and then jumped (interpolated=0, starved 981 of 982 frames). This clock fits the
// rate too: a least-squares slope over the captures of the current continuous run, the offset anchored to the newest
// captures, so a game running at any steady speed is shown in smooth slow motion with no added lag at full speed.
class FieldClock {
public:
    explicit FieldClock(double nominal_hz) : nominal_(nominal_hz), rate_(nominal_hz) {}
    // A capture: host seconds, guest field count. A pause, a menu, a load, a reset of the guest clock or a stall (more
    // than 0.25 s between captures, or more than 12 fields from the prediction) starts a new run: the anchor jumps to the
    // capture and the rate keeps its last estimate until the new run has enough captures to measure it again.
    void add(double t, double v) {
        if (n_ > 0) {
            const double dt = t - last_t_, err = v - fields_at(t);
            if (dt <= 0.0 || dt > kRunGapSeconds || std::fabs(err) > kRunBreakFields) { n_ = 0; ++runs_; }
        } else ++runs_;
        if (n_ == kWindow) { std::move(ts_.begin() + 1, ts_.end(), ts_.begin()); std::move(vs_.begin() + 1, vs_.end(), vs_.begin()); --n_; }
        ts_[n_] = t; vs_[n_] = v; ++n_;
        last_t_ = t;
        // the rate: least-squares slope of the run (centred, so the host-time magnitude does not cost precision)
        if (n_ >= kMinFit && ts_[n_ - 1] - ts_[0] >= kMinSpanSeconds) {
            double tm = 0, vm = 0;
            for (int i = 0; i < n_; ++i) { tm += ts_[i]; vm += vs_[i]; }
            tm /= n_; vm /= n_;
            double stv = 0, stt = 0;
            for (int i = 0; i < n_; ++i) { const double dt = ts_[i] - tm; stt += dt * dt; stv += dt * (vs_[i] - vm); }
            if (stt > 0) rate_ = std::clamp(stv / stt, kMinRate * nominal_, kMaxRate * nominal_);
        }
        // the offset: mean residual of the newest captures against that rate (follows a speed change within a few captures)
        const int k = std::min(n_, kAnchor);
        double off = 0;
        for (int i = n_ - k; i < n_; ++i) off += vs_[i] - rate_ * (ts_[i] - t);
        anchor_t_ = t; anchor_v_ = off / k;
        valid_ = true;
    }
    void reset() { n_ = 0; valid_ = false; rate_ = nominal_; }
    bool valid() const { return valid_; }
    double rate() const { return rate_; }                    // guest fields per host second
    uint64_t runs() const { return runs_; }                  // continuous runs started (diagnostics)
    double fields_at(double t) const { return anchor_v_ + (t - anchor_t_) * rate_; }
    double time_of(double fields) const { return anchor_t_ + (fields - anchor_v_) / rate_; }

    static constexpr int kWindow = 32, kMinFit = 6, kAnchor = 6;
    static constexpr double kRunGapSeconds = 0.25, kRunBreakFields = 12.0, kMinSpanSeconds = 0.15, kMinRate = 0.25, kMaxRate = 1.1;

private:
    double nominal_, rate_;
    double anchor_t_ = 0, anchor_v_ = 0, last_t_ = 0;
    std::array<double, kWindow> ts_{}, vs_{};
    int n_ = 0;
    bool valid_ = false;
    uint64_t runs_ = 0;
};
// Extra display latency (fields) the interpolation needs so that the display never runs past the newest capture. A capture
// is usable only after its preparation, and a displayed frame shows the game at its display time, one presenter frame after
// it is drawn: with a latency of exactly one capture interval the display reaches the newest capture before the next one is
// ready, by (preparation + presenter frame) x rate, and holds it, then jumps. Fast attack when the driver reports a held
// (starved) frame; slow release (at most 0.25 field per second) while the smallest headroom of a whole second stays above
// half a field. A steady game at full speed settles at the few milliseconds it really needs; nothing is added while no frame
// is ever held. Capped at two capture intervals.
struct LatencyServo {
    double extra = 0;                   // fields subtracted from the display clock
    void starved(double overshoot_fields, double interval_fields, double now) {
        extra = std::min(extra + std::max(0.1, 0.5 * std::max(0.0, overshoot_fields)), cap(interval_fields));
        window_start_ = now; min_headroom_ = 1e9;
    }
    void headroom(double headroom_fields, double interval_fields, double now) {
        if (window_start_ < 0) window_start_ = now;
        min_headroom_ = std::min(min_headroom_, headroom_fields);
        if (now - window_start_ < 1.0) return;
        if (min_headroom_ > kMargin && min_headroom_ < 1e8) extra = std::max(0.0, extra - std::min(kRelease, min_headroom_ - kMargin));
        extra = std::min(extra, cap(interval_fields));
        window_start_ = now; min_headroom_ = 1e9;
    }
    void reset() { extra = 0; window_start_ = -1; min_headroom_ = 1e9; }
    static double cap(double interval_fields) { return 2.0 * std::max(2.0, interval_fields); }
    static constexpr double kMargin = 0.5, kRelease = 0.25;
private:
    double window_start_ = -1, min_headroom_ = 1e9;
};
// Path of the game disk image the scene source reads textures from (the --disk
// argument). Call before the window is created; without it the source falls
// back to roms/gauntdl.img in the working directory. GDL_SCENE_DISK overrides both.
void set_scene_disk_path(const char* path);
// Creates the scene source if GDL_SCENE_SOURCE is set (to anything but 0). Call once, after the
// settings have been written to the GDL_SCENE_* / GDL_HUD_* variables and before the window exists.
void start_scene_source();
// GDL_SCENE_OFFSCREEN runs only: stop the offscreen presenter thread (its last frame finishes, then it is joined).
// Call before returning from main. Otherwise it is stopped from std::atexit, which can run after function-local
// statics the renderer still uses have been destroyed (exit crash 0xC0000005/0xC0000374, traces never written).
void stop_offscreen_presenter();
// Yield speculative asset prewarming while simulation deadlines are at risk.
void set_scene_pacing_pressure(bool late);
// Menu Apply: GDL_HUD_STYLE / GDL_HUD_SCALE / GDL_HUD_FILTER from the list take effect at the next frame.
void scene_source_apply(const std::vector<std::pair<std::string, std::string>>& variables);
// Whether the graphics card can trace rays (DXR 1.1, shader model 6.6, resource binding tier 3), known once the scene source
// has created its first renderer: -1 not known yet, 0 not supported (reason says why), 1 supported. Any thread. The host
// reports it to the menu with set_pc_menu_ray_tracing.
int scene_source_ray_tracing(std::string* reason);
// Option preview capture runs (GDL_PREVIEW_JOB): true while the director holds the frozen picture; the host pauses the
// guest then (main.cpp poll_host). Always false otherwise. Any thread.
bool scene_preview_pause_requested();
// Options menu performance readout (runtime/pc_menu.cpp via platform.cpp): the 3D scene's GPU time per drawn frame (a
// running mean over the frames drawn, not over repeats of an unchanged picture; paused, it follows what the menu
// previews) and this process's local video memory use and budget (0 when DXGI cannot tell). False until the scene source
// has drawn a frame. Any thread; null pointers are skipped.
bool scene_source_frame_stats(double* gpu_ms, uint64_t* vram_used, uint64_t* vram_budget);
// True while changed graphics options are being built into a new renderer on a background thread (the current one keeps
// drawing until it is swapped in). The options menu says so. Any thread.
bool scene_source_rebuilding();
// [title camera] The host's title screen is shown over the running attract sequence (scene_render/title_camera.h): the 3D
// scene behind it drifts while this is true and the setting GDL_SCENE_TITLE_CAMERA is on; false eases it back (0.5 s).
// Call every frame from the UI thread; any thread.
void scene_source_set_title_camera(bool shown);
// The board restarts (watchdog, the operator menu's EXIT TO GAME, Exit to Menu). While it boots the game draws nothing this
// source captures but programs the output tables, which turned the last level picture into a flat grey one for seconds. That
// picture is dropped: black until the new boot draws, as at the first start. Simulation thread, before the new boot runs.
void scene_source_board_reset();
}
