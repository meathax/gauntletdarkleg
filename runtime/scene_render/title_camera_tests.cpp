// Deterministic tests of the cinematic title camera (title_camera.h): containment of the drifted frustum in the culled one,
// smoothness of the path, cut detection and restart, ease in / out, and that the frame's world placement is unchanged.
// Build: the gdl_title_camera_tests target of runtime/scene_render/CMakeLists.txt. Exit code 0 = pass.
#include "title_camera.h"

#include <cmath>
#include <cstdio>
#include <cstring>

using namespace gdl::scene;
using namespace gdl::scene_render;

namespace {
int failures = 0;
#define CHECK(c, ...) do { if (!(c)) { ++failures; std::printf("FAIL %s:%d: ", __FILE__, __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

Mat34 yaw_at(float yaw, float x, float y, float z) {           // camera to world: yaw about y, at (x, y, z)
    Mat34 m{};
    const float c = std::cos(yaw), s = std::sin(yaw);
    m[0] = c; m[1] = 0; m[2] = -s; m[3] = 0; m[4] = 1; m[5] = 0; m[6] = s; m[7] = 0; m[8] = c;
    m[9] = x; m[10] = y; m[11] = z;
    return m;
}

SceneFrame make_frame(const Mat34& cam) {
    SceneFrame f;
    ViewState& v = f.view;
    v.xscale = 420; v.yscale = 420; v.xcenter = 256; v.ycenter = 192; v.near_z = 2;
    v.clip_xmin = 0; v.clip_xmax = 512; v.clip_ymin = 32; v.clip_ymax = 384;
    v.tan_h = 256.0f / 420.0f; v.tan_v = 192.0f / 420.0f; v.cos_h = std::cos(std::atan(v.tan_h)); v.cos_v = std::cos(std::atan(v.tan_v));
    v.hfov = 2 * std::atan(v.tan_h); v.vfov = 2 * std::atan(v.tan_v);
    v.cam_matrix = cam; v.view_matrix = mat_rigid_inverse(cam);
    for (int i = 0; i < 40; ++i) {                                // objects spread through the old frustum
        SceneObject o;
        const float z = 20.0f + 10.0f * static_cast<float>(i);
        const float lw[3] = {std::sin(i * 1.7f) * z * 0.5f, std::cos(i * 0.9f) * z * 0.3f, z};
        o.model_view = Mat34{1, 0, 0, 0, 1, 0, 0, 0, 1, lw[0], lw[1], lw[2]};
        o.mv_raw = o.model_view;
        o.world = mat_concat(cam, o.model_view);
        f.objects.push_back(o);
    }
    SpriteNode sp; sp.view_pos[0] = 3; sp.view_pos[1] = 4; sp.view_pos[2] = 90; mat_xform(cam, sp.view_pos, sp.world_pos); f.sprites.push_back(sp);
    SceneLight l; l.pos_local[2] = 50; l.dir_local[2] = 1; f.lights.push_back(l);
    return f;
}

// Independent check of the no-reveal rule: points on rays through the new window's edges, at many distances, must project
// inside the old window (in old camera space, in front of the old near plane).
bool brute_inside(const TitlePose& p, const TitleWindow& w, float near_z) {
    float r[9]; title_rotation(p, r);
    for (int e = 0; e < 4; ++e) for (int k = 0; k <= 16; ++k) {
        const float a = k / 16.0f;
        float u = 0, v = 0;
        if (e == 0) { u = w.x0 + (w.x1 - w.x0) * a; v = w.y0; } else if (e == 1) { u = w.x0 + (w.x1 - w.x0) * a; v = w.y1; }
        else if (e == 2) { u = w.x0; v = w.y0 + (w.y1 - w.y0) * a; } else { u = w.x1; v = w.y0 + (w.y1 - w.y0) * a; }
        u /= p.zoom; v /= p.zoom;
        for (float s : {near_z, 5.0f, 30.0f, 200.0f, 5000.0f, 1e6f}) {
            const float d[3] = {u * s, v * s, s};
            const float q[3] = {r[0] * d[0] + r[3] * d[1] + r[6] * d[2] + p.eye[0], r[1] * d[0] + r[4] * d[1] + r[7] * d[2] + p.eye[1],
                                r[2] * d[0] + r[5] * d[1] + r[8] * d[2] + p.eye[2]};
            if (!(q[2] > near_z * 0.999f)) return false;
            const float tx = q[0] / q[2], ty = q[1] / q[2];
            if (tx < w.x0 - 1e-5f || tx > w.x1 + 1e-5f || ty < w.y0 - 1e-5f || ty > w.y1 + 1e-5f) return false;
        }
    }
    return true;
}
} // namespace

