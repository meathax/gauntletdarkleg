#pragma once
// Surface weathering (option surface_weathering, GDL_SCENE_WEATHERING = off | low | high; docs/NEXTGEN_OPTIONS_weathering.md).
//
// A shader-only layer on the PBR material path of the static, light-mapped world: macro variation that breaks tile repetition,
// dirt in the crevices of the texture, damp darkening with a lower roughness, shallow puddles on flat floors, moss, and per realm
// dust / sand drift or frost instead of damp. No texture pack: every pattern is a function of the surface position and of the
// texture the game already draws there, so it cannot swim under camera motion, and every octave is faded out before it gets
// smaller than two pixels (no shimmer). It changes what the material outputs only: albedo, roughness and the share of the flat
// geometric normal; PSRT writes the same three into the G-buffer, so the ray-traced composite and its lights see the wet stone.
//
// Never touched: characters, enemies, pickups, props and every other object that is not the light-mapped world (mesh type 7,
// lighting class 1), the HUD and the 2D layer, liquids (water, lava, ice, goo, slime pools), emissive and luminous textures,
// see-through and cut-out surfaces, metal, scrolling and animated textures. draw_bits() below is that rule, per draw.
//
// Hooks (all marked "surface weathering" in the shared files):
//   scene_renderer.h    RenderOptions::surface_weathering
//   scene_renderer.cpp  FrameCB::weather, the level member, shader_source() in compile(), fill_frame() with the frame
//                       constants, draw_bits() where a batch's material is decided
//   scene_shaders.h     cbuffer Frame: weather[6]; shade_pixel: weathering_apply(); PSRT: weathering_gbuffer()
// With the option off none of the shader text exists (GDL_WEATHERING is not defined) and no draw carries the bits.

#include "scene_material.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace gdl::scene_render::weathering {

// DrawCB::rtpad[2] bits 9..10: what the surface is made of for the layer (0 = not weathered); bit 11: see kLowSpots
constexpr uint32_t kKindShift = 9;
enum Kind : uint32_t { kNone = 0, kStone = 1, kGround = 2, kTimber = 3 };
constexpr uint32_t kLowSpots = 4u << kKindShift;      // bit 11: the piece has one dominant floor, so floor below it is a low spot

// 0 off, 1 low, 2 high. explicit_level >= 0 wins (RenderOptions::surface_weathering), else the environment text.
inline int level_from(int explicit_level, const char* text) {
    if (explicit_level >= 0) return explicit_level > 2 ? 2 : explicit_level;
    if (!text || !*text) return 0;
    if (!std::strcmp(text, "low") || !std::strcmp(text, "1")) return 1;
    if (!std::strcmp(text, "high") || !std::strcmp(text, "2") || !std::strcmp(text, "on")) return 2;
    return 0;
}

// ---- per-realm look. Amounts are 0..1; a realm is either damp (damp, puddle, moss) or dry (dust) or frozen (frost).
struct Look {
    float damp, puddle, moss, dust, frost, dirt, macro;
    float dirt_rgb[3];      // what gathers in the crevices
    float dust_rgb[3];      // sand, golden dust, ash
    float moss_rgb[3];
    float lm_lo, lm_hi;     // baked light (light-map luminance) below lm_lo counts as a fully enclosed corner, above lm_hi as open
};

inline Look look_for(int realm, int level) {
    //                 damp  puddle moss  dust  frost dirt  macro  dirt colour           dust colour           moss colour           lm
    static const Look kDefault{0.30f, 0.20f, 0.20f, 0.00f, 0.00f, 0.50f, 0.80f, {0.40f, 0.33f, 0.25f}, {0.62f, 0.56f, 0.46f}, {0.26f, 0.33f, 0.13f}, 0.10f, 0.50f};
    Look k = kDefault;
    switch (realm) {
        case 1:  k = {0.62f, 0.50f, 0.34f, 0.00f, 0.00f, 0.80f, 0.85f, {0.36f, 0.31f, 0.25f}, {0.60f, 0.55f, 0.46f}, {0.24f, 0.32f, 0.13f}, 0.10f, 0.50f}; break;   // castle: damp dungeon stone
        case 2:  k = {0.42f, 0.28f, 0.42f, 0.10f, 0.00f, 0.60f, 0.90f, {0.34f, 0.31f, 0.27f}, {0.58f, 0.55f, 0.50f}, {0.30f, 0.34f, 0.15f}, 0.10f, 0.50f}; break;   // mountain: cold rock, lichen
        case 3:  k = {0.00f, 0.00f, 0.00f, 0.60f, 0.00f, 0.45f, 0.85f, {0.52f, 0.41f, 0.27f}, {0.86f, 0.70f, 0.46f}, {0.30f, 0.32f, 0.14f}, 0.10f, 0.50f}; break;   // desert: sand drift, no damp
        case 4:  k = {0.80f, 0.62f, 0.80f, 0.00f, 0.00f, 0.60f, 0.90f, {0.30f, 0.27f, 0.19f}, {0.50f, 0.48f, 0.38f}, {0.21f, 0.33f, 0.11f}, 0.10f, 0.50f}; break;   // forest: swamp, wet and mossy
        case 5:  k = {0.08f, 0.00f, 0.08f, 0.42f, 0.00f, 0.55f, 0.80f, {0.46f, 0.36f, 0.22f}, {0.80f, 0.64f, 0.36f}, {0.30f, 0.33f, 0.14f}, 0.10f, 0.50f}; break;   // temple: golden dust
        case 6:  k = {0.00f, 0.00f, 0.00f, 0.45f, 0.00f, 0.85f, 0.85f, {0.20f, 0.17f, 0.16f}, {0.30f, 0.27f, 0.26f}, {0.24f, 0.26f, 0.14f}, 0.10f, 0.50f}; break;   // underworld: ash and soot
        case 7:  k = {0.60f, 0.55f, 0.38f, 0.00f, 0.00f, 0.72f, 0.85f, {0.34f, 0.30f, 0.25f}, {0.56f, 0.52f, 0.45f}, {0.23f, 0.31f, 0.13f}, 0.10f, 0.50f}; break;   // town: wet cobbles at dusk
        case 8:  k = {0.50f, 0.46f, 0.10f, 0.22f, 0.00f, 0.90f, 0.90f, {0.30f, 0.25f, 0.19f}, {0.36f, 0.33f, 0.30f}, {0.26f, 0.29f, 0.13f}, 0.10f, 0.50f}; break;   // battlefield: mud and ash
        case 9:  k = {0.10f, 0.00f, 0.00f, 0.00f, 0.80f, 0.30f, 0.70f, {0.40f, 0.42f, 0.46f}, {0.80f, 0.86f, 0.92f}, {0.26f, 0.32f, 0.16f}, 0.10f, 0.50f}; break;   // ice: frost, nothing liquid
        case 10: k = {0.34f, 0.26f, 0.28f, 0.00f, 0.00f, 0.50f, 0.85f, {0.32f, 0.27f, 0.34f}, {0.56f, 0.52f, 0.60f}, {0.22f, 0.30f, 0.20f}, 0.10f, 0.50f}; break;   // dream: a little of everything, violet dirt
        case 11: k = {0.20f, 0.15f, 0.14f, 0.10f, 0.00f, 0.50f, 0.80f, {0.36f, 0.31f, 0.25f}, {0.62f, 0.58f, 0.50f}, {0.27f, 0.32f, 0.14f}, 0.10f, 0.50f}; break;   // sky decks: wind-dried timber
        case 12: k = {0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.25f, 0.50f, {0.34f, 0.31f, 0.30f}, {0.58f, 0.56f, 0.54f}, {0.25f, 0.31f, 0.15f}, 0.10f, 0.50f}; break;   // secret levels (offices, space): macro variation and a little dirt only
        default: break;
    }
    (void)level;      // per-level exceptions go here (none needed so far: the baked light already separates courtyard from cellar)
    return k;
}

