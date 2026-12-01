#ifndef GDL_GOLD_RULES_H
#define GDL_GOLD_RULES_H
// Gold rules (docs/gold_economy.md): what a hero gains from a level and what a death costs, all in gold.
// Local free play only (never in an online party or an attract demo). Everything works through the game's
// own code and data:
//
//  - Enemy and generator drops. MissileHitCreature (0x8008D538) and MissileHitObject (0x8008D3D4) are hooked
//    at their entries; a kill rolls a drop by the enemy's tier (its kind's animation file names the enemy).
//    A drop is a real coin of the level (COIN_BRONZE / SILVER / GOLD, every level has the three) made with the
//    game's ItemSpawn (0x8003D48C) at the enemy's feet, its value set to the drop. Any player can grab it.
//  - Level bounty. When a player takes the exit (record +0x7C4), the level pays: a clear bonus (full on the
//    hero's first clear of that level, a quarter on replays; boss levels pay more), +1 a kill and +5 a
//    generator destroyed this level, and an Untouched bonus for no deaths. The game's own "+N GOLD" pop-up
//    and gold sound show it (PickupPopupAdd 0x80019D28, the gold sound 0x8004B69C).
//  - Death. Dying (the continue offer, state 11) costs 10% of the purse. Continues in the same level cost
//    1x, 2x, 3x, then 4x the health price (console_play.h still makes a broke continue free at half health).
//  - The Hoard (treasury.h): gold picked up or paid counts toward the hero's lifetime hoard and its rank.
//
// Guest calls (ItemSpawn, the pop-up, the sound) run at PlayerUpdate's entry (0x80020280), the place where
// console_play.cpp already runs the game's save commit: ra (and sp, for ItemSpawn's matrix) is saved, the call
// returns to the entry, and the registers are put back.
//
// RNG: drops are decided only from guest state (the level, the creature's slot, the player's kill count and
// the game clock), so a run replays the same.
#include "console_play.h"
#include "treasury.h"
#include <array>
#include <cstdint>
#include <string>
#include <vector>

struct recomp_context;
extern "C" {
// Simulation thread. Read by gdl_block_enter3 (recomp.h): the two kill hooks' entry blocks are refused.
extern uint8_t gdl_gold_hooks;
}

