#include "hero_roster.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>

namespace gdl::hero_roster {
namespace {

// Class names, focus (record +0x04) and the host's one-line descriptions.
// Abbreviations: CS_CLASS_ABBR 0x801270E8; focus: CS_CLASS_NAMES 0x80130298
// ("STRENTH", "ARMOR", "MAGIC", "SPEED" for class & 3).
const ClassInfo kClasses[16] = {
    {"WAR", "Warrior", "A brute with an axe: the strongest blows of any hero.", 0xC8463Cu, 0},
    {"VAL", "Valkyrie", "A shield maiden clad in steel, hardest of all to bring down.", 0x4E86D8u, 1},
    {"WIZ", "Wizard", "Master of the arcane; his spells strike hardest of all.", 0xB46CE0u, 2},
    {"ARC", "Archer", "Swift and sure, she looses arrows faster than any blade.", 0x5DB04Au, 3},
    {"DWF", "Dwarf", "Stout and stubborn, a war hammer for every foe.", 0xB07A3Cu, 0},
    {"KNI", "Knight", "Sword and plate; a wall of honour against the dark.", 0x9CA6B8u, 1},
    {"SOR", "Sorceress", "Her sorcery turns foes to stone and pure light.", 0xE070B0u, 2},
    {"JES", "Jester", "Quick-witted trickster who juggles death at a dash.", 0xE0B030u, 3},
    {"MIN", "Minotaur", "Horned fury of the labyrinth, crushing all in reach.", 0x8C4A2Cu, 0},
    {"FAL", "Falconess", "Winged huntress, armoured in feathers of steel.", 0x7AA4C8u, 1},
    {"JAC", "Jackal", "Servant of old desert gods, wielding forbidden magic.", 0xC8A050u, 2},
    {"TIG", "Tigress", "Feline hunter, faster than the eye can follow.", 0xE08A2Cu, 3},
    {"OGR", "Ogre", "A mountain of muscle swinging a tree-trunk club.", 0x6E8A3Cu, 0},
    {"UNI", "Unicorn", "Proud and pale, horn and hide hard as diamond.", 0xD8D8F0u, 1},
    {"MED", "Medusa", "Her gaze and her serpents carry ancient spells.", 0x4CB48Cu, 2},
    {"HYE", "Hyena", "Laughing scavenger, swift as a desert wind.", 0xB89A5Cu, 3},
};
const ClassInfo kUnknown = {"???", "Hero", "A hero of the realms.", 0xB0A090u, 0};

// CS_LEVELS 0x80155850: realm id and passport bit of each realm (word 0 and word 8).
const char *kRealmByBit[12] = {"Castle", "Sky", "Mountain", "Ice", "Desert", "Province", "Forest", "Dream", "Temple",
                               "Hell", "Battle", nullptr};

constexpr uint32_t kGameState = 0x8021CC00u, kPlayers = 0x8021E3F0u, kStride = 0x964u;
constexpr uint32_t kPlayerData = 0x80226C30u, kMainOptions = 0x8021CBC8u, kPassportBlocks = 0x8019E218u;
constexpr size_t kNvRecords = 0x914, kNvRecordBytes = 0x70, kNvCapacity = 271;

uint32_t be16(const uint8_t *p) { return uint32_t(p[0]) << 8 | p[1]; }
uint32_t be24(const uint8_t *p) { return uint32_t(p[0]) << 16 | uint32_t(p[1]) << 8 | p[2]; }
uint32_t be32(const uint8_t *p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }

bool name_char(uint8_t c) { return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == ' ' || c == '-' || c == '.' || c == '!' || c == '?'; }
std::string initials_of(const uint8_t *p) {
    std::string s;
    for (int i = 0; i < 3; ++i) s += char(p[i]);
    return s;
}

// ---- Hub state.
struct Hub {
    std::mutex mutex;
    Snapshot snap;
    // Only the simulation thread reads or changes the raw roster cache.
    std::vector<uint8_t> last_records;
    int parsed_count = -2; // -1 scans all records, -2 forces a parse after a short image
    bool have_records = false;
    double next_nvram = 0;
    // thumbnail scheduling
    uint32_t last_state = 0;
    double play_since = -1;
    bool level_shot_taken = false, exit_shot_taken = false;
    CaptureRequest pending;
    uint64_t next_id = 1;
    std::vector<SaveNote> notes;
};
Hub &hub() { static Hub h; return h; }

}  // namespace

const ClassInfo &class_info(int id) { return id >= 0 && id < 16 ? kClasses[id] : kUnknown; }
uint32_t player_colour(int p) {
    static const uint32_t c[4] = {0xFFFF80u, 0x87CEEBu, 0xFFC0E0u, 0x80FF80u}; // CS_HUD_TEXT_COLOURS
    return p >= 0 && p < 4 ? c[p] : 0xFFFFFFu;
}
const char *player_colour_name(int p) {
    static const char *n[4] = {"Yellow", "Blue", "Red", "Green"};
    return p >= 0 && p < 4 ? n[p] : "";
}
const char *realm_of_bit(int bit) { return bit >= 0 && bit < 11 ? kRealmByBit[bit] : nullptr; }

bool Guest::valid(uint32_t address, size_t bytes) const {
    const size_t o = address & 0x1FFFFFFFu;
    return ram && o + bytes <= size;
}
uint32_t Guest::u32(uint32_t a) const { uint32_t v = 0; if (valid(a, 4)) std::memcpy(&v, ram + (a & 0x1FFFFFFFu), 4); return v; }
uint16_t Guest::u16(uint32_t a) const { uint16_t v = 0; if (valid(a, 2)) std::memcpy(&v, ram + (a & 0x1FFFFFFFu), 2); return v; }
uint8_t Guest::u8(uint32_t a) const { return valid(a, 1) ? ram[a & 0x1FFFFFFFu] : 0; }
float Guest::f32(uint32_t a) const { const uint32_t b = u32(a); float f; std::memcpy(&f, &b, 4); return f; }

int32_t eeprom_word(const Guest &g, uint32_t index) {
    // eeprom_800caf68: descriptor bits 0..4 extra byte (1-based), 5..13 nibble offset, 14..16 nibbles - 1.
    if (index >= 0x4F) return -1;
    constexpr uint32_t table = 0x8013DF68u, nibbles = 0x8020D7C0u, extra = 0x8020D848u;
    const uint32_t d = g.u32(table + index * 4u);
    const uint32_t n = (d >> 14) & 7u;
    uint32_t at = ((d >> 5) & 0x1FFu) + n + 1u, left;
    uint32_t value = 0;
    if (at & 1u) { at >>= 1; value = g.u8(nibbles + at) & 0xFu; left = n; }
    else { at >>= 1; left = n + 1u; }
    while (left) {
        if (left == 1) { value = value << 4 | uint32_t(g.u8(nibbles + at - 1u) >> 4); break; }
        left -= 2; value <<= 8; at -= 1; value |= g.u8(nibbles + at);
    }
    if (const uint32_t x = d & 0x1Fu) value = value << 8 | g.u8(extra + x - 1u);
    return int32_t(value);
}

// select3d hook: lines of text-list entry `index` of list 3 (src/ui/text.c TextListGet / TextGetString): G_TEXT_LISTS
// 0x8021CDF4 (TextList {count, first}), G_TEXT_LIST_MSGS 0x8021CDFC, G_TEXT_MESSAGES 0x8021CE00, TOFF 0x8021CE04, TEXT 0x8021CE0C.
static std::string select_motto(const Guest &g, int index) {
    const uint32_t lists = g.u32(0x8021CDF4u), msgs = g.u32(0x8021CDFCu), messages = g.u32(0x8021CE00u);
    const uint32_t offsets = g.u32(0x8021CE04u), data = g.u32(0x8021CE0Cu);
    if (!g.valid(lists + 3u * 8u, 8) || !g.valid(msgs, 4) || !g.valid(offsets, 4) || !g.valid(data, 1)) return {};
    const int32_t count = int32_t(g.u32(lists + 3u * 8u)), first = int32_t(g.u32(lists + 3u * 8u + 4u));
    if (index < 0 || index >= count || first < 0 || first > 100000) return {};
    const int32_t msg = int32_t(g.u32(msgs + uint32_t(first + index) * 4u));
    if (msg < 0 || msg > 100000 || !g.valid(messages + uint32_t(msg) * 0x14u, 0x14)) return {};
    const int32_t lines = int32_t(g.u32(messages + uint32_t(msg) * 0x14u)), line0 = int32_t(g.u32(messages + uint32_t(msg) * 0x14u + 4u));
    std::string out;
    for (int32_t k = 0; k < lines && k < 4; ++k) {
        if (!g.valid(offsets + uint32_t(line0 + k) * 4u, 4)) break;
        uint32_t a = data + g.u32(offsets + uint32_t(line0 + k) * 4u);
        std::string line;
        for (int n = 0; n < 48 && g.valid(a, 1); ++n, ++a) { const char c = char(g.u8(a)); if (!c) break; if (c >= 32 && c < 127) line += c; }
        if (!out.empty()) out += '\n';
        out += line;
    }
    return out;
}

SelectState read_select(const Guest &g) {
    SelectState s;
    s.game_state = g.u32(kGameState);
    s.active = s.game_state == 0x400Au;
    if (!s.active) return s;
    const bool passports_required = (g.u32(kMainOptions) & 0x01000000u) != 0;
    for (int p = 0; p < 4; ++p) {
        const uint32_t rec = kPlayers + uint32_t(p) * kStride;
        const uint32_t state = g.u32(rec + 0xC8u);
        SelectPlayer &out = s.players[size_t(p)];
        if (state != 4 && state != 5) continue;
        out.shown = true;
        out.chosen = state == 5;
        out.character = int(g.u32(rec + 0x08u) & 0xFu);
        out.choice = int(g.u32(rec + 0x04u) & 0x7u);
        out.motto = select_motto(g, out.choice);   // select3d hook
        const int32_t level = int32_t(g.u32(rec + 0x7A0u));
        out.level = level > 0 ? level : 1;
        uint8_t initials[3] = {g.u8(rec + 0x208u), g.u8(rec + 0x209u), g.u8(rec + 0x20Au)};
        if (name_char(initials[0]) && name_char(initials[1]) && name_char(initials[2]) && std::memcmp(initials, "___", 3) != 0)
            out.initials = initials_of(initials);
        // CsPlayerStatsShow: the record's own statistics when it keeps them (a passport in use,
        // PassportMissing 0x80065048, or the choice in +0x7B4 >> 4 is this character), else the
        // character data's starting values.
        const bool has_code = !(g.u8(rec + 0x220u) == '_' && g.u8(rec + 0x221u) == '_' && g.u8(rec + 0x222u) == '_');
        const bool keep = passports_required && has_code && g.u32(rec + 0xD0u) == 0;
        const uint32_t choice = g.u32(rec + 0x7B4u);
        const uint32_t data = g.u32(kPlayerData + uint32_t(p) * 4u);
        const bool data_ok = data >= 0x80000000u && g.valid(data, 0x44);
        if (keep || (choice != 0 && int(choice >> 4) == out.character) || !data_ok) {
            out.stat[Strength] = g.f32(rec + 0xD4u);
            out.stat[Armor] = g.f32(rec + 0xD8u);
            out.stat[Magic] = g.f32(rec + 0xDCu);
            out.stat[Speed] = g.f32(rec + 0xE0u);
        } else {
            out.stat[Strength] = g.f32(data + 0x24u);
            out.stat[Speed] = g.f32(data + 0x2Cu);
            out.stat[Armor] = g.f32(data + 0x34u);
            out.stat[Magic] = g.f32(data + 0x3Cu);
        }
        if (data_ok) {
            out.stat_max[Strength] = g.f32(data + 0x28u);
            out.stat_max[Speed] = g.f32(data + 0x30u);
            out.stat_max[Armor] = g.f32(data + 0x38u);
            out.stat_max[Magic] = g.f32(data + 0x40u);
        }
        for (auto &v : out.stat) if (!std::isfinite(v) || v < 0 || v > 100000) v = 0;
        for (auto &v : out.stat_max) if (!std::isfinite(v) || v < 0 || v > 100000) v = 0;
    }
    return s;
}

std::string SavedHero::key() const {
    std::string k;
    for (char c : initials) k += (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ? c : '_';
    return k + "_" + class_info(class_id).abbr;
}

bool parse_record(const uint8_t *r, SavedHero &h) {
    const uint8_t *ini = r + 0x66;
    if (!(ini[0] >= 0x30 && name_char(ini[0]) && name_char(ini[1]) && name_char(ini[2]))) return false;
    h.initials = initials_of(ini);
    h.class_id = r[0] & 0xF;
    h.realm_bits = uint32_t(r[1]) | uint32_t(r[0] & 0xF0u) << 4;
    h.rune_bits = be16(r + 4) & 0x1FFFu;
    h.play_seconds = int(be24(r + 7));
    h.credits = int(be16(r + 0x0A));
    h.enemies = int(be16(r + 0x0C));
    h.generators = int(be16(r + 0x0E));
    h.treasures = int(be16(r + 0x10));
    h.garm = int(be16(r + 0x12));
    h.skorne = int(be16(r + 0x14));
    for (int i = 0; i < 16; ++i) {
        const uint8_t *e = r + 0x16 + i * 5;
        ClassRecord &c = h.classes[size_t(i)];
        c.level = e[0];
        c.stat[Strength] = e[1] * 5;
        c.stat[Armor] = e[2] * 5;
        c.stat[Speed] = e[3] * 5;
        c.stat[Magic] = e[4] * 5;
    }
    h.level = h.classes[size_t(h.class_id)].level;
    h.stamp = be32(r + 0x6C);
    return true;
}

std::vector<SavedHero> parse_nvram(const uint8_t *nv, size_t size, int count) {
    std::vector<SavedHero> out;
    // The magic "pas4" is written only by PassportNvFormat (operator reset); PassportNvSave stores records
    // without it (seen on a fresh cabinet), so the EEPROM count, not the magic, says which records are in use.
    if (!nv || size < kNvRecords + kNvRecordBytes) return out;
    const size_t fit = std::min<size_t>(kNvCapacity, (size - kNvRecords) / kNvRecordBytes);
    const size_t n = count < 0 ? fit : std::min<size_t>(size_t(count), fit);
    // Sort compact indices, retaining the original slot order for equal stamps.
    struct Entry { uint32_t stamp; int record; };
    std::array<Entry, kNvCapacity> order;
    for (size_t i = 0; i < n; ++i)
        order[i] = {be32(nv + kNvRecords + i * kNvRecordBytes + 0x6C), int(i)};
    std::sort(order.begin(), order.begin() + n, [](Entry a, Entry b) {
        return a.stamp != b.stamp ? a.stamp > b.stamp : a.record < b.record;
    });
    if (count >= 0) out.reserve(n);
    for (size_t i = 0; i < n; ++i) {
        SavedHero h;
        const int slot = order[i].record;
        // Missing counts require scanning past corrupt or empty records.
        if (!parse_record(nv + kNvRecords + size_t(slot) * kNvRecordBytes, h)) continue;
        h.record = slot;
        out.push_back(std::move(h));
    }
    return out;
}

BlockExtras read_block(const Guest &g, int slot, int class_id) {
    BlockExtras x;
    if (slot < 0 || slot > 3) return x;
    const uint32_t b = kPassportBlocks + uint32_t(slot) * 0x200u;
    if (!g.valid(b, 0x200)) return x;
    uint8_t raw[0x200];
    for (uint32_t i = 0; i < 0x200; ++i) raw[i] = g.u8(b + i);
    if (be16(raw) != 0x2001u) return x;
    x.valid = true;
    x.gold = int32_t(be32(raw + 4));
    x.treasures = int32_t(be32(raw + 0x20));
    if (class_id >= 0 && class_id < 16) x.class_xp = int32_t(be32(raw + 0x40 + class_id * 0x14 + 4));
    return x;
}

// ---- The hub.
void poll(const Guest &g, const uint8_t *nvram, size_t nvram_size, double now) {
    Hub &h = hub();
    static double last_poll = -1;
    if (!nvram && last_poll >= 0 && now - last_poll < 0.012) return; // the UI needs about 60 updates a second
    last_poll = now;
    const SelectState select = read_select(g);
    // Diagnostic fixtures for tests/hero_roster_tests.cpp: GDL_HERO_RAM_DUMP=DIR writes the guest RAM once
    // the select screen has shown players for two seconds (select.ram), and RAM + NVRAM after each save
    // the hub sees (save.ram, save.nvram; the last one wins). Local test data only.
    static const char *dump_dir = std::getenv("GDL_HERO_RAM_DUMP");
    static double select_since = -1;
    static bool select_dumped = false;
    static std::vector<uint8_t> dump_nvram;
    auto dump = [&](const char *name, const uint8_t *bytes, size_t size) {
        std::error_code ec;
        std::filesystem::create_directories(std::filesystem::u8path(dump_dir), ec);
        std::ofstream f(std::filesystem::u8path(dump_dir) / name, std::ios::binary | std::ios::trunc);
        f.write(reinterpret_cast<const char *>(bytes), std::streamsize(size));
    };
    if (dump_dir && *dump_dir) {
        bool shown = false;
        for (const auto &p : select.players) shown = shown || p.shown;
        if (shown && select_since < 0) select_since = now;
        if (!shown) select_since = -1;
        if (shown && !select_dumped && now - select_since > 2.0) { select_dumped = true; dump("select.ram", g.ram, g.size); }
        if (nvram) dump_nvram.assign(nvram, nvram + nvram_size);
    }
    const uint32_t state = g.u32(kGameState);
    std::vector<SavedHero> heroes;
    bool roster_valid = false;
    bool refresh_roster = nvram != nullptr;
    std::vector<size_t> changed_records;
    if (nvram && nvram_size >= kNvRecords) {
        const int32_t count = eeprom_word(g, 0x4C);
        roster_valid = count >= 0 && count <= int32_t(kNvCapacity);
        const int parsed_count = roster_valid ? count : -1;
        const uint8_t *records = nvram + kNvRecords;
        const size_t bytes = std::min(nvram_size - kNvRecords, kNvCapacity * kNvRecordBytes);
        const bool changed = !h.have_records || bytes != h.last_records.size() ||
                             (bytes && std::memcmp(records, h.last_records.data(), bytes) != 0);
        // The EEPROM count can become valid at boot without a change to NVRAM.
        refresh_roster = changed || h.parsed_count != parsed_count;
        if (refresh_roster) heroes = parse_nvram(nvram, nvram_size, parsed_count);
        if (h.have_records && changed) {
            for (size_t i = 0; (i + 1) * kNvRecordBytes <= bytes; ++i) {   // whole records only: parse_record and memcmp read 0x70 bytes
                const size_t o = i * kNvRecordBytes;
                if (o + kNvRecordBytes > h.last_records.size() ||
                    std::memcmp(&records[o], &h.last_records[o], kNvRecordBytes) != 0) changed_records.push_back(i);
            }
        }
        if (changed) h.last_records.assign(records, records + bytes);
        h.parsed_count = parsed_count;
        h.have_records = true;
    } else if (nvram) {
        h.parsed_count = -2; // Clear the displayed list, retain the last complete image for save detection.
    }
    std::lock_guard<std::mutex> lock(h.mutex);
    // Gameplay pictures for thumbnails: one 12 s into each level, one when someone starts leaving
    // through an exit (exit mode 0x8021CC08 > 0, or a player standing on an exit, state 6).
    if (state == 0x400Fu) {
        if (h.last_state != 0x400Fu) { h.play_since = now; h.level_shot_taken = false; h.exit_shot_taken = false; }
        bool leaving = int32_t(g.u32(0x8021CC08u)) > 0;
        for (int p = 0; p < 4; ++p) leaving = leaving || g.u32(kPlayers + uint32_t(p) * kStride + 0xC8u) == 6;
        const bool want = (!h.level_shot_taken && now - h.play_since >= 12.0) || (leaving && !h.exit_shot_taken);
        if (want && !h.pending.valid) {
            if (leaving) h.exit_shot_taken = true; else h.level_shot_taken = true;
            h.pending = CaptureRequest{};
            h.pending.valid = true; h.pending.id = h.next_id++; h.pending.for_save = false;
        }
    }
    h.last_state = state;
    // A record written: which hero, and the slot whose passport block holds its full values.
    for (size_t i : changed_records) {
        SavedHero hero;
        const uint8_t *r = &h.last_records[i * kNvRecordBytes];
        if (!parse_record(r, hero)) continue;
        SaveNote note;
        note.key = hero.key();
        note.stamp = hero.stamp;
        for (int p = 0; p < 4; ++p) {
            const uint32_t rec = kPlayers + uint32_t(p) * kStride;
            if (g.u8(rec + 0x208u) == uint8_t(hero.initials[0]) && g.u8(rec + 0x209u) == uint8_t(hero.initials[1]) &&
                g.u8(rec + 0x20Au) == uint8_t(hero.initials[2]) && int(g.u32(rec + 0x08u) & 0xFu) == hero.class_id) {
                // The code identifies the passport (compared here only; never stored or shown).
                bool same = true;
                for (int k = 0; k < 3; ++k) {
                    uint8_t c = g.u8(rec + 0x220u + uint32_t(k));
                    if (k == 0 && int16_t(g.u16(rec + 0x214u)) != 0) c = uint8_t(c + 0x11u);
                    same = same && c == r[0x69 + k];
                }
                if (!same) continue;
                note.player = p;
                const BlockExtras x = read_block(g, p, hero.class_id);
                if (x.valid) note.gold = x.gold;
                break;
            }
        }
        h.notes.push_back(note);
        // every save overwrites them: the files hold the state after the last save
        if (dump_dir && *dump_dir && !dump_nvram.empty()) {
            dump("save.ram", g.ram, g.size);
            dump("save.nvram", dump_nvram.data(), dump_nvram.size());
        }
        if (!h.pending.valid || !h.pending.for_save) {
            CaptureRequest req;
            req.valid = true; req.id = h.next_id++; req.for_save = true; req.player_colour = std::max(note.player, 0);
            if (h.pending.valid) req.keys = h.pending.keys;
            h.pending = req;
        }
        h.pending.keys.push_back(note.key);
    }
    Snapshot &s = h.snap;
    s.select = select;
    s.game_state = state;
    if (refresh_roster) { s.heroes = std::move(heroes); s.roster_valid = roster_valid; }
    ++s.generation;
}

Snapshot snapshot() { Hub &h = hub(); std::lock_guard<std::mutex> lock(h.mutex); return h.snap; }
uint32_t game_state() { Hub &h = hub(); std::lock_guard<std::mutex> lock(h.mutex); return h.snap.select.game_state; }
CaptureRequest take_capture_request() {
    Hub &h = hub(); std::lock_guard<std::mutex> lock(h.mutex);
    CaptureRequest r = h.pending; h.pending = CaptureRequest{}; return r;
}
std::vector<SaveNote> take_save_notes() {
    Hub &h = hub(); std::lock_guard<std::mutex> lock(h.mutex);
    std::vector<SaveNote> n; n.swap(h.notes); return n;
}

// ---- Images.
namespace {
uint32_t crc_table(uint32_t n) { uint32_t c = n; for (int k = 0; k < 8; ++k) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1; return c; }
uint32_t crc32(const uint8_t *p, size_t n, uint32_t c = 0) {
    // Built once under the C++ static-init lock: write_png can run on several threads.
    static const std::array<uint32_t, 256> t = [] { std::array<uint32_t, 256> a{}; for (uint32_t i = 0; i < 256; ++i) a[i] = crc_table(i); return a; }();
    c = ~c;
    for (size_t i = 0; i < n; ++i) c = t[(c ^ p[i]) & 0xFF] ^ (c >> 8);
    return ~c;
}
void put32(std::vector<uint8_t> &o, uint32_t v) { o.push_back(uint8_t(v >> 24)); o.push_back(uint8_t(v >> 16)); o.push_back(uint8_t(v >> 8)); o.push_back(uint8_t(v)); }
void chunk(std::vector<uint8_t> &o, const char *type, const std::vector<uint8_t> &data) {
    put32(o, uint32_t(data.size()));
    const size_t start = o.size();
    o.insert(o.end(), type, type + 4);
    o.insert(o.end(), data.begin(), data.end());
    put32(o, crc32(&o[start], o.size() - start));
}
}

bool write_png(const std::string &path, const Image &im) {
    if (im.w <= 0 || im.h <= 0 || im.rgba.size() != size_t(im.w) * size_t(im.h)) return false;
    std::vector<uint8_t> raw;
    raw.reserve(size_t(im.h) * (size_t(im.w) * 3 + 1));
    for (int y = 0; y < im.h; ++y) {
        raw.push_back(0);
        for (int x = 0; x < im.w; ++x) {
            const uint32_t c = im.rgba[size_t(y) * size_t(im.w) + size_t(x)];
            raw.push_back(uint8_t(c)); raw.push_back(uint8_t(c >> 8)); raw.push_back(uint8_t(c >> 16));
        }
    }
    std::vector<uint8_t> z{0x78, 0x01};
    uint32_t a = 1, b = 0;
    for (uint8_t v : raw) { a = (a + v) % 65521u; b = (b + a) % 65521u; }
    for (size_t at = 0; at < raw.size() || raw.empty();) {
        const size_t n = std::min<size_t>(65535, raw.size() - at);
        const bool last = at + n >= raw.size();
        z.push_back(last ? 1 : 0);
        z.push_back(uint8_t(n)); z.push_back(uint8_t(n >> 8)); z.push_back(uint8_t(~n)); z.push_back(uint8_t(~n >> 8));
        z.insert(z.end(), raw.begin() + std::ptrdiff_t(at), raw.begin() + std::ptrdiff_t(at + n));
        at += n;
        if (last) break;
    }
    put32(z, b << 16 | a);
    std::vector<uint8_t> o{0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    std::vector<uint8_t> ihdr;
    put32(ihdr, uint32_t(im.w)); put32(ihdr, uint32_t(im.h));
    ihdr.insert(ihdr.end(), {8, 2, 0, 0, 0});
    chunk(o, "IHDR", ihdr);
    chunk(o, "IDAT", z);
    chunk(o, "IEND", {});
    std::error_code ec;
    const std::filesystem::path target = std::filesystem::u8path(path), temp = std::filesystem::u8path(path + ".partial");
    std::filesystem::create_directories(target.parent_path(), ec);
    {
        std::ofstream f(temp, std::ios::binary | std::ios::trunc);
        f.write(reinterpret_cast<const char *>(o.data()), std::streamsize(o.size()));
        f.close();   // flush now: a full disk must fail here, not leave a truncated PNG renamed into place
        if (!f) { std::filesystem::remove(temp, ec); return false; }
    }
    std::filesystem::rename(temp, target, ec);
    if (ec) { std::filesystem::remove(temp, ec); return false; }
    return true;
}

bool read_png(const std::string &path, Image &im) {
    std::ifstream f(std::filesystem::u8path(path), std::ios::binary);
    std::vector<uint8_t> d((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (d.size() < 33 || std::memcmp(d.data() + 1, "PNG", 3) != 0) return false;
    uint32_t w = 0, h = 0; int channels = 0;
    std::vector<uint8_t> z;
    for (size_t at = 8; at + 12 <= d.size();) {
        const uint32_t n = be32(&d[at]);
        if (at + 12 + n > d.size()) return false;
        const uint8_t *type = &d[at + 4], *data = &d[at + 8];
        if (!std::memcmp(type, "IHDR", 4) && n >= 13) {
            w = be32(data); h = be32(data + 4);
            if (data[8] != 8 || data[12] != 0) return false;
            channels = data[9] == 2 ? 3 : data[9] == 6 ? 4 : 0;
            if (!channels) return false;
        } else if (!std::memcmp(type, "IDAT", 4)) z.insert(z.end(), data, data + n);
        else if (!std::memcmp(type, "IEND", 4)) break;
        at += 12 + n;
    }
    if (!w || !h || w > 4096 || h > 4096 || z.size() < 2) return false;
    std::vector<uint8_t> raw;
    for (size_t at = 2; at < z.size();) { // stored blocks only (the files this module writes)
        const uint8_t head = z[at];
        if ((head >> 1 & 3) != 0 || at + 5 > z.size()) return false;
        const size_t n = size_t(z[at + 1]) | size_t(z[at + 2]) << 8;
        if (at + 5 + n > z.size()) return false;
        raw.insert(raw.end(), z.begin() + std::ptrdiff_t(at + 5), z.begin() + std::ptrdiff_t(at + 5 + n));
        at += 5 + n;
        if (head & 1) break;
    }
    const size_t stride = size_t(w) * size_t(channels) + 1;
    if (raw.size() < stride * h) return false;
    im.w = int(w); im.h = int(h); im.rgba.assign(size_t(w) * h, 0);
    for (uint32_t y = 0; y < h; ++y) {
        if (raw[y * stride] != 0) return false; // filter: none only
        const uint8_t *row = &raw[y * stride + 1];
        for (uint32_t x = 0; x < w; ++x) {
            const uint8_t *p = row + x * size_t(channels);
            im.rgba[y * w + x] = uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(channels == 4 ? p[3] : 255) << 24;
        }
    }
    return true;
}

bool read_ppm(const std::string &path, Image &im) {
    std::ifstream f(std::filesystem::u8path(path), std::ios::binary);
    std::string magic; int w = 0, h = 0, max = 0;
    if (!(f >> magic >> w >> h >> max) || magic != "P6" || w <= 0 || h <= 0 || w > 16384 || h > 16384 || max != 255) return false;
    f.get();
    {   // the pixel data must really be in the file before the header's size is allocated
        const auto here = f.tellg();
        f.seekg(0, std::ios::end);
        const auto end = f.tellg();
        f.seekg(here);
        if (here < 0 || end < here || uint64_t(end - here) < uint64_t(w) * uint64_t(h) * 3) return false;
    }
    std::vector<uint8_t> px(size_t(w) * size_t(h) * 3);
    if (!f.read(reinterpret_cast<char *>(px.data()), std::streamsize(px.size()))) return false;
    im.w = w; im.h = h; im.rgba.resize(size_t(w) * size_t(h));
    for (size_t i = 0; i < im.rgba.size(); ++i) im.rgba[i] = uint32_t(px[i * 3]) | uint32_t(px[i * 3 + 1]) << 8 | uint32_t(px[i * 3 + 2]) << 16 | 0xFF000000u;
    return true;
}

Image trim_black_bars(const Image &src) {
    if (src.w <= 8 || src.h <= 8 || src.rgba.size() < size_t(src.w) * size_t(src.h)) return src;
    auto bright = [&](int x0, int y0, int dx, int dy, int n) {
        uint64_t sum = 0;
        for (int i = 0; i < n; ++i) {
            const uint32_t c = src.rgba[size_t(y0 + dy * i) * size_t(src.w) + size_t(x0 + dx * i)];
            sum += (c & 0xFF) + (c >> 8 & 0xFF) + (c >> 16 & 0xFF);
        }
        return sum / uint64_t(3 * n);
    };
    int x0 = 0, x1 = src.w - 1, y0 = 0, y1 = src.h - 1;
    while (x0 < x1 && bright(x0, 0, 0, 1, src.h) < 6) ++x0;
    while (x1 > x0 && bright(x1, 0, 0, 1, src.h) < 6) --x1;
    while (y0 < y1 && bright(x0, y0, 1, 0, x1 - x0 + 1) < 6) ++y0;
    while (y1 > y0 && bright(x0, y1, 1, 0, x1 - x0 + 1) < 6) --y1;
    const int w = x1 - x0 + 1, h = y1 - y0 + 1;
    if (w < src.w / 4 || h < src.h / 4) return src; // a dark picture, not bars
    Image out;
    out.w = w; out.h = h; out.rgba.resize(size_t(w) * size_t(h));
    for (int y = 0; y < h; ++y)
        std::memcpy(&out.rgba[size_t(y) * size_t(w)], &src.rgba[size_t(y0 + y) * size_t(src.w) + size_t(x0)], size_t(w) * 4);
    return out;
}

Image downscale(const Image &src, int w, int h, float bias_y) {
    Image out;
    if (src.w <= 0 || src.h <= 0 || w <= 0 || h <= 0) return out;
    // Crop the source to the target's shape around its centre, then box-filter.
    const double target = double(w) / double(h), shape = double(src.w) / double(src.h);
    double cw = src.w, ch = src.h;
    if (shape > target) cw = ch * target; else ch = cw / target;
    const double x0 = (src.w - cw) * 0.5, y0 = (src.h - ch) * double(std::clamp(bias_y, 0.0f, 1.0f));
    out.w = w; out.h = h; out.rgba.resize(size_t(w) * size_t(h));
    for (int y = 0; y < h; ++y) {
        const int sy0 = int(y0 + ch * y / h), sy1 = std::max(sy0 + 1, int(y0 + ch * (y + 1) / h));
        for (int x = 0; x < w; ++x) {
            const int sx0 = int(x0 + cw * x / w), sx1 = std::max(sx0 + 1, int(x0 + cw * (x + 1) / w));
            uint64_t r = 0, gch = 0, b = 0, n = 0;
            for (int yy = sy0; yy < std::min(sy1, src.h); ++yy)
                for (int xx = sx0; xx < std::min(sx1, src.w); ++xx) {
                    const uint32_t c = src.rgba[size_t(yy) * size_t(src.w) + size_t(xx)];
                    r += c & 0xFF; gch += c >> 8 & 0xFF; b += c >> 16 & 0xFF; ++n;
                }
            if (!n) n = 1;
            out.rgba[size_t(y) * size_t(w) + size_t(x)] = uint32_t(r / n) | uint32_t(gch / n) << 8 | uint32_t(b / n) << 16 | 0xFF000000u;
        }
    }
    return out;
}

Image upscale_epx(const Image &s) {
    Image o;
    if (s.w <= 0 || s.h <= 0) return o;
    o.w = s.w * 2; o.h = s.h * 2; o.rgba.resize(size_t(o.w) * size_t(o.h));
    auto at = [&](int x, int y) { return s.rgba[size_t(std::clamp(y, 0, s.h - 1)) * size_t(s.w) + size_t(std::clamp(x, 0, s.w - 1))]; };
    for (int y = 0; y < s.h; ++y)
        for (int x = 0; x < s.w; ++x) {
            const uint32_t p = at(x, y), a = at(x, y - 1), b = at(x + 1, y), c = at(x - 1, y), d = at(x, y + 1);
            uint32_t e0 = p, e1 = p, e2 = p, e3 = p;
            if (c == a && c != d && a != b) e0 = a;
            if (a == b && a != c && b != d) e1 = b;
            if (d == c && d != b && c != a) e2 = c;
            if (b == d && b != a && d != c) e3 = d;
            o.rgba[size_t(y * 2) * size_t(o.w) + size_t(x * 2)] = e0;
            o.rgba[size_t(y * 2) * size_t(o.w) + size_t(x * 2 + 1)] = e1;
            o.rgba[size_t(y * 2 + 1) * size_t(o.w) + size_t(x * 2)] = e2;
            o.rgba[size_t(y * 2 + 1) * size_t(o.w) + size_t(x * 2 + 1)] = e3;
        }
    return o;
}

}  // namespace gdl::hero_roster