int main() {
    TitleCameraTuning k;
    // ---- 1. containment and smoothness of the path, several windows (4:3, off-centre, 16:9, 21:9 with band, tall)
    const TitleWindow windows[] = {{-0.61f, 0.61f, -0.38f, 0.46f}, {-0.35f, 0.9f, -0.5f, 0.3f}, {-0.81f, 0.81f, -0.46f, 0.46f},
                                   {-1.1f, 1.1f, -0.46f, 0.46f}, {-0.4f, 0.4f, -0.6f, 0.6f}};
    unsigned poses = 0; float max_zoom = 1, max_step_deg = 0, max_eye_step = 0;
    for (const TitleWindow& w : windows) {
        float wzoom = 1;
        for (float amount : {0.1f, 0.5f, 1.0f}) {
            TitlePose last; bool have = false;
            for (int i = 0; i < 60 * 120; ++i) {                  // two minutes at 60 Hz
                const double t = i / 60.0;
                const float depth = 150.0f;
                const TitlePose p = title_drift_pose(t, amount, depth, w, k);
                ++poses;
                CHECK(title_pose_contained(p, w, 1.0f), "pose not contained t=%.3f amount=%.2f", t, amount);
                // margin 1.0 brute force (the near plane of the new camera is in front of the old one)
                if (i % 7 == 0) CHECK(brute_inside(p, w, 2.0f), "brute-force reveal t=%.3f amount=%.2f", t, amount);
                max_zoom = std::max(max_zoom, p.zoom); wzoom = std::max(wzoom, p.zoom);
                if (have) {
                    const float dy = std::fabs(p.yaw - last.yaw) + std::fabs(p.pitch - last.pitch) + std::fabs(p.roll - last.roll);
                    const float de = std::sqrt((p.eye[0] - last.eye[0]) * (p.eye[0] - last.eye[0]) + (p.eye[1] - last.eye[1]) * (p.eye[1] - last.eye[1]) +
                                               (p.eye[2] - last.eye[2]) * (p.eye[2] - last.eye[2]));
                    max_step_deg = std::max(max_step_deg, dy * 57.29578f); max_eye_step = std::max(max_eye_step, de / depth);
                    CHECK(std::fabs(p.zoom - last.zoom) < 0.002f, "zoom jump %.5f at t=%.3f", p.zoom - last.zoom, t);
                }
                last = p; have = true;
            }
        }
        std::printf("window x %.2f..%.2f y %.2f..%.2f: max zoom %.4f\n", w.x0, w.x1, w.y0, w.y1, wzoom);
    }
    CHECK(max_zoom <= 1.06f, "zoom too strong %.4f", max_zoom);
    CHECK(max_step_deg < 0.02f, "rotation step per 1/60 s %.4f deg", max_step_deg);
    CHECK(max_eye_step < 0.0002f, "eye step per 1/60 s %.6f of the depth", max_eye_step);
    // the pose leaves identity continuously: no focal-scale step when the drift starts or ends
    for (const TitleWindow& w : windows) for (int i = 0; i < 600; ++i) {
        const TitlePose p = title_drift_pose(i / 60.0, 1e-4f, 150.0f, w, k);
        CHECK(p.zoom < 1.0005f, "zoom %.5f at amount 1e-4", p.zoom);
    }
    std::printf("path: %u poses contained; max zoom %.4f, max turn per frame %.4f deg, max eye step %.6f depth\n", poses, max_zoom, max_step_deg, max_eye_step);

    // ---- 2. frame transform: world placement unchanged, weight 0 leaves the frame byte-identical
    {
        const SceneFrame base = make_frame(yaw_at(0.3f, 10, 5, -40));
        SceneFrame f = base;
        TitlePose p = title_drift_pose(7.3, 1.0f, 150.0f, TitleCamera::window(f.view, 512, false), k);
        TitleCamera::transform(f, p);
        float worst = 0;
        for (size_t i = 0; i < f.objects.size(); ++i) {
            const Mat34 wd = mat_concat(f.view.cam_matrix, f.objects[i].model_view);
            for (int j = 0; j < 12; ++j) worst = std::max(worst, std::fabs(wd[j] - base.objects[i].world[j]));
        }
        float sw[3]; mat_xform(f.view.cam_matrix, f.sprites[0].view_pos, sw);
        for (int j = 0; j < 3; ++j) worst = std::max(worst, std::fabs(sw[j] - base.sprites[0].world_pos[j]));
        CHECK(worst < 1e-3f, "world placement changed by %.5f", worst);
        CHECK(f.view.xscale > base.view.xscale * 0.999f, "zoom lowered the focal scale");
        std::printf("transform: world placement error %.2e, zoom %.4f\n", worst, p.zoom);

        TitleCamera tc; tc.set_target(false);
        SceneFrame g = base; tc.apply(g, 1.0, false);
        CHECK(std::memcmp(&g.view, &base.view, sizeof base.view) == 0 && std::memcmp(g.objects.data(), base.objects.data(), sizeof(SceneObject) * base.objects.size()) == 0,
              "weight 0 changed the frame");
    }

    // ---- 3. live sequence: ease in, slow attract pan, a camera cut, ease out (Start Game)
    {
        TitleCamera tc;
        tc.set_target(true);
        const double hz = 60.0;
        float last_amount_eye = 0; TitlePose prev; bool have_prev = false;
        uint32_t cuts_seen = 0; double start_game = 14.0, cut_at = 8.0; float w_at_cut = 0; bool pose_zero_at_cut = false;
        float max_jump_no_cut = 0;
        double off_reached = -1; float ez_at_start = 0, max_out_step = 0;
        for (int i = 0; i < int(18 * hz); ++i) {
            const double t = i / hz;
            if (t >= start_game) tc.set_target(false);
            // attract camera: slow pan (6 deg/s) and walk, then a cut to a different place at cut_at
            const float yaw = static_cast<float>(t * 0.1047);
            const Mat34 cam = t < cut_at ? yaw_at(yaw, static_cast<float>(t * 3.0), 10, -50) : yaw_at(yaw + 2.0f, 400 + static_cast<float>(t * 3.0), 30, 600);
            SceneFrame f = make_frame(cam);
            tc.apply(f, t, false);
            const TitlePose& p = tc.last_pose();
            if (tc.cuts() != cuts_seen) {
                cuts_seen = tc.cuts();
                w_at_cut = tc.weight();
                pose_zero_at_cut = p.eye[0] == 0 && p.eye[1] == 0 && p.eye[2] == 0 && p.zoom == 1.0f;
                CHECK(std::fabs(t - cut_at) < 1.5 / hz, "cut detected at %.3f, expected %.3f", t, cut_at);
            } else if (have_prev && t < start_game) {
                const float de = std::fabs(p.eye[2] - prev.eye[2]) + std::fabs(p.eye[0] - prev.eye[0]) + std::fabs(p.yaw - prev.yaw) * 100.0f;
                max_jump_no_cut = std::max(max_jump_no_cut, de);
            }
            if (t >= start_game && off_reached < 0 && tc.weight() == 0.0f) off_reached = t - start_game;
            if (std::fabs(t - start_game) < 0.5 / hz) ez_at_start = p.eye[2];
            if (t > start_game && have_prev) max_out_step = std::max(max_out_step, std::fabs(p.eye[2] - prev.eye[2]));
            last_amount_eye = p.eye[2]; prev = p; have_prev = true;
        }
        (void)last_amount_eye;
        CHECK(cuts_seen == 1, "cuts detected %u, expected 1", cuts_seen);
        CHECK(pose_zero_at_cut, "drift did not restart from zero at the cut");
        CHECK(w_at_cut > 0.99f, "weight at the cut %.3f", w_at_cut);
        CHECK(off_reached > 0.45 && off_reached < 0.52, "ease out took %.3f s", off_reached);
        CHECK(max_jump_no_cut < 0.09f, "drift jumped by %.4f between frames without a cut", max_jump_no_cut);
        CHECK(ez_at_start > 0 && max_out_step < 0.06f * ez_at_start, "ease out snapped: step %.4f of push-in %.4f", max_out_step, ez_at_start);
        std::printf("sequence: cuts %u, restart at zero %d, ease out %.3f s, largest per-frame change %.4f\n", cuts_seen, int(pose_zero_at_cut), off_reached, max_jump_no_cut);
    }

    // ---- 4. ease curve: in over 1.4 s, out over 0.5 s, reversible mid-way
    {
        TitleCamera tc; tc.set_target(true);
        tc.advance(0.0);
        float w_half = 0;
        for (int i = 1; i <= 84; ++i) { tc.advance(i / 60.0); if (i == 42) w_half = tc.weight(); }
        CHECK(std::fabs(tc.weight() - 1.0f) < 1e-4f, "ease in incomplete %.4f", tc.weight());
        CHECK(std::fabs(w_half - 0.5f) < 0.02f, "ease in midpoint %.4f", w_half);
        tc.set_target(false);
        for (int i = 85; i <= 85 + 15; ++i) tc.advance(i / 60.0);
        const float mid = tc.weight();
        CHECK(mid > 0.4f && mid < 0.6f, "ease out midpoint %.4f", mid);
        tc.set_target(true); tc.advance(101 / 60.0);
        CHECK(tc.weight() > mid, "ease does not reverse");
        TitleCamera off; off.set_enabled(false); off.set_target(true); off.advance(0); off.advance(1);
        CHECK(off.weight() == 0.0f && !off.moving(), "disabled setting still moves");
    }

    if (failures) { std::printf("%d failure(s)\n", failures); return 1; }
    std::printf("title camera tests: pass\n");
    return 0;
}