// One batch of the frame, as scene_renderer.cpp knows it when the material is decided.
struct DrawInfo {
    int mesh_type = -1;                 // 7 = the light-mapped world
    uint32_t rtclass = 0;               // 1 = light-mapped
    MaterialClass cls = MaterialClass::kUnknown;
    TextureFinish finish = TextureFinish::Painted;
    uint32_t pack_profile = 0;          // tools/materials/profiles.py id of the authored pack entry, 0 = none
    bool texture_opaque = false;        // every texel has alpha 255
    bool zwrite = false;
    bool plain = false;                 // an ordinary world draw: no screen / particle / glow / water / soft flags, no backdrop
    bool moving_texture = false;        // scrolling or animated texture
    bool liquid = false;                // water, lava, ice, goo, slime pool (whatever option draws it)
    bool luminous = false;              // luminous texture name, effect art, emissive material, glow card
    const float* world = nullptr;       // the node's world matrix (3 x 3, then the translation)
    uint64_t node_key = 0;              // identity of the node within the level
    const gdl::scene::Mesh* mesh = nullptr;      // its geometry (the interim floor reference is measured from it)
};

inline uint32_t draw_bits(const DrawInfo& d) {
    if (d.mesh_type != 7 || d.rtclass != 1u || !d.zwrite || !d.texture_opaque || !d.plain) return 0;
    if (d.moving_texture || d.liquid || d.luminous) return 0;
    switch (d.cls) {      // the world is drawn with blend 1 / 5, so the colour rule calls much of it "transparent": the opaque texture decides
        case MaterialClass::kLightmappedWorld: case MaterialClass::kLitSurface: case MaterialClass::kPrelitSurface:
        case MaterialClass::kTransparentSurface: break;
        default: return 0;      // emissive, smoke, metal, water, glass
    }
    Kind kind = kStone;
    if (d.pack_profile) {      // the authored pack knows the material
        switch (d.pack_profile) {
            case 1: case 2: case 3: case 22: case 23: kind = kStone; break;      // stone, brick, tile, generic, marble
            case 4: case 5: kind = kTimber; break;                               // wood, bark
            case 6: case 7: kind = kGround; break;                               // foliage, soil
            default: return 0;      // snow, ice, metal, gold, leather, cloth, skin, water, glass, lava, fire, gem, rune
        }
    } else {
        switch (d.finish) {
            case TextureFinish::Painted: case TextureFinish::Stone: kind = kStone; break;
            case TextureFinish::Foliage: kind = kGround; break;
            case TextureFinish::Timber: kind = kTimber; break;
            default: return 0;      // metal, fabric, skin, liquid, vapour
        }
    }
    return static_cast<uint32_t>(kind) << kKindShift;
}

// GDL_SCENE_WEATHERING_LOG=1: one line on stderr per texture, the first time a batch with it is judged
inline bool logging() { static const bool on = std::getenv("GDL_SCENE_WEATHERING_LOG") != nullptr; return on; }
inline void log_draw(uint32_t tid, const char* name, const DrawInfo& d, uint32_t rtpad2) {
    static std::unordered_set<uint32_t> seen;
    if (!seen.insert(tid).second) return;
    bool moved = false;      // a node transform (measured: every piece of every level has one, a plain translation)
    if (d.world) for (int k = 0; k < 12; ++k) moved = moved || d.world[k] != ((k == 0 || k == 4 || k == 8) ? 1.0f : 0.0f);
    std::fprintf(stderr, "weathering: tex %08X %-22s type %d rtclass %u cls %u finish %d profile %u opaque %d zwrite %d plain %d moving %d liquid %d luminous %d transform %d -> kind %u\n",
                 tid, name ? name : "?", d.mesh_type, d.rtclass, static_cast<unsigned>(d.cls), static_cast<int>(d.finish), d.pack_profile, d.texture_opaque ? 1 : 0,
                 d.zwrite ? 1 : 0, d.plain ? 1 : 0, d.moving_texture ? 1 : 0, d.liquid ? 1 : 0, d.luminous ? 1 : 0, moved ? 1 : 0, (rtpad2 >> kKindShift) & 3u);
    if (d.world && moved && d.mesh_type == 7 && std::getenv("GDL_SCENE_WEATHERING_LOG")[0] == '2')
        std::fprintf(stderr, "weathering:   node matrix %.3f %.3f %.3f | %.3f %.3f %.3f | %.3f %.3f %.3f | t %.2f %.2f %.2f\n", d.world[0], d.world[1], d.world[2], d.world[3],
                     d.world[4], d.world[5], d.world[6], d.world[7], d.world[8], d.world[9], d.world[10], d.world[11]);
}

