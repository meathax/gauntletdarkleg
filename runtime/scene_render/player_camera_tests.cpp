// Deterministic tests of the player camera (player_camera.h): the zoom stays, the pan returns, nothing overshoots, the
// smoothed camera converges and snaps at cuts, the lag stays within its limit, and the cull need covers the pose.
// Build: the gdl_player_camera_tests target of runtime/scene_render/CMakeLists.txt. Exit code 0 = pass.
// --trace: prints the response curves (time, value) used to tune the feel.
#include "player_camera.h"
#include "scene_interp.h"
#include "foot_trail.h"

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
Mat34 orbit(float yaw) {
    const float c = std::cos(yaw), s = std::sin(yaw);
    return Mat34{{c,0,-s, 0,1,0, s,0,c, -s*kDepth,0,-c*kDepth}};
}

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
    {   // Shared P4 is moving with a chosen zoom when a human takes over P1.
        Sim s;
        s.rig.force(3, 1.45f, 0);
        auto shared = [&](int owner, int frame, bool cut = false) {
            s.rig.begin_frame(frame / 60., s.sx, s.sy, cut);
            return s.rig.pose_shared(owner, cam_at(.1f*frame,0,0), 24, kHalf, true, true);
        };
        RigPose before;
        for (int i=0; i<90; ++i) before=shared(3,i);
        auto after=shared(0,90);
        CHECK(std::fabs(after.dolly_zoom-before.dolly_zoom)<.001f, "shared handoff changed zoom immediately");
        CHECK(after.zoom==1.f && before.zoom==1.f, "right-stick zoom altered FOV");
        CHECK(std::fabs(after.cn[9]-before.cn[9])<.001f && before.cn[9]<-.1f, "shared handoff dropped follow lag");
        for (int i=91; i<=210; ++i) {
            const auto r=shared(0,i);
            CHECK(r.dolly_zoom<=after.dolly_zoom && r.dolly_zoom>=1.f, "shared handoff overshoot");
            CHECK(r.zoom==1.f, "handoff altered FOV");
            after=r;
        }
        CHECK(after.dolly_zoom==1.f && std::fabs(s.rig.zoom(3)-1.45f)<1e-5f, "handoff lost a player's zoom");
        CHECK(shared(3,211,true).cn[9]==0.f,"carried lag across a camera cut");
    }
    {   // A shared stretch after split play starts with that player's own view.
        Sim s;
        s.rig.force(1,1.25f,0); s.rig.force(3,.85f,0);
        s.rig.begin_frame(0,s.sx,s.sy,false);
        s.rig.pose_shared(1,still,24,kHalf,true,true);
        s.rig.begin_frame(kDt,s.sx,s.sy,false);
        for(int k : {1,3}) s.rig.pose(k,still,24,kHalf,true);
        s.rig.begin_frame(2*kDt,s.sx,s.sy,false);
        CHECK(std::fabs(s.rig.pose_shared(3,still,24,kHalf,true,true).dolly_zoom-.85f)<1e-5f,"borrowed another pane's zoom");
    }
    // A turn about a stationary hero should keep the hero centred, including
    // a direction reversal and a stop. Measure in fractions of the full width.
    for (int level : {1,2}) for (int hz : {30,60,144}) {
        Sim s; s.rig.set_smoothing(level);
        float drift = 0, bob = 0, eased = 0;
        for (int i = -hz; i < 3*hz; ++i) {
            const float t = std::clamp(float(i)/hz, 0.f, 2.f);
            const auto cam = orbit(1.f - std::fabs(1.f - t));
            const auto r = s.step(cam, true, false, 1.f/hz);
            const auto view = mat_rigid_inverse(mat_concat(cam, r.cn));
            drift = std::max(drift, std::fabs(view[9]) / (2*kHalf*view[11]));
            bob = std::max(bob, std::fabs(view[11]/kDepth - 1));
            eased = std::max(eased, std::fabs(r.cn[6]));
        }
        if (trace) std::printf("orbit %d at %d Hz: peak drift %.5f%%, depth change %.5f%%\n",level,hz,100*drift,100*bob);
        CHECK(drift < 0.001f && bob < 0.001f && eased > .005f, "orbit %d at %d Hz: drift %.5f bob %.5f turn %.5f",level,hz,drift,bob,eased);
    }
    {
        // Two published views, with different ranges and viewing directions.
        std::vector<uint8_t> ram(kGuestRamSize);
        auto write = [&](size_t address, auto value) {
            static_assert(sizeof(value)==4);
            std::memcpy(ram.data()+address, &value, 4);
        };
        write(0xE000,0x314C5053u); write(0xE004,1u); write(0xE008,10u); write(0xE010,1u);
        for (int k : {1,3}) {
            const auto cam = k==1 ? still : orbit(.8f);
            const size_t rec = 0xE040 + 0x140*k;
            for (int i=0; i<12; ++i) write(rec+4+4*i,cam[i]);
            for (int i=0; i<3; ++i) write(rec+0xF8+4*i,cam[9+i]+cam[6+i]*(k==1 ? 24.f : 56.f));
        }
        auto capture = std::make_unique<SceneCapture>();
        SceneFrame f;
        capture->capture(ram.data(),f);
        CHECK(f.split_depth[1]==24 && std::fabs(f.split_depth[3]-56.f)<1e-4f,"wrong per-player camera depth");
        for (unsigned flag : {0x21CC4Cu,0x157168u}) {
            write(flag,1u);
            capture->capture(ram.data(),f);
            CHECK(f.split_mode && !f.split_mask && !f.split_depth[3],"scripted camera kept split panes");
            write(flag,0u);
            capture->capture(ram.data(),f);
            CHECK(f.split_mask==10 && f.split_depth[1]==24,"split did not resume after scripted camera");
        }
        write(0x21CC18,4u);
        capture->capture(ram.data(),f);
        CHECK(!f.split_mask && !f.split_depth[3],"stale depth survived a camera change");
    }
    {
        SceneFrame a,b,out;
        a.serial=1; b.serial=2; a.view.active=b.view.active=true;
        a.view.cam_matrix=b.view.cam_matrix=still;
        a.split_mask=10; b.split_mask=14; a.split_owner=b.split_owner=1;
        a.split_cam[1]=b.split_cam[1]=still;
        a.split_cam[3]=still; b.split_cam[3]=orbit(.3f);
        b.split_cam[3][9]=4; b.split_cam[3][11]=0;
        a.split_depth[3]=30; b.split_depth[3]=50;
        SceneInterpolator interp;
        interp.interpolate(a,b,.25f,out);
        CHECK(out.split_mask==10 && out.split_depth[3]==35 && out.split_cam[3][9]==1,"existing pane stalled on join");
        CHECK(std::fabs(out.split_cam[3][6]-std::sin(.075f))<1e-5f,"pane turn lost rigid rotation");
        b.split_cam[3][9]=500;
        interp.interpolate(a,b,.25f,out);
        CHECK(out.split_cam[3][9]==0 && out.split_depth[3]==30,"pane glided across a respawn");
        interp.interpolate(a,b,.75f,out);
        CHECK(out.split_cam[3][9]==500 && out.split_depth[3]==50,"pane missed respawn");
    }
    {
        float lag=0;
        for(int hz:{30,60,144}){
            Sim s;FootTrail trail;int steps=0;
            auto stamp=[&](float,float z,float,float wave,float,float){
                if(wave){CHECK((z>0)==(steps%2==0),"alternating boots");++steps;}
            };
            for(int i=0;i<hz;++i)s.step(still,true,false,1.f/hz);
            RigPose r;
            for(int i=0;i<=hz;++i){
                const float x=10.f*i/hz;
                trail.advance(x,0,false,stamp);
                r=s.step(cam_at(x,0,0),true,false,1.f/hz);
            }
            trail.advance(10,0,false,stamp);trail.advance(100,0,false,stamp);
            CHECK(steps==10,"steps at %d Hz: %d",hz,steps);
            if(hz==30)lag=r.cn[9];
            CHECK(std::fabs(lag-r.cn[9])<.03f,"camera lag at %d Hz: %.4f vs %.4f",hz,r.cn[9],lag);
        }
    }
    {   // ---- rest: nothing held, camera still: identity and no extra cull beyond the smoothing margin
        Sim s; s.rig.set_smoothing(0);
        RigPose r; for (int i = 0; i < 240; ++i) r = s.step(still);
        CHECK(r.identity, "rest is not identity");
        CHECK(s.rig.cull_need() == 1.0f, "rest needs cull %.3f", s.rig.cull_need());
        CHECK(!s.rig.moving(), "rest is moving");
    }
    {   // ---- zoom: forward dollies in monotonically while preserving default FOV, stays when released, limits hold, no overshoot
        Sim s; s.rig.set_smoothing(0);
        for (int i = 0; i < 120; ++i) s.step(still);              // ease in
        s.sy[0] = -1.0f;
        float last = 1.0f, t_full = 0, zv = 0, zjerk = 0;
        for (int i = 0; i < 480; ++i) {
            const RigPose r = s.step(still);
            { const float v = (std::log2(r.dolly_zoom) - std::log2(last)) / kDt; if (i > 0) zjerk = std::max(zjerk, std::fabs(v - zv) / kDt); zv = v; }
            CHECK(r.zoom == 1.0f, "right-stick zoom-in altered FOV: %.4f", r.zoom);
            CHECK(r.dolly_zoom >= last - 1e-5f, "zoom in not monotonic at %d", i);
            CHECK(r.dolly_zoom <= s.rig.tuning.zoom_in + 1e-4f, "zoom beyond limit %.4f", r.dolly_zoom);
            if (!t_full && r.dolly_zoom > 0.99f * s.rig.tuning.zoom_in) t_full = (i + 1) * kDt;
            if (trace && i % 12 == 0) std::printf("zoom-in %.3f %.4f\n", (i + 1) * kDt, r.dolly_zoom);
            last = r.dolly_zoom;
        }
        if (trace) std::printf("zoom 1x -> max in %.2f s\n", t_full);
        if (trace) std::printf("zoom peak acceleration %.1f octaves/s^2 (an uneased stick: %.0f)\n", zjerk, s.rig.tuning.zoom_rate / kDt);
        CHECK(zjerk < 12.0f, "zoom start is not eased: %.1f", zjerk);
        CHECK(t_full > 0.7f && t_full < 1.8f, "zoom travel time %.2f", t_full);
        s.sy[0] = 0.0f;
        RigPose r; for (int i = 0; i < 600; ++i) r = s.step(still);
        CHECK(std::fabs(r.dolly_zoom - s.rig.tuning.zoom_in) < 1e-3f, "zoom did not stay: %.4f", r.dolly_zoom);
        CHECK(r.zoom == 1.0f && r.cn[11] > 0.35f * kDepth, "zoom-in did not dolly physically with constant FOV: z=%.3f cn11=%.2f", r.zoom, r.cn[11]);
        CHECK(!s.rig.moving(), "held zoom still moving");
        s.sy[0] = 1.0f;
        for (int i = 0; i < 900; ++i) {
            r = s.step(still);
            CHECK(r.zoom == 1.0f, "right-stick zoom-out altered FOV: %.4f", r.zoom);
            CHECK(r.dolly_zoom >= s.rig.tuning.zoom_out - 1e-4f, "zoom below limit %.4f", r.dolly_zoom);
        }
        CHECK(std::fabs(r.dolly_zoom - s.rig.tuning.zoom_out) < 1e-3f, "zoom out limit not reached: %.4f", r.dolly_zoom);
        CHECK(r.cn[11] < -1.4f * kDepth, "zoom-out did not dolly back physically: cn11=%.2f", r.cn[11]);
        CHECK(s.rig.cull_need() >= 1.0f / s.rig.tuning.zoom_out - 1e-3f, "cull need %.3f too small for zoom out", s.rig.cull_need());
        // a short tap near 1x settles on exactly 1x
        Sim d; d.rig.set_smoothing(0);
        for (int i = 0; i < 120; ++i) d.step(still);
        d.sy[0] = -0.5f; for (int i = 0; i < 8; ++i) d.step(still);
        d.sy[0] = 0.0f; for (int i = 0; i < 600; ++i) r = d.step(still);
        CHECK(r.identity, "detent did not settle on 1x: %.5f", r.dolly_zoom);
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
        CHECK(std::fabs(r.dolly_zoom - s.rig.tuning.zoom_in) < 1e-3f, "zoom not kept across a movie: %.3f", r.dolly_zoom);
    }
    {   // ---- players are independent
        Sim s; s.rig.set_smoothing(0);
        for (int i = 0; i < 60; ++i) { s.step(still); s.rig.pose(2, still, kDepth, kHalf, true); }
        s.sy[2] = -1.0f;
        for (int i = 0; i < 240; ++i) { s.step(still); s.rig.pose(2, still, kDepth, kHalf, true); }
        CHECK(s.rig.zoom(0) == 1.0f && s.rig.zoom(2) > 1.3f, "players not independent: %.3f %.3f", s.rig.zoom(0), s.rig.zoom(2));
    }
    {   // ---- wider zoom-out limit (0.4x) and seeded zoom (saved per hero)
        Sim s; s.rig.set_smoothing(0);
        CHECK(s.rig.tuning.zoom_out <= 0.40f + 1e-4f, "zoom_out limit not extended: %.3f", s.rig.tuning.zoom_out);
        s.rig.set_zoom(0, 0.45f);
        CHECK(std::fabs(s.rig.target_zoom(0) - 0.45f) < 1e-4f, "seeded target_zoom wrong: %.4f", s.rig.target_zoom(0));
        RigPose r; for (int i = 0; i < 120; ++i) r = s.step(still);
        CHECK(std::fabs(r.dolly_zoom - 0.45f) < 1e-3f && r.zoom == 1.0f, "seeded zoom not applied as constant-FOV dolly: dolly=%.4f fov=%.4f", r.dolly_zoom, r.zoom);
        s.rig.set_zoom(1, 0.05f);   // clamped to zoom_out
        CHECK(std::fabs(s.rig.target_zoom(1) - s.rig.tuning.zoom_out) < 1e-4f, "low seed not clamped: %.4f", s.rig.target_zoom(1));
        s.rig.set_zoom(2, std::nanf(""));   // invalid -> 1.0
        CHECK(std::fabs(s.rig.target_zoom(2) - 1.0f) < 1e-4f, "nan seed not reset: %.4f", s.rig.target_zoom(2));
    }
    {   // ---- in-game FOV slider: 1.0 = game default, 1.3 = wider FOV, 0.7 = narrower FOV, independent of right-stick zoom
        Sim s; s.rig.set_smoothing(0);
        s.rig.set_fov_scale(1.30f);
        RigPose r; for (int i = 0; i < 120; ++i) r = s.step(still);
        CHECK(std::fabs(r.zoom - (1.0f / 1.30f)) < 1e-4f, "wide FOV zoom wrong: %.4f", r.zoom);
        CHECK(s.rig.cull_need() >= 1.30f - 1e-3f, "cull need did not widen for FOV slider: %.3f", s.rig.cull_need());
        s.sy[0] = -1.0f; for (int i = 0; i < 120; ++i) r = s.step(still);
        CHECK(std::fabs(r.zoom - (1.0f / 1.30f)) < 1e-4f && r.cn[11] > 1.0f, "right-stick zoom disturbed FOV slider: z=%.4f cn11=%.2f", r.zoom, r.cn[11]);
        s.sy[0] = 0.0f; s.rig.set_fov_scale(0.70f);
        r = s.step(still);
        CHECK(std::fabs(r.zoom - (1.0f / 0.70f)) < 1e-4f, "narrow FOV zoom wrong: %.4f", r.zoom);
        s.rig.set_fov_scale(1.0f);
        r = s.step(still);
        CHECK(std::fabs(r.zoom - 1.0f) < 1e-4f, "default FOV not restored to 1.0: %.4f", r.zoom);
    }
    std::printf(failures ? "%d FAILED\n" : "player camera tests passed\n", failures);
    return failures ? 1 : 0;
}
