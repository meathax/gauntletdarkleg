#pragma once
// Lighting mood (setting lighting_mood = arcade | moody | dark, GDL_SCENE_LIGHTING_MOOD; docs/NEXTGEN_OPTIONS_relight.md).
//
// The arcade picture is lit by baked light: light maps on the level, a vertex shade on props, an ambient + key light on
// characters. All of it is a bright flat fill, so nothing is ever dark and added light has nothing to do. The mood option
// keeps the baked light but compresses it:
//
//   y' = s * y^p   (y = level of a light-map texel or of a vertex shade, hue kept; never above y)
//
// with a floor that keeps a share of the arcade level (smooth maximum of the two), so that no part of a room falls to black
// (lightfix: it was an absolute level, which left 1..9 of 255 in the unlit parts of dark rooms). p > 1 drops the flat fill much more than the baked
// pools of light (torches, windows), so the pools stay as dimmer pools and the fill sinks towards the floor. s and p come
// per realm from the MEASURED baked levels of the 63 gameplay snapshots (kBaked, tools/relight/measure_baked.py) and two
// art targets per realm and mood: where the median of the baked fill has to land and how much of the brightest pools is
// kept. Characters and enemies (the game-lit class) only lose ambient light, never the key light, are held above a
// readability guard and get a restrained rim in `dark`. Vertex-shaded props and pickups follow the fill part of the way and
// share the guard. Lava, water, skies and other self-lit art keep their level (kKeepBit).
//
// It works without ray tracing (the curve is in the main pixel shader). There the effect lights (torches, spells, lava:
// the same list the ray-traced tiers use) are added unshadowed in the pixel shader. With ray tracing the traced light,
// bounce and occlusion supply the light instead, and the caps that keep traced shadows from darkening the arcade picture
// are lifted with the mood (rt_lighting.h Params::relight).
//
// `arcade` (the default) compiles the scene shader without any of this (identity macros in scene_shaders.h) and leaves the
// ray-tracing constants as they were: the frame is byte-identical to the renderer without the option.
//
// Expert variables: GDL_SCENE_LIGHTING_MOOD_DEBUG=1 (measurement view: r = baked level, g = surface class code, b = luma
// of the light-map texel / ambient share; opaque scene surfaces only), GDL_SCENE_LIGHTING_MOOD_TUNE="fill,pool,floor,
// ambient,guard,rim,-,fog,prop" (override the realm's values; -1 keeps one), GDL_SCENE_LIGHTING_MOOD_LIGHTS=0 (no
// unshadowed effect lights without ray tracing; "gain,reach" tunes them), GDL_SCENE_LIGHTING_MOOD_LOG=1,
// GDL_SCENE_RT_SPECULAR_ROUGHNESS=0.05..1 (every surface at that roughness for the specular lobe: a preview of wet stone).
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace gdl::scene_render::relight {

enum : int { kArcade = 0, kEnhanced = 1 };
inline constexpr int kForwardLights = 8;      // unshadowed effect lights in the pixel shader (frames without ray tracing)
inline constexpr float kSpecularGain = 2.0f;  // rt_specular = on
// [expofix] Frames lit as gameplay: play (0x400F) and the level start (0x400B), the one capture between the load and play
// that already shows the level. With play alone the first picture of every level kept the arcade light and its realm was
// unknown, so the mood came one frame later: a bright flash at every level start (dark, J1: mean 88 -> 54 of 255).
inline bool lit_as_play(uint32_t game_state) { return game_state == 0x400fu || game_state == 0x400bu; }
// DrawCB rtpad[2] bit 30: a vertex-shaded or unshaded draw that keeps its arcade level under every mood: art that is its own
// light or has no baked light to compress (lava, water, mist, emissive effects, glass) and sky-sized art (star fields, cloud
// seas, nebulae). Without it the mood would turn a lava lake or a night sky into a dim painted floor.
inline constexpr unsigned kKeepBit = 0x40000000u;
// material_class: MaterialClass (4 emissive effect, 5 transparent, 6 smoke, 8 water, 9 glass); liquid: the texture is a liquid
// / vapour / lava by name; radius against big_radius (several times the median object radius of the frame)
inline bool keeps_level(unsigned rtclass, unsigned material_class, float emission, bool liquid, float radius, float big_radius) {
    if (rtclass != 3u) return false;      // light-mapped world and game-lit actors have their own rules
    if (liquid || emission > 0.0f) return true;
    if (material_class == 4u || material_class == 5u || material_class == 6u || material_class == 8u || material_class == 9u) return true;
    return big_radius > 0.0f && radius > big_radius;
}

// "arcade" | "off" | "0" -> 0, "enhanced" | "moody" | "dark" | "1" | "2" -> 1; anything else (or unset) -> arcade
inline int parse_mood(const char* v) {
    if (!v || !*v) return kArcade;
    const std::string s(v);
    if (s == "enhanced" || s == "moody" || s == "dark" || s == "1" || s == "2") return kEnhanced;
    return kArcade;
}

// Measured baked light of one realm (tools/relight/measure_baked.py; screen-weighted over the realm's snapshots, opaque
// scene surfaces, 3D view only). Levels are in the game's own display space, 0..1.
struct Baked {
    float lm_share;      // share of the 3D view that is light-mapped world
    float lm50, lm95;    // median and 95th percentile of the light-map level (peak channel)
    float pre_share;     // share that is vertex-shaded (pre-lit) props and world
    float pre50, pre95;  // median and 95th percentile of the vertex shade
    float flat_share;    // share that is neither (texture at full level: no baked light at all)
    float lit_share;     // share that is game-lit (characters, enemies, pickups)
    float lit_ambient;   // their median ambient share of the shade
};
// realm ids (0x8021CE90): 0 test, 1 castle A, 2 mountain B, 3 desert C, 4 forest D, 5 temple E, 6 underworld F, 7 town G,
// 8 battlefield H, 9 ice I, 10 dream J, 11 sky K, 12 secret S
inline constexpr int kRealms = 13;
// GENERATED by tools/relight/measure_baked.py --table (do not edit by hand)
// @@BAKED_BEGIN
inline constexpr Baked kBaked[kRealms] = {
    {0.64f, 0.396f, 0.459f, 0.06f, 0.996f, 0.996f, 0.00f, 0.008f, 0.40f},   // test
    {0.96f, 0.424f, 0.996f, 0.03f, 0.824f, 0.996f, 0.00f, 0.005f, 0.40f},   // castle
    {0.83f, 0.631f, 0.996f, 0.08f, 0.835f, 0.996f, 0.00f, 0.029f, 0.40f},   // mountain
    {0.83f, 0.592f, 0.996f, 0.04f, 0.694f, 0.996f, 0.00f, 0.003f, 0.42f},   // desert
    {0.76f, 0.525f, 0.996f, 0.01f, 0.525f, 0.996f, 0.01f, 0.008f, 0.40f},   // forest
    {0.95f, 0.537f, 0.996f, 0.05f, 0.992f, 0.996f, 0.00f, 0.004f, 0.56f},   // temple
    {0.86f, 0.482f, 0.996f, 0.06f, 0.435f, 0.996f, 0.01f, 0.001f, 0.82f},   // underworld
    {0.84f, 0.525f, 0.996f, 0.02f, 0.722f, 0.996f, 0.00f, 0.006f, 0.40f},   // town
    {0.59f, 0.298f, 0.996f, 0.04f, 0.094f, 0.502f, 0.00f, 0.005f, 0.40f},   // battlefield
    {0.89f, 0.741f, 0.996f, 0.01f, 0.741f, 0.996f, 0.00f, 0.008f, 0.40f},   // ice
    {0.75f, 0.643f, 0.996f, 0.02f, 0.643f, 0.996f, 0.01f, 0.005f, 0.41f},   // dream
    {0.53f, 0.396f, 0.996f, 0.02f, 0.765f, 0.996f, 0.03f, 0.023f, 0.29f},   // sky
    {0.78f, 0.514f, 0.996f, 0.01f, 0.514f, 0.996f, 0.01f, 0.002f, 0.44f},   // secret
};
// @@BAKED_END

// Measured per level (one snapshot each): the light-mapped share and its median, the share of vertex-shaded props (barrels,
// chests, pickups, structures without light maps) and their median shade, and the share that keeps its level (kKeepBit: skies,
// liquids, self-lit art). The props of a level sit at the level's own global shade, so their median is taken per level.
struct Level { unsigned id; float lm_share, lm50, pre_share, pre50, keep_share; };
// @@LEVELS_BEGIN
inline constexpr Level kLevels[] = {
    {0x000u, 0.93f, 0.396f, 0.06f, 0.996f, 0.00f},   // test-t1
    {0x001u, 0.00f, 0.000f, 0.11f, 0.882f, 0.86f},   // test-t2
    {0x002u, 0.99f, 0.396f, 0.00f, 0.000f, 0.00f},   // test-t3
    {0x100u, 0.93f, 0.875f, 0.06f, 0.627f, 0.00f},   // castle-a1
    {0x101u, 0.97f, 0.416f, 0.03f, 0.996f, 0.00f},   // castle-a6
    {0x102u, 0.98f, 0.298f, 0.02f, 0.996f, 0.00f},   // castle-a2
    {0x103u, 1.00f, 0.298f, 0.00f, 0.000f, 0.00f},   // castle-a3
    {0x104u, 0.97f, 0.416f, 0.01f, 0.863f, 0.01f},   // castle-a4
    {0x105u, 0.94f, 0.549f, 0.06f, 0.816f, 0.00f},   // castle-a5
    {0x200u, 0.95f, 0.996f, 0.05f, 0.604f, 0.00f},   // mount-b1
    {0x201u, 0.90f, 0.996f, 0.07f, 0.996f, 0.03f},   // mount-b2
    {0x202u, 0.95f, 0.384f, 0.04f, 0.494f, 0.00f},   // mount-b3
    {0x203u, 0.77f, 0.616f, 0.17f, 0.996f, 0.01f},   // mount-b4
    {0x204u, 0.72f, 0.620f, 0.03f, 0.761f, 0.00f},   // mount-b5
    {0x205u, 0.70f, 0.667f, 0.15f, 0.137f, 0.04f},   // mount-b6
    {0x300u, 0.97f, 0.451f, 0.03f, 0.973f, 0.00f},   // desert-c1
    {0x301u, 0.92f, 0.353f, 0.08f, 0.757f, 0.00f},   // desert-c2
    {0x302u, 0.47f, 0.482f, 0.01f, 0.533f, 0.32f},   // desert-c3
    {0x303u, 0.93f, 0.902f, 0.02f, 0.490f, 0.00f},   // desert-c4
    {0x304u, 0.89f, 0.733f, 0.05f, 0.400f, 0.01f},   // desert-c5
    {0x400u, 0.99f, 0.388f, 0.00f, 0.996f, 0.00f},   // forest-d1
    {0x401u, 0.97f, 0.969f, 0.02f, 0.878f, 0.00f},   // forest-d2
    {0x402u, 0.43f, 0.588f, 0.01f, 0.714f, 0.00f},   // forest-d3
    {0x403u, 0.77f, 0.482f, 0.01f, 0.996f, 0.00f},   // forest-d4
    {0x404u, 0.66f, 0.463f, 0.00f, 0.000f, 0.00f},   // forest-d5
    {0x500u, 0.98f, 0.604f, 0.01f, 0.996f, 0.00f},   // temple-e1
    {0x501u, 0.91f, 0.506f, 0.08f, 0.992f, 0.00f},   // temple-e2
    {0x600u, 0.98f, 0.482f, 0.01f, 0.000f, 0.00f},   // hell-f1
    {0x601u, 0.69f, 0.996f, 0.12f, 0.518f, 0.13f},   // hell-f2
    {0x700u, 0.41f, 0.204f, 0.00f, 0.000f, 0.00f},   // town-g1
    {0x701u, 0.91f, 0.514f, 0.04f, 0.851f, 0.00f},   // town-g2
    {0x702u, 0.93f, 0.867f, 0.02f, 0.827f, 0.00f},   // town-g3
    {0x703u, 0.98f, 0.565f, 0.01f, 0.827f, 0.00f},   // town-g4
    {0x704u, 0.97f, 0.255f, 0.03f, 0.549f, 0.00f},   // town-g5
    {0x800u, 0.12f, 0.945f, 0.05f, 0.000f, 0.00f},   // battle-h1
    {0x801u, 0.91f, 0.322f, 0.09f, 0.161f, 0.00f},   // battle-h2
    {0x802u, 0.98f, 0.196f, 0.02f, 0.502f, 0.00f},   // battle-h3
    {0x803u, 0.34f, 0.847f, 0.00f, 0.996f, 0.00f},   // battle-h4
    {0x900u, 0.75f, 0.518f, 0.01f, 0.996f, 0.22f},   // ice-i1
    {0x901u, 0.79f, 0.545f, 0.00f, 0.996f, 0.17f},   // ice-i2
    {0x902u, 0.96f, 0.812f, 0.03f, 0.996f, 0.00f},   // ice-i3
    {0x903u, 0.96f, 0.741f, 0.02f, 0.996f, 0.00f},   // ice-i4
    {0x904u, 0.99f, 0.584f, 0.00f, 0.996f, 0.00f},   // ice-i5
    {0xA00u, 0.95f, 0.875f, 0.03f, 0.996f, 0.00f},   // dream-j1
    {0xA01u, 0.95f, 0.753f, 0.03f, 0.996f, 0.00f},   // dream-j2
    {0xA02u, 0.99f, 0.733f, 0.00f, 0.800f, 0.00f},   // dream-j3
    {0xA03u, 0.28f, 0.757f, 0.01f, 0.996f, 0.00f},   // dream-j4
    {0xA04u, 0.96f, 0.392f, 0.02f, 0.478f, 0.00f},   // dream-j6
    {0xA05u, 0.37f, 0.192f, 0.00f, 0.400f, 0.61f},   // dream-j5
    {0xB00u, 0.18f, 0.337f, 0.01f, 0.400f, 0.00f},   // sky-k1
    {0xB01u, 0.87f, 0.353f, 0.02f, 0.584f, 0.00f},   // sky-k2
    {0xB02u, 0.57f, 0.996f, 0.02f, 0.906f, 0.02f},   // sky-k3
    {0xB03u, 0.37f, 0.322f, 0.05f, 0.627f, 0.09f},   // sky-k4
    {0xB04u, 0.71f, 0.459f, 0.02f, 0.992f, 0.17f},   // sky-k5
    {0xC00u, 1.00f, 0.608f, 0.00f, 0.996f, 0.00f},   // secret-s1
    {0xC01u, 0.99f, 0.886f, 0.00f, 0.000f, 0.00f},   // secret-s2
    {0xC02u, 0.44f, 0.549f, 0.02f, 0.996f, 0.49f},   // secret-s3
    {0xC03u, 1.00f, 0.478f, 0.00f, 0.000f, 0.00f},   // secret-s4
    {0xC04u, 1.00f, 0.416f, 0.00f, 0.000f, 0.00f},   // secret-s5
    {0xC05u, 0.99f, 0.416f, 0.00f, 0.000f, 0.00f},   // secret-s6
    {0xC06u, 0.96f, 0.996f, 0.03f, 0.000f, 0.00f},   // secret-s7
    {0xC07u, 0.70f, 0.420f, 0.00f, 0.000f, 0.28f},   // secret-s8
    {0xC08u, 0.01f, 0.576f, 0.00f, 0.000f, 0.99f},   // secret-s9
};
// @@LEVELS_END
inline const Level* find_level(unsigned id) {
    for (const Level& l : kLevels) if (l.id == id) return &l;
    return nullptr;
}

// Art direction of one realm: how dark it is meant to be (0 = open daylight: the sun stays, the shadows deepen;
// 1 = crypt: the fill falls to a low ambient and the pools of light carry the picture).
struct Art { float darkness; };
inline constexpr Art kArt[kRealms] = {
    {0.50f},   // test
    {0.78f},   // castle: gothic halls, dungeons, courtyards
    {0.66f},   // mountain: deep caverns and highland cliffs
    {0.40f},   // desert: dramatic golden-hour sandstone ruins
    {0.68f},   // forest: dark Mirkwood/Fangorn canopy
    {0.90f},   // temple: gothic cathedral & crypts
    {0.98f},   // underworld: Mordor basalt & molten lava abyss
    {0.76f},   // town: cursed gothic village at night
    {0.82f},   // battlefield: grim night siege
    {0.56f},   // ice: twilight alpine snow & glacial caves
    {0.88f},   // dream: eerie moonlit dark-fantasy nightmare
    {0.36f},   // sky: sunlit cloud decks with rich shadow depth
    {0.68f},   // secret: varied bonus stages
};

// [art-light] Art direction of one level where it is not its realm's (whole-game dark gothic fantasy pass across all 60
// gameplay stages & boss arenas at max path-traced/ray-traced settings). A realm is not one place: the castle has an overcast
// courtyard, candlelit barracks, deep dungeons and a stormy rooftop boss arena; the desert has sunlit canyons, a shaded tomb
// and a mythic colosseum.
//   darkness: replaces the realm's (< 0 keeps it)
//   emit:     the traced light's exposure of the mood x this (tames over-hot lava/lantern walls or boosts dark arenas)
//   ev_max:   auto exposure: the most an unlit room is opened in this level, stops (< 0 keeps the mood's)
struct LevelArt { unsigned id; float darkness, emit, ev_max; };
inline constexpr LevelArt kLevelArt[] = {
    // id      darkness emit  ev_max
    // ---- Castle (A)
    {0x100u, 0.58f, 1.05f, -1.0f},   // castle-a1 courtyard: overcast gothic fortress walls with deep shadows
    {0x101u, 0.88f, 0.95f, -1.0f},   // castle-a6 dungeon: deep Moria dungeon with readable stairs & chains
    {0x102u, 0.60f, 1.10f, -1.0f},   // castle-a2 barracks: candlelit timber barracks, dark yet readable
    {0x103u, 0.66f, 1.10f, -1.0f},   // castle-a3 armory: torchlit stone armory with crisp floor detail
    {0x104u, 0.80f, 0.90f, -1.0f},   // castle-a4 treasury: dark stone framing bright arcane/lightning effects
    {0x105u, 0.66f, 1.15f, -1.0f},   // castle-a5 BOSS Chimera rooftop: stormy gothic sky & blazing twin braziers
    // ---- Mountain (B)
    {0x200u, 0.36f, 1.00f, -1.0f},   // mount-b1 highland valley: crisp daylight with rich cliff shadows
    {0x201u, 0.60f, 0.95f, -1.0f},   // mount-b2 cliff portal: dusk mountain pass
    {0x202u, 0.66f, 1.05f, -1.0f},   // mount-b3 caverns: deep subterranean caves with warm pools
    {0x203u, 0.62f, 1.05f, -1.0f},   // mount-b4 chasm bridge: dark rock over glowing lava fissure
    {0x204u, 0.92f, 0.42f, -1.0f},   // mount-b5 lava cave: Mount Doom molten glow against dark obsidian
    {0x205u, 0.86f, 0.95f, -1.0f},   // mount-b6 BOSS Dragon lair: volcanic cavern, firelight on dragon scales
    // ---- Desert (C)
    {0x301u, 0.44f, 0.95f, -1.0f},   // desert-c2 oasis/obelisks: golden-hour sandstone contrast
    {0x302u, 0.56f, 0.95f, -1.0f},   // desert-c3 cliffs/scaffolds: dramatic sunlit canyon shadows
    {0x303u, 0.56f, 1.00f, -1.0f},   // desert-c4 sunken tomb: shaded chamber so the arcane vortex glows
    {0x304u, 0.64f, 0.72f, -1.0f},   // desert-c5 BOSS Genie arena: golden-hour colosseum, glowing Genie & fires
    // ---- Forest (D)
    {0x400u, 0.60f, 1.00f, -1.0f},   // forest-d1 swamp: Dead Marshes emerald twilight
    {0x401u, 0.52f, 1.00f, -1.0f},   // forest-d2 clearing: dappled dark-woodland shade
    {0x402u, 0.92f, 0.58f, -1.0f},   // forest-d3 night tree bridges: Mirkwood mist & golden lanterns
    {0x403u, 0.80f, 0.68f, -1.0f},   // forest-d4 hollow trunk: warm torchlit interior
    {0x404u, 0.82f, 0.85f, -1.0f},   // forest-d5 BOSS Spider Queen: misty dark canopy, glistening web & torches
    // ---- Temple / Crypt (E)
    {0x500u, 0.92f, 0.70f, -1.0f},   // temple-e1 entrance crypt: sculpted lantern pools without wall blowout
    {0x501u, 0.92f, 0.64f, -1.0f},   // temple-e2 BOSS/Nave Lich cathedral: stained-glass candlelight & deep stone
    // ---- Underworld / Hell (F)
    {0x600u, 0.98f, 0.48f, -1.0f},   // hell-f1 gates: dark Mordor basalt canyon over blazing lava river
    {0x601u, 1.00f, 0.45f, -1.0f},   // hell-f2 BOSS Skorne arena: fiery underworld pit under blood-red sky
    // ---- Town / Forsaken Province (G)
    {0x700u, 0.82f, 0.90f, -1.0f},   // town-g1 docks: eerie gothic horror night mist
    {0x701u, 0.80f, 0.85f, -1.0f},   // town-g2 burning square: dark-fantasy siege pyres at night
    {0x703u, 0.68f, 1.15f, -1.0f},   // town-g4 plague catacombs: creepy dark crypt with readable arches
    {0x704u, 0.60f, 1.15f, -1.0f},   // town-g5 BOSS Plague Fiend graveyard: torchlit Barrow-downs cobbled ring
    // ---- Battlefield (H)
    {0x800u, 0.68f, 1.15f, -1.0f},   // battle-h1 siege gate: grim Helm's Deep night with readable doors
    {0x801u, 0.76f, 1.05f, -1.0f},   // battle-h2 trenches: fire-lit siege trenches & readable palisades
    {0x802u, 0.82f, 0.80f, -1.0f},   // battle-h3 dark citadel: burning braziers over crimson abyss
    {0x803u, 0.95f, 0.75f, -1.0f},   // battle-h4 BOSS Wraith tower: brooding storm-shrouded fiery deck
    // ---- Ice (I)
    {0x900u, 0.56f, 0.68f, -1.0f},   // ice-i1 frozen docks: twilight glaciers & warm lantern boards
    {0x902u, 0.58f, 0.80f, -1.0f},   // ice-i3 frozen mine: snowy cavern with deep rock contrast
    {0x904u, 0.62f, 0.90f, -1.0f},   // ice-i5 BOSS Yeti peak: dramatic alpine storm contrast
    // ---- Dream (J)
    {0xA01u, 0.95f, 0.75f, -1.0f},   // dream-j2 boardwalk/hedge: darker surreal night so lanterns pop
    {0xA02u, 0.76f, 1.15f, -1.0f},   // dream-j3 haunted manor: creepy gothic woodwork & readable portraits
    {0xA04u, 0.82f, 1.05f, -1.0f},   // dream-j6 twisted alley: eerie violet-lit dark alley
    {0xA05u, 0.95f, 0.45f, -1.0f},   // dream-j5 BOSS Garm void: cosmic purple nebula & glowing ancient pillars
    // ---- Sky (K)
    {0xB02u, 0.50f, 0.95f, -1.0f},   // sky-k3 cloud fortress: rich sunlit deck contrast
    {0xB03u, 0.48f, 0.95f, -1.0f},   // sky-k4 sky galleons: warm ship shadows against bright clouds
    {0xB04u, 0.44f, 0.95f, -1.0f},   // sky-k5 BOSS Sky arena: dramatic emerald-mist floating stone platform
    // ---- Secret (S)
    {0xC04u, 0.58f, 1.10f, -1.0f},   // secret-s5 canyon trench: readable canyon walls
    {0xC06u, 0.42f, 1.00f, -1.0f},   // secret-s7 farm: crisp sunlit pasture
    {0xC07u, 0.52f, 1.00f, -1.0f},   // secret-s8 hedge maze: shaded garden corridors
    {0xC08u, 0.65f, 0.75f, -1.0f},   // secret-s9 starfire: blazing cosmic fire without highlight clipping
    {0xFFFFFFFFu, -1.0f, 1.0f, -1.0f},   // (end marker; entries are added above it)
};
inline const LevelArt* find_level_art(unsigned id) {
    // [verify] development override of one level's entry: GDL_SCENE_LIGHTING_MOOD_LEVEL="id,darkness,emit,ev_max" (hex id)
    static const LevelArt dev = [] {
        LevelArt a{0xFFFFFFFFu, -1.0f, 1.0f, -1.0f};
        if (const char* e = std::getenv("GDL_SCENE_LIGHTING_MOOD_LEVEL"); e && *e)
            if (std::sscanf(e, "%x,%f,%f,%f", &a.id, &a.darkness, &a.emit, &a.ev_max) != 4) a.id = 0xFFFFFFFFu;
        return a;
    }();
    if (dev.id == id) return &dev;
    for (const LevelArt& l : kLevelArt) if (l.id == id) return &l;
    return nullptr;
}

// What one frame needs (resolved from the realm and the mood).
struct Values {
    float s = 1.0f, p = 1.0f, floor = 0.0f;   // baked-light curve
    float unshaded = 1.0f;                    // level of solid surfaces without any baked light (texture at full level)
    float pre_scale = 1.0f;                   // vertex-shaded (pre-lit) surfaces: scale after the curve
    float actor_ambient = 1.0f;               // ambient share kept on game-lit actors
    float actor_guard = 1.0f;                 // the shade of actors and props never falls below this share of the arcade shade
    float actor_rim = 0.0f;                   // rim light on actors (dark)
    float fog = 1.0f;                         // level of the authored fog colour
    float fill = 1.0f, pool = 1.0f;           // the targets the curve was solved for (log, spec)
    float rt_emit = 1.0f, rt_reach = 1.0f;    // ray-traced light: exposure and reach against the arcade constants (lightfix)
    float rt_knee = 1.0f;                     // ... and the soft knee of its composite
    float ev_max = -1.0f;                     // [art-light] auto exposure: the level's own opening limit (< 0: the mood's)
    float darkness = 0.0f;                    // [art-light] the art direction the values were solved for (realm or level)
    float level_emit = 1.0f;                  // [art-light] the level's own emitter factor (kLevelArt), also on the unshadowed lights
};

inline float lerp(float a, float b, float t) { return a + (b - a) * t; }

// The curve y' = s y^p through two measured points: the median m of the baked level lands on fill * m and the 95th
// percentile q on pool * q. A realm whose baked fill is bright and flat (m close to q) would need a very steep curve for
// both; p is capped at 4 (a steeper curve shows the texel steps of the light maps) and the miss is then shared: the pools
// end dimmer than `pool` and the fill a little above its target.
inline void solve_curve(float m, float q, float fill, float pool, float& s, float& p) {
    m = std::clamp(m, 0.02f, 1.0f); q = std::clamp(q, m, 1.0f);
    const float spread = std::log(q / m);
    const float want = spread > 0.02f ? 1.0f + std::log(pool / fill) / spread : 4.0f;
    p = std::clamp(want, 1.0f, 4.0f);
    s = fill * m / std::pow(m, p);                                         // through the median
    if (want > p) s = std::sqrt(s * (pool * q / std::pow(q, p)));          // capped: half way (in stops) to the pool anchor
    // never brighter than the arcade level anywhere (y <= 1, p >= 1: s <= 1 is enough)
    s = std::min(s, 1.0f);
}

inline float curve_at(const Values& v, float y) {
    const float t = v.s * std::pow(std::max(y, 1e-4f), v.p), fl = v.floor * y;   // floor: share of the arcade level kept
    return std::min(y, std::sqrt(t * t + fl * fl));
}

// Art targets of one mood, each as {daylight realm (darkness 0), crypt (darkness 1)}: the level the median baked fill lands on,
// the share of the brightest baked pools kept (pool: frames without ray tracing, where the baked pools carry the picture;
// pool_rt: ray-traced frames, where the traced lights and the baked light sources light the pools again), the ambient floor of
// the curve, and the ray-traced light against the arcade constants of rt_lighting.h: exposure (kLightExposure), reach
// (kLightReach) and the soft knee of the emitted light (kLightKnee / kPtKnee; lower = brighter pool cores, the tails unchanged).
// Development override of the current mood's table (-1 keeps one): GDL_SCENE_LIGHTING_MOOD_TARGETS=
// "land0,land1,pool0,pool1,floor0,floor1,emit0,emit1,reach0,reach1,pool_rt0,pool_rt1,knee0,knee1".
struct Targets { float land[2], pool[2], floor[2], emit[2], reach[2], pool_rt[2], knee[2]; };
inline constexpr int kTargetFields = 14;
// [dark-world] irradiance below which the wide tail of the traced light is taken down, {daylight, crypt} (0 = off)
inline constexpr float kEmitToe[2] = {0.03f, 0.08f};
inline constexpr Targets kTargets[2] = {
    {{1.0f, 1.0f}, {1.0f, 1.0f}, {0.0f, 0.0f}, {1.0f, 1.0f}, {1.0f, 1.0f}, {1.0f, 1.0f}, {1.0f, 1.0f}},                 // arcade (unused)
    // Enhanced dark gothic fantasy profile: rich daylight shadow contrast on open stages, deep cinematic darkness in dungeons
    // and night realms with sculpted torch/lava/spell pools and a shadow floor that keeps architecture and detail readable.
    {{0.42f, 0.09f}, {1.00f, 0.88f}, {0.46f, 0.34f}, {1.30f, 1.60f}, {0.78f, 0.58f}, {0.95f, 0.56f}, {0.75f, 0.60f}},   // enhanced (dark world 2026-12-08: deeper fill, hotter pools)
};
inline const Targets& targets(int mood) {
    static Targets t[2] = {kTargets[0], kTargets[1]};
    static const bool once = [] {
        if (const char* e = std::getenv("GDL_SCENE_LIGHTING_MOOD_TARGETS"); e && *e) {
            const int m = parse_mood(std::getenv("GDL_SCENE_LIGHTING_MOOD"));
            float* dst[kTargetFields] = {&t[m].land[0], &t[m].land[1], &t[m].pool[0], &t[m].pool[1], &t[m].floor[0], &t[m].floor[1],
                                         &t[m].emit[0], &t[m].emit[1], &t[m].reach[0], &t[m].reach[1], &t[m].pool_rt[0], &t[m].pool_rt[1],
                                         &t[m].knee[0], &t[m].knee[1]};
            const char* p = e;
            for (int k = 0; k < kTargetFields && *p; ++k) {
                char* end = nullptr;
                const float v = std::strtof(p, &end);
                if (end == p) break;
                if (v >= 0.0f) *dst[k] = v;
                p = *end == ',' ? end + 1 : end;
            }
        }
        return true;
    }();
    (void)once;
    return t[std::clamp(mood, 0, 1)];
}

// level_id: the game's level id (0x8021CBE8: realm << 8 | level), ~0u = unknown; rt: a ray-traced frame
inline Values resolve(int mood, int realm, unsigned level_id, bool rt = false) {
    Values v;
    if (mood <= kArcade) return v;
    const int r = (realm >= 0 && realm < kRealms) ? realm : 0;
    const Baked& b = kBaked[r];
    const Level* lv = find_level(level_id);
    const LevelArt* la = find_level_art(level_id);                       // [art-light] the level's own art direction
    const float d = la && la->darkness >= 0.0f ? la->darkness : kArt[r].darkness;
    // targets: the level the realm's median baked fill lands on (so a realm whose baked fill is already dark is compressed
    // less, a bright one more), and the share of the brightest pools that remains
    const Targets& tg = targets(mood);
    // [art-light] daylight weight: the art targets of the fill leave the daylight end quickly (castle d 0.8 keeps 4 %), so a
    // sunlit realm or level stays sunlit and a dark one keeps the lightfix values
    const float day = 1.0f - (1.0f - d) * (1.0f - d);
    const float land_target = lerp(tg.land[0], tg.land[1], day);
    v.fill = std::clamp(land_target / std::max(b.lm50, 0.05f), 0.03f, 1.0f);
    v.pool = rt ? lerp(tg.pool_rt[0], tg.pool_rt[1], day) : lerp(tg.pool[0], tg.pool[1], day);
    v.floor = lerp(tg.floor[0], tg.floor[1], day);
    v.rt_emit = lerp(tg.emit[0], tg.emit[1], d);
    // Confine overlapping lights in crypts without taking intensity from the source.
    v.rt_reach = lerp(tg.reach[0], tg.reach[1], d) * (1.0f - 0.09f * d);
    v.rt_knee = lerp(tg.knee[0], tg.knee[1], d);
    if (la) { v.rt_emit *= la->emit; v.ev_max = la->ev_max; v.level_emit = la->emit; }
    v.darkness = d;
    solve_curve(b.lm50, b.lm95, v.fill, v.pool, v.s, v.p);
    // actors: the ambient follows the fill but more gently (readability), the key light stays
    v.actor_ambient = lerp(0.82f, 0.48f, d);
    v.actor_guard = lerp(0.82f, 0.60f, d);
    v.actor_rim = lerp(0.08f, 0.28f, d);
    v.fog = lerp(0.84f, 0.36f, d);
    const float prop_default = 0.62f;
    float prop_tune = -1.0f;
    static const char* const tune = std::getenv("GDL_SCENE_LIGHTING_MOOD_TUNE");
    if (tune && *tune) {
        float t[9] = {-1, -1, -1, -1, -1, -1, -1, -1, -1};
        std::sscanf(tune, "%f,%f,%f,%f,%f,%f,%f,%f,%f", t, t + 1, t + 2, t + 3, t + 4, t + 5, t + 6, t + 7, t + 8);
        if (t[0] >= 0) v.fill = t[0];
        if (t[1] >= 0) v.pool = t[1];
        if (t[2] >= 0) v.floor = t[2];
        if (t[0] >= 0 || t[1] >= 0) solve_curve(b.lm50, b.lm95, v.fill, v.pool, v.s, v.p);
        prop_tune = t[8];
        if (t[3] >= 0) v.actor_ambient = t[3];
        if (t[4] >= 0) v.actor_guard = t[4];
        if (t[5] >= 0) v.actor_rim = t[5];
        if (t[7] >= 0) v.fog = t[7];
    }
    // Vertex-shaded props (barrels, chests, pickups, structures without a light map) carry no baked pools: most sit at one
    // flat shade, often 1, so the curve alone would leave them the brightest things in the room. Their median is brought part
    // of the way towards the level the world's median fill lands on (part: they are gameplay objects and stay readable).
    const float pre50 = std::clamp(lv && lv->pre_share > 0.01f ? lv->pre50 : b.pre50, 0.05f, 1.0f);
    const float prop = prop_tune >= 0.0f ? prop_tune : prop_default;
    const float land = curve_at(v, std::clamp(b.lm50, 0.02f, 1.0f));          // where the world's median fill lands
    const float at50 = curve_at(v, pre50);
    v.pre_scale = at50 > land ? (land + prop * (at50 - land)) / at50 : 1.0f;
    v.unshaded = std::clamp(land + prop * (std::max(v.s, land) - land), v.actor_guard, 1.0f);
    return v;
}

// ---- scene shader code (inserted before colour_base when the option is on; scene_shaders.h holds the identity macros)
inline const char* const kRelightHlsl = R"HLSL(
#define GDL_RELIGHT 1
// relight0: baked-light curve s, p, floor (share of the arcade level always kept); w = debug view
// relight1: level of surfaces without baked light, actor ambient share, guard (actors and props), actor rim
// relight2: scale of the vertex shade after the curve, unshadowed effect lights (count), their gain, their soft knee
// relight_lp / relight_lc: view position + range, colour x intensity of each
float relight_level(float y) {
    const float t = relight0.x * pow(max(y, 1e-4), relight0.y);
    const float fl = relight0.z * y;               // lightfix: the floor keeps a share of the arcade level (was an absolute level)
    return min(y, sqrt(t * t + fl * fl));          // smooth maximum of the curve and the floor, never above the arcade level
}
bool relight_scene() { return !(flags & (F_SCREEN | F_EXACT | F_PARTICLE | F_HOST_GLOW)); }
// a solid surface: drawn opaque or with the game's plain alpha blend (most of the world is drawn that way with alpha 1); not an
// additive or multiplying effect layer
bool relight_solid() { return (blend_src == 4 && blend_dst == 0) || (blend_src == 1 && blend_dst == 5); }
// light-map texel: level remapped, hue kept
float3 relight_lm(float3 l) {
    if (!relight_scene()) return l;
    const float y = max(l.r, max(l.g, l.b));
    if (y <= 1e-4) return l;
    const float level = relight_level(y);
    // Cool skylight in the gaps between baked pools. Preserve dyed light
    // (lava, magical windows) and let bright pools keep their own hue.
    const float neutral = min(l.r, min(l.g, l.b)) / y;
    const float shade = relight_lc[2].w * neutral * (1.0 - smoothstep(0.12, 0.72, level));
    return l * (level / y) * (1.0 + float3(-0.36, -0.13, 0.20) * shade);
}
// [art-light] Light-map read under the mood. The curve's p (up to 4) multiplies the relative gradients of the light map, so the
// creases of plain bilinear filtering between 8-bit texels (a texel-sized staircase where a smooth ramp crosses a few codes)
// showed as steps on smooth floors (town-g4). Where the light map is magnified it is read with a cubic B-spline (four bilinear
// taps, Sigg and Hadwiger 2005): C2-smooth, no creases, the pools keep their shape. Minified it is the plain read (the mip
// chain already smooths it); alpha-mask combines (TMU1 as an alpha texture) are not light maps and keep the plain read. The
// light-map fetch of colour_base is rewritten to call this by State::shader_source (scene_shaders.h is not touched); with the
// sky option its far backdrop read (sample_tex_far, scene_sky.inl) keeps the distance where it applies (RELIGHT_LM_FAR).
float4 relight_lm_tex(Texture2D t, float2 uv, float2 gx, float2 gy, bool cs, bool ct, VsOut i) {
#ifdef RELIGHT_LM_FAR
    if (bloom.z > bloom.y && length(i.vp.xyz) > bloom.y) return sample_tex_far(t, uv, gx, gy, cs, ct, i);
#endif
    uint w, h;
    t.GetDimensions(w, h);
    const float2 size = float2(max(w, 1u), max(h, 1u));
    const float texels = max(length(gx * size), length(gy * size));
    if (!relight_scene() || (flags & F_ALPHA_MASK1) || texels > 1.0 || min(size.x, size.y) < 4.0) return sample_tex(t, uv, gx, gy, cs, ct);
    const float2 tc = uv * size - 0.5, base = floor(tc), f = tc - base, f2 = f * f, f3 = f2 * f;
    const float2 w0 = (-f3 + 3.0 * f2 - 3.0 * f + 1.0) / 6.0, w1 = (3.0 * f3 - 6.0 * f2 + 4.0) / 6.0;
    const float2 w2 = (-3.0 * f3 + 3.0 * f2 + 3.0 * f + 1.0) / 6.0, w3 = f3 / 6.0;
    const float2 g0 = w0 + w1, g1 = w2 + w3;
    const float2 p0 = (base - 0.5 + w1 / g0) / size, p1 = (base + 1.5 + w3 / g1) / size;
    return g0.y * (g0.x * sample_tex(t, p0, gx, gy, cs, ct) + g1.x * sample_tex(t, float2(p1.x, p0.y), gx, gy, cs, ct)) +
           g1.y * (g0.x * sample_tex(t, float2(p0.x, p1.y), gx, gy, cs, ct) + g1.x * sample_tex(t, p1, gx, gy, cs, ct));
}
// Place light (scene_prop_light.h): a prop takes the baked light of the place where it stands. place_mul: that light against the
// light the draw carries, rgb, 3 x 10 bits, 256 = 1 (0 = not a prop); place_foot: world height it stands on; place_inv: 1 / height
// of the darker zone above it; place_share: how far it takes the treatment of the world round it (shape, cold key, cloud shadow).
// Bit 30 of place_mul: painted. Barrels, chests, keys, food, potions, gates and switches are known by their colour (the green
// barrel is poison): the place changes how light they are and nothing else.
bool relight_painted() { return (place_mul >> 30u) != 0u; }
float relight_up(VsOut i) {                         // the surface against world up, -1 .. 1 (seen side)
    float3 g = cross(ddy(i.vp.xyz), ddx(i.vp.xyz));
    const float lg = dot(g, g), ln = dot(i.nv.xyz, i.nv.xyz);
    g = ln > 0.01 ? i.nv.xyz * rsqrt(ln) : lg > 1e-20 ? g * rsqrt(lg) : world_y.xyz;
    return dot(g, world_y.xyz) * (dot(g, i.vp.xyz) > 0.0 ? -1.0 : 1.0);
}
float3 relight_place(VsOut i) {
    const float3 m = float3(place_mul & 1023u, (place_mul >> 10u) & 1023u, (place_mul >> 20u) & 1023u) / 256.0;
    const float up = relight_up(i);
    // the light of a place comes from above and from round about: tops catch more of it than sides, undersides little
    const float shape = 1.0 + place_share * (up > 0.0 ? lerp(-0.10, 0.16, up) : lerp(-0.10, -0.42, -up));
    // where it meets the ground
    const float h = saturate((world_y.w + dot(world_y.xyz, i.vp.xyz) - place_foot) * place_inv);
    const float meet = place_inv > 0.0 ? 1.0 - (0.14 + 0.20 * place_share) * (1.0 - h) * (1.0 - h) * (1.0 - 0.7 * saturate(up)) : 1.0;
    return m * (shape * meet);
}
// new / old shade of a vertex-shaded surface. nv.w = direct shade term, vp.w = ambient (or whole pre-lit) shade term.
float relight_shade_factor(VsOut i, out float ambient) {
    ambient = i.vp.w;
    if (!relight_scene() || rtclass < 2u) return 1.0;
    if (shademode == 1 || shademode == 3) {
        // game-lit (characters, enemies): the ambient drops, the key light stays; never below the guard
        const float old_sh = min(i.nv.w + i.vp.w, 1.0);
        if (old_sh <= 1e-3) return 1.0;
        const float amb = i.vp.w * relight1.y;
        const float new_sh = max(min(i.nv.w + amb, 1.0), old_sh * relight1.z);
        ambient = max(new_sh - min(i.nv.w, new_sh), 0.0);
        return new_sh / old_sh;
    }
    if (rtclass == 3u && (rtpad2 & 0x40000000u)) return 1.0;      // self-lit, liquid or sky-sized art keeps its level (kKeepBit)
    if (shademode == 2 || shademode == 4) {
        const float y = saturate(i.vp.w);
        if (y <= 1e-3) return 1.0;
        // props and pickups are gameplay objects: like the actors they never fall below the guard
        const float k = max(relight_level(y) / y * relight2.x, relight1.z);
        ambient = i.vp.w * k;
        return k;
    }
    // no shade at all: solid props drawn at the full level of their texture
    if (relight_solid()) { ambient = i.vp.w * relight1.x; return relight1.x; }
    return 1.0;
}
// [art-light2] The light-mapped world under traced and unshadowed effect light (docs/NEXTGEN_OPTIONS_relight.md section 11).
// relight_lc[1].w: share of the painted relief (authored or derived normal) that the N.L of that light drops there. The painted
// normal of a busy ground texture under a strong, low light gave a high-contrast leopard pattern (town-g2, mount-b3, temple-e2)
// that the arcade never had: its light map does not depend on the normal. The specular lobe keeps the relief that remains.
// relight_lc[0].w: share of the light map's hue the traced light takes there. The colour of the world's light lives in its light
// map (dream-j5: grey stone, gold light); a pale effect light on the de-lit albedo turned the gold pillars white-grey.
// Both are 0 when the mood does not apply (the code then returns its input).
float3 relight_plain_normal(VsOut i, float3 n) {
    float3 g = cross(ddy(i.vp.xyz), ddx(i.vp.xyz));
    const float lg = length(g), lr = length(i.nv.xyz);
    g = lg > 1e-12 ? g / lg : n;
    float3 p = lr > 0.1 ? i.nv.xyz / lr : g;        // the interpolated vertex normal where there is one (as PSRT takes it)
    return dot(p, n) < 0.0 ? -p : p;
}
float3 relight_rt_normal(float3 n, VsOut i) {
    if (relight_lc[1].w <= 0.0 || (rtclass != 1u && place_mul == 0u) || !relight_scene()) return n;       // props with a place light: the same
    return normalize(lerp(n, relight_plain_normal(i, n), relight_lc[1].w));
}
float3 relight_rt_hue(VsOut i) {
    if (relight_lc[0].w <= 0.0 || rtclass != 1u || !relight_scene() || !(flags & F_TEX1) || (flags & F_ALPHA_MASK1)) return 1.0;
    const float3 l = sample_tex(tex1, i.uv2, ddx(i.uv2), ddy(i.uv2), (flags & F_CLAMP_S1) != 0, (flags & F_CLAMP_T1) != 0).rgb;
    const float peak = max(l.r, max(l.g, l.b));
    if (peak <= 1e-3) return 1.0;
    // the hue of a nearly black texel is noise: it fades in over the darkest few codes
    return lerp(1.0, l / peak, relight_lc[0].w * smoothstep(0.02, 0.08, peak));
}
// the same for a prop with a place: rgb factor of the draw's colour, and the two shade terms of the G-buffer
float3 relight_place_shade(VsOut i, out float ambient, out float direct) {
    const float3 place = relight_place(i);
    const float level = max(place.r, max(place.g, place.b));
    float k = 1.0;
    ambient = i.vp.w; direct = i.nv.w;
    if (shademode == 1 || shademode == 3) {
        ambient *= relight1.y;                      // as every game-lit surface: less of the flat share, the key light stays
        k = min(direct + ambient, 1.0) / max(min(i.nv.w + i.vp.w, 1.0), 1e-3);
    }
    ambient *= level; direct *= level;
    return place * k;
}
// What a texture is made of. The arcade drew its props without any light, so bone, plaster and rope are painted close to white
// and straw in pure yellow. In the light of a place they reflect what the real thing does; the darker half of a texture stays as
// it is. c: the colour that carries the texel `base` (lit colour, albedo). Props take it by their share, straw is straw in the
// light-mapped world too (the hay cart of castle-a1 next to a heap of the same hay).
float3 relight_matter(float3 c, float3 base) {
    if (place_share <= 0.0 || relight_painted() || !relight_scene()) return c;
    const float peak = max(max(base.r, max(base.g, base.b)), 1e-3), sat = 1.0 - min(base.r, min(base.g, base.b)) / peak;
    const float prop = place_mul != 0u ? place_share : 0.0;       // light-mapped batches carry a share alone
    c *= 1.0 - prop * lerp(1.0, 0.55, smoothstep(0.30, 0.75, sat)) * (0.72 * max(peak - 0.42, 0.0) / peak);
    const float gr = base.g / max(base.r, 1e-3);
    const float straw = smoothstep(0.55, 0.72, gr) * (1.0 - smoothstep(1.02, 1.20, gr)) * smoothstep(0.42, 0.75, sat) * smoothstep(0.20, 0.45, peak) * place_share;
    return lerp(c, dot(c, float3(0.2126, 0.7152, 0.0722)) * float3(1.10, 0.98, 0.74), 0.46 * straw) * (1.0 - 0.14 * straw);
}
// The lamps and the moon of a place are in its baked light already, and a prop standing free takes a traced light square on, where
// the floor catches it at a low angle: at full strength a barrel in the rain of castle-a1 stood out like a lamp. The things a
// player looks for keep a high level of their own (a low share): the lighter they are already, the less is added.
float relight_place_traced() {
    if (place_mul == 0u || !relight_scene()) return 1.0;
    const float level = max(place_mul & 1023u, max((place_mul >> 10u) & 1023u, (place_mul >> 20u) & 1023u)) / 256.0;
    return lerp(1.0, 0.5, saturate(1.4 * place_share)) * (1.0 - 0.65 * saturate(level) * saturate(2.0 - 2.0 * place_share));
}
float3 relight_shade(float3 c, VsOut i, float3 base) {
    float amb, direct;
    [branch] if (place_mul != 0u && relight_scene()) return relight_matter(c, base) * relight_place_shade(i, amb, direct);
    return relight_matter(c, base) * relight_shade_factor(i, amb);
}
float relight_ambient(VsOut i) {
    float amb, direct;
    [branch] if (place_mul != 0u && relight_scene()) relight_place_shade(i, amb, direct);
    else relight_shade_factor(i, amb);
    return amb;
}
float relight_direct(VsOut i) {
    float amb, direct = i.nv.w;
    [branch] if (place_mul != 0u && relight_scene()) relight_place_shade(i, amb, direct);
    return direct;
}
// end of shade_pixel: rim on actors, unshadowed effect lights (frames without ray tracing), measurement view
void relight_final(inout float3 c, float a, VsOut i, float3 base, float3 n) {
    if (relight0.w > 0.5) {
        // measurement view (GDL_SCENE_LIGHTING_MOOD_DEBUG): solid scene surfaces only
        if (!relight_scene() || !relight_solid() || a < 0.95) discard;
        float level = saturate(i.vp.w), code = 1.0, extra = dot(base, float3(0.2126, 0.7152, 0.0722));
        if (rtclass == 1u && (flags & F_TEX1) && !(flags & F_ALPHA_MASK1)) {
            const float3 l = sample_tex(tex1, i.uv2, ddx(i.uv2), ddy(i.uv2), (flags & F_CLAMP_S1) != 0, (flags & F_CLAMP_T1) != 0).rgb;
            level = max(l.r, max(l.g, l.b)); code = 0.2; extra = dot(l, float3(0.2126, 0.7152, 0.0722));
        } else if (rtclass == 2u) { level = min(i.nv.w + i.vp.w, 1.0); code = 0.4; extra = saturate(i.vp.w / max(level, 1e-3)); }
        else if (rtclass == 3u && (rtpad2 & 0x40000000u)) code = 0.9;       // keeps its level
        else if (rtclass == 3u && (shademode == 2 || shademode == 4)) code = 0.6;
        else if (rtclass == 3u) code = 0.8;
        c = float3(level, code, extra);
        return;
    }
    if (!relight_scene() || !relight_solid()) return;
    const float clear = ((flags & F_FOG) && (flags & F_FOG_ON)) ? 1.0 - saturate(fog_factor(1.0 / max(i.cur.w, 1e-6))) : 1.0;   // 1 - fog share
    float3 v = normalize(-i.vp.xyz);
    if (dot(n, v) < 0.0) n = -n;
    // A world-locked moon key on architecture only. Use the broad surface
    // normal so fine stone relief doesn't shimmer during camera movement.
    // Keep the local lights additive over this colder, darker base.
    const float open_air = rtclass == 1u ? 1.0 : place_mul != 0u && !relight_painted() ? 0.6 * place_share : 0.0;       // ... and less on the props in it: wood stays wood
    if (open_air > 0.0 && relight_lc[2].w > 0.0) {
        const float3 moon = -0.54 * world_x.xyz + 0.72 * world_y.xyz + 0.435 * world_z.xyz;
        const float facing = saturate(dot(relight_plain_normal(i, n), moon));
        const float key = facing * facing;
        const float y = dot(c, float3(0.2126, 0.7152, 0.0722));
        const float peak = max(c.r, max(c.g, c.b));
        const float chroma = (peak - min(c.r, min(c.g, c.b))) / max(peak, 0.001);
        const float shade = (1.0 - smoothstep(0.36, 0.82, peak)) * (1.0 - smoothstep(0.65, 0.98, chroma));
        const float3 silver = lerp(c, y.xxx, 0.40) * (float3(0.48, 0.62, 0.85) + key * float3(0.32, 0.39, 0.50));
        const float strength = saturate(1.35 * relight_lc[2].w) * clear * saturate(a) * open_air;
        c = lerp(c, silver, strength * shade);
    }
    if (relight1.w > 0.0 && rtclass == 2u && !fitted_hero_surface()) {
        // rim: the edge of an actor catches a little light of its own texture colour, so its outline reads on a dark floor
        const float rim = pow(saturate(1.0 - dot(n, v)), 3.0);
        // Cool upper edge against warm floors, keeping the original rim on the feet.
        const float sky = saturate(0.5 + 0.5 * dot(world_y.xyz, n)) * relight_lc[2].w;
        c += base * (rim * relight1.w * clear * a * (place_mul != 0u ? 1.0 - 0.8 * place_share : 1.0)) * (1.0 + float3(-0.10, 0.24, 0.78) * sky);
    }
    const int count = (int)relight2.y;
    if (count > 0 && rtclass != 0u) {
        n = relight_rt_normal(n, i);                // [art-light2] light-mapped world: the painted relief mostly left out of N.L
        float3 sum = 0.0;
        for (int k = 0; k < count; ++k) {
            const float3 d = relight_lp[k].xyz - i.vp.xyz;
            const float range = relight_lp[k].w, dist = length(d);
            if (dist >= range || dist <= 1e-3) continue;
            float fall = saturate(1.0 - dist / range);
            fall *= fall;
            sum += relight_lc[k].rgb * (fall * saturate(dot(n, d / dist)));
        }
        // albedo x light with a soft knee, into the headroom the picture leaves (a screen blend: no bleached pools)
        // through the draw's own colour path with a white texel: the game's shade, tint or fade to black applies to the added
        // light as well
        float3 e = relight_matter(base, base) * relight_rt_hue(i) * sum * relight2.z * voodoo_combine(float3(1.0, 1.0, 1.0), 1.0, i.col).rgb;   // [art-light2] hue
        e = e / (1.0 + dot(e, float3(0.2126, 0.7152, 0.0722)) * relight2.w);
        const float3 room = 1.0 - saturate(c);
        c += e * room * room * (clear * a);
    }
}
#define RELIGHT_LM(l) relight_lm(l)
#define RELIGHT_SHADE(c, i, base) relight_shade(c, i, base)
#define RELIGHT_AMBIENT(i) relight_ambient(i)
#define RELIGHT_FINAL(c, a, i, base, n) relight_final(c, a, i, base, n)
#define RELIGHT_OPEN_AIR (rtclass == 1u ? 1.0 : place_mul != 0u && !relight_painted() ? place_share : 0.0)
)HLSL";

