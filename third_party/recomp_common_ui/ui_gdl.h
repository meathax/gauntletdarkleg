// GDL adaptation of the recomp-common widgets (see ADAPTATIONS.md): the hooks the
// PC settings menu uses to dress the widgets in the game's own look. ui.h stays
// the unmodified upstream header; these are implemented in ui.cpp.
#pragma once

#include "ui.h"

namespace ui {

// A palette that replaces the built-in light/dark ones (null restores them). The
// pointed-to palette must outlive its use.
void set_palette(const Palette* palette);
// The two text roles. Null keeps the font load_fonts() chose for that role.
void set_fonts(ImFont* regular, ImFont* semibold);
ImFont* font(Font role);
// Increases each time load_fonts() rebuilds the font atlas (fonts and custom
// rectangles added after it must then be added again).
unsigned fonts_generation();
// Corner rounding of buttons, fields, chips and the focus ring, as a fraction of
// the upstream radii (1 = upstream pills, 0.2 = bevelled tablets).
void set_rounding(float fraction);
// Bevel: a dark rim and a light top edge round buttons, fields and chips.
void set_bevel(bool bevel);

// Show a preview when the current settings do not match any selectable item.
bool dropdown(const char* id, const std::vector<std::string>& labels, int& index, float width, const char* unselected_label);
// ... with entries that cannot be chosen: disabled[i] true draws entry i greyed, and pressing it does nothing
// (what this PC's hardware cannot run). A shorter `disabled` leaves the remaining entries enabled.
bool dropdown(const char* id, const std::vector<std::string>& labels, int& index, float width, const char* unselected_label, const std::vector<bool>& disabled);
// The entry highlighted (mouse hover first, else keyboard / controller focus) in the open list of the dropdown `id`
// of the current window during this frame; -1 while its list is closed. Call after that dropdown (the options menu
// previews the highlighted choice).
int dropdown_highlight(const char* id);

}

// Embedded OFL fonts (third_party/fonts, generated into the build by
// tools/embed_files.py). Size 0 when the build has none.
extern "C" {
extern const unsigned char gdl_font_body[];
extern const unsigned gdl_font_body_size;
extern const unsigned char gdl_font_label[];
extern const unsigned gdl_font_label_size;
}
