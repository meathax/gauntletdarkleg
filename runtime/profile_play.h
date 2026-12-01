#ifndef GDL_PROFILE_PLAY_H
#define GDL_PROFILE_PLAY_H
// Named heroes in the running game (docs/save_game.md). Each player slot can hold a "seat": the hero
// (runtime/save_profile.h) that slot plays. Hooks at fixed guest PCs (the generated code refuses the fast
// block, then gdl_step_predecoded calls step() before each instruction; recomp.h gdl_profile_block):
//
//  - Initials and password entry: when a seated slot's entry starts, its initials and code are put into the
//    game's own entry buffers and the result is taken at once; the game then finds or makes the passport
//    as for typed letters (src/game/passport_entry.c). The "enter your initials" and "enter your password"
//    voices and the "passport found" voice are not played; the entry countdown numbers are not drawn.
//  - A hero block to bring in (a local hero's progress made in an online party, or an online party member's
//    hero) is written into the slot's passport block (G_PP_BLOCKS) just before the game loads it from there.
//  - The full name instead of the three initials above the hero (PlayerDrawInitials) and on the level-end
//    board (StatsDrawName). The bottom HUD keeps the initials: the name's first three characters.
//  - No time limits (`no_timers`): the character select count-down never runs out and is not shown, an
//    in-game join's character choice waits, and the realm map waits for a choice.
//
// Everything a hook does depends only on guest state and the seat table, so every PC of an online party
// does the same at the same instruction (the seat table travels with the party's checkpoints).
#include "console_play.h"
#include <cstdint>
#include <string>
#include <vector>

struct recomp_context;
extern "C" {
// Simulation thread. Read by gdl_block_enter3 (recomp.h) and gdl_step_predecoded.
extern uint8_t gdl_profile_hooks;      // names, entry fill, voices
extern uint8_t gdl_profile_no_timers;  // the select / join / map time limits are held
}

namespace gdl::profile_play {
// Guest addresses (docs/save_game.md lists their sources).
constexpr uint32_t kNameEntry=0x8006594Cu, kCodeEntry=0x80066048u;              // PassportNameEntryUpdate / PassportCodeEntryUpdate(slot)
constexpr uint32_t kSoundName=0x80048B3Cu, kSoundCode=0x80048BA8u, kSoundOk=0x80048C80u; // announcer 0xB0001 / 0xB0002 / 0xB0004 (player)
constexpr uint32_t kDrawName=0x800201F8u, kDrawNameRaw=0xC4800830u;            // PlayerDrawInitials: lwc1 $f0,0x830($a0), buffer at sp+0x18
constexpr uint32_t kStatsName=0x80017248u, kJalTextScaled=0x0C013094u;         // StatsDrawName: jal TextPrintfScaled, buffer at sp+0x18, player in s0
constexpr uint32_t kNameNumber=0x80020DD8u, kCodeNumber=0x80020F3Cu, kJoinNumber=0x80021048u, kJalHudNumber=0x0C006876u; // PlayerUpdate: jal HudDrawPlayerNumber, player in s3
constexpr uint32_t kSelectCountdown=0x800838F0u;                               // CsCountdownUpdate
constexpr uint32_t kSelectPrint=0x80083C44u, kMapPrintA=0x80085768u, kMapPrintB=0x80085A80u, kJalTextPrintf=0x0C013071u; // jal TextPrintf, format at sp+0x10
constexpr uint32_t kMapUpdate=0x800853A4u;                                     // MapScreenUpdate
constexpr uint32_t kEmptyString=0x80130366u;                                   // the NUL of "%d" (0x80130364)
constexpr uint32_t kBlocks=0x8019E218u;                                        // G_PP_BLOCKS: uint8[4][0x200]
constexpr uint32_t kSelectMinutes=0x8021D050u, kSelectSeconds=0x8021D054u;
constexpr uint32_t kMapState=0x8021D05Cu, kMapTime=0x8021D074u, kGameTime=0x8021CF58u;
// Player record fields (src/game/passport.h).
constexpr uint32_t kNameLen=0x202u, kNameRpt=0x206u, kInitials=0x208u, kEntryDone=0x20Cu, kStatus=0x20Eu, kMsgTimer=0x210u;
constexpr uint32_t kCodeLen=0x21Au, kCodeRpt=0x21Eu, kCode=0x220u, kJoinSeconds=0x958u;

struct Seat {
    bool set=false;
    std::string name,initials,code;
    std::vector<uint8_t> inject;   // a block to bring in (empty: none)
    bool inject_found=false;       // bring it in over a passport the game found too (a local hero; online only a new one)
    bool online=false;             // an online party member: its progress is always "pending" for its own PC
};
// Any thread.
void set_seat(int slot,const Seat &seat);
void clear_seat(int slot);
void clear_seats();
Seat seat(int slot);
bool seated(int slot);
// The name a slot shows, "" when it has no seat.
std::string seat_name(int slot);
// Online: the party's seat table (save_profile.h encode_seat_table) replaces every seat.
bool apply_table(const std::vector<uint8_t> &table);

// Simulation thread, every host poll: the blocks of the seated slots this PC keeps (`owned` bit mask) whose
// passport block changed since the last call (the game packed and saved it).
struct Capture { int slot=-1; std::string name; std::vector<uint8_t> block; bool pending=false; };
std::vector<Capture> poll(const console::Ram &ram,unsigned owned);
// Simulation thread: forget what was captured and brought in (a board reset, a checkpoint).
void reset_tracking();

// gdl_step_predecoded, before the instruction at pc runs. May transfer (never returns then).
void step(struct ::recomp_context *ctx,const console::Ram &ram,uint32_t pc,uint32_t raw);
}
#endif
