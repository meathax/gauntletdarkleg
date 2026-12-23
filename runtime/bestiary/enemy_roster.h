#pragma once
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <string_view>
#include "../character_choices.h"

namespace gdl::bestiary {

// Disk animation tree names are stable identifiers. Never store an index in
// a passport, character_choices or the secret character input byte.
enum Family : uint8_t { Grunt, Troll, Skeleton, Knight, Zombie, Mummy, Sorcerer,
                        Lizard, Tree, Ice, Plague, Imp, FamilyCount };
enum Shot : uint8_t { Axe, Sword, Staff, Arrow, Hammer, Mace, Wand, Bomb };
enum Role : uint8_t { Melee, Heavy, Magic, Ranged };
inline constexpr const char* shots[] = {"Warrior axe", "Valkyrie sword", "Wizard bolt", "Archer arrow",
                                        "Dwarf hammer", "Knight mace", "Sorceress bolt", "Jester bomb"};
inline constexpr const char* roles[] = {"Melee", "Heavy", "Magic", "Ranged"};
struct Species {
    const char *dir, *name, *special, *effect;
    uint32_t colour;
    float height; // relative to a player. Only affects rendering.
};
inline constexpr Species species[] = {
    {"gru","Grunts","Berserker Charge","Rush the front line with a chopping blow.",0xdb8141,1.00f},
    {"tro","Trolls","Earthshaker","Stagger nearby foes in a wide ring.",0xa7bf5a,1.15f},
    {"ske","Skeletons","Bone Storm","Stagger close foes and deal extra damage.",0xe3dec1,1.02f},
    {"kni","Knights","Shield Charge","Drive through a line of attackers.",0xa7b5d1,1.10f},
    {"zom","Zombies","Feeding Frenzy","Each bite gives health back for a while.",0x8cb4a8,1.00f},
    {"mum","Mummies","Binding Curse","Bind nearby foes in place.",0xdab37c,1.06f},
    {"sor","Sorcerers","Arcane Barrage","Unleash a fan of arcane bolts.",0xb789ef,1.03f},
    {"liz","Lizardmen","Pouncing Strike","Close the distance with a sudden thrust.",0x86c55f,1.00f},
    {"tre","Treefolk","Root Eruption","Snare a wide circle of foes.",0xb1b959,1.23f},
    {"ice","Ice Grunts","Freezing Slam","Chill enemies caught in the impact.",0x71dafa,1.09f},
    {"pla","Plague Soldiers","Toxic Cloud","Foes take 20% more damage for 4 seconds.",0xb2da4e,1.00f},
    {"imp","Imps","Firebomb Barrage","Shower a group with explosive shots.",0xff6345,.85f},
};
static_assert(std::size(species) == FamilyCount);

struct Form {
    const char *key, *name;
    Family family;
    Shot shot;
    Role role;
    // The eight native combat sets each carry the matching thrown weapon,
    // Turbo A (close/medium/throw), B, C and the co-op partner animations.
    // Keep the native attack selector in charge of tier and partner priority.
    constexpr int turbo_hero() const { return int(shot); }
    const char* turbo_name() const { return character_choices[turbo_hero()].name; }
    constexpr bool specialist() const { return key[3]=='A' || key[3]=='B'; }
    // In the levels the top rank of these two throws fire at whoever stands
    // out of its reach (AI words 0x1C to 0x1E, EnemyAttackResolve).
    constexpr bool casts() const { return key[3]=='3' && (family==Sorcerer || family==Plague); }
    const char* effect() const {
        return specialist() ? (shot==Arrow?"Loose five arrows in a fan.":"Throw three bombs in a fan.") : type().effect;
    }
    unsigned kind() const {
        constexpr unsigned kinds[]={4,1,19,5,13,8,7,10,11,16,14,23};
        static_assert(std::size(kinds)==FamilyCount);
        return kinds[family];
    }
    const Species& type() const { return species[family]; }
    const char* special() const {
        return specialist() && shot==Arrow ? "Arrow Storm" :
               specialist() && shot==Bomb ? "Bomb Barrage" : type().special;
    }
};
inline constexpr Form roster[] = {
    {"GRU1","Grunt",Grunt,Axe,Melee},
    {"GRU2","Grunt Raider",Grunt,Axe,Melee},
    {"GRU3","Grunt Champion",Grunt,Axe,Heavy},
    {"GRUA","Grunt Archer",Grunt,Arrow,Ranged},
    {"GRUB","Grunt Bomber",Grunt,Bomb,Ranged},
    {"TRO1","Troll",Troll,Hammer,Melee},
    {"TRO2","Troll Bruiser",Troll,Hammer,Heavy},
    {"TRO3","Troll Destroyer",Troll,Hammer,Heavy},
    {"TROA","Troll Archer",Troll,Arrow,Ranged},
    {"TROB","Troll Bomber",Troll,Bomb,Ranged},
    {"SKE1","Skeleton Spearman",Skeleton,Sword,Melee},
    {"SKE2","Skeleton Swordsman",Skeleton,Sword,Melee},
    {"SKE3","Armoured Skeleton",Skeleton,Sword,Heavy},
    {"SKEA","Skeleton Archer",Skeleton,Arrow,Ranged},
    {"SKEB","Skeleton Bomber",Skeleton,Bomb,Ranged},
    {"KNI1","White Knight",Knight,Mace,Heavy},
    {"KNI2","Hammer Knight",Knight,Hammer,Heavy},
    {"KNI3","Black Knight",Knight,Mace,Heavy},
    {"ZOM1","Zombie Pikeman",Zombie,Axe,Melee},
    {"ZOM2","Sickle Zombie",Zombie,Sword,Melee},
    {"ZOM3","Zombie Executioner",Zombie,Axe,Heavy},
    {"ZOMA","Zombie Archer",Zombie,Arrow,Ranged},
    {"ZOMB","Zombie Bomber",Zombie,Bomb,Ranged},
    {"MUM1","Mummy",Mummy,Wand,Melee},
    {"MUM2","Cursed Mummy",Mummy,Wand,Magic},
    {"MUM3","Royal Mummy",Mummy,Wand,Heavy},
    {"SOR1","Sorcerer",Sorcerer,Staff,Magic},
    {"SOR2","Dark Sorcerer",Sorcerer,Staff,Magic},
    {"SOR3","High Sorcerer",Sorcerer,Staff,Magic},
    {"SORA","Sorcerer Marksman",Sorcerer,Arrow,Ranged},
    {"SORB","Sorcerer Bomber",Sorcerer,Bomb,Ranged},
    {"LIZ1","Lizardman",Lizard,Arrow,Melee},
    {"LIZ2","Lizard Hunter",Lizard,Arrow,Melee},
    {"LIZ3","Lizard Champion",Lizard,Arrow,Heavy},
    {"LIZA","Lizard Archer",Lizard,Arrow,Ranged},
    {"LIZB","Lizard Bomber",Lizard,Bomb,Ranged},
    {"TRE1","Treefolk",Tree,Hammer,Heavy},
    {"TRE2","Thornwood",Tree,Hammer,Heavy},
    {"TRE3","Elder Treefolk",Tree,Hammer,Heavy},
    {"ICE1","Ice Grunt",Ice,Axe,Melee},
    {"ICE2","Ice Miner",Ice,Hammer,Melee},
    {"ICE3","Ice Champion",Ice,Axe,Heavy},
    {"ICEA","Ice Archer",Ice,Arrow,Ranged},
    {"ICEB","Ice Bomber",Ice,Bomb,Ranged},
    {"PLA1","Plague Soldier",Plague,Wand,Melee},
    {"PLA2","Plague Assassin",Plague,Sword,Melee},
    {"PLA3","Plague Guard",Plague,Wand,Heavy},
    {"PLAA","Plague Marksman",Plague,Arrow,Ranged},
    {"PLAB","Plague Bomber",Plague,Bomb,Ranged},
    {"IMP1","Imp",Imp,Bomb,Melee},
    {"IMP2","Fire Imp",Imp,Bomb,Melee},
    {"IMP3","Hell Imp",Imp,Bomb,Magic},
    {"IMPA","Imp Archer",Imp,Arrow,Ranged},
    {"IMPB","Imp Bomber",Imp,Bomb,Ranged},
};
inline constexpr int count = int(std::size(roster));
inline constexpr const Form* form(int i) { return unsigned(i)<std::size(roster) ? &roster[i] : nullptr; }
// Zero is the ordinary class. The AI reads only a roster index, never a
// pointer into the render or animation caches.
inline std::array<std::atomic<unsigned>,4> active_forms{};
inline const Form* active_form(unsigned seat) {
    return seat<4 ? form(int(active_forms[seat].load(std::memory_order_relaxed))-1) : nullptr;
}
// The form a companion wears, or will put on as the level starts. For its
// name on the select screen, nothing else. Only the 3D scene can draw a form:
// under the arcade's own renderer (F10, or by choice) the seats are heroes.
inline std::array<std::atomic<unsigned>,4> named_forms{};
inline int64_t clock_ms() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}
inline std::atomic<int64_t> scene_drawn{-1000000}; // its last picture
inline const Form* named_form(unsigned seat) {
    if(seat>=4 || clock_ms()-scene_drawn.load(std::memory_order_relaxed)>2000)return nullptr;
    return form(int(named_forms[seat].load(std::memory_order_relaxed))-1);
}
inline constexpr int lookup(std::string_view key) {
    for (int i=0; i<count; ++i) if (key==roster[i].key) return i;
    return -1;
}
} // namespace gdl::bestiary
