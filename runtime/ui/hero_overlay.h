#ifndef GDL_UI_HERO_OVERLAY_H
#define GDL_UI_HERO_OVERLAY_H
// Display-only overlays of the PC front end (docs/pc_front_end.md, "Hero panels"):
//  - on the arcade's own character-select screen (game state 0x400A), only when the picture fills
//    the width (no free side bands), a small name / description strip in each selecting player's
//    column; with side bands nothing is drawn (the arcade's bottom HUD shows class and statistics);
//  - on the title screen, "Your Heroes": cards of the heroes saved in the cabinet's NVRAM, with a
//    picture of their last adventure (captured by the host when the game saves the hero).
// Neither ever filters, delays or injects game input: the select panel takes no input at all, and
// the title cards only see events while the title screen is up (the game gets no input then).
// Data: runtime/hero_roster.* (read-only guest RAM / NVRAM).

#include <SDL3/SDL_events.h>
#include <array>
#include <string>

namespace gdl {
class Platform;
namespace hero_overlay {

// True while players are choosing on the select screen (UI thread, any frame; also gates select3d).
bool select_wanted();
// Bitmask of columns where draw_select renders a compact strip plaque (so select3d can omit its overlapping motto).
unsigned select_plaque_mask(float ui_scale, bool side_bands, unsigned ai_mask = 0);
// Inside an ImGui frame. `side_bands`: the arcade picture is a centred 4:3 (aspect "original" or
// widescreen), so the space beside it is free.
// `slot_prompts`: per player slot, -1 or the glyph style (0 Xbox, 1 PlayStation, 2 Nintendo) of the controller whose
// LB / RB moves that choosing player to another free slot (Platform, "Player slot"): "LB < n > RB" under the heading.
void draw_select(float ui_scale, bool side_bands, const std::array<int, 4> &slot_prompts = {{-1, -1, -1, -1}}, unsigned ai_mask = 0);
// The title's hero cards (inside the title's ImGui frame, after FrontEnd::draw). `visibility` is
// the title's idle fade (0..1).
void draw_title(float ui_scale, float visibility);
// The title's couch-join slots (FrontEnd::slot_area), set before draw_title: the column ends above
// them when they sit beside the picture, and starts below them when they are a row along the top.
void set_title_slot_area(bool on, bool sides, float top, float bottom);
// Title-screen events (keyboard Tab / I, controller LB / RB / Y, the mouse over the cards).
// True: consumed (the details view is modal while open).
bool title_process_event(const SDL_Event &event);
bool title_details_open();
void close_details();
// UI thread, once per loop: thumbnail captures, sidecar notes, diagnostic pictures
// (GDL_HERO_UI_CAPTURE=DIR saves DIR/hero_select_<n>p.ppm, DIR/hero_title.ppm, DIR/hero_title_details.ppm).
void service(Platform &platform);
// Where thumbnails live: <save folder>/heroes (empty: none are stored).
std::string heroes_folder();
// UI thread stopped, before the static destructors run: waits for the picture jobs still running, so none of
// them works against statics that are being destroyed.
void shutdown();

}
}
#endif
