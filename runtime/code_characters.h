#ifndef GDL_CODE_CHARACTERS_H
#define GDL_CODE_CHARACTERS_H
// Cheats "Code characters on the select screen" (setting code_characters, default on; docs/console_play.md).
//
// The arcade's 26 secret code characters (G_PASSPORT_MODELS 0x80152F4C, stride 0x24: +0 player slot, +4 character
// 0..7, +8 initials, +0xC code, +0x10 model directory, +0x20 only with passports >= 2) are reached only by entering
// their passport initials and PIN in the ONE player slot the table binds them to; PlayerLoad (0x8001D6E4,
// src/game/player_load.c) then sets record +0xD0 = entry + 0x10 and loads "players/<class>/<dir>".
// With the setting on, every player can walk to any of them on the character select screen like a normal hero:
//
//  - Cursor (CsJoinersUpdate 0x80084078, src/ui/character_select_join.c): `slti v0, s1, 8` at 0x80084174 is reached
//    from Right (s1 + 1), Left (s1 - 1) and the wrapped Up/Down paths; s1 == 8 / -1 there only when Right / Left
//    stepped off the row of eight. Off the row the cursor enters the code characters (in table order; with the
//    "Unlock all characters" cheat the eight hidden twins come first), Right/Left walk them, past either end the
//    cursor returns to the row, Up/Down leave them at the class the game computed. While a player is on a code
//    character the host sets s1 to its base character (entry +4) before the clamp, so the game itself loads that
//    class's data, statistics, passport level and panel (save / passport credit = the base class), and the Turbo
//    tests (0x8008418C, 0x8008425C) see Turbo released, so the record's character (+0x08) stays the base class.
//  - Model (PlayerLoad): at `lw a3, 0xD0(s2)` (0x8001D7E0, after the passport loop) the host stores entry + 0x10
//    into record +0xD0 when that player chose a code character whose base is the record's character; the game then
//    loads the model, the "<CHR>_<DIR>" animation tree and the colour name exactly as for an entered passport code.
//    The original passport-code route is untouched (the loop runs first; a host choice only replaces its result).
//
//  - Name: the select panel's class name becomes the code character's own (see kStatsNameCall below; the game's
//    scratch printf buffer G_TEXT_PRINT_BUF is the one other byte range written).
//
// No other guest memory is written. The choice is host state per player slot, forgotten when the slot's record state
// is 0 (nobody playing) and in the attract screens. Each player has their own switch (gdl_code_characters bit p):
// locally the setting turns it on for all four; online / LAN each PC's setting turns it on for the player at that PC
// and travels in that player's synced input (PadState::flags, runtime/input_state.h), so every peer runs the same
// hooks on the same ticks. Everything else is derived from the guest's own (synced) switches, so all simulations
// make the same choices; the network checkpoint carries State (runtime/network_machine_state.cpp). The fast blocks
// holding the hooked instructions are refused only while some player's switch is on (runtime/recomp.h
// gdl_block_hooked), so with every switch off the generated code runs exactly as before.
#include "character_choices.h"
#include "input_state.h"
#include <array>
#include <cstdint>
#include <cstring>

extern "C" {
// Simulation thread: bit p = player p may walk to the code characters, set from the per-tick input snapshot
// (runtime/main.cpp); 0 = the original game.
extern uint8_t gdl_code_characters;
}

