#pragma once

#include "gpu/presenter_picture.h"
#include <algorithm>
#include <cmath>

namespace gdl {

// The title owns Start Game. From character select onwards, keep one outgoing
// picture across a chain of short loading states and dissolve it only once.
struct ScreenTransition {
    enum Phase { Idle, FadeOut, Hold, FadeIn };
    Phase phase = Idle;
    uint32_t last_state = 0, target_state = 0;
    double last_tick = 0, start_at = 0, began = 0, fade_elapsed = 0;
    uint64_t hold_id = 0, start_shown_b = 0;
    float alpha = 0, fade_from = 0;

    static constexpr uint32_t kStart = 0x400B, kPlay = 0x400F;
    static bool major(uint32_t s) {
        return (s >= 0x400A && s <= kPlay) || s == 0x4011 || s == 0x4012;
    }
    bool active() const { return phase != Idle && alpha > 0.002f; }
    bool held() const { return gpu::picture::hold_valid(hold_id); }
    float drift(double now) const {
        return float(1.0 - std::exp(-std::max(0.0, now - began) / 1.6));
    }
    static float smooth(double x) {
        const float t = float(std::clamp(x, 0.0, 1.0));
        return t*t*t*(t*(6*t - 15) + 10);
    }

    bool ready(double now) const {
        namespace pic = gpu::picture;
        const double waited = now - start_at;
        if (waited >= 3.2) return true; // a missing source must never lock out play
        const int64_t since = pic::now_ns() - int64_t(waited * 1e9);
        if (last_state == kStart) return false;
        if (pic::b_suppresses_a.load(std::memory_order_acquire) ||
            pic::taken_ns.load(std::memory_order_relaxed) > since - 1000000000) {
            const auto shown = pic::shown_scene.load(std::memory_order_acquire);
            if (shown.state != target_state || pic::shown_b.load(std::memory_order_acquire) == start_shown_b)
                return false;
            // Keep the scripted level fly-in visible. A direct start needs a few
            // captures for the new player view and its wider cull to reach display.
            if (target_state == kPlay) {
                if (!shown.player_view && pic::split_intro_held.load(std::memory_order_acquire)) return false;
                return shown.captures >= (shown.player_view ? 4 : 3);
            }
            return shown.captures >= 2;
        }
        if (pic::a_content_ns.load(std::memory_order_relaxed) > since - 1000000000)
            return pic::a_resume_ns.load(std::memory_order_relaxed) > since;
        return waited >= 0.30; // SDL without presenter telemetry
    }

    float update(double now, uint32_t state, bool enabled) {
        const uint32_t from = last_state;
        if (!enabled || !major(state)) {
            *this = {};
            last_state = state;
            last_tick = now;
            return 0;
        }
        const double step = std::clamp(now - last_tick, 0.0, 0.033);
        last_tick = now;
        last_state = state;
        if (from != state && major(from)) {
            // 400B is a single, often frozen level picture. It belongs to
            // 400F, even when fast loading skips the level movie.
            target_state = state == kStart ? kPlay : state;
            start_at = now;
            start_shown_b = gpu::picture::shown_b.load(std::memory_order_acquire);
            // The presenter copy excludes the 3D select overlay and exposes the
            // original portraits. Cover immediately, even on the SDL path.
            if (from == 0x400A) {
                hold_id = 0;
                alpha = 1;
                phase = Hold;
            } else if (phase == Idle || phase == FadeIn) {
                if (phase == Idle) {
                    hold_id = gpu::picture::request_hold();
                    began = now;
                }
                fade_from = alpha;
                fade_elapsed = 0;
                phase = FadeOut;
            }
        }
        if (phase == FadeOut) {
            if (hold_id && !held()) {
                if (now - began < 0.25) return alpha;
                hold_id = 0; // copy unavailable, use the SDL dip through black
            }
            fade_elapsed += step;
            // A new copy already matches the screen. If a dissolve was interrupted,
            // ease the same copy back to full opacity without swapping textures.
            const double duration = held() ? (fade_from > 0 ? 0.16 : 0.0) : 0.16;
            alpha = duration > 0 ? fade_from + (1 - fade_from)*smooth(fade_elapsed / duration) : 1;
            if (fade_elapsed >= duration) { phase = Hold; alpha = 1; }
        }
        if (phase == Hold && ready(now)) {
            phase = FadeIn;
            fade_elapsed = 0;
        } else if (phase == FadeIn) {
            fade_elapsed += step;
            const double duration = target_state == kPlay ? 0.56 : (held() ? 0.45 : 0.28);
            alpha = 1 - smooth(fade_elapsed / duration);
            if (fade_elapsed >= duration) { phase = Idle; alpha = 0; hold_id = 0; }
        }
        return alpha;
    }
};
} // namespace gdl
