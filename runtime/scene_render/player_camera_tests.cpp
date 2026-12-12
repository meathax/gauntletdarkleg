// Deterministic tests of the player camera (player_camera.h): the zoom stays, the pan returns, nothing overshoots, the
// smoothed camera converges and snaps at cuts, the lag stays within its limit, and the cull need covers the pose.
// Build: the gdl_player_camera_tests target of runtime/scene_render/CMakeLists.txt. Exit code 0 = pass.
// --trace: prints the response curves (time, value) used to tune the feel.
#include "player_camera.h"

#include <cmath>
#include <cstdio>
#include <cstring>

using namespace gdl::scene;
using namespace gdl::scene_render;

namespace {
int failures = 0;
#define CHECK(c, ...) do { if (!(c)) { ++failures; std::printf("FAIL %s:%d: ", __FILE__, __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

Mat34 cam_at(float x, float y, float z) { return Mat34{{1, 0, 0, 0, 1, 0, 0, 0, 1, x, y, z}}; }
constexpr float kDepth = 300.0f, kHalf = 0.6f, kDt = 1.0f / 120.0f;

struct Sim {
    PlayerCameraRig rig;
    double now = 0;
    float sx[4] = {}, sy[4] = {};
    RigPose step(const Mat34& cam, bool gameplay = true, bool cut = false, float dt = kDt) {
        now += dt;
        rig.begin_frame(now, sx, sy, cut);
        return rig.pose(0, cam, kDepth, kHalf, gameplay);
    }
};
}

