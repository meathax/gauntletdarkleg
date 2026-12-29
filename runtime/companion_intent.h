#pragma once
// Shared vocabulary of the companion decision layer. No guest RAM and no I/O:
// autoplay.cpp fills a View once per decision, companion_brain.h picks an
// Intent, companion_scout.h remembers the level and proposes places to go,
// and autoplay.cpp walks and fights accordingly.
// Distances are world units (heroes run about 0.3 per frame), times are guest
// logic frames (30 per second).
#include <cstdint>
#include <vector>

namespace gdl::companion {
struct Vec { float x=0,y=0,z=0; };

enum class Goal : std::uint8_t {
    Escort,   // travel with the leader (the existing follow code)
    Hunt,     // go to `target` and destroy it
    Scout,    // advance to `place` ahead of the leader
    Wait,     // hold `place` and watch for the leader
    Return,   // walk back to the leader
    Rescue    // the leader or a teammate needs help now
};
const char* goal_name(Goal);

struct Foe {
    std::uint32_t id=0;        // stable while the creature or spawner lives
    Vec at;
    float radius=0.5f;
    float life=0;              // 0 = unknown
    bool spawner=false;
    bool visible=false;        // clear line from this hero
    bool reachable=true;       // false while a recent route to it failed
    int victim=-1;             // seat it is after, -1 none
    float preference=0;        // Bestiary weapon's target preference in world units
};
struct Mate {                  // another companion
    bool active=false;
    Vec at;
    float health=0;
    Goal goal=Goal::Escort;
    std::uint32_t target=0;    // foe id it is hunting
    Vec place;                 // where it is scouting or waiting
};
struct Place {                 // a scouting proposal
    Vec at;
    float value=0;             // 0..1, higher is more useful
    float walk=0;              // walking distance from this hero
    std::uint32_t key=0;       // stable name for commitment and memory
};
struct View {
    unsigned frame=0,seat=0;
    int hero_class=0;          // 0 Warrior 1 Valkyrie 2 Wizard 3 Archer 4 Dwarf 5 Knight 6 Sorceress 7 Jester
    bool melee=true;
    float form_reach=0;        // current weapon, including a loaded spread; zero for a hero
    Vec self; float health=0;
    Vec leader; float leader_health=0;
    int leader_seat=-1;        // seat of the human being followed, -1 unknown
    bool leader_visible=false;
    bool leader_helpless=false;
    bool leader_attacked=false;
    unsigned leader_still=0;   // frames since the leader last took a step
    Vec leader_heading;        // unit travel direction, zero when still
    float leader_walk=0;       // walking distance to the leader (straight line when unknown)
    float max_range=0;         // farthest useful distance from the leader on this level
    Mate mates[4];             // by seat; own entry inactive
    std::vector<Foe> foes;
    std::vector<Place> places; // best first
};
struct Intent {
    Goal goal=Goal::Escort;
    std::uint32_t target=0;    // Hunt / Rescue
    Vec place;                 // Scout / Wait / Return
    std::uint32_t place_key=0;
    float score=0;
    const char* why="";        // static string for the decision log
};
}