namespace gdl::code_characters {

constexpr uint32_t kPassportModels = 0x80152F4Cu, kModelStride = 0x24u;
constexpr int kCount = 26;
constexpr uint32_t kPlayers = 0x8021E3F0u, kPlayerStride = 0x964u, kGameState = 0x8021CC00u;
constexpr uint32_t kChoiceClamp = 0x80084174u, kSltiV0S1Eight = 0x2A220008u;           // s1 = choice, s3 = player
constexpr uint32_t kTurboTestA = 0x8008418Cu, kAndiV1Turbo = 0x30630800u;              // v1 = held switches
constexpr uint32_t kTurboTestB = 0x8008425Cu, kAndiV0Turbo = 0x30420800u;              // v0 = held switches
constexpr uint32_t kTurboBit = 0x800u;
constexpr uint32_t kPlayerLoadModel = 0x8001D7E0u, kLwA3RecD0 = 0x8E4700D0u;           // s2 = record, s6 = player
// HudPanelSet 0x80021FE0 case 1/2: sprintf(buf, "BTMBK_%s", SS_COLOUR_NAMES[player]) before MBOX_FindTexture in the
// player's model. Each secret code character's model only ships the BTMBK_<colour> of its own bound slot (entry +0),
// so playing it in another slot fails the lookup (returns 0 = the font atlas). Pass the model's bound colour instead;
// the HD HUD renderer then restores the player slot's own colour plate.
constexpr uint32_t kHudBtmbkSprintf = 0x80022578u, kJalSsSprintf = 0x0C046E88u;        // s4 = player, a2 = colour name
constexpr uint32_t kColourNames = 0x80152E0Cu;                                         // SS_COLOUR_NAMES[4]
// Blocks to run hooked while the setting is on: CsJoinersUpdate's choice code, PlayerLoad up to the hooked load,
// and HudPanelSet's BTMBK_%s block.
constexpr uint32_t kSelectFirst = 0x80084170u, kSelectEnd = 0x800842B0u;
constexpr uint32_t kLoadFirst = 0x8001D6E4u, kLoadEnd = 0x8001D7E4u;
constexpr uint32_t kHudBtmbkFirst = 0x80022524u, kHudBtmbkEnd = 0x8002257Cu;
// CS_SWITCHES_LATCHED bits of the cursor (switch & 0xAA in CsJoinersUpdate)
constexpr uint32_t kUp = 0x08u, kDown = 0x02u, kLeft = 0x20u, kRight = 0x80u;

inline bool same_site(uint32_t pc, uint32_t site) { return (pc & ~0x20000000u) == site; }
inline bool hooked_block(uint32_t first_pc) {
    const uint32_t a = first_pc & ~0x20000000u;
    return (a - kSelectFirst) < (kSelectEnd - kSelectFirst) || (a - kLoadFirst) < (kLoadEnd - kLoadFirst)
        || (a - kHudBtmbkFirst) < (kHudBtmbkEnd - kHudBtmbkFirst);
}

// The code character each player slot is on (index into G_PASSPORT_MODELS), -1 = a normal class.
struct State {
    std::array<int, 4> code{{-1, -1, -1, -1}};
    void reset() { code = {{-1, -1, -1, -1}}; }
};
// Simulation thread only (hooks in runtime.cpp, the poll of runtime/code_char_art.cpp).
inline State &state() { static State s; return s; }

// Simulation-thread input, by seat. CsJoinersUpdate runs for both the opening screen
// and mid-level joins. After the Turbo checks the game compares s1 (cursor) and a1
// (character), loads the stats, then independently recomputes v0 for the record.
// Supply the same choice at both sites, without changing human unlocks or passports.
inline std::array<uint8_t,4> companion_choices{};
constexpr uint32_t kCompareChoice=0x800841DCu, kLwV0Choice=0x8E42F6C8u;
constexpr uint32_t kStoreCharacter=0x800842ACu, kSwV0Character=0xAE42F6CCu;
static_assert(first_secret+kCount==character_count);
inline void companion_step(State &st, int p, uint8_t selection, uint32_t pc, uint32_t raw,
                           uint64_t &s1, uint64_t &a1, uint64_t &v0) {
    if(p<0 || p>=4 || !selection || selection>character_count)return;
    const int index=selection-1;
    const int character=character_choices[index].character;
    if(raw==kLwV0Choice && same_site(pc,kCompareChoice)){
        s1=character&7;
        a1=character;
        st.code[size_t(p)]=index>=first_secret?index-first_secret:-1;
    }else if(raw==kSwV0Character && same_site(pc,kStoreCharacter)){
        v0=character;
    }
}
// Player p's switch in the mask gdl_code_characters.
inline bool enabled(uint8_t mask, int p) { return p >= 0 && p < 4 && ((mask >> p) & 1u); }
// A new mask: players whose switch is off forget their choice.
inline void allow(State &st, uint8_t mask) {
    for (int p = 0; p < 4; ++p)
        if (!enabled(mask, p)) st.code[size_t(p)] = -1;
}

// Online: the switches of one authoritative tick. Every synchronization (a start, a drop-in, a resync) begins with
// neutral ticks, and the host repeats one for a player whose first input is late: a pad that says nothing at all is not
// a player turning the switch off. Without this a drop-in took every player's code character away, and the hero came back
// as the base class in the next level (PlayerLoad). Only the pad and the choice the checkpoint carries: the same on
// every peer.
inline uint8_t network_mask(const State &st, const std::array<PadState, 4> &pads) {
    uint8_t mask = 0;
    for (size_t p = 0; p < 4; ++p) {
        const PadState &pad = pads[p];
        const bool silent = !pad.flags && !pad.buttons && !pad.digital_buttons && !pad.x && !pad.y && !pad.eye_heading;
        if ((pad.flags & kPadCodeCharacters) || (silent && st.code[p] >= 0)) mask |= uint8_t(1u << p);
    }
    return mask;
}

// The cursor at the clamp of player p: `s1` the choice the game computed, `latched` the player's latched switches,
// `bases` entry +4 of each table entry, `twin` the cheat's twin latch of this player (null without the cheat).
// Returns the choice the game continues with (s1 unchanged unless the host handles the move).
inline int32_t step_choice(State &st, int p, uint32_t latched, int32_t s1, const std::array<int, kCount> &bases, bool *twin) {
    if (p < 0 || p > 3) return s1;
    int &code = st.code[size_t(p)];
    const auto base = [&](int k) { const int b = bases[size_t(k)]; return b >= 0 && b < 8 ? b : 0; };
    const uint32_t dir = latched & 0xAAu;
    if (code >= 0) {
        if (dir == kRight || dir == kLeft) {
            code += dir == kRight ? 1 : -1;
            if (code >= kCount) { code = -1; if (twin) *twin = false; return 0; }        // back to the row's start
            if (code < 0) { code = -1; if (twin) *twin = true; return 7; }               // the twins' (or the row's) end
            return base(code);
        }
        code = -1;                                                                       // Up / Down: leave
        return s1;
    }
    if (s1 == 8) {                                                                       // Right off the row
        if (twin && !*twin) return s1;                                                   // the cheat: twins first
        if (twin) *twin = false;
        code = 0;
        return base(code);
    }
    if (s1 == -1) {                                                                      // Left off the row
        if (twin && *twin) return s1;                                                    // the cheat: twins -> row
        code = kCount - 1;
        return base(code);
    }
    return s1;
}
// Up / Down that stay inside the row (no wrap) never reach the clamp (0x80084160 / 0x8008414C jump past it), so the
// first Turbo test (0x8008418C, reached by every choosing player every frame) drops the code character on Up / Down:
// the game has already moved the choice from the base character by a row.
inline void leave_vertical(State &st, int p, uint32_t latched) {
    const uint32_t dir = latched & 0xAAu;
    if (p >= 0 && p < 4 && (dir == kUp || dir == kDown)) st.code[size_t(p)] = -1;
}
// Held switches as the Turbo tests should see them: Turbo released while the player is on a code character.
inline uint64_t turbo(const State &st, int p, uint64_t reg) {
    return p >= 0 && p < 4 && st.code[size_t(p)] >= 0 ? reg & ~uint64_t(kTurboBit) : reg;
}
// Record +0xD0 PlayerLoad should use for player p with character `character`: the code character's model
// directory (entry + 0x10) when the player chose one with that base character, else 0 (keep the game's result).
inline uint32_t model_entry(const State &st, int p, int32_t character, const std::array<int, kCount> &bases) {
    if (p < 0 || p > 3) return 0;
    const int k = st.code[size_t(p)];
    if (k < 0 || k >= kCount || bases[size_t(k)] != character) return 0;
    return kPassportModels + uint32_t(k) * kModelStride + 0x10u;
}
// ---- Name in the select screen's bottom HUD panel (CsPlayerStatsShow 0x80082FE4 draws message 4 line = character, the
// base class, with DrawStringText at 0x80083338: s0 = player, v0 = the record's character). While a player is on a
// code character (host choice, base == character) the host replaces the formatted text in G_TEXT_PRINT_BUF just
// before DrawStringText's TextDraw call (0x8004C834) with the code character's own name, so every frame's panel
// shows it through the game's own text path (same font, colour and centring). The buffer is the game's scratch
// printf output, rewritten by every printf-style drawer; the choice is synced state, so all peers write the same.
constexpr uint32_t kStatsNameCall = 0x80083338u, kJalDrawStringText = 0x0C0131C4u;    // jal DrawStringText
constexpr uint32_t kStatsNameReturn = 0x80083340u, kLwRaStats = 0x8FBF0054u;          // lw ra, 0x54(sp)
constexpr uint32_t kDrawStringTextDraw = 0x8004C834u, kJalTextDraw = 0x0C013007u;     // jal TextDraw
constexpr uint32_t kStatsFirst = 0x80082FE4u, kStatsEnd = 0x80083344u;                // CsPlayerStatsShow .. return
constexpr uint32_t kDrawStringFirst = 0x8004C710u, kDrawStringEnd = 0x8004C838u;      // DrawStringText .. TextDraw
constexpr uint32_t kTextPrintBuf = 0x8022BAF0u, kTextPrintBufSize = 0x50u;
// Fonts (G_DBG_FONTS: +4 glyph templates of 0x28 bytes, s16 width at +0x0C; +8 glyph count; G_DBG_FONT_SPACE) and the
// text tables (G_TEXT_MESSAGES / TOFF / TEXT) the width test reads; the panel's font is 9, message 4 the class names.
constexpr uint32_t kFonts = 0x80204330u, kFontSpace = 0x80204380u, kPanelFont = 9u;
constexpr uint32_t kTextMessages = 0x8021CE00u, kTextOffsets = 0x8021CE04u, kTextData = 0x8021CE0Cu, kClassNameMessage = 4u;
inline bool hooked_name_block(uint32_t first_pc) {
    const uint32_t a = first_pc & ~0x20000000u;
    return (a - kStatsFirst) < (kStatsEnd - kStatsFirst) || (a - kDrawStringFirst) < (kDrawStringEnd - kDrawStringFirst);
}
// Panel names by model directory (G_PASSPORT_MODELS +0x10), longest first; the font has capitals only. The first
// that is no wider than the widest stock class name (SORCERESS) is shown; the last is the fallback.
inline const char *const *hud_names(const char *dir) {
    struct Row { const char *dir; const char *names[4]; };
    static const Row rows[] = {
        {"gei", {"ICE GENERAL", "ICE GEN", nullptr}},          {"snm", {"SM DWARF", nullptr}},
        {"stk", {"STICK FIGURE", "STICK FIG", "STICK", nullptr}},
        {"kjh", {"CAP HEAD", nullptr}},                        {"pnk", {"PUNK", nullptr}},
        {"geb", {"BATTLE GENERAL", "BATTLE GEN", "BTL GEN", nullptr}},
        {"nin", {"NINJA", nullptr}},                           {"stg", {"EMPLOYEE STIG", "EMP STIG", "STIG", nullptr}},
        {"wtr", {"WAITRESS", nullptr}},                        {"css", {"EX EMPLOYEE CHRIS", "CHRIS", nullptr}},
        {"riz", {"FOOTBALL PLAYER", "FOOTBALL", nullptr}},     {"arv", {"MAN WITH MACE", "MACE MAN", nullptr}},
        {"dib", {"MANAGER MIKE", "MGR MIKE", "MIKE", nullptr}},
        {"sjb", {"KARATE STEVE", "STEVE", nullptr}},
        {"nud", {"BATHROBE VALKYRIE", "BATHROBE", nullptr}},   {"get", {"GENERAL DEATH", "DEATH", nullptr}},
        {"sch", {"SCHOOLGIRL", nullptr}},                      {"cel", {"CHEERLEADER", "CHEERLDR", "CHEER", nullptr}},
        {"gec", {"CASTLE GENERAL", "CASTLE GEN", "CSTL GEN", nullptr}},
        {"gem", {"MOUNTAIN GENERAL", "MOUNTAIN GEN", "MTN GEN", nullptr}},
        {"rat", {"RAT", nullptr}},                             {"ga2", {"EVIL WIZARD", "EVIL WIZ", nullptr}},
        {"gam", {"EVIL WIZARD", "EVIL WIZ", nullptr}},         {"ged", {"DESERT GENERAL", "DESERT GEN", "DES GEN", nullptr}},
        {"gep", {"SKY GENERAL", "SKY GEN", nullptr}},          {"sum", {"SUMNER", nullptr}},
    };
    for (const Row &r : rows) {
        bool same = true;
        for (int i = 0; i < 4 && same; ++i) { same = r.dir[i] == dir[i]; if (!dir[i]) break; }
        if (same) return r.names;
    }
    return nullptr;
}
// The panel name of `dir`: the first candidate with width(name) <= limit, else the shortest (last); null when unknown.
template <class Width>
inline const char *fit_hud_name(const char *dir, Width width, int limit) {
    const char *const *n = hud_names(dir);
    if (!n || !n[0]) return nullptr;
    const char *last = n[0];
    for (int i = 0; n[i]; ++i) {
        last = n[i];
        if (width(n[i]) <= limit) return n[i];
    }
    return last;
}
// The code character whose name player p's panel shows (host choice whose base is the record's character), or -1.
inline int name_code(const State &st, int p, int32_t character, const std::array<int, kCount> &bases) {
    if (p < 0 || p > 3) return -1;
    const int k = st.code[size_t(p)];
    return k >= 0 && k < kCount && bases[size_t(k)] == character ? k : -1;
}
// Passport-entered code character for player p (PlayerLoad 0x8001D6E4's own G_PASSPORT_MODELS check), or -1.
// `in_ram(addr, len)` returns a pointer to guest RAM or nullptr.
constexpr uint32_t kPassportsOn = 0x8021CC64u;
template <class InRam>
inline int passport_code(int p, int32_t character, InRam in_ram) {
    if (p < 0 || p > 3) return -1;
    auto u32 = [&](uint32_t a) -> uint32_t {
        uint32_t v = 0;
        if (const uint8_t *q = in_ram(a, 4)) std::memcpy(&v, q, 4);
        return v;
    };
    const int32_t passports = int32_t(u32(kPassportsOn));
    if (passports <= 0) return -1;
    const uint32_t rec = kPlayers + uint32_t(p) * kPlayerStride;
    const uint8_t *ini = in_ram(rec + 0x208u, 3), *pin = in_ram(rec + 0x220u, 3);
    if (!ini || !pin) return -1;
    auto same3 = [](const uint8_t *a, const uint8_t *b) {
        for (int i = 0; i < 3; ++i) { if (a[i] != b[i]) return false; if (!a[i]) break; }
        return true;
    };
    for (int k = 0; k < kCount; ++k) {
        const uint32_t e = kPassportModels + uint32_t(k) * kModelStride;
        if (int32_t(u32(e + 4u)) != character || int32_t(u32(e)) != p) continue;
        const uint8_t *e_ini = in_ram(e + 8u, 3), *e_pin = in_ram(e + 0xCu, 3);
        if (!e_ini || !e_pin || !same3(ini, e_ini) || !same3(pin, e_pin)) continue;
        if (u32(e + 0x20u) == 0 || passports >= 2) return k;
    }
    return -1;
}

// Forget the choices of empty slots (record state 0) and every choice in the attract screens (game state 0x8xxx).
inline void forget(State &st, const std::array<int32_t, 4> &record_state, uint32_t game_state) {
    for (size_t p = 0; p < 4; ++p)
        if (record_state[p] == 0 || (game_state & 0xF000u) == 0x8000u) st.code[p] = -1;
}

} // namespace gdl::code_characters
#endif