// [art-light] Auto-exposure art per mood: the opening limit at darkness 1 (crypt); daylight keeps the mood's own limit.
// Development override: GDL_SCENE_LIGHTING_MOOD_EXPOSURE="ev_max_crypt" (current mood).
struct ExposureArt { float ev_max_crypt; };
inline const ExposureArt& exposure_art(int mood) {
    static ExposureArt t[2] = {{0.5f}, {0.80f}};   // dark world: an unlit room may open (one at a third of the key by 0.8 stops): the darkest stages stay readable; the key itself is low
    static const bool once = [] {
        if (const char* e = std::getenv("GDL_SCENE_LIGHTING_MOOD_EXPOSURE"); e && *e)
            t[parse_mood(std::getenv("GDL_SCENE_LIGHTING_MOOD"))].ev_max_crypt = static_cast<float>(std::atof(e));
        return true;
    }();
    (void)once;
    return t[std::clamp(mood, 0, 1)];
}

// Renderer-side state: decided at construction.
struct State {
    int mood = kArcade;
    bool debug = false;          // measurement view
    bool props = false;          // the props take the light of their place (scene_prop_light.h; set by the renderer)
    bool forward_lights = true;  // unshadowed effect lights without ray tracing
    // [art-light2] gain 0.6 -> 0.8, reach 1.0 -> 1.3: without RT the living fog glows around torches, lava and spells while
    // the world beside them showed little of that light (Medium castle-a6 dungeon 42 against 52 arcade, its torch walls flat)
    float forward_gain = 0.8f;   // their gain on albedo x irradiance (the ray-traced tiers: 2.6, but shadowed and eased)
    float forward_reach = 1.3f;  // their range against the effect's own size (the ray-traced tiers: 2.5, but shadowed)
    bool log = false;
    int logged_realm = -2;
    float specular = 0.0f;       // specular lobe of the ray-traced lights: gain (0 = off)
    float specular_roughness = 0.0f;   // GDL_SCENE_RT_SPECULAR_ROUGHNESS: every surface at this roughness for the lobe (preview / test)
    float big_radius = 0.0f;     // objects above this radius are sky-sized (kKeepBit); 6 x the median object radius of the frame
    // [art-light2] the light-mapped world under traced / unshadowed effect light: share of the light map's hue the light takes,
    // share of the painted relief its N.L drops (relight_rt_hue / relight_rt_normal). Dev override GDL_SCENE_LIGHTING_MOOD_WORLD="hue,flat".
    // flat 0.8: at 0.6 town-g2's grass kept a faint wavy pattern, 0.9 was smoother still but took more of the light the relief
    // caught at grazing angles (town-g5 crop 38.5 / 33.7 / 30.9 at 0.6 / 0.8 / 0.9)
    float world_hue = 0.85f, world_flat = 0.8f;

