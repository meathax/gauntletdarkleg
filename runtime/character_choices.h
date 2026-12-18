#pragma once
#include <string_view>

namespace gdl {
// Selection order shared by the companion picker, synced input and Hall of Heroes.
// The first 16 are character IDs. Secret models play as their base character.
struct CharacterChoice {
    const char *key, *name;
    int character;
    const char *passport = "";
};
inline constexpr CharacterChoice character_choices[] = {
    {"warrior", "Warrior", 0},
    {"valkyrie", "Valkyrie", 1},
    {"wizard", "Wizard", 2},
    {"archer", "Archer", 3},
    {"dwarf", "Dwarf", 4},
    {"knight", "Knight", 5},
    {"sorceress", "Sorceress", 6},
    {"jester", "Jester", 7},
    {"minotaur", "Minotaur", 8},
    {"falconess", "Falconess", 9},
    {"jackal", "Jackal", 10},
    {"tigress", "Tigress", 11},
    {"ogre", "Ogre", 12},
    {"unicorn", "Unicorn", 13},
    {"medusa", "Medusa", 14},
    {"hyena", "Hyena", 15},
    // G_PASSPORT_MODELS order. The setting key is the model directory.
    {"gei", "Ice General", 4, "ICE \xC2\xB7 600"},
    {"snm", "SM Dwarf", 4, "NUD \xC2\xB7 069"},
    {"stk", "Stick Figure", 7, "STX \xC2\xB7 222"},
    {"kjh", "Cap Head", 7, "KJH \xC2\xB7 105"},
    {"pnk", "Punk", 7, "PNK \xC2\xB7 666"},
    {"geb", "Battle General", 5, "BAT \xC2\xB7 900"},
    {"nin", "Ninja", 5, "TAK \xC2\xB7 118"},
    {"stg", "Employee Stig", 5, "STG \xC2\xB7 333"},
    {"wtr", "Waitress", 5, "KAO \xC2\xB7 292"},
    {"css", "Ex Employee Chris", 5, "CSS \xC2\xB7 222"},
    {"riz", "Football Player", 5, "RIZ \xC2\xB7 721"},
    {"arv", "Man With Mace", 5, "ARV \xC2\xB7 984"},
    {"dib", "Manager Mike", 5, "DIB \xC2\xB7 626"},
    {"sjb", "Karate Steve", 5, "SJB \xC2\xB7 742"},
    {"nud", "Bathrobe Valkyrie", 1, "NAK \xC2\xB7 069"},
    {"get", "Town General Death", 1, "TWN \xC2\xB7 300"},
    {"sch", "Schoolgirl", 1, "AYA \xC2\xB7 555"},
    {"cel", "Cheerleader", 1, "CEL \xC2\xB7 721"},
    {"gec", "Castle General", 0, "CAS \xC2\xB7 400"},
    {"gem", "Mountain General", 0, "MTN \xC2\xB7 200"},
    {"rat", "Rat", 0, "RAT \xC2\xB7 333"},
    {"ga2", "Evil Wizard Yellow", 2, "GAM \xC2\xB7 666"},
    {"gam", "Evil Wizard Green", 2, "GAM \xC2\xB7 666"},
    {"ged", "Desert General", 2, "DES \xC2\xB7 700"},
    {"gep", "Sky General", 2, "SKY \xC2\xB7 100"},
    {"sum", "Sumner", 2, "SUM \xC2\xB7 224"},
};
inline constexpr int first_secret = 16;
inline constexpr int character_count = sizeof(character_choices)/sizeof(character_choices[0]);

inline int companion_choice(std::string_view key) {
    if(key=="auto")return -1;
    for(int i=0;i<character_count;++i)if(key==character_choices[i].key)return i;
    return -2; // Off or invalid
}
}
