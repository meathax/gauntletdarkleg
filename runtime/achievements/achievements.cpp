#include <atomic>
// Achievements tracker. Guest RAM addresses: docs/game_state_map.md and docs/achievements.md (all read only).
#include "achievements.h"
#include "rl_client.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>

namespace gdl::achievements {
static std::atomic<unsigned> g_player_mask{0xFu};   // seats whose deeds count (Tracker::set_player_mask)

const char *tier_name(Tier tier) {
    switch (tier) {
    case Tier::Quick: return "Quick";
    case Tier::Medium: return "Seasoned";
    case Tier::Long: return "Heroic";
    case Tier::Epic: return "Legendary";
    }
    return "";
}

// ---- the list (keep ids and keys stable: the hosted Recomp Achievements list uses them) ----
const std::vector<Definition> &definitions() {
    static const std::vector<Definition> list = {
        // Quick: the first hour.
        {1, "first_blood", "First Blood", "Slay your first enemy.", 5, Tier::Quick, 1, "progression"},
        {2, "spawn_killer", "Spawn Killer", "Destroy 5 monster generators.", 5, Tier::Quick, 5, ""},
        {3, "needs_food", "Needs Food, Badly!", "Eat food while your health is below 100.", 5, Tier::Quick, 1, ""},
        {4, "full_throttle", "Full Throttle", "Fill your Turbo meter and unleash a Turbo attack.", 5, Tier::Quick, 1, ""},
        {5, "arcane_nova", "Arcane Nova", "Cast a magic potion and slay 5 enemies in the blast.", 5, Tier::Quick, 1, ""},
        {6, "through_the_portal", "Through the Portal", "Complete your first level.", 5, Tier::Quick, 1, "progression"},
        {7, "crate_cracker", "Crate Cracker", "Smash open 25 barrels or chests.", 5, Tier::Quick, 25, ""},
        {8, "overcharged", "Overcharged", "Have 3 power-ups active on one hero at once.", 5, Tier::Quick, 1, ""},
        // Seasoned: a few evenings.
        {9, "monster_masher", "Monster Masher", "Slay 1,000 enemies.", 10, Tier::Medium, 1000, ""},
        {10, "frenzy", "Frenzy", "Slay 15 enemies within 5 seconds.", 10, Tier::Medium, 15, ""},
        {11, "giant_slayer", "Giant Slayer", "Defeat a realm boss.", 10, Tier::Medium, 1, "progression"},
        {12, "reapers_bane", "Reaper's Bane", "Banish Death himself.", 10, Tier::Medium, 1, ""},
        {13, "rune_seeker", "Rune Seeker", "Find a hidden runestone.", 10, Tier::Medium, 1, ""},
        {14, "secret_seeker", "Secret Seeker", "Discover a secret level.", 10, Tier::Medium, 1, ""},
        {15, "fellowship", "Fellowship", "Complete a level with two or more heroes.", 10, Tier::Medium, 1, ""},
        {16, "close_call", "Close Call", "Finish a level with a hero on less than 50 health.", 10, Tier::Medium, 1, ""},
        {17, "many_faces", "Many Faces", "Play as 4 different heroes.", 10, Tier::Medium, 4, ""},
        {18, "battle_hardened", "Battle-Hardened", "Raise a hero to level 20.", 10, Tier::Medium, 20, ""},
        {37, "alter_ego", "Alter Ego", "Enter battle as an unlocked Alter Ego hero.", 10, Tier::Medium, 1, ""},
        {38, "blitz", "Blitz", "Clear a normal realm level in under 2 minutes.", 10, Tier::Medium, 1, ""},
        // Heroic: conquer every realm (every level on its normal path, boss included).
        {19, "lord_of_the_castle", "Lord of the Castle", "Complete every level of the Castle realm.", 25, Tier::Long, 5, "progression"},
        {20, "king_of_the_mountain", "King of the Mountain", "Complete every level of the Mountain realm.", 25, Tier::Long, 6, "progression"},
        {21, "sand_walker", "Sand Walker", "Complete every level of the Desert realm.", 25, Tier::Long, 5, "progression"},
        {22, "heart_of_the_forest", "Heart of the Forest", "Complete every level of the Forest realm.", 25, Tier::Long, 5, "progression"},
        {23, "town_crier", "Town Crier", "Complete every level of the Town realm.", 25, Tier::Long, 5, "progression"},
        {24, "frostbitten", "Frostbitten", "Complete every level of the Ice realm.", 25, Tier::Long, 5, "progression"},
        {25, "dream_walker", "Dream Walker", "Complete every level of the Dream realm.", 25, Tier::Long, 4, "progression"},
        {26, "head_in_the_clouds", "Head in the Clouds", "Complete every level of the Sky realm.", 25, Tier::Long, 4, "progression"},
        // Heroic skill.
        {27, "untouchable", "Untouchable", "Complete a level lasting at least a minute without any hero taking a hit.", 25, Tier::Long, 1, ""},
        {28, "iron_will", "Iron Will", "Defeat a realm boss without any hero falling.", 25, Tier::Long, 1, ""},
        {39, "cold_steel", "Cold Steel", "Defeat a realm boss without using a magic potion.", 25, Tier::Long, 1, ""},
        {29, "bestiary", "Bestiary", "Slay 20 different kinds of creature.", 25, Tier::Long, 20, ""},
        // Legendary: the long haul.
        {30, "keeper_of_the_runes", "Keeper of the Runes", "Hold all 13 runestones with one hero.", 50, Tier::Epic, 13, ""},
        {31, "legend_slayer", "Legend Slayer", "Defeat all 11 bosses.", 50, Tier::Epic, 11, ""},
        {32, "skorne_falls", "Skorne Falls", "Defeat Skorne in his Underworld lair.", 50, Tier::Epic, 1, "progression"},
        {35, "dark_legacy", "Dark Legacy", "Defeat Garm on the Battlefield and claim the true ending.", 50, Tier::Epic, 1, "win"},
        {40, "godslayer", "Godslayer", "Defeat Underworld Skorne or Garm without any hero falling.", 50, Tier::Epic, 1, ""},
        {33, "vault_raider", "Vault Raider", "Enter all 9 secret levels.", 50, Tier::Epic, 9, ""},
        {34, "army_of_one", "Army of One", "Slay 10,000 enemies.", 50, Tier::Epic, 10000, ""},
        {36, "living_legend", "Living Legend", "Raise a hero to level 99.", 50, Tier::Epic, 99, ""},
    };
    return list;
}

namespace {
// Guest RAM (docs/game_state_map.md, docs/achievements.md).
constexpr uint32_t G_STATE = 0x8021CC00u, G_FRAME = 0x8021CC18u, G_LEVEL = 0x8021CBE8u, G_IN_GAME = 0x8021CC44u;
constexpr uint32_t G_LEVEL_TYPE = 0x8021D16Cu, G_TIME = 0x8021CF58u;
constexpr uint32_t G_CREATURES = 0x80220BB0u, G_CREATURE_COUNT = 0x8021CD28u, kCreatureSize = 0x368u;
constexpr uint32_t G_ITEMS = 0x8021CDA8u, G_ITEM_COUNT = 0x8021CDA0u, kItemSize = 0xD8u;
constexpr uint32_t G_PLAYERS = 0x8021E3F0u, kPlayerSize = 0x964u;
constexpr uint32_t P_CLASS = 0x08, P_STATE = 0xC8, P_POWERUPS = 0x108, P_KILLS = 0x1CC, P_GENERATORS = 0x1D0,
                   P_TREASURE = 0x1D4, P_KEYS = 0x1D8, P_POTIONS = 0x1DC, P_HEALTH = 0x758, P_RAGE = 0x75C,
                   P_MAGIC_HELD = 0x778, P_LEVEL = 0x7A0, P_RUNES = 0x7B8;
constexpr uint32_t kStatePlay = 0x400Fu, kStateTally = 0x4011u, kDeathKind = 0x18u;
constexpr int kBossFirst = 0x1E, kBossLast = 0x28, kSkorneLair = 0x27, kGarmLair = 0x28;

// Normal-path level indices of the eight main realms (docs/game_state_map.md section 8):
// Castle skips A2 (index 2), Dream skips J2 and J6 (1, 4), Sky skips K1 (0).
struct RealmPath { int realm; int key_id; std::vector<int> levels; };
const std::vector<RealmPath> &realm_paths() {
    static const std::vector<RealmPath> paths = {
        {1, 19, {0, 1, 3, 4, 5}}, {2, 20, {0, 1, 2, 3, 4, 5}}, {3, 21, {0, 1, 2, 3, 4}}, {4, 22, {0, 1, 2, 3, 4}},
        {7, 23, {0, 1, 2, 3, 4}}, {9, 24, {0, 1, 2, 3, 4}}, {10, 25, {0, 2, 3, 5}}, {11, 26, {1, 2, 3, 4}},
    };
    return paths;
}

int popcount(uint32_t v) { int n = 0; while (v) { v &= v - 1; ++n; } return n; }
float as_float(uint32_t v) { float f; std::memcpy(&f, &v, 4); return f; }
int64_t unix_now() {
    return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}
}  // namespace

struct Tracker::State {
    std::string file, version;
    bool loaded = false, tracking = true, dirty = false;
    std::string paused_reason;
    LauncherClient launcher;
    std::chrono::steady_clock::time_point last_save{}, last_connect{};