    // median object radius of the frame -> big_radius (objects: anything with a float member `radius`)
    template <class Objects> void frame_objects(const Objects& objects) {
        big_radius = 0.0f;
        if (!shader_on()) return;
        radii_.clear();
        for (const auto& o : objects) if (o.radius > 0.0f && o.radius < 1e5f) radii_.push_back(o.radius);
        if (radii_.empty()) return;
        std::nth_element(radii_.begin(), radii_.begin() + radii_.size() / 2, radii_.end());
        big_radius = 6.0f * radii_[radii_.size() / 2];
    }
    std::vector<float> radii_;

    // explicit: RenderOptions::lighting_mood (-1 = GDL_SCENE_LIGHTING_MOOD); never in the exact arcade mode
    void configure(int explicit_mood, int explicit_specular, bool exact565) {
        // specular of the ray-traced lights: RenderOptions::rt_specular (-1 = GDL_SCENE_RT_SPECULAR: off | on | a gain)
        // on = gain 2: in this renderer's display-referred units a physically scaled lobe of a rough dielectric is lost against
        // the diffuse light; 2 makes smooth stone and metal read without bleaching rough surfaces (they stay a broad sheen)
        if (explicit_specular >= 0) specular = explicit_specular ? kSpecularGain : 0.0f;
        else if (const char* v = std::getenv("GDL_SCENE_RT_SPECULAR"); v && *v) {
            const std::string s(v);
            specular = (s == "on" || s == "1") ? kSpecularGain : (s == "off" || s == "0") ? 0.0f : std::clamp(static_cast<float>(std::atof(v)), 0.0f, 8.0f);
        }
        if (exact565) specular = 0.0f;
        if (const char* v = std::getenv("GDL_SCENE_RT_SPECULAR_ROUGHNESS"); v && *v) specular_roughness = std::clamp(static_cast<float>(std::atof(v)), 0.0f, 1.0f);
        mood = explicit_mood >= 0 ? std::min(explicit_mood, static_cast<int>(kEnhanced)) : parse_mood(std::getenv("GDL_SCENE_LIGHTING_MOOD"));
        if (exact565) mood = kArcade;
        const auto flag = [](const char* name, bool dflt) { const char* v = std::getenv(name); return v && *v ? std::atoi(v) != 0 : dflt; };
        debug = !exact565 && flag("GDL_SCENE_LIGHTING_MOOD_DEBUG", false);
        forward_lights = flag("GDL_SCENE_LIGHTING_MOOD_LIGHTS", true);
        if (const char* v = std::getenv("GDL_SCENE_LIGHTING_MOOD_LIGHTS"); v && std::strchr(v, ',')) {      // "gain,reach" (tuning)
            float g = 0.0f, r = 0.0f;
            if (std::sscanf(v, "%f,%f", &g, &r) == 2 && g > 0.0f && r > 0.0f) { forward_lights = true; forward_gain = g; forward_reach = r; }
        }
        log = flag("GDL_SCENE_LIGHTING_MOOD_LOG", false);
        if (const char* v = std::getenv("GDL_SCENE_LIGHTING_MOOD_WORLD"); v && *v) {
            float h = -1.0f, fl = -1.0f;
            std::sscanf(v, "%f,%f", &h, &fl);
            if (h >= 0.0f) world_hue = std::min(h, 1.0f);
            if (fl >= 0.0f) world_flat = std::min(fl, 1.0f);
        }
    }
    bool shader_on() const { return mood > kArcade || debug; }
    bool on() const { return mood > kArcade; }

