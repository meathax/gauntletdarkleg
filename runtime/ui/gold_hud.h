#ifndef GDL_UI_GOLD_HUD_H
#define GDL_UI_GOLD_HUD_H
// Gold progress on screen (docs/gold_economy.md, "On screen"), host-drawn over the game:
//  - the level bounty on the level-end board (game state 0x4011): a panel in each paid player's column with
//    "Clear 300 / No deaths 250 / Slayer 340", the total and a FIRST CLEAR! or Replay tag, numbers counting up.
//    A bounty whose board does not come (a co-op partner still playing) shows as a timed card instead;
//  - a rank-up banner: the rank emblem stamping in, "SCAVENGER!" and the rank's perk, one at a time;
//  - the hero's progress (emblem, "Gold Baron · Hoard 61,250 / 150,000 to Dragon's Hoard · 38 of 51 levels
//    cleared", a bar) for the pause menu and the Load Game rows.
// Art: our own HD emblems, coin and chest (tools/ui_art/make_gold_art.py -> assets/ui/gold_art.webp, embedded).
// Text: the menus' own fonts (Grenze Gotisch, the title lettering, Alegreya), never scaled pictures of letters.
#include "gold_progress.h"
#include "gold_rules.h"
#include "imgui.h"
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace gdl::gold_hud {

struct Seat { std::string name, code; int gold=-1; };   // a seat's saved hero ("" none) and purse (-1 unknown)

// Simulation thread, every host poll of a play session (main.cpp console_play_poll).
void feed(uint32_t game_state,const std::array<Seat,4> &seats,std::vector<gold::BountyNote> bounties,
          std::vector<gold::RankUp> rank_ups);
void clear();                       // a board reset / New Game: nothing pending is shown

// UI thread. `now_ms`: SDL_GetTicks (any steady millisecond clock).
bool wanted(uint64_t now_ms);       // something is on screen now (keeps the overlay frame running)
bool take_chime();                  // a rank-up banner has just begun (the platform plays a sound)
// Over the game, on the foreground list. `side_bands`: the arcade picture is a centred 4:3 (as hero_overlay).
void draw(ImDrawList *list,ImVec2 pos,ImVec2 size,float ui_scale,bool side_bands,uint64_t now_ms);

// ---- Pieces for the menus (inside their ImGui frame, `s` = their scale).
// The rank emblem (HD art; a drawn medallion when the art is missing), centred, `size` pixels square.
void emblem(ImDrawList *list,ImVec2 center,float size,int rank,float alpha=1.0f);
// One progress line with its bar, no emblem: the longest wording that fits `width`. Returns the height used.
float progress_line(ImDrawList *list,ImVec2 at,float width,float s,const gold_progress::Progress &p,float alpha=1.0f);
// The pause menu's card for `player`'s saved hero: emblem, rank, purse and hoard, bar, levels. Centred under
// `top_center`, at most `width` wide. Returns the height used (0: that seat has no saved hero, nothing drawn).
float pause_card(ImDrawList *list,ImVec2 top_center,float width,float s,int player);
}
#endif
