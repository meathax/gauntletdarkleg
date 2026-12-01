#ifndef GDL_UI_HEALTH_HINT_H
#define GDL_UI_HEALTH_HINT_H
// Health top-up hint (setting health_hint): in free play with gold-priced health, a small pill above a player's
// plate in the arcade HUD, over its HEALTH number, says that this player can buy health now: the button that
// buys it (Y / triangle / X, or the H / Keypad 4 keycap), a heart in the hero's colour and the price with a coin.
//  - smart (default): only while that player's health is low (kLow) and their gold covers the price. It eases in
//    with two heartbeats, settles, dims after a few seconds, and does not beat again until the health has
//    recovered (kRearm) and fallen again. The first one a player sees in a session also says "Buy health".
//  - always: whenever that player is in a level and can pay (dim unless health is low).
//  - off: never.
// A purchase (gold down by the price and health up in the same poll) flashes the pill, lets a few embers rise and
// floats "+N" up in the hero's colour, then the pill goes. Host-drawn over the game; never touches the game.
#include "imgui.h"
#include <array>
#include <cstdint>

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
};

// UI thread, every frame the game is shown (not under menus). `price` < 0: health is not sold for gold (coins, or
// gold-priced health off): no hint. `side_bands`: the arcade picture (and its 4:3 HUD) is a centred 4:3 of the
// full height. Draws on `list`.
void draw(ImDrawList *list, ImVec2 pos, ImVec2 size, float ui_scale, bool side_bands, Mode mode, int price,
          const std::array<Seat, 4> &seats, uint64_t now_ms);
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