    // the scene shader with the option's code (unchanged text when the option is off)
    std::string shader_source(std::string source) const {
        if (!shader_on()) return source;
        static const char* const anchor = "float4 colour_base(VsOut i, out float3 base) {";
        const size_t at = source.find(anchor);
        if (at == std::string::npos) { std::fprintf(stderr, "scene renderer: lighting mood not available (scene shader anchor moved)\n"); return source; }
        std::string code = kRelightHlsl;
        if (const char* f = std::getenv("GDL_SCENE_LIGHTING_MOOD_HLSL")) {      // dev switch: the option's shader text from a file (no rebuild per edit)
            if (FILE* in = std::fopen(f, "rb")) { code.clear(); char buf[4096]; size_t n; while ((n = std::fread(buf, 1, sizeof buf, in)) > 0) code.append(buf, n); std::fclose(in); }
        }
        // [art-light] the light-map fetch of colour_base (plain, or the sky option's far-backdrop read) -> relight_lm_tex
        static const char* const lm_plain = "float4 l = sample_tex(tex1, i.uv2, ddx(i.uv2), ddy(i.uv2), (flags & F_CLAMP_S1) != 0, (flags & F_CLAMP_T1) != 0);";
        static const char* const lm_far = "float4 l = sample_tex_far(tex1, i.uv2, ddx(i.uv2), ddy(i.uv2), (flags & F_CLAMP_S1) != 0, (flags & F_CLAMP_T1) != 0, i);";
        static const char* const lm_new = "float4 l = relight_lm_tex(tex1, i.uv2, ddx(i.uv2), ddy(i.uv2), (flags & F_CLAMP_S1) != 0, (flags & F_CLAMP_T1) != 0, i);";
        const size_t at_plain = source.find(lm_plain, at), at_far = source.find(lm_far, at);   // (`far` is a Windows macro)
        if (at_far != std::string::npos) { source.replace(at_far, std::strlen(lm_far), lm_new); code = "#define RELIGHT_LM_FAR 1\n" + code; }
        else if (at_plain != std::string::npos) source.replace(at_plain, std::strlen(lm_plain), lm_new);
        else std::fprintf(stderr, "scene renderer: smooth light-map read not available (scene shader anchor moved)\n");
        // [art-light2] G-buffer of the ray-traced lighting (PSRT): the light-mapped world's normal for the traced N.L and its
        // albedo in the hue of its light map (relight_rt_normal / relight_rt_hue; unchanged when the mood does not apply)
        // (the normal before the G-buffer line, so that the weathering's G-buffer normal starts from it as well)
        static const char* const gb_line = "    o.gb = float4(oct_encode(n), cls * 4.0 + min(i.nv.w, 3.99), RELIGHT_AMBIENT(i));";
        static const char* const al_line = "    o.al = float4(saturate(base * g_stain_mul + g_stain_add), 1.0 - rc.fog_s);\n";   // (text of scene_shaders.h PSRT since d507939f8)
        const size_t at_gb = source.find(gb_line, at), at_al = source.find(al_line, at);
        if (at_gb != std::string::npos && at_al != std::string::npos && at_al > at_gb) {
            source.insert(at_al + std::strlen(al_line), "    o.al.rgb *= relight_rt_hue(i);   // lighting mood (scene_relight.h)\n"
                                                        "    o.al.rgb = relight_matter(o.al.rgb, base) * relight_place_traced();\n"
                                                        "    if (place_mul != 0u) o.gb.z = cls * 4.0 + min(relight_direct(i), 3.99);\n");
            source.insert(at_gb, "    n = relight_rt_normal(n, i);     // lighting mood (scene_relight.h)\n");
        } else std::fprintf(stderr, "scene renderer: lighting mood G-buffer not available (scene shader anchor moved)\n");
        source.insert(at, code);
        return source;
    }

