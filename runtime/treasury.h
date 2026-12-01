#ifndef GDL_TREASURY_H
#define GDL_TREASURY_H
// The Treasury (docs/gold_economy.md): what each saved hero has earned in gold over its whole life, kept
// beside the save as <saves>/treasury.txt. A hero is its name and passport code (save_profile.h).
//
//  - hoard: every gold piece the hero ever picked up or was paid (spending never lowers it). It sets the
//    hero's Hoard rank, and each rank gives a small permanent perk (rank_perks).
//  - cleared: the levels (id realm<<8 | index) the hero has finished, so a level's first-clear bounty
//    is paid once and replays pay the smaller one.
//
// Any thread (one mutex). Every change is written at once (atomic replace). An empty path keeps nothing on
// disk (tests, replays, online parties).
#include <cstdint>
#include <filesystem>
#include <string>

namespace gdl::treasury {

constexpr int kRanks=6;
// Lifetime gold for each rank: about one first clear of the whole game reaches Legend (docs/gold_economy.md).
constexpr uint64_t kRankGold[kRanks]={0,5000,20000,60000,150000,300000};
const char *rank_name(int rank);           // "Pauper" .. "Legend"
int rank_of(uint64_t hoard);               // 0..5
uint64_t next_rank_gold(uint64_t hoard);   // gold the next rank needs (0 at Legend)

// What a rank gives (each rank keeps the perks of the ranks below it).
struct Perks {
    float drop_chance=1.0f;     // Scavenger: enemies and generators drop gold 25% more often
    float price=1.0f;           // Treasure Hunter: health and continues cost 10% less
    float death_loss=0.10f;     // Gold Baron: a death costs 5% of the purse instead of 10%
    bool free_continue=false;   // Dragon's Hoard: the first continue of each level is free, at full health
    float bounty=1.0f;          // Legend: level bounties pay 25% more
};
Perks rank_perks(int rank);
// One line per rank for the Load Game list and the docs.
const char *rank_perk_text(int rank);

void open(const std::filesystem::path &folder);   // empty: nothing kept on disk
void wipe();                                      // New Game
void forget(const std::string &name);             // a hero was deleted
uint64_t hoard(const std::string &name,const std::string &code);
// Adds gold to the hero's hoard; returns the rank reached when this crossed a rank line, else -1.
int add_hoard(const std::string &name,const std::string &code,uint64_t gold);
bool cleared(const std::string &name,const std::string &code,uint32_t level);
void mark_cleared(const std::string &name,const std::string &code,uint32_t level);
// The game's 51 levels (realms 1-11; the tutorial and the secret treasure rooms are extras): progress counts these.
constexpr int kLevels=51;
bool counted_level(uint32_t level);
int cleared_count(const std::string &name,const std::string &code);
uint64_t generation();                            // changes with every change (UI refresh)
}
#endif
