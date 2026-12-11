// Select-screen presentation of the secret code characters: see code_char_art.h.
#include "code_char_art.h"
#include "code_characters.h"
#include "import/texture_cache.h"
#include <array>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <memory>
#include <mutex>
#include <sstream>
#include <utility>

namespace gdl::code_char_art {
namespace {
// strncmp(a, b, 3) == 0 over guest bytes
bool same3(const hero_roster::Guest &g, uint32_t a, uint32_t b) {
    for (uint32_t i = 0; i < 3; ++i) {
        const uint8_t x = g.u8(a + i), y = g.u8(b + i);
        if (x != y) return false;
        if (x == 0) break;
    }
    return true;
}
std::string entry_dir(const hero_roster::Guest &g, uint32_t e) {
    std::string dir;
    for (uint32_t i = 0; i < 16; ++i) {
        const char c = char(g.u8(e + 0x10u + i));
        if (!c) break;
        dir.push_back(c);
    }
    return dir;
}
std::mutex &shown_mutex() { static std::mutex &m = *new std::mutex; return m; }
std::array<Shown, 4> &shown_table() { static auto &t = *new std::array<Shown, 4>; return t; }
// Simulation thread: the pack's codechars.txt (poll loads it).
std::vector<Art> &art_table() { static auto &t = *new std::vector<Art>; return t; }
// Host choices of empty slots (record state 0) and of the attract screens are forgotten.
void forget_now(const hero_roster::Guest &g) {
    std::array<int32_t, 4> states{};
    for (size_t p = 0; p < 4; ++p) states[p] = int32_t(g.u32(kPlayers + uint32_t(p) * kPlayerStride + 0xC8u));
    code_characters::forget(code_characters::state(), states, g.u32(code_characters::kGameState));
}
} // namespace

std::vector<Art> parse_table(std::istream &in) {
    std::vector<Art> out;
    std::string line;
    while (std::getline(in, line)) {
        std::istringstream s(line);
        Art a;
        std::string source;
        if (!(s >> a.dir >> a.player >> source >> a.alias)) continue;
        if (a.player < 1 || a.player > 4 || source.size() != 16 || a.alias.size() != 16) continue;
        char *end = nullptr;
        a.source = std::strtoull(source.c_str(), &end, 16);
        if (!end || *end) continue;
        if (!(s >> a.kind)) a.kind.clear();
        out.push_back(std::move(a));
    }
    return out;
}

int passport_model(const hero_roster::Guest &g, int slot, std::string *dir) {
    if (slot < 0 || slot > 3) return -1;
    const int32_t passports = int32_t(g.u32(kPassportsOn));
    if (passports <= 0) return -1;
    const uint32_t rec = kPlayers + uint32_t(slot) * kPlayerStride;
    const int32_t character = int32_t(g.u32(rec + 0x08u));
    for (uint32_t k = 0; k < kModelCount; ++k) {
        const uint32_t e = kPassportModels + k * kModelStride;
        if (!g.valid(e, kModelStride)) return -1;
        if (character != int32_t(g.u32(e + 4u)) || slot != int32_t(g.u32(e))) continue;
        if (!same3(g, rec + 0x208u, e + 8u) || !same3(g, rec + 0x220u, e + 0xCu)) continue;
        if (g.u32(e + 0x20u) == 0 || passports >= 2) {
            if (dir) *dir = entry_dir(g, e);
            return int(k);
        }
    }
    return -1;
}

int shown_model(const hero_roster::Guest &g, int slot, std::string *dir) {
    if (slot < 0 || slot > 3) return -1;
    const int k = code_characters::state().code[size_t(slot)];
    if (k >= 0 && k < int(kModelCount)) {
        const uint32_t e = kPassportModels + uint32_t(k) * kModelStride;
        const uint32_t rec = kPlayers + uint32_t(slot) * kPlayerStride;
        if (g.valid(e, kModelStride) && g.u32(e + 4u) == g.u32(rec + 0x08u)) {
            if (dir) *dir = entry_dir(g, e);
            return k;
        }
    }
    return passport_model(g, slot, dir);
}

int loaded_model(const hero_roster::Guest &g, int slot, std::string *dir) {
    if (slot < 0 || slot > 3) return -1;
    const uint32_t a = g.u32(kPlayers + uint32_t(slot) * kPlayerStride + 0xD0u) - (kPassportModels + 0x10u);
    if (a % kModelStride || a / kModelStride >= kModelCount) return -1;
    const uint32_t e = kPassportModels + a;
    if (!g.valid(e, kModelStride)) return -1;
    if (dir) *dir = entry_dir(g, e);
    return int(a / kModelStride);
}

std::unordered_map<uint64_t, std::string> aliases(const hero_roster::Guest &g, const std::vector<Art> &table) {
    std::unordered_map<uint64_t, std::string> out;
    if (table.empty()) return out;
    for (int slot = 0; slot < 4; ++slot) {
        const uint32_t state = g.u32(kPlayers + uint32_t(slot) * kPlayerStride + 0xC8u);
        if (state == 0) continue;
        std::string dir;
        if ((state == 4 || state == 5 ? shown_model(g, slot, &dir) : loaded_model(g, slot, &dir)) < 0) continue;
        for (const Art &a : table)
            if (a.player == slot + 1 && a.dir == dir) out.emplace(a.source, a.alias);
    }
    return out;
}

const char *name_of(const std::string &dir) {
    // portraits_base/code_characters/index.csv (model_dir -> name)
    static const char *const names[][2] = {
        {"gei", "Ice General"}, {"snm", "SM Dwarf"}, {"stk", "Stick Figure"}, {"kjh", "Cap Head"}, {"pnk", "Punk"},
        {"geb", "Battle General"}, {"nin", "Ninja"}, {"stg", "Employee Stig"}, {"wtr", "Waitress"},
        {"css", "Ex Employee Chris"}, {"riz", "Football Player"}, {"arv", "Man With Mace"}, {"dib", "Manager Mike"},
        {"sjb", "Karate Steve"}, {"nud", "Bathrobe Valkyrie"}, {"get", "Town General Death"}, {"sch", "Schoolgirl"},
        {"cel", "Cheerleader"}, {"gec", "Castle General"}, {"gem", "Mountain General"}, {"rat", "Rat"},
        {"ga2", "Evil Wizard Yellow"}, {"gam", "Evil Wizard Green"}, {"ged", "Desert General"}, {"gep", "Sky General"},
        {"sum", "Sumner"}};
    for (const auto &n : names)
        if (dir == n[0]) return n[1];
    return "";
}

// The four empty-slot bases (128 x 64) are drawn under the tally/shop columns and under the empty player columns of
// the character select. The pack image of each continues the shop's tower painting; the select screen shows a variant
// continuing its own castle column instead (tools/textures/hd_select_empty_bases.py, SELECT_ALIAS), in game state
// 0x400A (docs/game_state_map.md). A pack without the variant keeps the shared image (an alias whose image is missing
// is not used).
constexpr std::array<std::pair<uint64_t, const char *>, 4> kEmptyBaseAliases{{
    {0x200fae6bd3346c02ull, "e0b45ac10000c001"},
    {0xeeeab22eeb74ad31ull, "e0b45ac10000c002"},
    {0x3f3082a56bc2bf02ull, "e0b45ac10000c003"},
    {0xaf0856d9c7201bb9ull, "e0b45ac10000c004"},
}};
constexpr uint32_t kCharacterSelectState = 0x400Au;

std::shared_ptr<const textures::HudAliases> capture_aliases(const uint8_t *ram, size_t size) {
    static std::shared_ptr<const textures::HudAliases> last;
    const hero_roster::Guest g{ram, size};
    textures::HudAliases now;
    if (!art_table().empty()) {
        forget_now(g);
        now = aliases(g, art_table());
    }
    if (g.u32(code_characters::kGameState) == kCharacterSelectState)
        for (const auto &[key, alias] : kEmptyBaseAliases) now.emplace(key, alias);
    if (now.empty()) { last.reset(); return nullptr; }
    if (!last || *last != now) last = std::make_shared<const textures::HudAliases>(std::move(now));
    return last;
}

Shown shown(int player) {
    if (player < 0 || player > 3) return {};
    std::lock_guard lock(shown_mutex());
    return shown_table()[size_t(player)];
}

void poll(const hero_roster::Guest &g) {
    static uint64_t loaded_revision = 0;
    std::vector<Art> &table = art_table();
    forget_now(g);
    const uint64_t r = textures::revision.load();
    if (r != loaded_revision) {
        loaded_revision = r;
        table.clear();
        const auto pack = textures::pack_path(true);
        if (!pack.empty()) {
            std::ifstream in(pack / "codechars.txt");
            if (in) table = parse_table(in);
        }
    }
    // The aliases themselves travel with each captured frame (capture_aliases), never from this poll: the picture
    // is drawn later than the game runs.
    textures::hud_alias_provider.store(&capture_aliases, std::memory_order_release);
    std::array<Shown, 4> next{};
    for (int slot = 0; slot < 4; ++slot) {
        const uint32_t state = g.u32(kPlayers + uint32_t(slot) * kPlayerStride + 0xC8u);
        if (state != 4 && state != 5) continue;
        Shown &s = next[size_t(slot)];
        s.code = shown_model(g, slot, &s.dir);
        if (s.code < 0) { s.dir.clear(); continue; }
        s.name = name_of(s.dir);
        for (const Art &a : table)
            if (a.player == slot + 1 && a.dir == s.dir && a.kind == "icon") s.icon = a.alias;
    }
    std::lock_guard lock(shown_mutex());
    shown_table() = next;
}

} // namespace gdl::code_char_art
