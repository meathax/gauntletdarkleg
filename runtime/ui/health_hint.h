#ifndef GDL_UI_HEALTH_HINT_H
#define GDL_UI_HEALTH_HINT_H
// Health top-up prompt (setting health_hint): in free play with gold-priced health, just under a player's HEALTH
// number in the arcade HUD plate, the button that buys health for them (their bound controller button in their
// controller's style, or their bound key as a keycap) and "Buy" in the HD HUD lettering, centred on the HEALTH column.
//  - smart (default) and always: whenever that player is in a level and their gold covers the price. While their
//    health is low (kLow) "Buy" glows with a slow heartbeat.
//  - off: never.
// A pick-up card rising over the plate hides it until the card has gone. A purchase (gold down by the price and health
// up in the same poll) flashes, lets a few embers rise and floats "+N" up in the hero's colour. Host-drawn over the
// game; never touches the game.
#include "imgui.h"
#include <array>
#include <cstdint>
#include <string>

namespace gdl::health_hint {

constexpr int kLow = 400;     // health under this is "low" (heroes start at 884 and lose about 1 a second)
constexpr int kRearm = 600;   // health back over this lets the next low spell beat again
constexpr int kKeep = 480;    // a shown hint stays until health is back over this (no flicker around kLow)
constexpr int kCritical = 150; // under this the heart keeps a slow beat and the hint does not dim

enum class Device { None, Xbox, PlayStation, Nintendo, KeyboardP1, KeyboardP2 };
enum class Mode { Off, Smart, Always };
Mode mode_of(const char *setting);   // "off" / "always" / anything else smart

struct Seat {
    bool in_level = false;            // in the game and alive in a level (not a board, a continue, a menu)
    int health = 0, gold = 0;
    Device device = Device::None;     // what this player buys with (None: nothing can buy for them: no hint)
    std::string binding;              // their Buy health binding: a controller token (gamepad_bindings.h) or an SDL key name
    bool card = false;                // a pick-up card is over their plate (the prompt stands aside)
};

// UI thread, every frame the game is shown (not under menus). `price` < 0: health is not sold for gold (coins, or
// gold-priced health off): no hint. `side_bands`: the arcade picture (and its 4:3 HUD) is a centred 4:3 of the
// full height. Draws on `list`.
// `anchors` (the Minimal HUD, ui/split_hud.h): instead of the arcade plates, player n's hint sits centred on
// anchors[n].x just above anchors[n].y (their strip's HEALTH column and top); a player not in `anchor_mask` has none.
void draw(ImDrawList *list, ImVec2 pos, ImVec2 size, float ui_scale, bool side_bands, Mode mode, int price,
          const std::array<Seat, 4> &seats, uint64_t now_ms, const std::array<ImVec2, 4> *anchors = nullptr,
          unsigned anchor_mask = 0);
// A purchase the game refused for want of gold (console::take_refusal): that player's hint shows the price in red
// with how much gold is missing, shaking once, for a moment. UI thread.
void refused(int player, int price, int gold, uint64_t now_ms);
// Something is shown or animating (keeps the overlay frame running).
bool wanted(uint64_t now_ms);
// Forget per-session state (a board reset / New Game): the next hint says "Buy health" again.
void reset();
// Every player has seen a hint this session (no "Buy health" words). Diagnostic and tests.
void mark_seen();

}
#endif
