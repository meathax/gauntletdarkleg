#pragma once
// The select stage: where each player's hero stands and how the one camera sees all of them.
// Plain C++ (unit tested): column geometry of the arcade's select screen in game pixels (512 x 384, y down), the
// camera and the hero placement, the presentation timeline (turntable, cursor swap, chosen flourish).
//
// Arcade layout (src/ui/attract.c ScreenBorderBlits, src/ui/character_select_panel2.c PlayerPanelSetup): each player's
// panel is two blits at x = G_ATR_BORDER_X[p] = 0, 112, 288, 400: S1_<char>_<col> (128 x 256 texels, rows 0..255 of the
// screen) and S2_<char>_<col> (128 x 64, rows 256..319); the next column's panel (and the 64-wide middle panel at 224)
// is drawn over the last 16 texels, so a column shows 112 pixels. S1_<col> / S2_<col> are the same panel without a
// hero (frame, "PLAYER n" and the castle backdrop). The class motto is game text centred on x + 56 at y 234
// (character_select_join.c, DrawStringTextMulti(-(x + 0x38), 0xEA, ...)). The stat tabs start at y 320.
// (no scene headers: the UI side builds as C++17)

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace gdl::select3d {

// 3x4 matrix in the engine layout (the same type as gdl::scene::Mat34)
using StageMat = std::array<float, 12>;

struct Rect { float x0 = 0, y0 = 0, x1 = 0, y1 = 0; float w() const { return x1 - x0; } float h() const { return y1 - y0; } };

inline constexpr float kColumnX[4] = {0.0f, 112.0f, 288.0f, 400.0f};
inline constexpr float kColumnShown = 112.0f;     // pixels of a 128-wide panel left visible
inline constexpr float kPanelRows = 320.0f;       // S1 + S2
inline constexpr float kMottoY = 234.0f;

// Game-pixel rectangles of player p's column (p 0..3).
Rect column_panel(int p);            // the whole visible panel: x .. x + 112, rows 0 .. 320
Rect column_portrait(int p);         // what the 3D hero replaces: inside the frame (x + 7 .. x + 105), rows 44 .. 306
Rect column_motto(int p);            // the motto's text box (x + 4 .. x + 108, rows 230 .. 254)
float column_centre(int p);          // x + 56
// The heroes are drawn into one picture 512 wide in which each has a pane of 128, wider than his panel: what reaches out of
// his panel ends behind its frame and is never seen in the next one.
float pane_centre(int p);            // 64 + 128 p
Rect column_pane(int p);             // the part of the picture his panel shows: pane_centre +- 56

// Game pixels -> display pixels of the arcade picture at (pic_x, pic_y) with size (pic_w, pic_h).
struct Picture { float x = 0, y = 0, w = 512, h = 384; };
Rect to_display(const Rect& r, const Picture& pic);

// Camera of the stage (one camera for all columns; a long lens so the side columns are seen nearly straight on).
struct Stage {
    float distance = 64.0f;          // camera to the heroes' plane, units
    float xscale = 0, yscale = 0;    // game pixels per (x / z), as MBView
    float xcenter = 256, ycenter = 192;
    float feet_row = 300.0f;         // screen row (from the top) of the feet of a hero of `height`
    float head_room = 0.0f;          // rows above the head
    float units_px = 0;              // game pixels per unit at the heroes' plane
};
// Stage for heroes of `height` units (the tallest hero shown): the hero fills the portrait from feet_row up to
// about row 60 (below the "PLAYER n" header).
Stage make_stage(float height);
// World x of the hero standing in column p (projects to the centre of his pane).
float column_world_x(const Stage& st, int p);
// World y of the feet so that they stand on feet_row.
float feet_world_y(const Stage& st);

// The camera matrices (camera at (0, eye_y, -distance) looking along +z, slightly down).
void stage_camera(const Stage& st, float eye_y, float pitch, StageMat& view, StageMat& cam);

// How a class stands in its column: turned (degrees) so that its weapon stays close to the body, scaled about the feet to
// fill the panel, moved (game pixels) so that the figure with its weapon is centred. Measured from the idle
// animations (gdl_select3d_tool fit CLASS,...); the new and the arcade models hold themselves differently.
inline constexpr float kShowcaseFloor = 258.0f;
struct Framing { float turn = 0, scale = 1, shift = 0, sole_offset = 0; };
Rect showcase_motto(int p);
Framing class_framing(int cls, bool new_model);

// ---- presentation timeline of one column (host clock, seconds)
struct ColumnAnim {
    int shown_class = -1;            // the class asked of the renderer; follows the cursor when the old hero has faded out
    double out_start = -1;           // the cursor moved: the old hero fades out since
    double in_start = -1;            // the shown class is on the picture since (-1: the renderer is still preparing it)
    double class_start = 0;          // the shown class started (animation clock)
    bool chosen = false;
    double chosen_start = -1;
    float yaw = 0;                   // the player's own turn (right stick); 0 = facing the camera, reset for each new hero
    double last = -1;                // time of the previous update (turn integration)
};
struct ColumnPose {
    int cls = -1;
    float yaw = 0;                   // radians about the vertical axis (0 = facing the camera)
    float alpha = 1;                 // transition fade; 0 while the renderer prepares the hero
    float flare = 0;                 // 0..1 flourish when chosen
    bool victory = false;            // play the chosen flourish sequence (VICTORY) once
    double stage_time = 0;           // continuous through confirmation
    double anim_time = 0;            // seconds into the hero's animation
    double clock = 0;                // the caller's clock, running on when the animation changes
    bool raw = false;                // the measuring tool: no framing of the class (class_framing)
};
double showcase_time(const ColumnPose& pose, int player);
// Degrees of additional forward bend, on top of the continuing standing pose.
struct Salute { float chest, head; };
Salute showcase_salute(const ColumnPose& pose);
// Advances the timeline: cls = class under the cursor (-1 = column not shown), chosen = state 5, turn = that player's
// right stick X (-1..1, host-only input; the dead zone is applied here), drawn = the class the renderer last drew in this
// column (-1 none yet; kDrawn: whatever is asked is there). Heroes face the camera until turned.
inline constexpr int kDrawn = -2;
ColumnPose column_update(ColumnAnim& a, int cls, bool chosen, double now, float turn = 0.0f, int drawn = kDrawn);
inline constexpr double kOutSeconds = 0.09, kInSeconds = 0.16;
inline constexpr double kFlareSeconds = 0.9;
inline constexpr float kStickTurnRate = 3.5f;   // radians per second at full right-stick deflection
inline constexpr float kStickDeadzone = 0.20f;
// Stick deflection to turn speed (radians/s): dead zone, then a squared curve for fine control near the centre.
inline float stick_turn_speed(float x) {
    const float m = std::fabs(x);
    if (m <= kStickDeadzone) return 0.0f;
    const float k = std::min(1.0f, (m - kStickDeadzone) / (1.0f - kStickDeadzone));
    return (x < 0 ? -1.0f : 1.0f) * k * k * kStickTurnRate;
}

} // namespace gdl::select3d