    // persisted
    std::map<std::string, int64_t> unlocked;          // key -> unix time
    uint64_t kills = 0, generators = 0, treasure = 0, keys = 0, potions = 0, crates = 0, powerups = 0;
    uint32_t classes = 0, kinds = 0, bosses = 0, secrets = 0, realms_seen = 0, best_runes = 0, best_level = 0;
    std::map<int, uint32_t> completed;                  // realm -> bit per level index
    std::map<std::string, HeroRecord> heroes;           // "NAME#class" -> battle record
    std::function<std::string(int)> name_of;
    std::vector<const Definition *> fresh;
    static std::string hero_key(const std::string &name, uint32_t cls) { return name + "#" + std::to_string(cls); }
    HeroRecord *hero_of(const ReadWord &read, unsigned p, uint32_t base) {
        const uint32_t cls = read(base + P_CLASS);
        if (cls >= 16 || !name_of) return nullptr;
        const std::string name = name_of(int(p));
        return name.empty() ? nullptr : &heroes[hero_key(name, cls)];
    }

    // per session (not persisted)
    uint32_t last_frame = ~0u, last_state = 0, level = ~0u;
    struct Player {
        bool tracked = false, turbo_full = false;
        uint32_t kills = 0, generators = 0, treasure = 0, keys = 0, potions = 0, runes = 0, magic_held = 0;
        float health = NAN, rage = NAN, secs[10] = {}, seen_at = NAN;
        float magic_blast_until = -1.0f;
        uint32_t magic_blast_kills = 0;
        uint32_t state = 0;
    };
    std::array<Player, 4> players{};
    std::vector<uint32_t> creature_state;
    struct Item { uint32_t def = 0; bool alive = false; };
    std::vector<Item> items;
    uint32_t items_level = ~0u;
    std::deque<std::pair<float, uint32_t>> recent_kills; // game time, kills then
    bool level_hit = false, level_fall = false, level_magic_used = false;
    float level_start = 0;
    int level_type = -1;