    Values values(int realm, unsigned level_id, bool rt = false) {
        const Values v = resolve(mood, realm, level_id, rt);
        if (log && static_cast<int>(level_id | (rt ? 0x10000u : 0u)) != logged_realm) {
            logged_realm = static_cast<int>(level_id | (rt ? 0x10000u : 0u));
            std::fprintf(stderr, "lighting mood %d realm %d level %X%s: fill %.3f pool %.3f -> s %.3f p %.3f floor %.3f; vertex shade x %.2f, unshaded %.2f, actor ambient %.2f guard %.2f rim %.2f, fog %.2f, traced light x %.2f reach x %.2f\n",
                         mood, realm, level_id, find_level(level_id) ? "" : " (not in the table)", v.fill, v.pool, v.s, v.p, v.floor, v.pre_scale, v.unshaded,
                         v.actor_ambient, v.actor_guard, v.actor_rim, v.fog, v.rt_emit, v.rt_reach);
        }
        return v;
    }

    // FrameCB tail (relight0..2) and the fog colour; gameplay frames only (menus and 2D screens keep the arcade light)
    // lc: relight_lc, whose w components carry the light-mapped world's hue share ([0]) and relief share ([1]) (art-light2)
    void fill_frame(float r0[4], float r1[4], float r2[4], float fogc[4], const Values& v, bool gameplay, float (*lc)[4] = nullptr) const {
        r0[0] = 1.0f; r0[1] = 1.0f; r0[2] = 0.0f; r0[3] = debug ? 1.0f : 0.0f;
        r1[0] = 1.0f; r1[1] = 1.0f; r1[2] = 1.0f; r1[3] = 0.0f;
        r2[0] = 1.0f; r2[1] = r2[2] = r2[3] = 0.0f;
        if (lc) lc[0][3] = lc[1][3] = lc[2][3] = 0.0f;
        if (!on() || !gameplay) return;
        if (lc) { lc[0][3] = world_hue; lc[1][3] = world_flat; lc[2][3] = v.darkness; }
        r2[0] = v.pre_scale;
        r0[0] = v.s; r0[1] = v.p; r0[2] = v.floor;
        r1[0] = v.unshaded; r1[1] = v.actor_ambient; r1[2] = v.actor_guard; r1[3] = v.actor_rim;
        for (int k = 0; k < 3; ++k) fogc[k] *= v.fog;
    }

