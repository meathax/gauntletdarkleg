#pragma once
// World sound sources (docs/audio/SOUND_ENGINE.md, "World emitters"; docs/audio/WORLD_SOUNDS.md).
//
// A one-way, header-only hand-off like surface_hints.h: the scene renderer, which already walks the drawn meshes, their
// texture names and the fluid surfaces of every frame, keeps a per-level registry of the things in the world that make a
// sound (lava, waterfalls, rivers, torches, braziers, portals, monster generators, ice, the sky decks' open edges, moving
// platforms and boats, ...) and publishes it here; the sound engine reads the latest set on the simulation thread and
// runs positioned looping emitters and one-shots from it. Neither side links to the other: both only include this
// header (C++17 inline variables give one instance per program). Guest RAM is never written. With no renderer nothing
// is published and only emitters with a fixed per-level placement (emitbox) play.
#include <cmath>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <mutex>
#include <string>
#include <string_view>

namespace gdl::world_sound {

// Families of sound sources. The values index kind_name (the sound map's KIND words): append only.
enum Kind : uint8_t {
    kNone = 0,
    kLava,       // molten surfaces (renderer's lava classification: names, material profile, content hash)
    kPool,       // still water: pools, moats, lakes (horizontal water)
    kRiver,      // flowing water: rivers, rapids, white water (named, or water whose texture scrolls)
    kWaterfall,  // steep water surfaces and named falls
    kSwamp,      // stagnant green water, marsh, slime pools
    kTorch,      // torches and flame cards
    kBrazier,    // fire bowls, firewood, fire portals, big fires
    kCandle,     // candles, lamps, lanterns, chandeliers
    kIce,        // frozen lakes and ice walls (ice realm's opaque water, ICE_WATER / ICEWALL / CREVASSE names)
    kCrystal,    // crystals, glowing pyramids, twinkling star cards
    kPortal,     // transporter pads, portals, rune stones
    kGenerator,  // monster generators (the gore tracker's generator glows, blob generators)
    kSteam,      // steam, vents, grates, sewers, poison gas
    kCauldron,   // cauldrons and bubbling pots
    kFlag,       // flags, banners, sails
    kChain,      // hanging chains, ropes, coaster chains, cages
    kMachine,    // gears, cogs, windmills, cranks
    kMover,      // a large world object that moves (platform, lift, drawbridge): dynamic
    kBoat,       // a ship or boat (named), or a large mover riding water: dynamic when it moves
    kWindEdge,   // the open edge of the floor round the heroes (sky decks, ramparts): dynamic, speed = exposure 0..1
    kFountain,   // fountains
    kSea,        // the sea (named, or a water surface wider than 60 units)
    kBeacon,     // glowing beacons and sky-deck lamps
    kDrip,       // dripping water cards
    kField,      // force fields, force-field generators, lasers
    kKindCount
};

inline const char *kind_name(unsigned k) {
    static const char *const names[kKindCount] = {"none", "lava", "pool", "river", "waterfall", "swamp", "torch", "brazier", "candle",
                                                  "ice", "crystal", "portal", "generator", "steam", "cauldron", "flag", "chain", "machine",
                                                  "mover", "boat", "windedge", "fountain", "sea", "beacon", "drip", "field"};
    return k < kKindCount ? names[k] : "none";
}
inline unsigned kind_from_string(std::string_view s) {
    for (unsigned k = 1; k < kKindCount; ++k) if (s == kind_name(k)) return k;
    return kNone;
}

// Class of a world texture name (any case; trailing frame digits ignored). Lava, water and swamp surfaces are also found
// by the renderer's fluid tests (content hash, material profile); this catches what the names say. "has": anywhere in the
// name; "word": at the start of the name or of a part after '_' (short words: LAKE must not catch SNOWFLAKE). The words
// come from the texture names the survey found in the 63 levels (docs/audio/WORLD_SOUNDS.md, "Survey").
inline Kind kind_of_texture(std::string_view raw) {
    std::string n(raw);
    for (char &c : n) c = char((c >= 'a' && c <= 'z') ? c - 32 : c);
    while (!n.empty() && n.back() >= '0' && n.back() <= '9') n.pop_back();
    const auto has = [&](std::initializer_list<const char *> words) {
        for (const char *w : words) if (n.find(w) != std::string::npos) return true;
        return false;
    };
    const auto word = [&](std::initializer_list<const char *> words) {
        for (const char *w : words)
            for (size_t at = n.find(w); at != std::string::npos; at = n.find(w, at + 1))
                if (at == 0 || n[at - 1] == '_') return true;
        return false;
    };
    // effects of spells, weapons, deaths, traps, items and creatures carry the same words: they are not places (the game
    // sounds them itself)
    if (has({"FIRE_AXE", "AMFIRE", "FIRE_AMULET", "FIREBALL", "FBALL", "DEATH", "DTH_", "ATCK", "BOSS", "POTION", "POT_", "CHAR_",
             "MAGIC", "_HIT", "HANDGLOW", "HEADGLOW", "EXPL", "SPLASH", "SHADOW", "STUN", "FLAMEJET", "FIRECLOUD", "GENIE", "WHIRL",
             "QUIVER", "_HIP", "ICE_BOMB", "_GATE", "METEOR"}))
        return kNone;
    if (has({"LAVA", "MAGMA", "MOLTEN", "BRIMSTONE", "LAVRIV"})) return kLava;
    if (has({"WATERFALL", "CASCADE", "FALLS"}) || word({"WFALL"})) return kWaterfall;
    if (has({"FOUNTAIN"})) return kFountain;
    if (has({"CAULDRON"})) return kCauldron;
    if (has({"BRAZIER", "FIRE_BOWL", "FIREBOWL", "FIREPIT", "FIRE_PIT", "CAMPFIRE", "BONFIRE", "FORGE", "FURNACE", "FIREWOOD", "FIRE_PORT"}))
        return kBrazier;
    if (has({"TORCH", "SCONCE"})) return kTorch;
    if (has({"CANDLE", "CANDEL", "CHANDEL", "LANTERN"}) || word({"CNDL", "LAMP", "LAMPA", "LAMPB", "LAMPC", "LAMPS"})) return kCandle;
    if (has({"BEACON"})) return kBeacon;
    if (has({"CRYSTAL", "ANIMTWINKLE", "GLOWPYR"}) || word({"GEM"})) return kCrystal;
    if (has({"PORTAL", "WARP", "TRANSBASE", "PUR_TRAN", "NEWTRAN", "PENTAGRAM", "TELEPORT"}) ||
        word({"RUNE", "GLYPH", "SIGIL", "VORTEX", "SM_RUNE", "BK_RUNE"}))
        return kPortal;
    if (has({"FFGEN", "FFIELD", "FORCEFIELD", "SCRT3_LSR"})) return kField;
    if (has({"BLOB_GEN"})) return kGenerator;
    if (has({"MURKY", "SWAMP", "MARSH", "S1_SEA", "TOXIC", "SEWAGE"}) || word({"BOG", "SLIME", "OOZE", "SLUDGE", "MIRE", "MUCK"})) return kSwamp;
    if (has({"STEAM", "GEYSER", "SEWER", "CHIMNEY", "POISON_GAS"}) || word({"GRATE", "VENT", "DRAIN"})) return kSteam;
    if (has({"ICEWATER", "ICE_WATER", "ICEWALL", "ICEBRIDGE", "ICEEDGE", "ICERIV", "GLACIER", "FROST", "ICICLE", "FROZEN", "CREVASSE",
             "SNOWTOICE"}))
        return kIce;
    if (has({"WATERDROPS"}) || word({"DRIP", "DRIPA", "DRIPB", "DRIPC"})) return kDrip;
    if (has({"RIVER", "STREAM", "CANAL", "RAPID", "WHITEWATER", "ROARINRVR", "RFLOW"}) || word({"CREEK", "FLOW", "FLOWIN", "FLOWINSLOW"}))
        return kRiver;
    if (has({"OCEAN", "SURF", "WHITECAPS"}) || word({"SEA", "WAVE", "WAVES"})) return kSea;
    if (has({"WATER", "MOAT", "POND"}) || word({"LAKE", "POOL"})) return kPool;
    if (has({"FLAG", "BANNER", "PENNANT", "STREAMER"}) || word({"SAIL", "SAILS", "FOLDED_SAIL"})) return kFlag;
    if (has({"CHAIN", "HANGING_ROPE"}) || word({"CAGE"})) return kChain;
    if (has({"WINDMILL", "GEAR", "COGWHEEL", "PULLEY", "PROPELLER"}) || word({"COG", "COGS", "MILL", "CRANK", "WINCH"})) return kMachine;
    if (has({"BOAT", "SHIP", "HULL", "RAFT", "GALLEON", "GONDOLA", "CANOE"})) return kBoat;
    if (has({"FIRE", "FLAME"})) return kTorch;
    return kNone;
}

struct Source {
    uint8_t kind = kNone;
    uint8_t flags = 0;   // kDynamic: moves (lo/hi follow it, vel / speed are live)
    uint16_t id = 0;     // stable within a level: the sound engine matches its voices across publishes by (kind, id)
    float lo[3] = {}, hi[3] = {};  // world box (guest coordinates, y up); a point source has lo == hi
    float vel[3] = {};             // units per second (dynamic sources)
    float speed = 0;               // |vel| smoothed; for kWindEdge the exposure 0..1
};
constexpr uint8_t kDynamic = 1;
constexpr unsigned kMaxSources = 256;

struct Set {
    uint32_t level = 0xFFFFFFFFu;  // guest level id (0x8021CBE8) the sources belong to
    uint32_t serial = 0;           // increments on every publish
    unsigned count = 0;
    Source src[kMaxSources]{};
};

// The places the wind edge is looked for: heroes who stand together (within `join` units of the first of them) share the
// middle of their group, anyone further away has a place of their own. Returns the number of places (n <= 4).
// The middle of everybody is no such place: with a companion off hunting, or two players in split screen, nobody is there.
inline unsigned group_places(const float (*at)[3], unsigned n, float join, float (*place)[3]) {
    unsigned first[4] = {}, members[4] = {}, groups = 0;
    for (unsigned i = 0; i < n && i < 4; ++i) {
        unsigned g = 0;
        for (; g < groups; ++g) {
            const float *a = at[first[g]];
            const float x = at[i][0] - a[0], y = at[i][1] - a[1], z = at[i][2] - a[2];
            if (x * x + y * y + z * z <= join * join) break;
        }
        if (g == groups) { first[g] = i; members[g] = 0; for (int k = 0; k < 3; ++k) place[g][k] = 0; ++groups; }
        for (int k = 0; k < 3; ++k) place[g][k] += at[i][k];
        ++members[g];
    }
    for (unsigned g = 0; g < groups; ++g) for (int k = 0; k < 3; ++k) place[g][k] /= float(members[g]);
    return groups;
}

inline std::mutex g_mutex;
inline Set g_set;

// Renderer side: the level's registry (at most kMaxSources; extra sources are ignored).
inline void publish(uint32_t level_id, const Source *s, unsigned count) {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_set.level = level_id;
    g_set.count = count < kMaxSources ? count : kMaxSources;
    for (unsigned i = 0; i < g_set.count; ++i) g_set.src[i] = s[i];
    ++g_set.serial;
}
inline uint32_t serial() {
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_set.serial;
}
// Sound side: copy of the latest set (at most about 12 KB; copy only when serial() changed).
inline void read(Set &out) {
    std::lock_guard<std::mutex> lock(g_mutex);
    out.level = g_set.level;
    out.serial = g_set.serial;
    out.count = g_set.count;
    std::memcpy(out.src, g_set.src, sizeof(Source) * g_set.count);
}

// Nearest point of a source's box to p, and the distance to it.
inline float nearest(const Source &s, const float p[3], float q[3]) {
    float d2 = 0;
    for (int k = 0; k < 3; ++k) {
        q[k] = p[k] < s.lo[k] ? s.lo[k] : p[k] > s.hi[k] ? s.hi[k] : p[k];
        d2 += (p[k] - q[k]) * (p[k] - q[k]);
    }
    return d2 > 0 ? std::sqrt(d2) : 0.f;
}

}  // namespace gdl::world_sound
