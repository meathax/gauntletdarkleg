#pragma once
// 3D heroes on the character-select screen, UI side (setting select_3d_models). Inside the overlay's ImGui frame, before
// the hero panels (runtime/ui/hero_overlay.cpp draw_select): for every selecting player whose hero the presenter-thread
// renderer (select3d_renderer.cpp) has drawn, the column's portrait is covered by the arcade's own empty panel of that
// player colour (S1_/S2_<col> of /select: frame, "PLAYER n", castle backdrop), the 3D hero, the frame's ornaments again
// over the hero, and the class motto the arcade prints there. Everything else of the screen stays the game's.
// Display only: the game's RAM is only read (hero_roster snapshot). The one input is host-side: each player's right stick
// X turns that player's hero (set_turn); it never reaches the game, which has no right stick.
namespace gdl {
struct PcSettings;
class Platform;
namespace select3d {

// enabled = settings.select_3d_models == "on". side_bands: the arcade picture is a centred 4:3 (as hero_overlay).
void draw(const PcSettings& settings, bool side_bands);
// UI thread, once per loop (beside hero_overlay::service): GDL_SELECT3D_CAPTURE=DIR saves DIR/select3d_<n>p_<k>.ppm, a
// short frame sequence (GDL_SELECT3D_CAPTURE_FRAMES pictures, default 6, GDL_SELECT3D_CAPTURE_STEP seconds apart,
// default 0.25) once every selecting player's column has shown its 3D hero for 2.5 s (diagnostic pictures).
void service(Platform& platform);
// Input thread: player p's (guest slot 0..3) right stick X, -1..1 (0 = released, also when no pad or a menu is open).
void set_turn(int player, float x);

} // namespace select3d
} // namespace gdl