    uint32_t progress(const Definition &d) const {
        auto realm_done = [&](int id) -> uint32_t {
            for (const auto &p : realm_paths()) if (p.key_id == id) {
                const auto it = completed.find(p.realm);
                uint32_t n = 0;
                for (int l : p.levels) if (it != completed.end() && (it->second >> l & 1u)) ++n;
                return n;
            }
            return 0;
        };
        switch (d.id) {
        case 1: case 9: case 34: return uint32_t(std::min<uint64_t>(kills, d.target));
        case 2: return uint32_t(std::min<uint64_t>(generators, d.target));
        case 7: return uint32_t(std::min<uint64_t>(crates, d.target));
        case 17: return std::min<uint32_t>(uint32_t(popcount(classes)), d.target);
        case 18: case 36: return std::min(best_level, d.target);
        case 29: return std::min<uint32_t>(uint32_t(popcount(kinds)), d.target);
        case 30: return std::min(best_runes, d.target);
        case 31: return std::min<uint32_t>(uint32_t(popcount(bosses)), d.target);
        case 33: return std::min<uint32_t>(uint32_t(popcount(secrets)), d.target);
        default:
            if (d.id >= 19 && d.id <= 26) return realm_done(d.id);
            return unlocked.count(d.key) ? d.target : 0;
        }
    }