    // Unshadowed effect lights for the pixel shader (frames without ray tracing): the gathered list of the ray-traced tiers
    // (gather_dynamic_lights with a budget of kForwardLights), ranges and colours treated as rt_lighting.h does.
    template <class Params> void fill_lights(float lp[][4], float lc[][4], float r2[4], const Params& p, float gain_scale = 1.0f) const {
        const float reach = forward_reach;
        unsigned m = 0;
        for (unsigned i = 0; i < p.light_count && m < static_cast<unsigned>(kForwardLights); ++i) {
            const auto& l = p.lights[i];
            if (l.direction_kind[3] > 0.5f || !(l.color_intensity[3] > 0.0f) || !(l.position_range[3] > 0.0f)) continue;
            const float peak = std::max({l.color_intensity[0], l.color_intensity[1], l.color_intensity[2]});
            if (!(peak > 1e-4f)) continue;
            for (int k = 0; k < 3; ++k) { lp[m][k] = l.position_range[k]; lc[m][k] = l.color_intensity[k] / peak * l.color_intensity[3]; }
            const float warmth = std::clamp((l.color_intensity[0] - l.color_intensity[2]) / peak, 0.0f, 1.0f);
            lc[m][1] *= 1.0f - 0.06f * warmth;
            lc[m][2] *= 1.0f - 0.18f * warmth;
            lp[m][3] = l.position_range[3] * reach * (1.0f - 0.09f * lc[2][3]);
            ++m;
        }
        r2[1] = static_cast<float>(m);
        r2[2] = forward_gain * gain_scale * (1.0f + 0.30f * lc[2][3]);
        r2[3] = 1.1f;      // soft knee
    }

