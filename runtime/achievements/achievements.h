#pragma once
// Achievements (docs/achievements.md). The tracker reads guest RAM once per logic frame (never writes it),
// keeps lifetime statistics in <saves>/achievements.ini, and reports each unlock to RecompLauncher as an
// event over its RL_SESSION pipe (Recomp Achievements protocol, "events" source; runtime/achievements/rl_client.h).
// The platform shows a pop-up for each new unlock and an Achievements screen listing them all.
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace gdl::achievements {

enum class Tier : uint8_t { Quick, Medium, Long, Epic };
const char *tier_name(Tier tier);

struct Definition {
    int id;                  // stable id in the hosted Recomp Achievements list
    const char *key;         // event name sent to RecompLauncher ("ach_" + key)
    const char *title;
    const char *description;
    int points;              // 5, 10, 25 or 50 (Recomp Achievements rule)
    Tier tier;
    uint32_t target;         // progress target; 1 = a single moment
    const char *type;        // "progression", "win", "missable" or "" (hosted list field)
};
const std::vector<Definition> &definitions();

struct Entry {
    const Definition *def = nullptr;
    bool unlocked = false;
    int64_t unlocked_at = 0; // unix seconds
    uint32_t progress = 0;   // clamped to target
};
struct Snapshot {
    std::vector<Entry> entries;
    int unlocked = 0, points = 0, total_points = 0;
    bool tracking = true;    // false: cheats, replays or tests are running (nothing is recorded)
    std::string paused_reason;
};

// Battle record of one hero (profile name) with one class 0..15, kept by this PC (the arcade passport only keeps
// whole-hero totals). Counts gains made in play while a profile name was shown for the player's slot.
struct HeroRecord {
    uint64_t kills = 0, generators = 0, treasure = 0, potions = 0, levels = 0;
    double seconds = 0.0;    // time alive in play
    bool any() const { return kills || generators || treasure || potions || levels || seconds >= 1.0; }
};

// Guest RAM reader: little-endian 32-bit word at a guest virtual address; 0 when unmapped.
using ReadWord = std::function<uint32_t(uint32_t)>;

class Tracker {
public:
    Tracker();
    ~Tracker();
    // `file` is <saves>/achievements.ini. Missing file = fresh profile. Starts the launcher client.
    void load(const std::string &file, const std::string &version);
    // Called from the simulation thread after each run slice (cheap when the logic frame did not advance).
    void poll(const ReadWord &read);
    // Tracking off while a cheat, replay or test runs; the reason is shown on the Achievements screen.
    void set_tracking(bool on, const std::string &reason = {});
    // Local human seats for personal credit. Party-wide challenges observe every hero.
    void set_player_mask(unsigned mask);
    // The "Unlock all characters" cheat is on: an Alter Ego hero chosen with it was not unlocked (docs/cheats.md).
    void set_character_cheat(bool on);
    // UI thread.
    Snapshot snapshot() const;
    std::vector<const Definition *> take_new_unlocks();
    void flush();            // save now if anything changed
    // Profile name shown for a player slot 0..3 (profile::shown_name); empty: no per-hero records for that slot.
    void set_name_source(std::function<std::string(int)> source);
    HeroRecord hero_record(const std::string &name, int class_id) const;
    // A new hero was made with this name: the battle records of an erased or deleted hero of the same name are not theirs.
    // (Not called on delete: a hero restored from a backup finds its record again.)
    void forget_hero(const std::string &name);

private:
    struct State;
    std::unique_ptr<State> s_;
    mutable std::mutex mutex_;
};

Tracker &tracker();          // process-wide instance

}  // namespace gdl::achievements