namespace gdl::gold {
constexpr uint32_t kMissileHitCreature=0x8008D538u, kMissileHitCreatureRaw=0x27BDFFD8u; // (player rec, creature, type, killed, magic)
constexpr uint32_t kMissileHitObject=0x8008D3D4u, kMissileHitObjectRaw=0x27BDFFB8u;     // (player rec, object, killed)
constexpr uint32_t kItemSpawn=0x8003D48Cu, kPickupPopupAdd=0x80019D28u, kSoundGold=0x8004B69Cu;
constexpr uint32_t kLevelId=0x8021CBE8u, kLevelMode=0x8021CE90u, kLevelState=0x8021D16Cu, kBossFollow=0x801570E4u;
constexpr uint32_t kGameClock=0x8021CF58u;
constexpr uint32_t kLevelHeader=0x8022BFF0u, kDefsAt=0x64u, kDefCountAt=0x70u;
constexpr uint32_t kItems=0x8021CDA8u, kItemCount=0x8021CDA0u, kItemCapacity=0x8021CDA4u, kItemStride=0xD8u;
constexpr uint32_t kKindFiles=0x80226590u;          // gaddr[41]: animation file of each creature kind
constexpr uint32_t kCreatures=0x80220BB0u, kCreatureSize=0x368u;
// Player record fields.
constexpr uint32_t kKills=0x1CCu, kGenerators=0x1D0u, kKillsStart=0x1E8u, kGeneratorsStart=0x1ECu;
constexpr uint32_t kGoldGot=0x8B0u, kExitTaken=0x7C4u;
// Item fields.
constexpr uint32_t kItemFlags=0xACu, kItemOwner=0xB3u, kItemValue=0xC8u, kPos=0x2Cu;

// ---- Tuning (docs/gold_economy.md gives the census and the bot measurement these come from).
struct Drop { int chance_pct, min, max; };
// Enemy tiers: 0 fodder (rats, grunts, spiders, snakes), 1 soldiers (knights, lizards, mummies, scorpions,
// hounds...), 2 brutes (sorcerers, demons, trolls, golems), 3 Death.
constexpr Drop kTierDrop[4]={{12,10,25},{20,20,50},{35,50,120},{75,100,250}};
constexpr Drop kGeneratorDrop={35,25,60};
constexpr int kClearBonus=300, kBossBonus=1500, kUntouchedBonus=250, kReplayDivisor=4;
constexpr int kPerKill=2, kKillCap=300, kPerGenerator=5, kGeneratorCap=60;
constexpr int kContinueMultiplierMax=4;
constexpr int kSpareItemSlots=24;                   // a drop is paid straight to the killer when fewer slots are free

// The tier of an enemy from a name in its kind's file ("RAT1", "GRU_ARROW", "KNI..."): 0..3, -1 unknown.
int tier_of_name(const std::string &token);
// Whether a level (realm << 8 | index) ends with a realm boss.
bool boss_level(uint32_t level);
// Deterministic roll for a drop: 0 (no drop) or the gold, a multiple of 5.
int roll_drop(const Drop &d,float chance_scale,uint64_t seed);
// The bounty of a level for one player.
struct Bounty { int clear=0, slayer=0, untouched=0, total=0; };
Bounty bounty(bool boss,bool secret,bool first_clear,int kills,int generators,int deaths,float scale);

// ---- Host control (simulation thread).
struct Hero { std::string name,code; };      // empty name: the slot has no saved hero (no hoard, no first clears)
void set_active(bool on);                     // local free play in a level-playing session
bool active();
void set_heroes(const std::array<Hero,4> &heroes);
// Every host poll: deaths, exits, level changes and the hoard. Returns lines for the log.
std::vector<std::string> poll(const console::Ram &ram);
// Rank-ups since the last call (player slot, rank) for a notice.
struct RankUp { int player=-1; std::string name; int rank=0; };
std::vector<RankUp> take_rank_ups();
// Bounties paid since the last call, oldest first (the level-end board, runtime/ui/gold_hud.h). At most
// kBountyNotes are kept; older ones are dropped.
struct BountyNote {
    int player=-1; std::string name;          // name: the saved hero ("" without one)
    uint32_t level=0; Bounty parts;
    bool first_clear=true, boss=false, secret=false;
    int kills=0, generators=0;
};
constexpr size_t kBountyNotes=16;
std::vector<BountyNote> take_bounties();
// Forget everything about the running game (board reset, New Game, a party).
void reset();

// ---- Prices (console_play.cpp, simulation thread).
int continue_price(int player,int base);      // 0: a free full-health continue (Dragon's Hoard)
int health_price(int player,int base);
void note_continue(int player,int price);     // a continue was paid with `price` gold

// ---- Guest calls at PlayerUpdate's entry (console_play.cpp).
struct Call {
    uint32_t fn=0; uint32_t a[4]{};
    bool matrix=false; float pos[3]{};        // ItemSpawn: a1 = a matrix at this position on the guest stack
    int value=0; uint32_t level=0;            // ItemSpawn: the coin's gold; the level it was made for
    int player=-1;                            // a drop's killer (paid directly if the coin cannot be made)
};
bool has_call();
// The next call that can run now (a drop that cannot be made is paid to the killer instead). false: none.
bool next_call(const console::Ram &ram,Call &out);
void call_returned(const console::Ram &ram,const Call &call,uint32_t v0);

// gdl_step_predecoded (through console::step), before the instruction at pc runs. Never transfers.
void step(struct ::recomp_context *ctx,const console::Ram &ram,uint32_t pc,uint32_t raw);

// Counters since start (tests, log).
struct Stats { int drops=0, drop_gold=0, paid_direct=0, bounties=0, bounty_gold=0, deaths=0, death_gold=0; };
Stats stats();
}
#endif
