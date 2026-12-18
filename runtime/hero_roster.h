#ifndef GDL_HERO_ROSTER_H
#define GDL_HERO_ROSTER_H
// Saved heroes and the character-select facts the PC front end shows
// (runtime/ui/hero_overlay.*). Everything here is READ from guest memory and
// the cabinet's battery-backed NVRAM; nothing is ever written to the game.
//
// Sources (all in the decompilation, src/):
//  - NVRAM copy of the passports (src/game/passport_nvram.c, passport.h): timekeeper
//    RAM 0xA4600000 = NVRAM image offset 0. Magic "pas4" at 0x910, records of 0x70
//    bytes from 0x914 (capacity 271), EEPROM record 0x4C = records in use.
//  - EEPROM image in guest RAM: eeprom_800caf68 (descriptor table 0x8013DF68,
//    nibble-packed bytes at 0x8020D7C0, extra bytes at 0x8020D848).
//  - Player records 0x8021E3F0 + 0x964 * p: +0x08 class (0..15), +0xC8 state
//    (4 choosing on the select screen, 5 chosen), +0xD4..+0xE0 statistics
//    (strength, armor, magic, speed), +0x7A0 level, +0x7B4 select choice,
//    +0x208 initials. G_PLAYER_DATA 0x80226C30[p] -> character data: (min, max)
//    pairs of the statistics at +0x24 strength, +0x2C speed, +0x34 armor, +0x3C magic
//    (CsPlayerStatsShow 0x80082FE4, player.h CHR_STAT*).
//  - Passport block of a player slot in RAM G_PP_BLOCKS 0x8019E218 + 0x200 * slot
//    (PassportPlayerSave): BE32 gold at +4, counters, 16 classes of 0x14 bytes at +0x40.
// The passwords (record +0x69, player +0x220) are never copied out of this module.

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace gdl::hero_roster {

// ---- The 16 character classes (record +0x08; CS_CLASS_ABBR 0x801270E8 "WAR", "VAL", ...).
enum Stat { Strength = 0, Speed = 1, Armor = 2, Magic = 3, StatCount = 4 };
struct ClassInfo {
    const char *abbr;        // the game's three letters (texture names /players/sel/<col> <ABBR>_FACE_<COL>)
    const char *name;        // "Warrior"
    const char *description; // one line, host text
    uint32_t colour;         // signature colour of the class (0xRRGGBB), host choice for the emblem
    int focus;               // record +0x04 = class & 3: 0 strength, 1 armor, 2 magic, 3 speed (CS_CLASS_NAMES)
};
const ClassInfo &class_info(int id); // any id: out of range gives a neutral "Hero"
// Player colours of the cabinet panels (CS_HUD_TEXT_COLOURS 0x80152EB0): yellow, blue, red, green.
uint32_t player_colour(int player);
const char *player_colour_name(int player); // "Yellow", ...
// Realms whose passport bit is set (CS_LEVELS 0x80155850 .. "bit"): name of the realm for bit index b (0..10).
const char *realm_of_bit(int bit);

// ---- Guest RAM view (little-endian, physical = address & 0x1FFFFFFF).
struct Guest {
    const uint8_t *ram = nullptr;
    size_t size = 0;
    bool valid(uint32_t address, size_t bytes) const;
    uint32_t u32(uint32_t address) const;
    uint16_t u16(uint32_t address) const;
    uint8_t u8(uint32_t address) const;
    float f32(uint32_t address) const;
};
// The original EEPROM read (eeprom_800caf68, index 0..78; -1 outside).
int32_t eeprom_word(const Guest &guest, uint32_t index);

// ---- Character select (game state 0x400A).
struct SelectPlayer {
    bool shown = false;      // state 4 or 5 on the select screen
    bool chosen = false;     // state 5: chosen, waiting for the others
    int character = 0;       // class under the cursor
    int level = 1;
    std::array<float, StatCount> stat{};     // what the arcade's own sheet shows for this choice
    std::array<float, StatCount> stat_max{}; // class maxima (0 when the data is not loaded)
    std::string initials;    // "" for none / "___"
    // select3d hook: the class motto the arcade prints over the portrait (text list 3, entry record +0x04; lines joined
    // with a line feed; character_select_join.c DrawStringTextMulti at y 0xEA). Empty when the text tables are not readable.
    int choice = 0;          // record +0x04: the base class 0..7 under the cursor (the animation tree set)
    std::string motto;
};
struct SelectState {
    bool active = false;     // g_gameState == 0x400A
    uint32_t game_state = 0;
    std::array<SelectPlayer, 4> players{};
};
SelectState read_select(const Guest &guest);

// ---- Saved heroes (NVRAM passports).
struct ClassRecord { int level = 0; std::array<int, StatCount> stat{}; };
struct SavedHero {
    int record = -1;          // NVRAM record index
    std::string initials;     // three characters
    int class_id = 0;         // class last played (record +0 low nibble)
    int level = 0;            // its level
    std::array<ClassRecord, 16> classes{};
    uint32_t realm_bits = 0;  // passport (realm) bits, 12 (record +0/+1)
    uint32_t rune_bits = 0;   // record +4 (player +0x7B8 & 0x1FFF): rune stones
    int credits = 0;          // player +0x1BC
    int play_seconds = 0;     // player +0x1C0 / 60 (fields at 60 per second)
    int enemies = 0, generators = 0, treasures = 0; // +0x1CC, +0x1D0, +0x1D4
    int garm = 0, skorne = 0; // boss kills
    uint32_t stamp = 0;       // EEPROM stamp of the save (larger = later)
    std::string key() const;  // file-name key: initials + class, e.g. "AAA_JES"
};
// Parses the NVRAM image (32768 bytes). `count` = EEPROM record 0x4C; a negative
// count scans every record. Records without letters/digits as initials are skipped.
// Returns heroes newest first. (The magic "pas4" is not required: see the .cpp.)
std::vector<SavedHero> parse_nvram(const uint8_t *nvram, size_t size, int count);
// One record of 0x70 bytes (record +0x69..+0x6B, the code, is ignored).
bool parse_record(const uint8_t *record, SavedHero &out);
// Values of the passport block of a player slot in RAM that the NVRAM copy truncates.
struct BlockExtras { bool valid = false; int gold = 0; int class_xp = 0; int treasures = 0; };
BlockExtras read_block(const Guest &guest, int slot, int class_id);

// ---- Live hub: the simulation thread polls, the UI thread reads.
struct Snapshot {
    uint64_t generation = 0;
    SelectState select;
    bool roster_valid = false;           // the EEPROM record count was readable (0..271)
    std::vector<SavedHero> heroes;
    uint32_t game_state = 0;
};
// Simulation thread, at host polls. `nvram` may be null (not re-read this time).
void poll(const Guest &guest, const uint8_t *nvram, size_t nvram_size, double now_seconds);
Snapshot snapshot();
uint32_t game_state(); // Same published state without copying the roster and select panels.
// Thumbnail requests: when a hero's record is written the hub asks for one picture.
// UI thread: take the pending request (empty when none) and later deliver it.
struct CaptureRequest { bool valid = false; uint64_t id = 0; bool for_save = false; std::vector<std::string> keys; int player_colour = 0; };
CaptureRequest take_capture_request();
// Notes from the simulation thread for the UI side (gold of a just-saved hero and so on).
struct SaveNote { std::string key; int gold = -1; int player = -1; uint32_t stamp = 0; };
std::vector<SaveNote> take_save_notes();

// ---- Small image helpers (thumbnails; stored PNG, no compression needed).
struct Image { int w = 0, h = 0; std::vector<uint32_t> rgba; }; // 0xAABBGGRR (ImGui order)
bool write_png(const std::string &path, const Image &image);   // stored-deflate PNG, atomic replace
bool read_png(const std::string &path, Image &image);          // reads PNGs this module wrote (8-bit RGB/RGBA, stored deflate, no filters)
bool read_ppm(const std::string &path, Image &image);
Image downscale(const Image &src, int w, int h, float bias_y = 0.5f); // area filter; crops to the target shape (bias_y: where the vertical crop sits, 0 top .. 1 bottom)
Image trim_black_bars(const Image &src);                        // removes pillar / letter-box bars (window pictures)
Image upscale_epx(const Image &src);                            // Scale2x: crisp pixel-art doubling

}
#endif