    void unlock(const Definition &d, uint64_t frame) {
        if (unlocked.count(d.key)) return;
        unlocked[d.key] = unix_now();
        fresh.push_back(&d);
        dirty = true;
        last_save = {};   // save at the end of this poll: an unlock lost to a crash would fire (and pop up) again
        std::cout << "Achievement unlocked: " << d.title << " (" << d.points << ")" << std::endl;
        launcher.event(std::string("ach_") + d.key, frame);
    }
    void unlock_id(int id, uint64_t frame) {
        for (const auto &d : definitions()) if (d.id == id) { unlock(d, frame); return; }
    }
    void check_counts(uint64_t frame) {
        for (const auto &d : definitions())
            if (!unlocked.count(d.key) && d.target > 0 && progress(d) >= d.target) {
                // single-moment achievements unlock where they happen, not from progress
                if (d.target == 1 && d.id != 1) continue;
                unlock(d, frame);
            }
    }

    // ---- persistence: simple key=value lines ----
    void load_file() {
        std::ifstream in(std::filesystem::u8path(file));
        std::string line;
        auto u64 = [](const std::string &v) { return uint64_t(std::strtoull(v.c_str(), nullptr, 0)); };
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            const auto eq = line.find('=');
            if (line.empty() || line[0] == '#' || eq == std::string::npos) continue;
            const std::string k = line.substr(0, eq), v = line.substr(eq + 1);
            if (k.rfind("unlocked.", 0) == 0) unlocked[k.substr(9)] = int64_t(u64(v));
            else if (k.rfind("completed.", 0) == 0) completed[std::atoi(k.c_str() + 10)] = uint32_t(u64(v));
            else if (k == "kills") kills = u64(v);
            else if (k == "generators") generators = u64(v);
            else if (k == "treasure") treasure = u64(v);
            else if (k == "keys") keys = u64(v);
            else if (k == "potions") potions = u64(v);
            else if (k == "crates") crates = u64(v);
            else if (k == "powerups") powerups = u64(v);
            else if (k == "classes") classes = uint32_t(u64(v));
            else if (k == "kinds") kinds = uint32_t(u64(v));
            else if (k == "bosses") bosses = uint32_t(u64(v));
            else if (k == "secrets") secrets = uint32_t(u64(v));
            else if (k == "realms") realms_seen = uint32_t(u64(v));
            else if (k == "best_runes") best_runes = uint32_t(u64(v));
            else if (k == "best_level") best_level = uint32_t(u64(v));
            else if (k.rfind("hero.", 0) == 0) {
                HeroRecord h;
                unsigned long long a = 0, b = 0, c = 0, d = 0, e = 0;
                double secs = 0.0;
                if (std::sscanf(v.c_str(), "%llu,%llu,%llu,%llu,%llu,%lf", &a, &b, &c, &d, &e, &secs) == 6) {
                    h.kills = a; h.generators = b; h.treasure = c; h.potions = d; h.levels = e; h.seconds = secs;
                    heroes[k.substr(5)] = h;
                }
            }
        }
    }
    void save_file() {
        if (file.empty()) return;
        std::ostringstream o;
        o << "# Gauntlet Dark Legacy: Recompiled achievements. Lifetime totals; edit at your own risk.\n";
        o << "kills=" << kills << "\ngenerators=" << generators << "\ntreasure=" << treasure << "\nkeys=" << keys
          << "\npotions=" << potions << "\ncrates=" << crates << "\npowerups=" << powerups << "\nclasses=0x" << std::hex
          << classes << "\nkinds=0x" << kinds << "\nbosses=0x" << bosses << "\nsecrets=0x" << secrets << "\nrealms=0x"
          << realms_seen << std::dec << "\nbest_runes=" << best_runes << "\nbest_level=" << best_level << "\n";
        for (const auto &[realm, bits] : completed) o << "completed." << realm << "=0x" << std::hex << bits << std::dec << "\n";
        for (const auto &[key, when] : unlocked) o << "unlocked." << key << "=" << when << "\n";
        for (const auto &[key, h] : heroes)
            o << "hero." << key << "=" << h.kills << "," << h.generators << "," << h.treasure << "," << h.potions << ","
              << h.levels << "," << uint64_t(h.seconds) << "\n";
        const auto path = std::filesystem::u8path(file);
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
        auto temp = path;
        temp += ".tmp";
        {
            std::ofstream out(temp, std::ios::binary | std::ios::trunc);
            out << o.str();
            if (!out) {
                std::cerr << "Achievements: cannot write " << temp.string() << std::endl;
                out.close(); std::filesystem::remove(temp, ec);
                last_save = std::chrono::steady_clock::now();   // retry in 10 s, not on every poll
                return;
            }
        }
        std::filesystem::rename(temp, path, ec);
        if (ec) {
            std::cerr << "Achievements: cannot save " << path.string() << ": " << ec.message() << std::endl;
            std::filesystem::remove(temp, ec);
            last_save = std::chrono::steady_clock::now();
            return;
        }
        dirty = false;
        last_save = std::chrono::steady_clock::now();
    }
};