int main(int argc, char** argv) {
    const bool trace = argc > 1 && !std::strcmp(argv[1], "--trace");
    const Mat34 still = cam_at(0, 0, 0);
    {   // ---- rest: nothing held, camera still: identity and no extra cull beyond the smoothing margin
        Sim s; s.rig.set_smoothing(0);
        RigPose r; for (int i = 0; i < 240; ++i) r = s.step(still);
        CHECK(r.identity, "rest is not identity");
        CHECK(s.rig.cull_need() == 1.0f, "rest needs cull %.3f", s.rig.cull_need());
        CHECK(!s.rig.moving(), "rest is moving");
    }
    {   // ---- zoom: forward zooms in monotonically, stays when released, limits hold, no overshoot
        Sim s; s.rig.set_smoothing(0);
        for (int i = 0; i < 120; ++i) s.step(still);              // ease in
        s.sy[0] = -1.0f;
        float last = 1.0f, t_full = 0, zv = 0, zjerk = 0;
        for (int i = 0; i < 480; ++i) {
            const RigPose r = s.step(still);
            { const float v = (std::log2(r.zoom) - std::log2(last)) / kDt; if (i > 0) zjerk = std::max(zjerk, std::fabs(v - zv) / kDt); zv = v; }
            CHECK(r.zoom >= last - 1e-5f, "zoom in not monotonic at %d", i);
            CHECK(r.zoom <= s.rig.tuning.zoom_in + 1e-4f, "zoom beyond limit %.4f", r.zoom);
            if (!t_full && r.zoom > 0.99f * s.rig.tuning.zoom_in) t_full = (i + 1) * kDt;
            if (trace && i % 12 == 0) std::printf("zoom-in %.3f %.4f\n", (i + 1) * kDt, r.zoom);
            last = r.zoom;
        }
        if (trace) std::printf("zoom 1x -> max in %.2f s\n", t_full);
        if (trace) std::printf("zoom peak acceleration %.1f octaves/s^2 (an uneased stick: %.0f)\n", zjerk, s.rig.tuning.zoom_rate / kDt);
        CHECK(zjerk < 12.0f, "zoom start is not eased: %.1f", zjerk);
        CHECK(t_full > 0.7f && t_full < 1.8f, "zoom travel time %.2f", t_full);
        s.sy[0] = 0.0f;
        RigPose r; for (int i = 0; i < 600; ++i) r = s.step(still);
        CHECK(std::fabs(r.zoom - s.rig.tuning.zoom_in) < 1e-3f, "zoom did not stay: %.4f", r.zoom);
        CHECK(!s.rig.moving(), "held zoom still moving");
        s.sy[0] = 1.0f;
        for (int i = 0; i < 900; ++i) { r = s.step(still); CHECK(r.zoom >= s.rig.tuning.zoom_out - 1e-4f, "zoom below limit %.4f", r.zoom); }
        CHECK(std::fabs(r.zoom - s.rig.tuning.zoom_out) < 1e-3f, "zoom out limit not reached: %.4f", r.zoom);
        CHECK(s.rig.cull_need() >= 1.0f / s.rig.tuning.zoom_out - 1e-3f, "cull need %.3f too small for zoom out", s.rig.cull_need());
        // a short tap near 1x settles on exactly 1x
        Sim d; d.rig.set_smoothing(0);
        for (int i = 0; i < 120; ++i) d.step(still);
        d.sy[0] = -0.5f; for (int i = 0; i < 8; ++i) d.step(still);
        d.sy[0] = 0.0f; for (int i = 0; i < 600; ++i) r = d.step(still);
        CHECK(r.identity, "detent did not settle on 1x: %.5f", r.zoom);
    }
    {   // ---- pan: follows the stick, returns to the centre without overshoot, stays within its share of the picture
        Sim s; s.rig.set_smoothing(0);
        for (int i = 0; i < 120; ++i) s.step(still);
        s.sx[0] = 1.0f;
        const float full = s.rig.tuning.pan_max;
        float last = 0, t90 = 0, pv = 0, pacc = 0;
        for (int i = 0; i < 240; ++i) {
            const RigPose r = s.step(still);
            { const float v = (r.shift - last) / kDt; if (i > 0) pacc = std::max(pacc, std::fabs(v - pv) / kDt); pv = v; }
            CHECK(r.shift >= last - 1e-5f && r.shift <= full + 1e-4f, "pan out overshoot %.4f of %.4f", r.shift, full);
            if (!t90 && r.shift > 0.9f * full) t90 = (i + 1) * kDt;
            if (trace && i % 6 == 0) std::printf("pan-out %.3f %.4f\n", (i + 1) * kDt, r.shift / full);
            last = r.shift;
        }
        CHECK(t90 > 0.25f && t90 < 0.7f, "pan out time %.2f", t90);
        CHECK(s.rig.cull_need() >= 1.0f + s.rig.tuning.pan_max - 1e-3f, "cull need %.3f too small for the pan", s.rig.cull_need());
        s.sx[0] = 0.0f;
        float t10 = 0, racc = 0; RigPose r;
        for (int i = 0; i < 480; ++i) {
            r = s.step(still);
            { const float v = (r.shift - last) / kDt; racc = std::max(racc, std::fabs(v - pv) / kDt); pv = v; }
            CHECK(r.shift <= last + 1e-5f && r.shift >= -1e-5f, "pan return overshoot %.5f", r.shift);
            if (!t10 && r.shift < 0.1f * full) t10 = (i + 1) * kDt;
            if (trace && i % 6 == 0 && i < 180) std::printf("pan-back %.3f %.4f\n", (i + 1) * kDt, r.shift / full);
            last = r.shift;
        }
        if (trace) std::printf("pan out 90%% in %.2f s, back to 10%% in %.2f s\n", t90, t10);
        if (trace) std::printf("pan peak acceleration: out %.1f, back %.1f (share of the travel per s^2)\n", pacc / full, racc / full);
        CHECK(racc / full < 12.0f, "pan return is not gentle: %.1f", racc / full);
        CHECK(t10 > 0.4f && t10 < 1.2f, "pan return time %.2f", t10);
        CHECK(r.identity && !s.rig.moving(), "pan did not come to rest");
        // a push that is mostly sideways does not zoom; the camera itself never moves (a lens shift)
        s.sx[0] = 0.9f; s.sy[0] = 0.3f;
        for (int i = 0; i < 120; ++i) r = s.step(still);
        CHECK(r.zoom == 1.0f, "sideways push zoomed: %.4f", r.zoom);
        CHECK(r.shift > 0.2f && r.cn[9] == 0.0f && r.cn[10] == 0.0f && r.cn[11] == 0.0f, "pan moved the camera");
    }
    for (int level = 1; level <= 2; ++level) {   // ---- smoothing: a camera that starts, runs and stops
        Sim s; s.rig.set_smoothing(level);
        for (int i = 0; i < 120; ++i) s.step(still);
        const float speed = 120.0f;                                // world units per second, sideways
        const float limit = s.rig.tuning.lag_limit[level] * kDepth * kHalf;
        float x = 0, worst = 0, prev_shown = 0, max_accel = 0, prev_v = 0;
        for (int i = 0; i < 360; ++i) {
            // the arcade camera: steps at 30 Hz, linear between (as the interpolator shows it)
            const float tt = (i + 1) * kDt;
            x = tt < 1.5f ? speed * tt : speed * 1.5f;
            const RigPose r = s.step(cam_at(x, 0, 0));
            const float shown = x + r.cn[9], v = (shown - prev_shown) / kDt;
            worst = std::max(worst, std::fabs(r.cn[9]));
            if (i > 0) max_accel = std::max(max_accel, std::fabs(v - prev_v) / kDt);
            CHECK(shown <= x + 1e-2f, "level %d: smoothed camera ahead of the game's", level);
            CHECK(v > -1e-2f * speed, "level %d: smoothed camera went backwards", level);
            if (trace && i % 12 == 0) std::printf("smooth%d %.3f game %.2f shown %.2f lag %.2f\n", level, tt, x, shown, -r.cn[9]);
            prev_shown = shown; prev_v = v;
        }
        CHECK(worst <= 1.25f * limit, "level %d: lag %.3f beyond limit %.3f", level, worst, limit);
        if (trace) std::printf("smooth%d: worst lag %.2f of limit %.2f (%.1f%% of half width), peak accel %.0f (game: %.0f)\n", level, worst, limit,
                               100.0f * worst / (kDepth * kHalf), max_accel, speed / kDt);
        CHECK(max_accel < 0.25f * speed / kDt, "level %d: start is not eased", level);
        RigPose r; for (int i = 0; i < 480; ++i) r = s.step(cam_at(x, 0, 0));
        CHECK(r.identity && !s.rig.moving(), "level %d: did not converge (%.5f)", level, r.cn[9]);
        r = s.step(cam_at(x + 5000.0f, 0, 0));                     // a cut: no glide across the level
        CHECK(r.identity, "level %d: cut did not snap", level);
        for (int i = 0; i < 60; ++i) s.step(cam_at(x + 5000.0f, 0, 0));
        r = s.step(cam_at(x + 5020.0f, 0, 0), true, true);         // the driver's history reset
        CHECK(r.identity, "level %d: driver cut did not snap", level);
    }
    {   // ---- outside gameplay the rig fades out and the stick does nothing; the zoom is there again afterwards
        Sim s; s.rig.set_smoothing(1);
        for (int i = 0; i < 120; ++i) s.step(still);
        s.sy[0] = -1.0f; for (int i = 0; i < 360; ++i) s.step(still);
        s.sy[0] = 0.0f;
        RigPose r; for (int i = 0; i < 120; ++i) r = s.step(still, false);
        CHECK(r.identity, "rig not off outside gameplay: zoom %.3f", r.zoom);
        s.sy[0] = 1.0f; for (int i = 0; i < 240; ++i) s.step(still, false);
        s.sy[0] = 0.0f; for (int i = 0; i < 240; ++i) r = s.step(still);
        CHECK(std::fabs(r.zoom - s.rig.tuning.zoom_in) < 1e-3f, "zoom not kept across a movie: %.3f", r.zoom);
    }
    {   // ---- players are independent
        Sim s; s.rig.set_smoothing(0);
        for (int i = 0; i < 60; ++i) { s.step(still); s.rig.pose(2, still, kDepth, kHalf, true); }
        s.sy[2] = -1.0f;
        for (int i = 0; i < 240; ++i) { s.step(still); s.rig.pose(2, still, kDepth, kHalf, true); }
        CHECK(s.rig.zoom(0) == 1.0f && s.rig.zoom(2) > 1.3f, "players not independent: %.3f %.3f", s.rig.zoom(0), s.rig.zoom(2));
    }
    std::printf(failures ? "%d FAILED\n" : "player camera tests passed\n", failures);
    return failures ? 1 : 0;
}
