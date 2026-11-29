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
}

#endif
