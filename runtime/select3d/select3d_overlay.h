#pragma once
// 3D heroes on the character-select screen, UI side. Inside the overlay's ImGui frame, before the hero panels
// (runtime/ui/hero_overlay.cpp draw_select): every selecting player's column is covered by the empty panel of that player
// colour (S1_/S2_<col> of /select, or its redrawing in the HD HUD pack: frame, "PLAYER n", castle backdrop); the hero drawn
// by the presenter-thread renderer (select3d_renderer.cpp) stands in front of it, with the class motto the arcade prints
// there. The setting character_models chooses the new or the arcade models. Everything else of the screen stays the game's,
// and with the arcade's own renderer (scene_source off: Arcade Original, the stock view) so do its painted heroes.
// Display only: the game's RAM is only read (hero_roster snapshot). The one input is host-side: each player's right stick
// X turns that player's hero (set_turn); it never reaches the game, which has no right stick.
namespace gdl {
struct PcSettings;
class Platform;
namespace select3d {

// side_bands: the arcade picture is a centred 4:3 (as hero_overlay).
// Returns false while live columns are still waiting for their first picture.
// plaque_mask: bit p set when hero_overlay::draw_select draws a plaque in column p (suppresses overlapping motto).
bool draw(const PcSettings& settings, bool side_bands, bool under_transition = false, unsigned plaque_mask = 0);
// UI thread, every frame: on the title and before the first hero of a select screen, gets panels and renderer ready.
// start_class: the class of the hero a start would bring (called at most ten times a second), loaded ahead; -1 none.
// Optional pixel_w / pixel_h: actual window pixel dimensions before ImGui has its first frame (avoids HiDPI / borderless boot rebuilds).
void prepare(const PcSettings& settings, bool side_bands, int (*start_class)(), int pixel_w = 0, int pixel_h = 0);
// UI thread stopped, before static destructors run: joins any panel build job and frees panel textures.
void shutdown();
// UI thread, once per loop (beside hero_overlay::service): GDL_SELECT3D_CAPTURE=DIR saves DIR/select3d_<n>p_<k>.ppm, a
// short frame sequence (GDL_SELECT3D_CAPTURE_FRAMES pictures, default 6, GDL_SELECT3D_CAPTURE_STEP seconds apart,
// default 0.25) once every selecting player's column has shown its 3D hero for 2.5 s (diagnostic pictures).
void service(Platform& platform);
// Input thread: player p's (guest slot 0..3) right stick X, -1..1 (0 = released, also when no pad or a menu is open).
void set_turn(int player, float x);

} // namespace select3d
} // namespace gdl