Tracker::Tracker() : s_(std::make_unique<State>()) {}
Tracker::~Tracker() { flush(); }

Tracker &tracker() {
    static Tracker instance;
    return instance;
}

void Tracker::load(const std::string &file, const std::string &version) {
    std::lock_guard lock(mutex_);
    s_->file = file;
    s_->version = version;
    s_->load_file();
    s_->loaded = true;
    if (s_->launcher.connect(version))
        for (const auto &[key, when] : s_->unlocked) s_->launcher.event("ach_" + key, 0);   // resend: an unlock fires once
    s_->last_connect = std::chrono::steady_clock::now();
    std::cout << "Achievements: " << s_->unlocked.size() << " of " << definitions().size() << " unlocked ("
              << (file.empty() ? std::string("not saved") : file) << ")" << std::endl;
}

void Tracker::set_player_mask(unsigned mask) { g_player_mask.store(mask & 0xFu, std::memory_order_relaxed); }
void Tracker::set_tracking(bool on, const std::string &reason) {
    std::lock_guard lock(mutex_);
    s_->tracking = on;
    s_->paused_reason = on ? std::string() : reason;
}

void Tracker::poll(const ReadWord &read) {
    std::lock_guard lock(mutex_);
    State &s = *s_;
    if (!s.loaded || !s.tracking) return;
    s.launcher.pump();
    const uint32_t frame = read(G_FRAME);
    if (frame == s.last_frame) return;
    s.last_frame = frame;
    const uint32_t state = read(G_STATE), level = read(G_LEVEL);
    const uint32_t in_game = read(G_IN_GAME) & 0xFu;
    const float now = as_float(read(G_TIME));
    const bool playing = state == kStatePlay;
    auto rd16 = [&](uint32_t a) { return (read(a & ~3u) >> ((a & 2u) * 8)) & 0xFFFFu; };
    auto rd8 = [&](uint32_t a) { return (read(a & ~3u) >> ((a & 3u) * 8)) & 0xFFu; };

    // ---- level entry ----
    if (playing && level != s.level) {
        s.level = level;
        s.level_hit = s.level_fall = s.level_magic_used = false;
        s.level_start = now;
        s.level_type = int32_t(read(G_LEVEL_TYPE));
        for (auto &pl : s.players) { pl.turbo_full = false; pl.magic_blast_until = -1.0f; pl.magic_blast_kills = 0; }
        const int realm = int(level >> 8);
        if (realm >= 1 && realm <= 11) s.realms_seen |= 1u << realm;
        if (realm == 12) {
            const uint32_t bit = (level & 0xFFu) < 32 ? 1u << (level & 0xFFu) : 0u;   // shift by >= 32 is undefined
            if (bit && !(s.secrets & bit)) { s.secrets |= bit; s.dirty = true; }
            s.unlock_id(14, frame);
        }
    }
    if (!playing && state != kStateTally && (state & 0xC000u) != 0x4000u) s.level = ~0u;   // attract / boot: forget the level

    // ---- players ----
    for (unsigned p = 0; p < 4; ++p) {
        const uint32_t base = G_PLAYERS + p * kPlayerSize;
        State::Player &pl = s.players[p];
        const uint32_t pstate = read(base + P_STATE);
        const bool present = ((in_game >> p) & 1u) && ((g_player_mask.load(std::memory_order_relaxed) >> p) & 1u) && pstate != 0 && (state & 0xC000u) == 0x4000u;
        if (!present) { pl = {}; continue; }
        const uint32_t kills = read(base + P_KILLS), gens = read(base + P_GENERATORS), gold = read(base + P_TREASURE),
                       keys = read(base + P_KEYS), pots = read(base + P_POTIONS), magic_held = read(base + P_MAGIC_HELD),
                       runes = uint32_t(popcount(read(base + P_RUNES) & 0x1FFFu));
        const float health = as_float(read(base + P_HEALTH)), rage = as_float(read(base + P_RAGE));
        if (!pl.tracked) {
            // first sight of this hero (joined, or a saved hero loaded): its counters are the baseline
            pl = {};
            pl.tracked = true;
            pl.kills = kills; pl.generators = gens; pl.treasure = gold; pl.keys = keys; pl.potions = pots; pl.runes = runes;
            pl.magic_held = magic_held;
            pl.health = health;
            pl.rage = rage;
            pl.turbo_full = std::isfinite(rage) && rage >= 99.0f;
            for (int i = 0; i < 10; ++i) pl.secs[i] = as_float(read(base + P_POWERUPS + i * 16));
            pl.state = pstate;
            continue;
        }
        // Only gains made in play count: counters reset or a saved hero loads outside the play state.
        auto gain = [playing](uint32_t now_v, uint32_t &last) -> uint32_t {
            const uint32_t d = playing && now_v >= last && now_v - last < 5000 ? now_v - last : 0;
            last = now_v;
            return d;
        };
        const uint32_t k = gain(kills, pl.kills), gk = gain(gens, pl.generators), gt = gain(gold, pl.treasure),
                       gp = gain(pots, pl.potions);
        s.kills += k; s.generators += gk; s.treasure += gt;
        s.keys += gain(keys, pl.keys); s.potions += gp;
        if (playing) {
            const float dt = now - pl.seen_at;
            const double alive = pstate == 1 && std::isfinite(dt) && dt > 0.0f && dt < 1.0f ? double(dt) : 0.0;
            if (k || gk || gt || gp || alive > 0.0) {
                if (HeroRecord *h = s.hero_of(read, p, base)) {
                    h->kills += k; h->generators += gk; h->treasure += gt; h->potions += gp; h->seconds += alive;
                    if (k || gk || gt || gp) s.dirty = true;
                }
            }
        }
        pl.seen_at = now;
        if (k) {
            s.dirty = true;
            s.recent_kills.emplace_back(now, k);
            uint32_t sum = 0;
            while (!s.recent_kills.empty() && now - s.recent_kills.front().first > 5.0f) s.recent_kills.pop_front();
            for (const auto &e : s.recent_kills) sum += e.second;
            if (sum >= 15) s.unlock_id(10, frame);
            if (playing && now <= pl.magic_blast_until) {
                pl.magic_blast_kills += k;
                if (pl.magic_blast_kills >= 5) s.unlock_id(5, frame);
            }
        }
        if (runes > pl.runes && playing) s.unlock_id(13, frame);
        pl.runes = runes;
        s.best_runes = std::max(s.best_runes, runes);
        if (pstate == 1) {
            const uint32_t cls = read(base + P_CLASS);
            if (cls < 16 && !(s.classes & (1u << cls))) { s.classes |= 1u << cls; s.dirty = true; }
            if (playing && cls >= 8 && cls < 16) s.unlock_id(37, frame);
            const uint32_t lvl = read(base + P_LEVEL);
            if (lvl >= 1 && lvl <= 99 && lvl > s.best_level) { s.best_level = lvl; s.dirty = true; }
        }
        if (playing && pstate == 1 && pl.state == 1) {
            if (std::isfinite(health) && std::isfinite(pl.health)) {
                const float change = health - pl.health;
                if (change <= -2.0f) s.level_hit = true;                                            // a hit (drain is ~1/s)
                if (change >= 40.0f && change <= 160.0f && pl.health < 100.0f) s.unlock_id(3, frame);   // food
            }
            if (std::isfinite(rage)) {
                if (rage >= 99.0f) pl.turbo_full = true;
                else if (pl.turbo_full && std::isfinite(pl.rage) && pl.rage - rage >= 25.0f) {
                    s.unlock_id(4, frame);
                    pl.turbo_full = false;
                } else if (rage < 25.0f) {
                    pl.turbo_full = false;
                }
            }
            if (magic_held < pl.magic_held && pl.magic_held - magic_held <= 2) {
                s.level_magic_used = true;
                pl.magic_blast_until = now + 2.5f;
                pl.magic_blast_kills = 0;
            }
        }
        if (playing && (pstate == 10 || pstate == 11) && pl.state == 1) s.level_fall = true;
        if (playing && pstate == 1) {
            int active_powers = 0;
            for (int i = 0; i < 10; ++i) {
                const float secs = as_float(read(base + P_POWERUPS + i * 16));
                if (std::isfinite(secs) && secs > 0.0f) ++active_powers;
                if (std::isfinite(secs) && secs > 0.5f && !(pl.secs[i] > 0.0f)) { ++s.powerups; s.dirty = true; }
                pl.secs[i] = std::isfinite(secs) ? secs : 0.0f;
            }
            if (active_powers >= 3) s.unlock_id(8, frame);
        }
        pl.magic_held = magic_held;
        pl.health = health;
        pl.rage = rage;
        pl.state = pstate;
    }

    // ---- creatures: kinds slain & Death banished ----
    const uint32_t count = std::min<uint32_t>(read(G_CREATURE_COUNT), 40);
    s.creature_state.resize(40, 0);
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t cr = G_CREATURES + i * kCreatureSize;
        const uint32_t cs = read(cr + 0x9C), kind = read(cr), killer = rd16(cr + 0x1DE);
        if (playing && s.creature_state[i] == 1) {
            if (cs == 10 && kind < 30 && !(s.kinds & (1u << kind))) {
                s.kinds |= 1u << kind;
                s.dirty = true;
            }
            if (kind == kDeathKind && (cs == 10 || (cs == 0 && killer < 4))) s.unlock_id(12, frame);
        }
        s.creature_state[i] = cs;
    }

    // ---- items: barrels and chests smashed ----
    if (playing) {
        const uint32_t base = read(G_ITEMS), n = std::min<uint32_t>(read(G_ITEM_COUNT), 4096);
        if (s.items_level != level) { s.items.assign(n, {}); s.items_level = level; }
        if (s.items.size() < n) s.items.resize(n);
        if (base >= 0x80000000u && base < 0x80800000u) {
            for (uint32_t i = 0; i < n; ++i) {
                const uint32_t it = base + i * kItemSize;
                const uint32_t def = read(it);
                const bool live = rd16(it + 0xAC) != 0xFFFFu && rd8(it + 0xB7) != 0xFFu;
                const bool crate = def >= 0x80000000u && def < 0x80800000u && read(def) == 2;
                State::Item &prev = s.items[i];
                if (prev.alive && prev.def == def && !live) { ++s.crates; s.dirty = true; }
                prev.def = def;
                prev.alive = live && crate;
            }
        }
    } else {
        s.items_level = ~0u;
    }

    // ---- level complete (play -> tally) ----
    if (state == kStateTally && s.last_state != kStateTally && s.level != ~0u) {
        const int realm = int(s.level >> 8), index = int(s.level & 0xFFu);
        s.unlock_id(6, frame);
        if (popcount(in_game) >= 2) s.unlock_id(15, frame);
        if (realm >= 1 && realm <= 11 && index < 32) { s.completed[realm] |= 1u << index; s.dirty = true; }
        for (unsigned p = 0; p < 4; ++p)
            if ((in_game >> p) & 1u)
                if (HeroRecord *h = s.hero_of(read, p, G_PLAYERS + p * kPlayerSize)) { ++h->levels; s.dirty = true; }
        for (unsigned p = 0; p < 4; ++p) {
            const float h = as_float(read(G_PLAYERS + p * kPlayerSize + P_HEALTH));
            if (((in_game >> p) & 1u) && std::isfinite(h) && h > 0.0f && h < 50.0f) s.unlock_id(16, frame);
        }
        const float elapsed = now - s.level_start;
        if (!s.level_hit && elapsed >= 60.0f) s.unlock_id(27, frame);
        if (s.level_type < 0 && realm >= 1 && realm <= 11 && elapsed > 5.0f && elapsed <= 120.0f) s.unlock_id(38, frame);
        if (s.level_type >= kBossFirst && s.level_type <= kBossLast) {
            s.bosses |= 1u << (s.level_type - kBossFirst);
            s.unlock_id(11, frame);
            if (!s.level_fall) s.unlock_id(28, frame);
            if (!s.level_magic_used) s.unlock_id(39, frame);
            if (s.level_type == kSkorneLair) s.unlock_id(32, frame);
            if (s.level_type == kGarmLair) s.unlock_id(35, frame);
            if (!s.level_fall && (s.level_type == kSkorneLair || s.level_type == kGarmLair)) s.unlock_id(40, frame);
        }
        s.level = ~0u;
    }
    s.last_state = state;

    s.check_counts(frame);
    const auto t = std::chrono::steady_clock::now();
    if (s.dirty && t - s.last_save > std::chrono::seconds(10)) s.save_file();
    if (!s.launcher.connected() && t - s.last_connect > std::chrono::seconds(30)) {
        s.last_connect = t;
        if (s.launcher.connect(s.version))
            for (const auto &[key, when] : s.unlocked) s.launcher.event("ach_" + key, frame);
    }
}

