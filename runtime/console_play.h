#ifndef GDL_CONSOLE_PLAY_H
#define GDL_CONSOLE_PLAY_H
// Console-style play (docs/console_play.md): the arcade's saving and credit rules
// adjusted for a home game. Everything here works through the game's own code:
//
//  - Save now: the game's own PassportPlayerCommit(record, 0) (0x80064A8C, the call
//    the exit portal makes, src/game/player_update.c) is run for every player in
//    play with a passport, at the entry of PlayerUpdate (0x80020280). PlayerUpdate
//    takes no arguments, so at its entry a0/a1 and the caller-saved registers are
//    free by the MIPS ABI: the host saves ra, points ra back at the entry and
//    transfers to the commit; when it returns there, ra is put back and
//    PlayerUpdate runs as usual.
//  - Gold-priced health (free play only): the two in-game credit spends,
//    PlayersBuyHealth (0x8001833C, return site 0x8001841C, player in s1) and the
//    continue of PlayerUpdate state 11 (return site 0x8002115C, player in s3),
//    take gold instead of a credit. A health top-up needs the full price. A
//    continue with the price in gold comes back at full continue health; without
//    it the continue is free and comes back at half (hold() cuts the health).
//  - Free play: the I/O ASIC pricing word 0x8020E214 bit 0 (read at every credit
//    test, ioasic_800d1e90) is held set.
//  - No continue time-out: the continue offer counts its seconds down when the
//    field counter rec+0x950 wraps (src/game/player_main.c, state 11); holding it
//    at 59 stops the time-out, while Fight/Magic/Turbo presses still count the
//    seconds down so a player can give up.
//  - On-screen notifications off: the arcade's help scrolls (level-ups, turbo attack
//    callouts, hints, tips) still run in full - HelpMessageShow (0x8008B014) marks them
//    shown, starts their narrator line and keeps them for their time, so the same lines
//    play as with the scrolls on - but nothing is drawn and play does not pause for
//    them: HelpMessageDraw (0x8008A908) takes its own "no text" exit and the scroll's
//    blit is sized 0x0, and the reading pause HelpMessageShow sets is stored as 0.
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

struct recomp_context;
extern "C" {
// Simulation thread only. Read by gdl_block_enter3 (recomp.h) and gdl_step_predecoded.
extern uint8_t gdl_console_save_armed;  // a save request or a running commit: PlayerUpdate's entry block is refused
extern uint8_t gdl_console_gold_health; // gold-priced health on: the two credit return sites are refused
extern uint8_t gdl_console_hide_notifications; // help scrolls hidden: the text test and the pause store are refused
}

