#ifndef GDL_GOLD_PROGRESS_H
#define GDL_GOLD_PROGRESS_H
// What the gold progress UI says (docs/gold_economy.md, "On screen"): a hero's Hoard rank, the way to the next
// rank and the levels cleared, and the lines of a level bounty. Text only (no ImGui), so it is unit tested;
// runtime/ui/gold_hud.* draws it. Words: "Gold" is the purse a hero spends, "Hoard" the lifetime total.
#include "gold_rules.h"
#include "treasury.h"
#include <cstdint>
#include <string>
#include <vector>

namespace gdl::gold_progress {

// 61250 -> "61,250".
std::string grouped(uint64_t n);

struct Progress {
    int rank=0;
    uint64_t hoard=0;
    uint64_t floor=0, next=0;     // gold of this rank and of the next (next 0: Legend, the last rank)
    float fraction=1.0f;          // of the way from this rank to the next (1 at Legend)
    int cleared=0, levels=treasury::kLevels;
};
Progress of(uint64_t hoard,int cleared);
Progress of_hero(const std::string &name,const std::string &code);   // from the Treasury

// One line, as long as the room allows:
//   Full:  "Gold Baron · Hoard 61,250 / 150,000 to Dragon's Hoard · 38 of 51 levels cleared"
//   Short: "Gold Baron · Hoard 61,250 / 150,000 · 38/51 levels"
//   Tight: "Gold Baron · 38/51 levels"
// At Legend: "Legend · Hoard 312,400 · every rank reached · 51 of 51 levels cleared" (shorter forms alike).
enum class Detail { Full, Short, Tight };
std::string line(const Progress &p,Detail detail);
// The pieces separately (the UI draws the rank name in its own lettering): "Hoard 61,250 / 150,000 to Dragon's
// Hoard" ("Hoard 312,400 · every rank reached" at Legend) and "38 of 51 levels cleared".
std::string hoard_text(const Progress &p,bool short_form=false);
std::string levels_text(const Progress &p,bool short_form=false);

// A level bounty as board lines: "Clear" (or "Boss slain"), "No deaths", "Slayer", and "Legend bonus" when the
// rank perk added to the sum. Zero parts are left out. detail: "120 kills · 10 generators" for Slayer.
struct Row { std::string label, detail; int gold=0; };
std::vector<Row> bounty_rows(const gold::BountyNote &note);
// "FIRST CLEAR!" or "Replay" (a secret room's first visit: "FIRST VISIT!").
std::string bounty_tag(const gold::BountyNote &note);

}
#endif