Snapshot Tracker::snapshot() const {
    std::lock_guard lock(mutex_);
    Snapshot snap;
    snap.tracking = s_->tracking;
    snap.paused_reason = s_->paused_reason;
    for (const auto &d : definitions()) {
        Entry e;
        e.def = &d;
        const auto it = s_->unlocked.find(d.key);
        e.unlocked = it != s_->unlocked.end();
        e.unlocked_at = e.unlocked ? it->second : 0;
        e.progress = e.unlocked ? d.target : s_->progress(d);
        snap.total_points += d.points;
        if (e.unlocked) { ++snap.unlocked; snap.points += d.points; }
        snap.entries.push_back(e);
    }
    return snap;
}

void Tracker::set_name_source(std::function<std::string(int)> source) {
    std::lock_guard lock(mutex_);
    s_->name_of = std::move(source);
}

HeroRecord Tracker::hero_record(const std::string &name, int class_id) const {
    std::lock_guard lock(mutex_);
    const auto it = s_->heroes.find(State::hero_key(name, uint32_t(class_id)));
    return it == s_->heroes.end() ? HeroRecord{} : it->second;
}

std::vector<const Definition *> Tracker::take_new_unlocks() {
    std::lock_guard lock(mutex_);
    std::vector<const Definition *> out;
    out.swap(s_->fresh);
    return out;
}

void Tracker::flush() {
    std::lock_guard lock(mutex_);
    if (s_ && s_->dirty) s_->save_file();
}

}  // namespace gdl::achievements