namespace gdl::console {
constexpr uint32_t kPlayerUpdate=0x80020280u, kPlayerUpdateFirst=0x3C028022u; // lui v0, 0x8022
constexpr uint32_t kCommit=0x80064A8Cu;                                       // PassportPlayerCommit(record, add_credits)
constexpr uint32_t kBuyHealthReturn=0x8001841Cu, kBuyHealthRaw=0x1040001Eu;  // beqz v0 after jal ioasic_800d1e90
constexpr uint32_t kContinueReturn=0x8002115Cu, kContinueRaw=0x10400003u;    // beqz v0 after jal ioasic_800d1e90
constexpr uint32_t kPlayers=0x8021E3F0u, kPlayerSize=0x964u;
constexpr uint32_t kGameState=0x8021CC00u, kInGame=0x8021CC44u, kMainOptions=0x8021CBC8u;
constexpr uint32_t kHealthPerCredit=0x80157000u;  // float[8], index G_MAIN_OPTIONS bits 3..5
constexpr uint32_t kCoinReady=0x8020E1E8u, kPricing=0x8020E214u;
constexpr uint32_t kStrNone=0x8012BFC4u;          // "___"
constexpr uint32_t kHealth=0x758u;
constexpr uint32_t kState=0xC8u, kBarred=0xD0u, kCode=0x220u, kGold=0x7B0u, kContinueSeconds=0x94Cu, kContinueFields=0x950u;
constexpr uint32_t kHelpActive=0x8021D09Cu, kHelpTimer=0x8021D0A8u, kHelpPause=0x8021D0C4u, kHelpLimit=0x8021D0C8u;
constexpr uint32_t kHelpLimitArcade=0x80u;
constexpr uint32_t kHelpBlitSlot=0x8021D0B4u, kHelpBlits=0x80234D10u;   // G_HELP_BLIT_SLOT, G_HELP_BLITS[3]
constexpr uint32_t kHelpTextTest=0x8008A98Cu, kHelpTextTestRaw=0x04400181u;   // HelpMessageDraw: bltz v0 (message text < 0: draw nothing)
constexpr uint32_t kHelpPauseStore=0x8008B570u, kHelpPauseStoreRaw=0xAC62D0C4u; // HelpMessageShow: sw v0, G_HELP_PAUSE (0x1E / 0x3C)

// Guest RAM, little-endian, physical = address & 0x1FFFFFFF; out of range reads 0, writes are dropped.
struct Ram {
    uint8_t *data=nullptr; size_t size=0;
    uint32_t u32(uint32_t a) const;
    void put32(uint32_t a,uint32_t v) const;
    uint8_t u8(uint32_t a) const;
    void put8(uint32_t a,uint8_t v) const;
    uint16_t u16(uint32_t a) const;
    void put16(uint32_t a,uint16_t v) const;
    float f32(uint32_t a) const;
};
inline uint32_t record(int player){return kPlayers+uint32_t(player)*kPlayerSize;}
// PassportMissing (0x80065048), allowing an indexed hero wearing a model from the PC select screen.
bool has_passport(const Ram &ram,int player);
// Whether "save now" commits this player: in the game, alive in a level (state 1) or offered a
// continue (state 11), with a passport.
bool can_save(const Ram &ram,int player);
// Players `can_save` accepts (bit mask).
unsigned savable_players(const Ram &ram);
// Health one purchase gives (HealthPerCreditGet, 0x80016888).
float health_per_purchase(const Ram &ram);
int health_price(const Ram &ram,float gold_per_health);
bool free_play(const Ram &ram);

// ---- Host requests (simulation thread).
void request_save(unsigned players);      // commit these players at the next PlayerUpdate entry they qualify at
// Simulation-thread state the hooks act on that is not in guest memory: it travels with a party's checkpoint
// (main.cpp) so every PC resumes with the host's. set_party_state also drops requests still on their way.
struct PartyState { uint8_t pending=0,returning=0,half_health=0; uint64_t saved_ra=0; };
PartyState party_state();
void set_party_state(const PartyState &state);
// The code character whose name the next TextDraw shows (runtime.cpp; -1 none): the same kind of state.
int code_name_pending();
void set_code_name_pending(int k);
bool save_busy();                         // a request is waiting or a commit is running
bool save_returning();                    // a commit trampoline is in flight at PlayerUpdate's entry
uint64_t saves_completed();               // commits that returned, since start
void set_gold_health(bool on,float gold_per_health);
// Last purchase refused for want of gold: player (-1 none) and the price. Cleared by the call.
struct Refusal { int player=-1; int price=0; int gold=0; };
Refusal take_refusal();
// Continues since start: paid (full health, gold taken) and free (half health, no gold).
struct ContinueCounts { int paid=0, free=0; };
ContinueCounts continue_counts();
// Per host poll: hold free play, the continue counter, and hidden help scrolls (each only when its flag is set).
void hold(const Ram &ram,bool hold_free_play,bool hold_continue,bool hide_notifications=false);

// ---- Remembered heroes (setting skip_code_entry): the initials and code of every hero made or
// entered on this PC are kept in <saves>/heroes.txt ("ABC 123 <last use> <slot>" per line), with the
// player slot (P1..P4) that played it last. When a player's initials entry starts and that slot has a
// hero, its initials and code are written into the game's own entry buffers (player record +0x208 /
// +0x202, then +0x220 / +0x21A); otherwise the player types initials once and the code entry that
// follows is answered (the newest hero with those initials, else a new code). The game then looks the
// passport up and loads it, or makes a new one, exactly as for typed letters and digits
// (src/game/passport_entry.c). No screen of its own; the entry's messages are shortened.
constexpr uint32_t kInitials=0x208u, kNameLen=0x202u, kEntryDone=0x20Cu, kPpStatus=0x20Eu, kMsgTimer=0x210u, kCodeLen=0x21Au;
struct HeroEntry { std::string initials,code; uint64_t used=0; int slot=-1; /* player slot 0..3 that plays it, -1 none */ };
void heroes_open(const std::string &path);           // load; empty path: nothing kept
std::vector<HeroEntry> heroes_list();                 // newest first
void heroes_note(const std::string &initials,const std::string &code,int slot=-1);
// The hero player slot `slot` played last (false: none yet).
bool slot_hero(int slot,HeroEntry &out);
// Every slot starts fresh: the next game asks each player for initials once.
void heroes_forget_slots();
// <saves>/forget_hero_slots, written by the PC menu, asks for heroes_forget_slots (the file is removed).
void heroes_check_forget();
// The NVRAM copy of the last passports (32 KiB image, records of 0x70 from 0x914; initials at +0x66,
// code at +0x69): every record with letters and digits is noted (heroes saved before the picker existed).
void heroes_seed(const uint8_t *nvram,size_t size);
// Fill player's entry with this hero (code empty: a new hero, a code is made up). Any thread.
void request_entry(int player,const std::string &initials,const std::string &code);
// Simulation thread, every host poll: with `auto_code`, answer each code entry that starts; carry out
// requested fills; note completed entries in heroes.txt.
void entries_poll(const Ram &ram,bool auto_code);
// Codes entered for a player since the last call (known: a saved hero's code, else a new hero).
struct EntryNote { int player=-1; std::string initials; bool known=false; };
std::vector<EntryNote> take_entry_notes();

// gdl_step_predecoded, before the instruction at pc runs. May transfer (never returns then).
void step(struct ::recomp_context *ctx,const Ram &ram,uint32_t pc,uint32_t raw);
}
#endif
