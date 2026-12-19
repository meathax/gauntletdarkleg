#ifndef GDL_SAVE_PROFILE_H
#define GDL_SAVE_PROFILE_H
// The single save (docs/save_game.md): the heroes of this PC, each a NAME of up to six characters.
//
// One save = <saves>/profile.txt plus the arcade's own save files beside it (disk.gdlovl, timekeeper.bin,
// pic_nvram.bin). The game keeps a hero's progress in its passport, keyed by three initials and a three-digit
// code; here each name owns one such key: the initials are the name's first three characters (what the
// bottom HUD shows), the code is chosen once so the key is unique and never one of the arcade's secret
// character codes. The game itself never sees the long name: the host draws it (runtime/profile_play.h).
//
// A hero's latest passport block (0x200 bytes, the game's own packing) is kept here too, so a hero can take
// its progress into an online party and bring the party's progress back (`pending`: the block is newer than
// the hero's passport on this PC's disk; it is written into the game the next time the hero joins).
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace gdl::profile {

constexpr size_t kNameMax=6;
constexpr size_t kBlockBytes=0x200;

struct Hero {
    std::string name;      // "ARTHUR"
    std::string initials;  // "ART" (space as '_')
    std::string code;      // "417"
    uint64_t created=0,used=0;   // Unix seconds
    bool pending=false;          // `block` is newer than the passport on this PC's disk
    std::vector<uint8_t> block;  // the game's passport block (empty: none seen yet)
    float camera_zoom=1.0f;      // right-stick camera zoom remembered for this hero (1.0 = default)
};

// ---- Names.
// Upper case, outer spaces removed, inner runs of spaces made one.
std::string normalize_name(const std::string &raw);
// Why a (normalized) name cannot be used; empty when it can. One to six of A-Z, 0-9 and space, starting with a letter.
std::string name_error(const std::string &name);
bool name_char(char c);
// The passport initials of a name: its first three characters, a space or a missing one as '_'.
std::string initials_of(const std::string &name);

// ---- Passport codes.
// Codes the arcade gives meaning to (secret characters, default heroes, cheats): never handed out.
bool reserved_code(const std::string &code);
// The code a name uses in an online party: 9xx (local heroes never get one), from the name, never reserved.
std::string online_code(const std::string &name);

// ---- What a block says (the Load Game list).
struct Summary { bool valid=false; int best_class=-1,best_level=0,gold=0; };
Summary summarize(const std::vector<uint8_t> &block);
bool valid_block(const std::vector<uint8_t> &block);
bool ahead(const std::vector<uint8_t> &candidate,const std::vector<uint8_t> &disk);

// ---- The save. Any thread (one mutex). Heroes made or deleted, New Game and flush() are on the disk when the call
// returns. Progress during play (touch, note_blocks) is kept in memory at once and written by a background thread,
// newest state last; until that write has succeeded saved() is false and retry() / flush() still own it.
// Returns true for a newly initialized folder. Refuse to overwrite an unreadable save.
bool open(const std::filesystem::path &folder);   // empty: nothing kept on disk (tests, replays)
std::filesystem::path folder();
bool has_save();                    // at least one hero
std::vector<Hero> heroes();         // last played first
std::optional<Hero> find(const std::string &name);
std::optional<Hero> last();         // the hero Continue plays
struct Created { bool ok=false; std::string error; Hero hero; };
Created create(const std::string &name);   // the first hero of a save becomes the Continue hero; later ones once touched
bool remove(const std::string &name);
void touch(const std::string &name,bool continue_hero=true);   // played now; `continue_hero`: Continue plays it next (player 1)
void set_camera_zoom(const std::string &name,float zoom);      // remember this hero's right-stick camera zoom across sessions
// The game's block of a hero (a commit was seen); `pending`: not yet on this PC's disk.
struct Capture {
    int slot=-1;
    std::string name;
    std::vector<uint8_t> block;
    bool pending=false;
    std::string local_code{}; // reject stale captures after a delete/recreate (online uses a different key)
};
bool note_blocks(const std::vector<Capture> &captures);   // false: a capture was refused (unknown hero, damaged block)
bool flush();                       // everything on the disk before this returns; false: it could not be written
bool saved();                       // nothing waits to be written
void retry();                       // queue a failed background write again (never waits for the disk)
void wipe();                        // New Game: no heroes
uint64_t generation();              // changes with every change (UI refresh)

// ---- The name each player slot shows now (runtime/profile_play.h keeps it; the select-screen panels read it).
void set_shown_name(int slot,const std::string &name);
std::string shown_name(int slot);

// ---- A hero on the wire (online parties): name and block.
std::vector<uint8_t> encode_hero(const Hero &hero);
std::optional<Hero> decode_hero(const std::vector<uint8_t> &bytes);
// The party's seat table: player slot -> encoded hero (a slot without a hero is left out).
std::vector<uint8_t> encode_seat_table(const std::vector<std::pair<int,std::vector<uint8_t>>> &heroes);
std::optional<std::vector<std::pair<int,Hero>>> decode_seat_table(const std::vector<uint8_t> &table);
// A machine checkpoint carries the table at its end (8-byte tag, length, table); `take` removes it.
void append_seat_table(std::vector<uint8_t> &checkpoint,const std::vector<uint8_t> &table);
std::optional<std::vector<uint8_t>> take_seat_table(std::vector<uint8_t> &checkpoint);

}
#endif