    // Auto exposure (scene_exposure.h ExposureMood) of the mood, set every frame: how far the eye may open in an unlit room and
    // close in a bright one, the key it steers to, and the toe. Arcade keeps the struct's defaults.
    // lightfix: the old dark limits (-0.7 .. +1.2 stops, key 0.10, toe 0.45) opened an unlit room by up to 1.2 stops, undoing the
    // mood, and their toe crushed what was left to black. The darkness now comes from the mood curve and its floor; the exposure
    // only trims (a bright pool darkens the room a little, an unlit room opens a little), so dark stays visibly dark.
    template <class X> void exposure(X& x, bool rt, const Values* v = nullptr) const {
        (void)rt;
        if (mood >= kEnhanced) { x.ev_min = -0.42f; x.ev_max = 0.20f; x.key = 0.090f; x.strength = 0.5f; x.toe = 0.18f; x.bloom = 0.66f; }
        if (mood > kArcade && v) {
            // [art-light] how far the eye opens follows the art direction: a daylight level may open by the mood's limit, a crypt
            // hardly at all (the whole-game pass found the moody exposure lifting dark levels above arcade: mount-b5 44 -> 76,
            // battle-h3 37 -> 58, castle-a6 62 -> 65 mean, undoing the mood); the level table can set its own limit
            const ExposureArt& e = exposure_art(mood);
            x.ev_max = lerp(x.ev_max, e.ev_max_crypt, std::clamp(v->darkness, 0.0f, 1.0f));
            if (v->ev_max >= 0.0f) x.ev_max = v->ev_max;
            x.ev_max = std::max(x.ev_max, x.ev_min);
        }
    }

