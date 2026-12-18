#ifndef GDL_CHEATS_H
#define GDL_CHEATS_H
// The PC Cheats tab (docs/cheats.md). One cheat so far: "Unlock all characters".
//
// How the arcade gates its hidden classes (src/ui/character_select_join.c,
// CsJoinersUpdate 0x80084078, the character choice of game state 0x400A): a
// player choosing class c (0..7) who holds Turbo (switch 0x800) gets the hidden
// twin c + 8 (MIN, FAL, JAC, TIG, OGR, UNI, MED, HYE; CS_CHARACTER_NAMES
// 0x80130218) only when PassportClassLevel(player, c) (0x80064590) is at least
// 10, or in game mode 3. Those two calls, at 0x8008419C and 0x80084274, are the
// only callers of PassportClassLevel in the whole program, and their results go
// straight into `slti v0, v0, 0xA` at the return sites 0x800841A4 / 0x8008427C.
//
// The cheat answers that one query: at those two return sites it raises v0 to
// 10 before the comparison, so the game's own code takes the "unlocked" branch
// and loads the twin exactly as for a player who earned it. No guest memory is
// written by the host; passports change only through the game's own saving of
// whatever the player then does, as for a legitimately unlocked class.
//
// The fast block at each return site is refused only while the cheat is on
// (runtime/recomp.h, gdl_block_enter3), so with the cheat off the generated
// code runs exactly as before.
#include <cstdint>

extern "C" {
// Simulation thread only: set from the per-frame input snapshot (runtime/main.cpp),
// read by gdl_block_enter3 and gdl_step_predecoded. 0 = off (the original game).
extern uint8_t gdl_cheat_unlock_characters;
// Simulation thread: forget every player's Turbo twin latch (called when the cheat is turned off).
void gdl_cheat_turbo_reset(void);
}

namespace gdl::cheats {
constexpr uint32_t kSelectLevelReturnA=0x800841A4u; // after jal PassportClassLevel at 0x8008419C
constexpr uint32_t kSelectLevelReturnB=0x8008427Cu; // after jal PassportClassLevel at 0x80084274
constexpr uint32_t kSltiV0Ten=0x2842000Au;          // slti v0, v0, 0xA at both sites
constexpr int64_t kUnlockLevel=10;

// v0 as the select screen's level test should see it at `pc` (raw = the live
// instruction word there). Unchanged unless the cheat is on, pc is one of the two
// return sites and the instruction is still the original comparison.
inline uint64_t select_level(bool enabled,uint32_t pc,uint32_t raw,uint64_t v0){
    const uint32_t site=pc|0x20000000u; // kseg0 / kseg1 spellings of the same code
    if(!enabled||raw!=kSltiV0Ten||(site!=(kSelectLevelReturnA|0x20000000u)&&site!=(kSelectLevelReturnB|0x20000000u)))return v0;
    return int64_t(v0)<kUnlockLevel?uint64_t(kUnlockLevel):v0;
}

// Turbo as a toggle on the select screen. The arcade only shows a twin while
// Turbo is HELD (lw 0($s6); andi ..,0x800 at 0x8008418C and 0x8008425C, $s6 =
// G_PLAYER_SWITCHES + 4*player), so with the cheat on the twins looked absent.
// With the cheat on, each Turbo press flips that player's twin on/off and the
// two tests see the latch instead of the held bit. Site A runs once per frame
// for each choosing player (edge detection); site B reuses the latch.
constexpr uint32_t kTurboTestA=0x8008418Cu,kAndiV1Turbo=0x30630800u; // andi v1, v1, 0x800
constexpr uint32_t kTurboTestB=0x8008425Cu,kAndiV0Turbo=0x30420800u; // andi v0, v0, 0x800
constexpr uint32_t kPlayerSwitches=0x8021D6F0u,kTurboBit=0x800u;
// The fast blocks starting in [first, end) contain the two tests or the two
// level return sites; they are refused while the cheat is on (runtime/recomp.h).
constexpr uint32_t kHookRangeFirst=0x80084170u,kHookRangeEnd=0x80084280u;
struct TurboLatch{bool twin[4]{},held[4]{};};
// The select hook and roster poll run on the simulation thread. A fresh
// player must not inherit the previous occupant's twin or held-button edge.
inline TurboLatch turbo_latch{};
inline void forget_turbo(TurboLatch &l,uint32_t joined,uint32_t game_state){
    for(unsigned p=0;p<4;++p)
        if(!(joined&(1u<<p))||(game_state&0xF000u)==0x8000u)l.twin[p]=l.held[p]=false;
}
// Returns the register value the andi at `pc` should see; `reg` is v1 at site A, v0 at site B.
inline uint64_t select_turbo(TurboLatch &l,uint32_t pc,uint32_t raw,uint64_t s6,uint64_t reg){
    const uint32_t site=pc&~0x20000000u;
    const bool a=site==kTurboTestA&&raw==kAndiV1Turbo,b=site==kTurboTestB&&raw==kAndiV0Turbo;
    if(!a&&!b)return reg;
    const uint32_t off=(uint32_t(s6)&~0x20000000u)-kPlayerSwitches;
    if(off%4u||off/4u>=4u)return reg;
    const unsigned p=off/4u;
    if(a){
        const bool held=(reg&kTurboBit)!=0;
        if(held&&!l.held[p])l.twin[p]=!l.twin[p];
        l.held[p]=held;
    }
    return l.twin[p]?(reg|kTurboBit):(reg&~uint64_t(kTurboBit));
}

// The twins in the cursor cycle: Left/Right past either end of the row of eight
// also flips the player's twin latch, so with the cheat on the cursor walks a
// carousel of sixteen heroes (Warrior..Jester, Minotaur..Hyena) without Turbo.
// `slti v0, s1, 8` at 0x80084174 is reached from Right (s1+1, 0x80084170), Left
// (s1-1, delay slot 0x8008416C) and the already-wrapped Up/Down paths (beql /
// bltzl delay slots); s1 == 8 or -1 there only when Right/Left stepped off the row.
constexpr uint32_t kChoiceClamp=0x80084174u,kSltiV0S1Eight=0x2A220008u;
inline void select_wrap(TurboLatch &l,uint32_t pc,uint32_t raw,uint64_t s6,uint64_t s1){
    if((pc&~0x20000000u)!=kChoiceClamp||raw!=kSltiV0S1Eight)return;
    const int32_t choice=int32_t(uint32_t(s1));
    if(choice!=8&&choice!=-1)return;
    const uint32_t off=(uint32_t(s6)&~0x20000000u)-kPlayerSwitches;
    if(off%4u||off/4u>=4u)return;
    l.twin[off/4u]=!l.twin[off/4u];
}
}

#endif