// ---- interim floor reference (wave 1). The level floor map of agent "dressing" will give the floor height and the wall distance
// at every point; until then each piece of the level supplies one number, in its own coordinates: the height its walls rise
// from. That is the lowest broad level surface of the piece when its walls stand on it; when the level surface is at the top of
// the walls instead (a wall with a walkway or battlements on it, a platform with skirts) it is the bottom of the walls. Walls get
// their damp foot just above it, floor below it is a low spot. kNoFloor: nothing to go by (a slope, a lone ledge), and the piece
// gets neither. One number per piece is crude, but it fails by leaving a foot out, not by drawing a tide line across a wall.
constexpr float kNoFloor = -1.0e9f;
inline float piece_floor(const gdl::scene::Mesh& m, bool* dominant = nullptr) {
    if (dominant) *dominant = false;
    const size_t nv = m.pos.size() / 3;
    std::vector<std::pair<float, float>> level, wall_low, wall_high;      // (height, area)
    double level_area = 0.0, wall_area = 0.0;
    for (const auto& t : m.tris) {
        if (t.i0 >= nv || t.i1 >= nv || t.i2 >= nv) continue;
        const float* a = &m.pos[t.i0 * 3]; const float* b = &m.pos[t.i1 * 3]; const float* c = &m.pos[t.i2 * 3];
        const float e1[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, e2[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
        const float n[3] = {e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0]};
        const float twice = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        if (twice < 1e-6f) continue;
        const float area = 0.5f * twice, steep = std::fabs(n[1]) / twice;
        if (steep > 0.95f) {             // within 18 degrees of level, either side
            level.emplace_back((a[1] + b[1] + c[1]) * (1.0f / 3.0f), area); level_area += area;
        } else if (steep < 0.5f) {       // a wall
            wall_low.emplace_back(std::min(a[1], std::min(b[1], c[1])), area);
            wall_high.emplace_back(std::max(a[1], std::max(b[1], c[1])), area); wall_area += area;
        }
    }
    // the lowest 0.3-unit slab of height that holds a quarter of the piece's level area (ledges lie above it, a small pit below
    // it holds too little)
    float slab = kNoFloor;
    if (level_area >= 6.0) {
        std::sort(level.begin(), level.end());
        size_t j = 0;
        double in_slab = 0.0, moment = 0.0;
        for (size_t i = 0; i < level.size() && slab == kNoFloor; ++i) {
            while (j < level.size() && level[j].first - level[i].first <= 0.3f) { in_slab += level[j].second; moment += static_cast<double>(level[j].first) * level[j].second; ++j; }
            if (in_slab >= 0.25 * level_area) {
                slab = static_cast<float>(moment / in_slab);
                // one floor with little below it: what lies lower is a pit or a sunken corner, not a second terrace or a slope
                double below = 0.0;
                for (size_t k = 0; k < i; ++k) below += level[k].second;
                if (dominant) *dominant = in_slab >= 0.55 * level_area && below <= 0.20 * level_area;
            }
            in_slab -= level[i].second; moment -= static_cast<double>(level[i].first) * level[i].second;
        }
    }
    if (wall_area < 4.0) return slab;
    const auto quantile = [](std::vector<std::pair<float, float>>& v, double total, double q) {
        std::sort(v.begin(), v.end());
        double sum = 0.0;
        for (const auto& e : v) { sum += e.second; if (sum >= q * total) return e.first; }
        return v.back().first;
    };
    const float bottom = quantile(wall_low, wall_area, 0.05), top = quantile(wall_high, wall_area, 0.95);
    if (slab != kNoFloor && slab <= bottom + 0.4f * (top - bottom)) return slab;      // the walls stand on the level surface
    if (dominant) *dominant = false;
    return top - bottom > 0.6f ? bottom : slab;
}
// The level is a set of translated pieces: every world node has its own origin and none is rotated (measured on all realms), so
// the pattern lives in world space. A piece that slides later (a door, a lift, a wall that sinks) must carry its pattern with it:
// State remembers where each node was first seen and gives the shader the offset since then (DrawCB::particle.xyz, which a
// weathered world draw does not use for anything else; particle.w is the piece's floor reference in that first position).
// A piece whose orientation changes is left alone from then on.
struct State {
    struct Rest { float m[12]; bool turned; };
    std::unordered_map<uint64_t, Rest> rest;
    std::unordered_map<uint64_t, std::pair<float, bool>> floors;      // piece_floor() per mesh (model base, LOD record)
    uint32_t level_id = ~0u;
    uint32_t marked = 0, slid = 0, footed = 0;       // this frame: batches weathered; whose node has moved; with a floor reference
    void begin_frame(uint32_t id) {
        if (id != level_id) { rest.clear(); floors.clear(); level_id = id; }
        if (logging() && marked) std::fprintf(stderr, "weathering: frame had %u batches, %u slid, %u with a floor reference\n", marked, slid, footed);
        marked = slid = footed = 0;
    }
    bool anchor(uint64_t key, const float* world, float offset[3], float& rest_y) {
        const auto [it, added] = rest.try_emplace(key);
        Rest& r = it->second;
        if (added) { std::memcpy(r.m, world, sizeof r.m); r.turned = false; }
        for (int k = 0; k < 9 && !r.turned; ++k) r.turned = std::fabs(world[k] - r.m[k]) > 1e-4f;
        if (r.turned) return false;
        for (int k = 0; k < 3; ++k) offset[k] = world[9 + k] - r.m[9 + k];
        rest_y = r.m[10];
        return true;
    }
    std::pair<float, bool> floor_of(const gdl::scene::Mesh& m) {
        const uint64_t key = (static_cast<uint64_t>(m.model_base) << 32) ^ m.lodrec;
        const auto it = floors.find(key);
        if (it != floors.end()) return it->second;
        bool dominant = false;
        const float y = piece_floor(m, &dominant);
        return floors.emplace(key, std::make_pair(y, dominant)).first->second;
    }
};

// One batch: the kind bits into rtpad2, the slide of its node into particle[0..2] and its floor reference (world height, first
// position) into particle[3]. Returns the bits it set (0 = left alone).
inline uint32_t mark_draw(State& state, const DrawInfo& d, uint32_t& rtpad2, float particle[4]) {
    const uint32_t bits = draw_bits(d);
    if (!bits || !d.world) return 0;
    float offset[3], rest_y = 0.0f;
    if (!state.anchor(d.node_key, d.world, offset, rest_y)) return 0;
    const std::pair<float, bool> ref = d.mesh ? state.floor_of(*d.mesh) : std::make_pair(kNoFloor, false);
    const float floor_y = ref.first;
    rtpad2 |= bits | (ref.second ? kLowSpots : 0u);
    particle[0] = offset[0]; particle[1] = offset[1]; particle[2] = offset[2];
    particle[3] = floor_y == kNoFloor ? kNoFloor : floor_y + rest_y;
    ++state.marked;
    if (offset[0] != 0.0f || offset[1] != 0.0f || offset[2] != 0.0f) ++state.slid;
    if (floor_y != kNoFloor) ++state.footed;
    return bits;
}
// Frame constants (FrameCB::weather, cbuffer Frame weather[6]).
//   [0] level, damp, puddle, moss      [1] dust, frost, dirt, macro variation
//   [2] dirt rgb, baked-light low      [3] dust rgb, baked-light high
//   [4] moss rgb, debug view           [5] level floor map of agent "dressing" (wave 2): origin x, origin z, 1 / size x, 1 / size z; 0 = none
inline void fill_frame(float w[6][4], int level, int realm, int level_index) {
    const Look k = look_for(realm, level_index);
    w[0][0] = static_cast<float>(level); w[0][1] = k.damp; w[0][2] = k.puddle; w[0][3] = k.moss;
    w[1][0] = k.dust; w[1][1] = k.frost; w[1][2] = k.dirt; w[1][3] = k.macro;
    for (int c = 0; c < 3; ++c) { w[2][c] = k.dirt_rgb[c]; w[3][c] = k.dust_rgb[c]; w[4][c] = k.moss_rgb[c]; }
    w[2][3] = k.lm_lo; w[3][3] = k.lm_hi;
    static const float debug = [] { const char* e = std::getenv("GDL_SCENE_WEATHERING_DEBUG"); return e ? static_cast<float>(std::atoi(e)) : 0.0f; }();
    w[4][3] = debug;      // 1 masks (red damp, green moss / dust / frost, blue puddle), 2 crevice, 3 baked light, 4 kind
    w[5][0] = w[5][1] = w[5][2] = w[5][3] = 0.0f;
    // test switches: GDL_SCENE_WEATHERING_REALM forces the table row, GDL_SCENE_WEATHERING_ONLY = macro|dirt|damp|puddle|moss|dust|frost keeps one term
    if (const char* only = std::getenv("GDL_SCENE_WEATHERING_ONLY"); only && *only) {
        const auto keep = [&](const char* name, float& v) { if (std::strcmp(only, name) != 0) v = 0.0f; };
        keep("damp", w[0][1]); keep("puddle", w[0][2]); keep("moss", w[0][3]);
        keep("dust", w[1][0]); keep("frost", w[1][1]); keep("dirt", w[1][2]); keep("macro", w[1][3]);
        if (!std::strcmp(only, "puddle")) w[0][1] = k.damp;      // a puddle needs its damp margin
    }
}
inline int realm_override(int realm) {
    static const int forced = [] { const char* e = std::getenv("GDL_SCENE_WEATHERING_REALM"); return e && *e ? std::atoi(e) : -1; }();
    return forced >= 0 ? forced : realm;
}

inline const char* const kHlsl = R"HLSL(
// ---- surface weathering (scene_weathering.h). Results for PSRT (the G-buffer of the ray-traced composite):
static float3 g_wx_ratio = float3(1.0, 1.0, 1.0);     // albedo after / before
static float g_wx_rough = -1.0;                       // roughness after (< 0: this pixel is not weathered)
static float g_wx_flat = 0.0;                         // share of the flat geometric normal (water fills the relief)
static float3 g_wx_ng = float3(0.0, 0.0, -1.0);       // geometric normal, view space, facing the viewer

float wx_luma(float3 c) { return dot(c, float3(0.2126, 0.7152, 0.0722)); }
// three independent values per lattice point from one integer hash (exact on every GPU: no sin, no precision games). The
// products of the three coordinates are shared by the eight corners: eleven integer multiplies for a whole noise value.
float3 wx_mix(uint h) {
    h = (h ^ (h >> 13)) * 0x5BD1E995u;
    return float3(h >> 22, (h >> 12) & 1023u, (h >> 2) & 1023u) * (1.0 / 1023.0);
}
float3 wx_noise(float3 p) {
    const float3 f0 = floor(p);
    const int3 q = (int3)f0;
    float3 f = p - f0;
    f = f * f * (3.0 - 2.0 * f);
    const uint x0 = (uint)q.x * 0x8DA6B343u, x1 = x0 + 0x8DA6B343u;
    const uint y0 = (uint)q.y * 0xD8163841u, y1 = y0 + 0xD8163841u;
    const uint z0 = (uint)q.z * 0xCB1AB31Fu, z1 = z0 + 0xCB1AB31Fu;
    const float3 a = lerp(wx_mix(x0 ^ y0 ^ z0), wx_mix(x1 ^ y0 ^ z0), f.x);
    const float3 b = lerp(wx_mix(x0 ^ y1 ^ z0), wx_mix(x1 ^ y1 ^ z0), f.x);
    const float3 c = lerp(wx_mix(x0 ^ y0 ^ z1), wx_mix(x1 ^ y0 ^ z1), f.x);
    const float3 d = lerp(wx_mix(x0 ^ y1 ^ z1), wx_mix(x1 ^ y1 ^ z1), f.x);
    return lerp(lerp(a, b, f.y), lerp(c, d, f.y), f.z);
}
// the same in two dimensions (four corners): the coarse octave and the streak patterns (water down a wall, sand along the
// wind) need no more
float3 wx_noise2(float2 p) {
    const float2 f0 = floor(p);
    const int2 q = (int2)f0;
    float2 f = p - f0;
    f = f * f * (3.0 - 2.0 * f);
    const uint x0 = (uint)q.x * 0x8DA6B343u, x1 = x0 + 0x8DA6B343u;
    const uint y0 = (uint)q.y * 0xD8163841u, y1 = y0 + 0xD8163841u;
    return lerp(lerp(wx_mix(x0 ^ y0), wx_mix(x1 ^ y0), f.x), lerp(wx_mix(x0 ^ y1), wx_mix(x1 ^ y1), f.x), f.y);
}
float3 wx_tex_level(Texture2D t, float2 uv, float lod, bool cs, bool ct) {
    if (cs && ct) return t.SampleLevel(s_cc, uv, lod).rgb;
    if (cs) return t.SampleLevel(s_cw, uv, lod).rgb;
    if (ct) return t.SampleLevel(s_wc, uv, lod).rgb;
    return t.SampleLevel(s_ww, uv, lod).rgb;
}
// 1 while a pattern of this wavelength is well resolved, 0 before it reaches two pixels: it is replaced by its mean
float wx_fade(float footprint, float wavelength) { return 1.0 - smoothstep(0.20, 0.50, footprint / wavelength); }
float3 wx_rain_drop(float2 p, float footprint);   // scene_shaders_water_post.inl

// Where the pixel sits in the level: x = height above the floor it stands on or rises from (world units; negative = below it),
// y = distance to the nearest wall along the floor (negative = not known), z = 1 when floor below that height is a low spot
// (a pit, a sunken corner) and not just another terrace, w = 1 when x is known.
// Wave 1: no level floor map exists. x comes from one number per piece of the level (particle.w, scene_weathering.h
// piece_floor), y is not known and the caller uses the baked light instead.
// Wave 2 (floor map of agent "dressing"): sample the map here at P.xz through weather[5] (floor height -> x, wall distance -> y)
// and return w = 1; this function is the only thing that changes.
float4 wx_level_info(float3 P) {
    if (particle.w < -1.0e8) return float4(0.0, -1.0, 0.0, 0.0);
    return float4(P.y - particle.w, -1.0, (rtpad2 >> 11u) & 1u, 1.0);
}

float3 weathering_apply(VsOut i, float3 c, float3 base, inout float3 nrm, inout float roughness) {
    const uint kind = (rtpad2 >> 9u) & 3u;
    [branch] if (kind == 0u || (flags & (F_SCREEN | F_EXACT | F_PARTICLE | F_HOST_GLOW | F_WATER))) return c;
    const float3 vp = i.vp.xyz;
    const float3 wp = float3(world_x.w + dot(world_x.xyz, vp), world_y.w + dot(world_y.xyz, vp), world_z.w + dot(world_z.xyz, vp));
    // The pattern lives in world space; a piece of the level that has slid since it was first seen (a door, a lift) carries it
    // along: particle.xyz of a weathered draw is that slide (scene_weathering.h State), 0 for everything that stands still.
    const float3 P = wp - particle.xyz;
    const float fw = max(length(g_rt_cache.vp_dx), length(g_rt_cache.vp_dy));     // world units per pixel (reuses shade_pixel derivatives)
    const float3 ng = g_rt_cache.ng;
    const float up = dot(world_y.xyz, ng);                      // 1 floor, 0 wall, -1 ceiling
    const float floor_k = smoothstep(0.78, 0.94, up);
    // level enough to hold water, and not the back of something round (a log, a boulder: scene/mesh_round.h gives those normals)
    float bend = 0.0;
    [flatten] if (dot(i.nv.xyz, i.nv.xyz) > 0.01) { const float3 nb = normalize(i.nv.xyz); bend = max(length(ddx(nb)), length(ddy(nb))) / max(fw, 1e-5); }     // 1 / radius
    const float flat_k = smoothstep(0.980, 0.996, up) * (1.0 - smoothstep(0.02, 0.09, bend));
    const float4 lv = wx_level_info(P);

    // ---- what the texture says: a crevice is a texel darker than its surroundings (the same band-pass the derived relief uses)
    const float lum = wx_luma(base);
    float cav = 0.0, hgt = 0.5, smooth_k = 1.0;      // smooth_k: the texel's surroundings / the texel (luminance)
    const float2 uv = PARA_UV((flags & F_AFFINE) ? i.uvn : i.uv);
    const float2 gx = ddx(PARA_GRAD(uv)), gy = ddy(PARA_GRAD(uv));
    if (flags & F_TEX0) {
        const bool cs = (flags & F_CLAMP_S0) != 0, ct = (flags & F_CLAMP_T0) != 0;
        uint tw, th, tl;
        tex0.GetDimensions(0, tw, th, tl);
        const float2 size = max(float2(tw, th), float2(1.0, 1.0));
        const float texels = max(length(gx * size), length(gy * size));      // texels per pixel
        const float resolve = 1.0 - smoothstep(0.8, 2.5, texels);            // joints under a pixel carry no signal
        float around;
        [branch] if (tl > 1u) {
            // one tap two and a half mip levels up: the mean of the five or six texels around (the game always has the mips)
            around = wx_luma(wx_tex_level(tex0, uv, log2(max(texels, 1.0)) + 2.5, cs, ct));
        } else {
            // no mip chain (an offline render without --mips): two taps across the texel, footprint of the pixel without anisotropy
            const float2 r = 2.5 / size;
            const float2 ix = float2(texels / size.x, 0.0), iy = float2(0.0, texels / size.y);
            around = 0.5 * (wx_luma(sample_tex(tex0, uv + r, ix, iy, cs, ct).rgb) + wx_luma(sample_tex(tex0, uv - r, ix, iy, cs, ct).rgb));
        }
        const float rel = (lum - around) / max(around, 0.08);
        cav = saturate(-rel * 2.6 - 0.06) * resolve;
        hgt = lerp(0.5, saturate(0.5 + rel * 1.6), resolve);
        smooth_k = clamp(around / max(lum, 0.04), 0.6, 1.6);
    }
    // ---- baked light of the level: reuse the light map already sampled in colour_base
    float3 lm_rgb = g_lm_sampled ? g_lm_rgb : float3(1.0, 1.0, 1.0);
    if (!g_lm_sampled && (flags & F_TEX1) && !(flags & F_ALPHA_MASK1)) {
        const float l2 = max(length(ddx(i.uv2)), length(ddy(i.uv2)));
        lm_rgb = sample_tex(tex1, i.uv2, float2(l2, 0.0), float2(0.0, l2), (flags & F_CLAMP_S1) != 0, (flags & F_CLAMP_T1) != 0).rgb;
    }
    const float lm = wx_luma(lm_rgb);
    const float occ = 1.0 - smoothstep(weather[2].w, weather[3].w, lm);
    // ---- never on glowing texels (runes, lamps, stained glass painted into a wall texture)
    const float3 chroma = abs(base - lum);
    const float chroma_max = max(chroma.r, max(chroma.g, chroma.b));
    float guard = 1.0 - smoothstep(0.62, 0.90, lum) * smoothstep(0.12, 0.40, chroma_max);
    // pale, colourless surfaces (plaster, snow, white marble) show every stain: they take a third of the layer
    guard *= 1.0 - 0.65 * smoothstep(0.60, 0.85, lum) * (1.0 - smoothstep(0.05, 0.18, chroma_max));
#ifdef GDL_MATERIAL_MAPS
    if (g_rt_cache.maps && g_rt_cache.map_emis > 0.0)
        guard *= saturate(1.0 - g_rt_cache.map_emis * 3.0);
#endif
    // ---- three octaves of the pattern, each replaced by its mean before it aliases. The finer two are warped by the coarse one,
    // so a patch gets lobes and inlets instead of a round blob.
    const float f1 = wx_fade(fw, 9.5);
    const float3 n1 = f1 > 0.0 ? lerp(float3(0.5, 0.5, 0.5), wx_noise2(float2(P.x + 0.45 * P.y, P.z - 0.16 * P.y) * (1.0 / 9.5)), f1) : float3(0.5, 0.5, 0.5);
    const float3 Pw = P + (n1.zxy - 0.5) * 3.0;
    const float f2 = wx_fade(fw, 2.6);
    float3 n2 = float3(0.5, 0.5, 0.5);
    [branch] if (f2 > 0.0) {
        const float3 q2 = float3(dot(Pw, float3(0.36, 0.08, -0.12)), dot(Pw, float3(-0.10, 0.37, 0.07)), dot(Pw, float3(0.11, -0.05, 0.36))) + 17.3;
        n2 = lerp(float3(0.5, 0.5, 0.5), wx_noise(q2), f2);
    }
    float3 n3 = float3(0.5, 0.5, 0.5);
#if GDL_WEATHERING > 1
    const float f3 = wx_fade(fw, 0.66);
    [branch] if (f3 > 0.0) {
        const float3 q3 = float3(dot(Pw, float3(1.31, -0.52, 0.47)), dot(Pw, float3(0.61, 1.33, -0.28)), dot(Pw, float3(-0.34, 0.45, 1.38))) + 5.1;
        n3 = lerp(float3(0.5, 0.5, 0.5), wx_noise(q3), f3);
    }
#endif
    // ---- where in the level: the foot of a wall (the band above the floor it rises from, ragged at the top), a low spot of
    // the floor, the strip of floor along a wall (floor map only), and how enclosed the place is
    const float wallish = (1.0 - floor_k) * saturate(up + 1.0);
    const float foot = lv.w * wallish * (1.0 - smoothstep(0.10, 0.55 + 1.10 * n2.y, lv.x)) * smoothstep(-0.60, -0.20, lv.x);
    const float low = lv.w * lv.z * floor_k * smoothstep(0.12, 0.55, -lv.x);
    const float skirt = max(foot, lv.y >= 0.0 ? floor_k * (1.0 - smoothstep(0.15, 1.20 + 1.00 * n2.y, lv.y)) : 0.0);
    const float enclosed = max(occ, skirt);
    // Shelter only excludes live weather. The realm's ordinary damp, dirt, puddles
    // and frost remain even on a covered floor. Test the actual world position,
    // not the rest position used to keep material patterns fixed to moving pieces.
    float exposed = 0.0;
    [branch] if (dyn_wx2.w > 0.0) exposed = wx_surface_exposure(wp);
    const float4 rain = dyn_wx * exposed;
    const float snow = dyn_wx2.y * exposed;
    const float sand = dyn_wx2.z * exposed;
    const float damp_a = saturate(weather[0].y + rain.z), puddle_a = saturate(weather[0].z + rain.z * 0.72), moss_a = weather[0].w;
    const float dust_a = weather[1].x, frost_a = saturate(weather[1].y + snow * 0.25), dirt_a = weather[1].z, macro_a = weather[1].w;
    const float ground = kind == 2u ? 1.0 : 0.0, timber = kind == 3u ? 1.0 : 0.0;
    // Every patch field below has mean 0.5 and a deviation of about 0.10, so a threshold is a coverage: 0.66 = 5 percent of the
    // surface, 0.63 = 10, 0.58 = 20, 0.55 = 30. A realm amount moves the threshold; it does not scale the picture.

    // 1. macro variation: the same tile is never twice the same tone
    const float tone = (n1.x - 0.5) * 0.58 + (n2.x - 0.5) * 0.30 + (n3.x - 0.5) * 0.12;
    float3 alb = base * (1.0 + tone * macro_a * guard * 0.70);
    alb *= 1.0 + (n1.y - 0.5) * macro_a * guard * float3(0.10, 0.02, -0.10);                 // slow warm / cool drift
    float rough = roughness + tone * macro_a * guard * 0.10;

    // 2. dirt: in the crevices everywhere, in patches, and more where the level is enclosed
    float dirt = 0.0;
    if (dirt_a > 0.0) {
        const float dirt_field = saturate((n2.y * 0.85 + n3.y * 0.15 - 0.40) * 2.2 + enclosed * 0.32);
        dirt = dirt_a * guard * saturate(cav * (0.40 + 0.60 * dirt_field) + dirt_field * dirt_field * 0.25 + enclosed * 0.05);
        alb = lerp(alb, weather[2].rgb * (0.25 + 0.95 * wx_luma(alb)), dirt * 0.80);
        rough += dirt * 0.10;
    }

    // 3. damp: patches on floors and, weaker, on walls; more in enclosed corners and low spots; it creeps along the joints
    float wet = 0.0, runoff = 0.0;
    [branch] if (damp_a > 0.0) {
        const float wet_field = n1.x * 0.46 + n2.z * 0.38 + n3.z * 0.16 + cav * 0.05 + occ * 0.06 + skirt * 0.20 + low * 0.30;
        const float wet_at = 0.68 - 0.14 * damp_a;
        wet = guard * min(1.0, 0.40 + damp_a) * smoothstep(wet_at - 0.035, wet_at + 0.035, wet_field) * lerp(wallish * (0.30 + 0.70 * foot), 1.0, floor_k);
        // Rain soaks exposed stone between the deep patches. Fine relief still breaks up the film.
        wet = max(wet, guard * rain.z * (0.45 + 0.55 * n2.z + 0.30 * cav) * saturate(0.35 + 0.75 * up));
#if GDL_WEATHERING > 1
        // water runs down walls in streaks under whatever leaks above them; dynamic rain adds live downward rivulets
        const float streak_w = wx_fade(fw, 1.2) * (1.0 - floor_k) * saturate(up + 1.0);
        [branch] if (streak_w > 0.0) {
            const float streak = wx_noise2(float2(P.x * 0.83 + P.z * 0.61, P.y * 0.055) + 31.7).x;
            wet = max(wet, guard * damp_a * smoothstep(0.70, 0.82, streak + (n1.z - 0.5) * 0.3 + enclosed * 0.06) * 0.70 * streak_w);
            if (rain.y > 0.01) {
                // The channels follow the stone, while bright beads travel down them.
                const float across = (abs(dot(ng, world_x.xyz)) > abs(dot(ng, world_z.xyz))) ? P.z : P.x;
                const float channel = across * 3.6 + n2.x * 0.48 + n3.y * 0.22;
                const float3 stream = wx_noise2(float2(channel, P.y * 0.21) + 13.1);
                const float3 bead = wx_noise2(float2(channel, P.y * 1.15 + jit.z * 2.15) + 47.2);
                const float riv = smoothstep(0.63, 0.88, stream.x + 0.12 * cav + 0.08 * streak) *
                                  rain.y * wx_fade(fw, 0.31) * wallish * guard;
                runoff = riv * smoothstep(0.44, 0.84, bead.y) * (0.35 + 0.65 * bead.x);
                wet = max(wet, riv * (0.46 + 0.48 * bead.y));
            }
        }
#endif
    }
    // 4. puddles: level floor only; the water finds the joints first, so the stones stand out of it at the rim
    float pud = 0.0;
    [branch] if (puddle_a > 0.0 && flat_k > 0.0 && timber < 0.5) {
        const float field = n1.y * 0.50 + n2.x * 0.34 + n3.y * 0.16 + (0.5 - hgt) * 0.16 + enclosed * 0.03 + low * 0.40;
        const float at = 0.715 - 0.11 * puddle_a + 0.03 * ground - 0.125 * rain.z;
        const float aa = min(fw * 0.35, 0.08);
        pud = flat_k * guard * smoothstep(at - aa, at + 0.025 + aa, field);
        wet = max(wet, flat_k * guard * smoothstep(at - 0.09, at, field) * 0.90);      // the wet margin round it
    }
    if (wet > 0.0 || pud > 0.0) {
        // wet stone: darker, a little more colour (the water fills the pores), smoother (glossy enough to catch torchlight)
        const float3 wet_tint = lerp(float3(0.56, 0.58, 0.62), float3(0.72, 0.74, 0.70), max(ground, timber));
        alb = lerp(wx_luma(alb).xxx, alb, 1.0 + 0.22 * wet) * lerp(float3(1.0, 1.0, 1.0), wet_tint, wet);
        rough = lerp(rough, max(rough * 0.42, lerp(0.26, 0.52, max(ground, timber))), wet);
        // a film of murky water: what lies under it loses its fine contrast and takes the colour of the silt
        alb = lerp(alb * lerp(1.0, 0.80 * lerp(1.0, smooth_k, 0.55), pud), weather[2].rgb * 0.20, pud * 0.28);
    }
    // 5. moss: in the shade, in the joints first; never a carpet
    float moss = 0.0;
    [branch] if (moss_a > 0.0) {
        const float moss_field = n2.y * 0.44 + n1.z * 0.40 + n3.x * 0.16 + cav * 0.10 + wet * 0.05 + skirt * 0.10;
        const float moss_at = 0.70 - 0.16 * moss_a;
        moss = guard * (1.0 - pud) * min(1.0, 0.35 + moss_a) * lerp(1.0, 0.30, ground) * lerp(0.45, 1.0, enclosed) *
               smoothstep(moss_at - 0.03, moss_at + 0.04, moss_field) * lerp(wallish * (0.25 + 0.75 * foot), 1.0, floor_k);
        alb = lerp(alb, weather[4].rgb * (0.30 + 0.75 * wx_luma(alb)) * (0.80 + 0.40 * n3.y), moss * 0.78);
        rough = lerp(rough, 0.92, moss);
    }
    // 6. dust and sand: settles on what faces up, drifts in long streaks with the wind, fills the joints
    const float2 along = float2(dot(P.xz, float2(0.83, 0.56)), dot(P.xz, float2(-0.56, 0.83)));
    float dust = 0.0;
    [branch] if (dust_a > 0.0) {
        const float f_dust = wx_fade(fw, 1.4);
        float drift = 0.5;
        if (f_dust > 0.0) {
            drift = lerp(0.5, wx_noise2(float2(along.x * 0.10, along.y * 0.72 + P.y * 0.31) + 9.1).x, f_dust);
        }
        const float dust_field = drift * 0.44 + n1.z * 0.30 + n3.z * 0.14 + n2.y * 0.12 + cav * 0.20 + skirt * 0.12;
        const float dust_at = 0.66 - 0.20 * dust_a;
        dust = guard * min(1.0, 0.35 + dust_a) * smoothstep(dust_at - 0.07, dust_at + 0.07, dust_field) * max(0.22 + 0.78 * smoothstep(0.15, 0.90, up), 0.75 * skirt);
        alb = lerp(alb, weather[3].rgb * (0.45 + 0.90 * wx_luma(alb)), dust * 0.55);
        rough = lerp(rough, 0.96, dust * 0.80);
    }
    // 7. frost: rime in the joints and in patches, thicker on what faces up (its colour is the realm's dust colour: a realm has one or the other)
    float frost = 0.0;
    [branch] if (frost_a > 0.0) {
        const float frost_field = n2.x * 0.44 + n1.y * 0.34 + n3.z * 0.22 + cav * 0.20 + skirt * 0.08;
        const float frost_at = 0.66 - 0.18 * frost_a;
        frost = guard * min(1.0, 0.35 + frost_a) * smoothstep(frost_at - 0.06, frost_at + 0.06, frost_field) * (0.45 + 0.55 * saturate(up * 0.5 + 0.5));
        alb = lerp(alb, weather[3].rgb * (0.60 + 0.55 * wx_luma(alb)), frost * 0.60);
        rough = lerp(rough, 0.62, frost * 0.70);
    }
#if GDL_WEATHERING > 1
    // Loose powder skims the surface in gusts. The long bands follow the settled
    // drifts, splitting around raised stones. Footprints cut through them below.
    const float powder = max(snow, sand) * guard * floor_k * wx_fade(fw, 0.60);
    [branch] if (powder > 0.01) {
        const float2 q = float2(along.x - jit.z * (3.7 + sand * 1.8), along.y + P.y * 0.35);
        const float3 gust = wx_noise2(q * float2(0.14, 0.46));
        const float filaments = wx_noise2(q * float2(0.41, 2.55) + gust.yz * 1.35 + n2.yz * 0.54).x;
        const float veil = powder * smoothstep(0.42, 0.82, 0.47 * gust.x + 0.53 * filaments) * (1.0 - hgt * 0.48);
        const float3 powder_rgb = snow > 0.0 ? float3(0.66, 0.79, 0.94) : weather[3].rgb;
        alb = lerp(alb, powder_rgb * (0.52 + 0.58 * wx_luma(alb)), veil * 0.48);
        rough = lerp(rough, 0.84, veil);
    }
#endif
    // ---- 2D interactive surface sim (ripples, wakes, persistent snow/sand/mud footprints) + raindrop puddle rings
    float3 ng_rip = ng;
    float wake_foam = 0.0;
    [branch] if (floor_k > 0.35 && ripple_grid.w > 0.5) {
        const float2 ruv = (wp.xz - ripple_grid.xy) * ripple_grid.z;
        if (all(ruv > 0.02) && all(ruv < 0.98)) {
            const float2 ef = smoothstep(0.02, 0.14, ruv) * smoothstep(0.02, 0.14, 1.0 - ruv);
            const float rfade = ef.x * ef.y;
            const float4 rs = ripple_map.SampleLevel(s_cc, ruv, 0);
            const float eps = 1.0 / 256.0;
            const float4 rx = ripple_map.SampleLevel(s_cc, ruv + float2(eps, 0.0), 0);
            const float4 rz = ripple_map.SampleLevel(s_cc, ruv + float2(0.0, eps), 0);
            if (pud > 0.04) {
                const float2 wg = float2(rx.r - rs.r, rz.r - rs.r) * (2.6 * pud * rfade);
                const float3 gv = world_x.xyz * (-wg.x) + world_z.xyz * (-wg.y);
                ng_rip = normalize(ng_rip + gv);
                wake_foam = saturate(rs.a * 0.45 + smoothstep(0.22, 0.80, abs(rs.r)) * 0.25) * pud * rfade;
            }
            // Recessed persistent footprints / drag trails in snow, sand, or wet mud/soil
            const float soft_surf = max(max(frost * 1.15, dust * 1.05), ground * (0.45 + 0.55 * wet));
            const float tr = rs.b * smoothstep(0.10, 0.38, soft_surf) * floor_k * (1.0 - pud) * rfade;
            if (tr > 0.02) {
                const float3 tr_col = frost > dust ? float3(0.42, 0.52, 0.68) : (dust > 0.15 ? weather[2].rgb * 0.55 : float3(0.20, 0.16, 0.12));
                alb = lerp(alb, alb * tr_col + tr_col * 0.06, tr * 0.62);
                rough = lerp(rough, frost > dust ? 0.42 : (dust > 0.15 ? 0.96 : 0.34), tr * 0.65);
                const float2 bg = float2(rx.b - rs.b, rz.b - rs.b) * (3.4 * smoothstep(0.10, 0.38, soft_surf) * rfade);
                nrm = normalize(nrm + world_x.xyz * bg.x + world_z.xyz * bg.y);
            }
        }
    }
    float rain_rim = 0.0;
    [branch] if (pud > 0.04 && rain.x > 0.01 && fw < 0.091) {
        const float3 ring = wx_rain_drop(P.xz, fw) * (pud * exposed);
        ng_rip = normalize(ng_rip + world_x.xyz * ring.x + world_z.xyz * ring.y);
        rain_rim = ring.z;
    }
    // ---- the material outputs
    rough = clamp(lerp(rough, 0.07, pud), lerp(min(roughness, 0.26), 0.06, pud), 1.0);
    const float flatten = saturate(pud + wet * 0.30);
    if (flatten > 0.0) nrm = normalize(lerp(nrm, dot(ng_rip, nrm) < 0.0 ? -ng_rip : ng_rip, flatten));
    const float3 ratio = clamp(alb / max(base, 0.03), 0.0, 3.0);
    const float fog = g_rt_cache.fog_s;
    c += (c - min(c, fogc.rgb * fog)) * (ratio - 1.0);
    if (wake_foam > 0.01) c += float3(0.55, 0.62, 0.70) * (wake_foam * 0.26 * (1.0 - fog));
    [branch] if (rain.x > 0.01) {
        // A broken blue-grey sky reflection on rough stone, silver at the water line.
        // The light map lets warm torch pools bleed through the cold storm highlights.
        const float grazing = 1.0 - saturate(dot(ng_rip, normalize(-vp)));
        const float sheen = (0.012 + 0.082 * grazing * grazing) * wet * (1.0 - pud) * (0.40 + 0.60 * hgt);
        const float3 silver = float3(0.48, 0.66, 0.88) * (0.58 + 0.52 * rain.w) + lm_rgb * 0.36;
        c += silver * (rain.x * sheen + 0.23 * runoff + 0.27 * rain_rim) * (1.0 - fog);
    }
    if (rain.w > 0.01) {
        // Distant storm lightning flash glancing off rain-slick stone & puddles
        const float flash_k = rain.w * (0.14 + 0.42 * wet + 0.55 * pud) * saturate(up * 0.6 + 0.4) * (1.0 - fog);
        c += float3(0.68, 0.80, 1.0) * flash_k * 0.28;
    }
#if GDL_WEATHERING > 1
    if (pud > 0.0 || moss > 0.05 || frost > 0.05) {
        const float3 wx_v = normalize(-vp);
        const float wx_nv = saturate(dot(ng, wx_v));
        const float wx_omv = 1.0 - wx_nv;
        if (pud > 0.0) {
            // What a puddle mirrors: what is straight above it by fresnel, plus a crisp directional key-light glint.
            const float3 mirror_n = rain.x > 0.01 ? ng_rip : ng;
            const float fresnel = 0.06 + 0.94 * pow(1.0 - saturate(dot(mirror_n, wx_v)), 5.0);
            const float3 above = max(lerp(performance.yzw, fogc.rgb, 0.35) * 1.5, lm_rgb * 0.85);
            float3 pud_add = above * fresnel;
            const float3 raw_l = -light.xyz;
            const float ll = length(raw_l);
            if (ll > 0.1) {
                const float3 L = raw_l / ll;
                const float3 H = normalize(wx_v + L);
                const float glint = pow(saturate(dot(mirror_n, H)), 180.0) * 0.65 * saturate(light.w) * saturate(lm * 1.6);
                pud_add += float3(1.0, 0.97, 0.90) * glint;
            }
            c += pud_add * pud * (1.0 - fog);
        }
        if (moss > 0.05) {
            // Velvety grazing sheen on moss patches so they read as fuzzy growth rather than green paint
            c += weather[4].rgb * pow(wx_omv, 3.0) * moss * 0.18 * saturate(lm * 1.4) * (1.0 - fog);
        }
        if (frost > 0.05) {
            // Fine crystalline rime sparkle on frozen surfaces, band-limited so it never aliases at distance
            const float f_sp = wx_fade(fw, 0.18);
            if (f_sp > 0.0) {
                const float3 sp_cell = wx_noise(P * 11.0 + wx_v * 1.8);
                const float glint = pow(saturate(sp_cell.x * sp_cell.y * 1.6), 8.0) * f_sp;
                c += float3(0.85, 0.93, 1.0) * glint * frost * 0.45 * saturate(lm * 1.5) * (1.0 - fog);
            }
        }
    }
#endif
    g_wx_ratio = ratio; g_wx_rough = rough; g_wx_flat = flatten; g_wx_ng = ng_rip;
    roughness = rough;
    if (weather[4].w > 0.5) {      // GDL_SCENE_WEATHERING_DEBUG
        if (weather[4].w < 1.5) return float3(wet, max(moss, max(dust, frost)), pud);
        if (weather[4].w < 2.5) return float3(cav, hgt, dirt);
        if (weather[4].w < 3.5) return float3(lm, foot, low);
        if (weather[4].w < 4.5) return float3(kind == 1u ? 1.0 : 0.0, ground, timber);
        if (weather[4].w < 5.5) return n1;
        if (weather[4].w < 6.5) return n2;
        return float3(up * 0.5 + 0.5, floor_k, flat_k);
    }
    return c;
}
// PSRT: the same albedo, roughness and normal for the ray-traced composite (gb.xy octahedral normal, al.rgb albedo, mat.g roughness)
void weathering_gbuffer(inout float4 gb, inout float4 al, inout float4 mat, float3 n) {
    if (g_wx_rough < 0.0) return;
    al.rgb = saturate(al.rgb * g_wx_ratio);
    if (visual.x > 0.5) mat.g = saturate(g_wx_rough);      // without the PBR model the G-buffer roughness stays the draw constant
    if (g_wx_flat > 0.0) {
        float3 m = normalize(lerp(n, dot(g_wx_ng, n) < 0.0 ? -g_wx_ng : g_wx_ng, g_wx_flat));
        m /= (abs(m.x) + abs(m.y) + abs(m.z));
        gb.xy = m.z >= 0.0 ? m.xy : (1.0 - abs(m.yx)) * float2(m.x >= 0.0 ? 1.0 : -1.0, m.y >= 0.0 ? 1.0 : -1.0);
    }
}
)HLSL";

// The scene shader with the weathering code (level > 0), else unchanged. GDL_WEATHERING is 1 (low) or 2 (high).
inline std::string shader_source(std::string source, int level) {
    if (level <= 0) return source;
    static const char* const anchor = "PsOut shade_pixel(VsOut i, out float3 base) {";
    const size_t at = source.find(anchor);
    if (at == std::string::npos) throw std::runtime_error("surface weathering: shade_pixel anchor not found in the scene shader");
    source.insert(at, kHlsl);
    source.insert(0, level > 1 ? "#define GDL_WEATHERING 2\n" : "#define GDL_WEATHERING 1\n");
    return source;
}

} // namespace gdl::scene_render::weathering
