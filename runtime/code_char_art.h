#ifndef GDL_CODE_CHAR_ART_H
#define GDL_CODE_CHAR_ART_H
// Select-screen presentation of the arcade's secret code characters (e.g. ICE/600 Ice General): HD select column,
// base and small select icon per player colour, and the name the PC panels show. Guest memory is only READ here.
//
// Which code character a player shows, in this order:
//  1. the host choice of the play style "code characters" (runtime/code_characters.h: any player, any of the 26),
//     while its base character (entry +4) is the record's character (+0x08);
//  2. the game's own decision (PlayerLoad 0x8001D6E4, src/game/player_load.c): with passports on (G_PASSPORTS_ON
//     0x8021CC64 > 0) the first of the 26 entries of G_PASSPORT_MODELS 0x80152F4C (stride 0x24: +0 player slot 0..3,
//     +4 character 0..7, +8 initials, +0xC code, +0x10 model directory, +0x20 non-zero: only with passports >= 2)
//     whose slot, character, initials (record +0x208) and code (record +0x220) all match. Each entry belongs to ONE
//     player slot there.
// While a player chooses or has chosen (record +0xC8 state 4 / 5) such a character, the HUD pack's textures of that
// player's colour and base class (select column, its base and the 32x32 select icon /players/sel/<colour>#<class>)
// resolve to the code character's images, when the pack lists them in codechars.txt
// ("<dir> <player 1..4> <arcade key> <pack key> [colm|base|icon]" per line, tools/textures/hd_select_codechars.py
// pack). A character or player without art keeps the base class's images (nothing is aliased).
// In play (any other non-zero state) the character is the model PlayerLoad actually loaded: record +0xD0 =
// G_PASSPORT_MODELS entry + 0x10 (host choice or passport code alike). The select icon "<ABBR>_FACE_<COL>" is the very
// texture the in-game HUD draws as the player's face (PlayerPanelSetup 0x80082B50 HUD blit 3, same content key; the
// low-resolution set /players/sel_lr holds identical images), so the alias keeps the code character's face on the
// gameplay HUD, the shop and every other screen drawing that player's face. Saved records (Hall of Legends / Heroes,
// "%s_FACE_HS") keep only the class index (hiscore.c G_HS_CLASS_CODES), so they keep the class portrait.
#include "hero_roster.h"
#include <cstdint>
#include <istream>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace gdl::code_char_art {

constexpr uint32_t kPassportModels = 0x80152F4Cu, kModelStride = 0x24u, kModelCount = 26u;
constexpr uint32_t kPassportsOn = 0x8021CC64u, kPlayers = 0x8021E3F0u, kPlayerStride = 0x964u;

struct Art {
    std::string dir;         // model directory, e.g. "gei"
    int player = 0;          // 1..4
    uint64_t source = 0;     // content key of the arcade texture (column, base or select icon)
    std::string alias;       // pack key shown instead
    std::string kind;        // "colm", "base", "icon" or "" (older tables)
};
// codechars.txt lines; malformed lines are skipped.
std::vector<Art> parse_table(std::istream &in);
// PlayerLoad's passport-model test for player slot 0..3: the entry index 0..25, or -1. dir receives its directory.
int passport_model(const hero_roster::Guest &guest, int slot, std::string *dir = nullptr);
// The code character player slot 0..3 shows (host choice first, then the passport test), or -1.
int shown_model(const hero_roster::Guest &guest, int slot, std::string *dir = nullptr);
// The code character whose model PlayerLoad loaded for player slot 0..3 (record +0xD0), or -1.
int loaded_model(const hero_roster::Guest &guest, int slot, std::string *dir = nullptr);
// Arcade key -> pack key for every player with a code character and art: on the select screen (state 4 or 5) the
// one shown, in play (other non-zero states) the one loaded.
std::unordered_map<uint64_t, std::string> aliases(const hero_roster::Guest &guest, const std::vector<Art> &table);
// Simulation thread, at a scene capture (textures::hud_alias_provider): the aliases of the frame being captured from
// guest RAM `ram`, null when none. The same object is returned while nothing changes.
std::shared_ptr<const std::unordered_map<uint64_t, std::string>> capture_aliases(const uint8_t *ram, size_t size);
// Name of a code character by model directory ("gei" -> "Ice General"; portraits_base/code_characters/index.csv);
// empty for an unknown directory.
const char *name_of(const std::string &dir);

// What the PC panels show for a player (runtime/ui/hero_overlay.cpp): the code character, its name and the pack key
// of its select icon (empty: none in the pack). code < 0: a normal class.
struct Shown {
    int code = -1;
    std::string dir, name, icon;
    bool operator==(const Shown &o) const { return code == o.code && dir == o.dir && name == o.name && icon == o.icon; }
};
Shown shown(int player);   // any thread
// Simulation thread, at host polls: forgets host choices of empty slots, (re)loads the pack's table, registers
// capture_aliases as the HUD texture lookup's provider and publishes the panels' Shown.
void poll(const hero_roster::Guest &guest);

} // namespace gdl::code_char_art
#endif
