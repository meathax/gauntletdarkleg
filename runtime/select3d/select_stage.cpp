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
Rect showcase_motto(int p) { const float x = column_centre(p); return {x - 42, 268, x + 42, 290}; }
float column_centre(int p) { return kColumnX[cp(p)] + 56.0f; }

float pane_centre(int p) { return 64.0f + 128.0f * float(cp(p)); }
Rect column_pane(int p) { const float x = pane_centre(p) - kColumnShown * 0.5f; return {x, 0.0f, x + kColumnShown, kPanelRows}; }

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

float column_world_x(const Stage& st, int p) { return (pane_centre(p) - st.xcenter) / st.units_px; }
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

Framing class_framing(int cls, bool new_model) {
    static constexpr Framing kNew[16] = {
        // Match standing stature first. Turn broad poses into depth so an
        // extended arm or staff does not set the apparent height of the body.
        {-14, 0.99f,  0,  4},  // Warrior
        {  5, 0.92f, 10,  3},  // Valkyrie
        { 49, 1.04f, -2,  5},  // Wizard
        {-28, 0.97f,  1,  0},  // Archer
        {-10, 1.00f,  6,  6},  // Dwarf
        { -9, 0.90f, 12,  2},  // Knight
        { -3, 0.96f,  0,  3},  // Sorceress
        { 13, 0.98f, 10,  9},  // Jester
        {-23, 0.97f, -3,  0},  // Minotaur
        {-22, 0.85f,  3,  4},  // Falconess
        { -5, 0.89f, -7,  6},  // Jackal
        {-50, 0.92f,-10, -1},  // Tigress
        {  1, 1.14f, 11, 15},  // Ogre
        {-16, 0.94f, 12,  2},  // Unicorn
        {-14, 0.98f, -3,  0},  // Medusa
        { 19, 0.96f, 10, 15},  // Hyena
    };
    static constexpr Framing kArcade[16] = {
        {0, 1.02f, 14},  // War
        {0, 1.00f, 9},  // Val
        {0, 1.11f, -12},  // Wiz
        {0, 1.17f, 10},  // Arc
        {0, 1.28f, 14},  // Dwf
        {0, 1.19f, 14},  // Kni
        {0, 1.27f, 1},  // Sor
        {15, 1.21f, 12},  // Jes
        {0, 0.94f, 14},  // Min
        {0, 0.88f, 0},  // Fal
        {0, 0.93f, -3},  // Jac
        {0, 1.26f, 1},  // Tig
        {0, 1.28f, 14},  // Ogr
        {0, 1.12f, 4},  // Uni
        {0, 1.16f, 3},  // Med
        {15, 1.20f, 9},  // Hye
    };
    return cls < 0 || cls > 15 ? Framing{} : (new_model ? kNew : kArcade)[cls];
}

// The full combat idles and overhead victory swings can reach into the next
// player's panel. Ease through a clear, breathing portion of each native idle.
// Keep the idle clock moving through confirmation. Offset matching heroes.
double showcase_time(const ColumnPose& pose, int player) {
    struct Range { double start, end; };
    static constexpr Range idle[16] = {
        {.38, 1.08}, {.20, .84}, {.18, .57}, {.44, .86},  // Warrior through Archer
        {.12, 1.24}, {.46, .77}, {.08, 1.06}, {.41, .68}, // Dwarf through Jester
        {.43, 1.04}, {.15, .79}, {.40, .95}, {.14, .39},  // Minotaur through Tigress
        {.15, 1.25}, {.48, .74}, {.10, 1.16}, {.41, .68}, // Ogre through Hyena
    };
    if (pose.cls < 0 || pose.cls >= 16) return pose.anim_time;
    const auto r = idle[pose.cls];
    const double t = 0.5 + 0.5 * std::sin(pose.stage_time * 2.15 + player * 1.45);
    return r.start + (r.end - r.start) * t;
}

Salute showcase_salute(const ColumnPose& pose) {
    if (!pose.victory || pose.cls < 0 || pose.cls >= 16) return {};
    // A planted salute: gather, dip, lift the chin, settle. Armour and long
    // muzzles need less neck travel. The head follows the chest a beat later.
    static constexpr Salute depth[] = {
        {10, 8}, {7, 9}, {8, 11}, {7, 8}, {10, 6}, {8, 5}, {9, 10}, {14, 10},
        {12, 5}, {7, 6}, {9, 8}, {8, 7}, {11, 5}, {7, 4}, {9, 8}, {12, 8}
    };
    const auto beat = [](float t) {
        return -.15f * smooth(t / .12f) + 1.15f * smooth((t - .12f) / .24f)
             - 1.12f * smooth((t - .41f) / .29f) + .12f * smooth((t - .70f) / .20f);
    };
    const float t = float(pose.anim_time);
    if (t <= 0 || t >= .96f) return {};
    return {depth[pose.cls].chest * beat(t), depth[pose.cls].head * beat(t - .06f)};
}

ColumnPose column_update(ColumnAnim& a, int cls, bool chosen, double now, float turn, int drawn) {
    ColumnPose out;
    if (cls < 0) { a = ColumnAnim{}; out.cls = -1; out.alpha = 0; return out; }
    const auto alpha = [&] {
        if (a.in_start < 0) return 0.0f;
        const float in = smooth(float((now - a.in_start) / kInSeconds));
        return a.out_start < 0 ? in : in * (1.0f - smooth(float((now - a.out_start) / kOutSeconds)));
    };
    const auto show = [&](int c) { a.shown_class = c; a.in_start = a.out_start = -1; a.yaw = 0; };   // a new hero faces the camera
    if (a.shown_class < 0) show(cls);
    if (cls != a.shown_class) {
        // a cursor move: the old hero goes at once when nothing of him is seen, else he fades out first
        if (a.out_start < 0) a.out_start = now;
        if (alpha() <= 0.0f || now - a.out_start >= kOutSeconds) show(cls);
    } else if (a.out_start >= 0) {
        a.out_start = -1;              // back before he was gone
    }
    if (drawn != kDrawn && drawn != a.shown_class) { if (a.out_start < 0) a.in_start = -1; }
    else if (a.in_start < 0) a.in_start = now;
    if (a.in_start < 0 || a.in_start == now) a.class_start = now;     // his performance starts when he is seen
    if (chosen && !a.chosen) a.chosen_start = now;
    if (!chosen) a.chosen_start = -1;
    a.chosen = chosen;
    out.cls = a.shown_class;
    out.stage_time = out.anim_time = now - a.class_start;
    out.clock = now;
    // the hero faces the camera; the player's right stick turns it (frame-rate independent, clamped step)
    const double dt = a.last < 0 ? 0.0 : std::clamp(now - a.last, 0.0, 0.1);
    a.last = now;
    a.yaw = std::remainder(a.yaw + stick_turn_speed(std::isfinite(turn) ? turn : 0.0f) * float(dt), 6.28318548f);
    out.yaw = a.yaw;
    out.alpha = alpha();
    if (a.chosen_start >= 0) {
        const float c = float((now - a.chosen_start) / kFlareSeconds);
        out.flare = c < 1.0f ? std::sin(std::clamp(c, 0.0f, 1.0f) * 3.14159265f) : 0.0f;
        out.victory = true;
        out.anim_time = now - a.chosen_start;
    }
    return out;
}

} // namespace gdl::select3d
