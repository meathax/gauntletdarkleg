#include "select_stage.h"

#include <algorithm>
#include <cmath>

namespace gdl::select3d {

namespace {
int cp(int p) { return std::clamp(p, 0, 3); }
float smooth(float t) { t = std::clamp(t, 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); }
}

Rect column_panel(int p) { const float x = kColumnX[cp(p)]; return {x, 0.0f, x + kColumnShown, kPanelRows}; }
Rect column_portrait(int p) { const float x = kColumnX[cp(p)]; return {x + 7.0f, 44.0f, x + 105.0f, 306.0f}; }
Rect column_motto(int p) { const float x = kColumnX[cp(p)]; return {x + 4.0f, 230.0f, x + 108.0f, 254.0f}; }
float column_centre(int p) { return kColumnX[cp(p)] + 56.0f; }

Rect to_display(const Rect& r, const Picture& pic) {
    const float sx = pic.w / 512.0f, sy = pic.h / 384.0f;
    return {pic.x + r.x0 * sx, pic.y + r.y0 * sy, pic.x + r.x1 * sx, pic.y + r.y1 * sy};
}

Stage make_stage(float height) {
    Stage st;
    if (!(height > 1.0f && height < 30.0f)) height = 5.6f;
    // feet on row 296, the top of the tallest hero near row 70: 226 rows for `height` units plus a little air
    st.feet_row = 296.0f;
    const float rows = 200.0f;
    st.units_px = rows / (height * 1.06f);
    st.xscale = st.yscale = st.units_px * st.distance;
    st.xcenter = 256.0f; st.ycenter = 192.0f;
    st.head_room = st.feet_row - rows - 44.0f;
    return st;
}

float column_world_x(const Stage& st, int p) { return (column_centre(p) - st.xcenter) / st.units_px; }
// y up in the camera: screen row r (from the top) is ycenter - y / z * yscale from the bottom... with ycenter 192 and
// y up, row r = 384 - (ycenter + y * units_px)
float feet_world_y(const Stage& st) { return ((384.0f - st.feet_row) - st.ycenter) / st.units_px; }

void stage_camera(const Stage& st, float eye_y, float pitch, StageMat& view, StageMat& cam) {
    // camera-to-world: rotation about x by `pitch` (looking down for positive pitch), at (0, eye_y, -distance)
    const float c = std::cos(pitch), s = std::sin(pitch);
    // basis vectors of the camera in world space: X = (1,0,0), Y = (0,c,s), Z = (0,-s,c)
    cam = {1, 0, 0, 0, c, s, 0, -s, c, 0, eye_y, -st.distance};
    // the rigid inverse: transposed rotation, translation -R^T t
    view = {1, 0, 0, 0, c, -s, 0, s, c, 0, 0, 0};
    for (int k = 0; k < 3; ++k) view[9 + k] = -(view[k] * cam[9] + view[3 + k] * cam[10] + view[6 + k] * cam[11]);
}

ColumnPose column_update(ColumnAnim& a, int cls, bool chosen, double now, float turn) {
    ColumnPose out;
    if (cls < 0) { a = ColumnAnim{}; out.cls = -1; out.alpha = 0; return out; }
    if (a.shown_class < 0) { a.shown_class = cls; a.class_start = now; a.swap_start = -1; a.yaw = 0; }
    if (cls != a.shown_class && cls != a.pending_class) {
        // a cursor move: start (or restart from the middle of) the swap; the new class appears at its half-way point
        if (a.swap_start < 0 || now - a.swap_start > kSwapSeconds * 0.5) a.swap_start = now;
        a.pending_class = cls;
    }
    if (a.pending_class >= 0 && a.pending_class != cls) a.pending_class = cls;
    if (cls == a.shown_class && a.pending_class >= 0 && now - a.swap_start < kSwapSeconds * 0.5) { a.pending_class = -1; a.swap_start = -1; }
    float k = 1.0f;
    if (a.swap_start >= 0) {
        const double t = (now - a.swap_start) / kSwapSeconds;
        if (t < 0.5) k = 1.0f - smooth(float(t * 2.0));
        else {
            if (a.pending_class >= 0) {
                a.yaw = 0;   // a new hero faces the camera
                a.shown_class = a.pending_class; a.pending_class = -1; a.class_start = now;
            }
            k = smooth(float((t - 0.5) * 2.0));
            if (t >= 1.0) { a.swap_start = -1; k = 1.0f; }
        }
    }
    if (chosen && !a.chosen) a.chosen_start = now;
    if (!chosen) a.chosen_start = -1;
    a.chosen = chosen;
    out.cls = a.shown_class;
    out.anim_time = now - a.class_start;
    out.clock = now;
    // the hero faces the camera; the player's right stick turns it (frame-rate independent, clamped step)
    const double dt = a.last < 0 ? 0.0 : std::clamp(now - a.last, 0.0, 0.1);
    a.last = now;
    a.yaw = std::remainder(a.yaw + stick_turn_speed(std::isfinite(turn) ? turn : 0.0f) * float(dt), 6.28318548f);
    out.yaw = a.yaw;
    out.scale = 0.82f + 0.18f * k;
    out.alpha = k;
    out.lift = (1.0f - k) * 0.35f;
    if (a.chosen_start >= 0) {
        const float c = float((now - a.chosen_start) / kFlareSeconds);
        out.flare = c < 1.0f ? std::sin(std::clamp(c, 0.0f, 1.0f) * 3.14159265f) : 0.0f;
        out.victory = true;
        out.anim_time = now - a.chosen_start;
    }
    return out;
}

} // namespace gdl::select3d