    // Ray-traced lighting: the mood's curve for the bounce, the lifted shadow / occlusion caps, the specular gain
    // (gdl::rt::Params::Relight). Arcade leaves the struct at its defaults, which are the constants the renderer always used.
    template <class R> void fill_rt(R& r, const Values& v, bool gameplay) const {
        r.specular = specular; r.specular_roughness = specular_roughness;
        if (!on() || !gameplay) return;
        r.on = true; r.props = props;
        r.curve[0] = v.s; r.curve[1] = v.p; r.curve[2] = v.floor;
        r.unshaded = v.unshaded; r.actor_ambient = v.actor_ambient; r.pre_scale = v.pre_scale;
        // lightfix: 0.92 / 0.75 / 0.85 / 0.90 took a shadowed or occluded piece of world down to a twelfth of its already
        // compressed baked light (black walls under ray tracing); the lower caps keep the mood's floor visible
        r.shadow_world = 0.78f;
        r.shadow_far = 0.62f;
        r.ao_world = 0.60f;
        r.ao_actor = 0.82f;
        r.self_floor = 0.38f;
        r.bounce_world = 0.92f;
        r.bounce_gain = 0.26f;
        r.bounce_lo = 0.56f;
        r.emit_scale = v.rt_emit; r.reach_scale = v.rt_reach; r.knee_scale = v.rt_knee;   // lightfix: tighter, brighter pools of traced light
        r.world_floor = 0.46f;                     // lightfix: traced shadows / occlusion keep nearly half the compressed baked light
        r.emit_toe = lerp(kEmitToe[0], kEmitToe[1], v.darkness);   // [dark-world] the traced light's grey tail (rt_shaders.hlsl PSComposite)
        // development: "shadow_world,shadow_far,ao_world,ao_actor,self_floor,bounce_world,bounce_gain,bounce_lo,world_floor,emit_toe"
        static const char* const caps = std::getenv("GDL_SCENE_LIGHTING_MOOD_RTCAPS");
        if (caps && *caps) {
            float c[10] = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
            std::sscanf(caps, "%f,%f,%f,%f,%f,%f,%f,%f,%f,%f", c, c + 1, c + 2, c + 3, c + 4, c + 5, c + 6, c + 7, c + 8, c + 9);
            float* dst[10] = {&r.shadow_world, &r.shadow_far, &r.ao_world, &r.ao_actor, &r.self_floor, &r.bounce_world, &r.bounce_gain,
                              &r.bounce_lo, &r.world_floor, &r.emit_toe};
            for (int k = 0; k < 10; ++k) if (c[k] >= 0) *dst[k] = c[k];
        }
    }
};

} // namespace gdl::scene_render::relight
