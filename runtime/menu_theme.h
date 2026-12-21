#ifndef GDL_MENU_THEME_H
#define GDL_MENU_THEME_H
// The look of the PC settings menu: Gauntlet Dark Legacy's own colours, fonts
// and ornaments. Art and the game's title font are read at run time from the
// user's disk image (roms/gauntdl.img) and kept in memory only; nothing from
// the game is stored in this repository or written to disk. Without the disk
// (settings-only window started elsewhere, a damaged image) every piece has a
// drawn fallback, so the menu always looks complete.

#include "imgui.h"
#include "ui.h"
#include <cstdint>
#include <string>
#include <vector>

namespace gdl::menu_theme {

// Pieces of game art the menu can draw.
enum class Art {
    Logo,        // /static LOGO_B: the Gauntlet Dark Legacy logo
    Scroll,      // /static TEXTSCROLL: the gold parchment text scroll
    ScrollRed,   // /static RED_TEXTSCROLL
    Crest,       // /shop S2_MID: pewter crest with a skull
    Arch,        // /shop SHP_BORDER_TOP: pewter arch with a jewel
    Claws,       // /shop S3_LOWR_BORDR: pewter claws (lower border; not loaded at present)
    Plaque,      // /shop SELECT_BOARDER: pewter plaque (not loaded at present)
    AchievementEmblems, // achievement IDs followed by tier stars and locks
    HudItems,    // the minimal HUD icons: 80 x 104 cells (key, potion, runestone, gold, heart, quest, ...)
    Count
};

void companion_panel(ImDrawList* list, ImVec2 a, ImVec2 b, float scale);
void companion_art(ImDrawList* list, ImVec2 a, ImVec2 b, bool book=false);
void draw_achievement_emblem(ImDrawList *list, int id, int tier, bool unlocked, ImVec2 a, ImVec2 b, ImU32 tint);

struct Image {
    ImTextureRef texture;
    ImVec2 uv0, uv1;
    float width = 0, height = 0;  // source pixels
    bool valid = false;
};

// Reads the art from `disk_image` once per process (empty: the default
// roms/gauntdl.img beside the working directory is not guessed; nothing loads)
// and adds it to the current ImGui context's font atlas. Call outside an ImGui
// frame; repeated calls are cheap. Never throws.
void ensure_loaded(const std::string &disk_image);
// Diagnostic: GDL_MENU_ART=0 forces the drawn fallback.
bool game_art_loaded();
std::string art_status();  // one line for the About page

Image image(Art art);
// The logo at a whole number of screen pixels per source pixel (the biggest that fits max_w x max_h,
// nearest-neighbour, on whole screen pixels): hard-edged, never blurred. `top_center` is the middle of
// its top edge. False (nothing drawn) when there is no logo or not even 1x fits: draw image(Art::Logo).
bool draw_logo_pixel_perfect(ImDrawList *list, ImVec2 top_center, float max_w, float max_h, ImU32 tint,
                             ImVec2 *min = nullptr, ImVec2 *max = nullptr);
// The game's title lettering (FONT32 from /static, with Cinzel for characters
// it lacks), or Cinzel alone.
ImFont *title_font();
// Grenze Gotisch, a readable blackletter (achievement pop-up); the title font if it is missing.
ImFont *gothic_font();
// The HD HUD's 16 x 8 ASCII glyph atlas (a31e5e1ec700002b, same texture used by the HUD Kills tally).
Image hud_font_atlas();
const ui::Palette &palette();
// Applies the palette, shapes and fonts to the widgets (call each frame before drawing).
void apply();

// ---- Drawing helpers (screen coordinates; `s` = ui::scale()).
// A carved-stone panel with a pewter rim.
// opacity < 1 lets the paused game show through (the options menu over a game session).
void stone_panel(ImDrawList *list, ImVec2 a, ImVec2 b, float rounding, bool raised = true, float opacity = 1.0f);
// The window frame: pewter double rim, gold corner studs.
void frame(ImDrawList *list, ImVec2 a, ImVec2 b);
// A gold filigree corner bracket at `corner`, its arms going along `dir` (+-1, +-1), `size` pixels long.
void filigree(ImDrawList *list, ImVec2 corner, ImVec2 dir, float size, ImU32 color);
// Menu atmosphere over the backdrop: torch glow from below, dark edges and drifting embers (t in seconds).
void atmosphere(ImDrawList *list, ImVec2 display, double t, float strength = 1.0f);
// A thin gold rule with a diamond in the middle, fading at both ends.
void rule(ImDrawList *list, float x0, float x1, float y, ImU32 color);
// A parchment scroll stretched over [a,b] (game TEXTSCROLL or drawn).
void scroll(ImDrawList *list, ImVec2 a, ImVec2 b, Art art = Art::Scroll, float alpha = 1.0f);
// Image stretched with its left/right `cap` source pixels kept unscaled-in-width.
void three_slice(ImDrawList *list, const Image &image, ImVec2 a, ImVec2 b, float cap_pixels, ImU32 tint = IM_COL32_WHITE);
void draw_image(ImDrawList *list, const Image &image, ImVec2 a, ImVec2 b, ImU32 tint = IM_COL32_WHITE,
                ImVec2 src0 = ImVec2(0, 0), ImVec2 src1 = ImVec2(1, 1));
// A small vector icon for a settings page (page IDs as PcMenu::select_page).
void page_icon(ImDrawList *list, int page, ImVec2 center, float size, ImU32 color);
// A gem marking a changed row.
void gem(ImDrawList *list, ImVec2 center, float radius, ImU32 color);

// Pictures of one texture bank of the disk image (e.g. "/players/sel/yel"), decoded as the menu art
// (RGBA, IM_COL32 order). Entries not found stay empty. In memory only. Never throws.
struct BankPicture { int w = 0, h = 0; std::vector<uint32_t> rgba; };
bool read_bank_pictures(const std::string &disk_image, const std::string &bank, const std::vector<std::string> &names,
                        std::vector<BankPicture> &out);

// ---- Button prompts.
// Before / After: the trigger buttons (LT / RT) the options menu's preview compare is held on.
enum class Prompt { Confirm, Back, PagePrev, PageNext, Alternate, Extra, Menu, Start, Select, Before, After, LeftStick, RightStick };
enum class Pad { Xbox, PlayStation, Nintendo, Generic };
// Width of the glyph drawn for a prompt on a controller. Draws when list != null.
float pad_glyph(ImDrawList *list, ImVec2 at, float height, Prompt prompt, Pad pad);
// Width of a keyboard keycap with `key`. Draws when list != null.
float keycap(ImDrawList *list, ImVec2 at, float height, const char *key);

}

#endif
