#pragma once
// Light sources of the dark world (docs/DARK_WORLD_PLAN.md W2, docs/NEXTGEN_OPTIONS_lights.md). Three features, each off by
// default; with all three off nothing here runs and the light list is exactly what gather_dynamic_lights built.
//
//   baked_light_sources  GDL_SCENE_BAKED_LIGHTS   The level's light maps (world type 7) are read once per object: every
//                        texel is put back on its triangle (world position, face normal), binned into a world grid, and the
//                        pools of light the artists baked (a bright core with a falloff around it) become static point
//                        lights: colour from the map, range from the falloff, the source lifted off the surface by the
//                        height that falloff implies, or moved into a detected emitter (torch, fire, lamp) when one stands
//                        in the pool. A light whose way off the surface runs into other world geometry is shortened or
//                        dropped; lights that describe the same source are merged; wide, white or cool pools and every pool
//                        of a daylit level are daylight and are left out unless an emitter stands in them. An emitter's own
//                        light is left as it is while the emitter is drawn (the pool adds the wide part the map shows); when
//                        it is not drawn a stand-in with its last values keeps the source burning past the picture's edge.
//                        Baked lights only take free slots of the frame's list, the nearest and strongest first, and the
//                        last ones fade towards the first that is left out, so the set changes without a pop.
//   hero_light           GDL_SCENE_HERO_LIGHT     One soft, class-tinted light per live hero at chest height that follows
//                        the hero smoothly and fades in and out. Its strength is light_sources_mood_scale() x the level.
//   living_flames        GDL_SCENE_LIVING_FLAMES  Torch-class emitters only (TORCH*, FLAME, FIRE, FIRE_BOWL, candles, hearth;
//                        not lamps, lava, runes, flame jets, spells): the light breathes by about 10 % and its position
//                        wanders by a few percent of the range, so the shadows it casts move. Smooth in time (band-limited
//                        noise on an eased game clock, no per-frame random).
//
// All three only write gdl::rt::Params::lights (the list of the ray-traced lighting and of the path tracer's light grid):
// the shadows, the area-light sampling and the fog come from the existing passes. No shader is touched, and nothing runs
// without a ray-traced frame. What the existing code had: only the special-effects boss lights flicker (spfx_core.h
// boss_light_gain); the lights gather_dynamic_lights makes of torches are constant.
//
// Debug: GDL_SCENE_LIGHTS_DEBUG=1 prints the inventory to stderr; GDL_SCENE_LIGHTS_DUMP=FILE rewrites FILE every frame with
// one line per light of the frame (screen position, kind) for tools/lights/mark_lights.py. Development only:
// GDL_SCENE_LIGHTS_TUNE=k=v,.. overrides a constant of LightTune; GDL_SCENE_LIGHTS_STEP=SECONDS moves the clock by that much
// per rendered frame (a still snapshot has no time, so nothing would flicker or fade); GDL_SCENE_LIGHTS_BUDGET=1 makes the
// offline tools read the light maps under the game's per-frame budget and build the inventory on the worker.

#include "scene/scene_geometry.h"
#include "gpu/rt/rt_lighting.h"
#include "scene_wind.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <future>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace gdl::scene_render {

// Hand-over to the lighting mood (W1 "relight"): the hero light is meant to be zero in `arcade` and to grow with `moody`
// and `dark`. Until that accessor exists the strength is the option level alone; W1 replaces the body of this function
// with its mood factor (arcade 0, moody about 0.6, dark 1) and nothing else changes.
// Hero-light strength per lighting mood (scene_relight.h: 0 arcade, 1 moody, 2 dark); set once by the renderer.
inline float& light_sources_mood_scale_ref() { static float s = 1.0f; return s; }
inline float light_sources_mood_scale() { return light_sources_mood_scale_ref(); }
inline void light_sources_set_mood(int mood) { light_sources_mood_scale_ref() = mood >= 2 ? 1.0f : mood == 1 ? 0.75f : 0.5f; }

// lightfix: a lamp glow without a luminous texture name (temple-e1's hanging lanterns) is an emitter of the inventory too: an
// additive draw (gather_dynamic_lights already makes a light of it) of a compact object (a hero is about 9 tall; mist sheets,
// light shafts and sky art are larger) whose texels add a visible, warm light (the brightness-weighted texel colour: the
// temple-e1 lanterns' glow is 0.30 0.21 0.06, added). Whether a baked pool lies under it decides the inventory's attach step, as
// for named emitters; a carried or flying glow is dropped there; game-lit actors never get here (the renderer's hook).
inline bool light_sources_lamp_glow(bool additive, float radius, const float bright_rgb[3]) {
    if (!additive || !(radius > 0.0f) || radius > 6.0f) return false;
    const float peak = std::max({bright_rgb[0], bright_rgb[1], bright_rgb[2]});
    return peak >= 0.2f && bright_rgb[0] >= bright_rgb[2];
}

namespace light_sources_detail {
using namespace gdl::scene;

struct LightTune {
    float cell = 3.0f;            // world grid cell, game units (a hero is about 9 tall)
    float hot_abs = 0.60f;        // a pool core texel is at least this bright (0..1 as stored, brightest channel)
    float hot_rel = 1.45f;        // ... and this many times the level's median baked level
    float hot_max = 0.94f;        // a level whose threshold would pass this has no pools (daylight everywhere)
    float min_contrast = 0.20f;   // the core must stand this far above the floor around it
    float max_core = 24.0f;       // a larger hot area is flat fill (a sunlit floor), not a pool
    float max_half = 12.0f;       // ... and so is a pool whose half-level radius passes this, unless an emitter stands in it
    float daylit = 0.16f;         // share of the level's light-mapped area above the threshold from which the level counts as
                                  // daylit: its bright patches are sun, so only pools with an emitter in them become lights
    float min_area = 5.0f;        // smallest pool core, world area
    float scan = 54.0f;           // the falloff is measured this far from the core
    float lift = 1.3f;            // height of the source above the surface per half-level radius (cos^3 falloff)
    float lift_min = 2.5f, lift_max = 9.0f;
    // The lighting's falloff is (1 - d / reach)^2 with reach = 2.5 x range. A source 1.3 half-level radii above the surface
    // with reach = 2 x that height lights a pool of the baked one's size: half level at 0.9, dark at 2.25 half-level radii.
    float range_k = 1.05f;        // light range per half-level radius
    float range_min = 4.0f, range_max = 16.0f;
    float energy = 1.8f;          // light energy of a full-contrast pool (a quarter of it arrives at the pool's centre)
    float sat = 1.0f;             // saturation of the colour taken from the map
    float min_sat = 0.22f;        // a pool without an emitter must have a colour: white and sky-blue patches are daylight
    float merge = 0.5f;           // sources closer than this x the sum of their pools' half-level radii (+ 1.5) are one source
    float attached = 0.6f;        // energy of the wide part a pool adds to its emitter's own light
    // [art-light] a lamp glow with no baked pool under it (temple-e1's hanging lanterns) gets a wide part of its own, so it
    // lights the room around it as a lamp with a painted pool does (before, only its own short light: a lit lantern in a dark
    // room). Energy against a full-contrast pool, range as a pool of that size; the colour is the lamp's own light once seen.
    float lamp_wide = 0.75f;
    float lamp_range = 9.0f;
    float attach = 8.0f;          // an emitter this near the pool or the source (or within 1.2 half-level radii, at most 14) takes the light
    float view_far = 330.0f;      // lights fade out towards this distance from the camera
    float share = 0.5f;           // share of the frame's light budget the baked lights may take (free slots only)
    float hero_range = 11.0f;     // hero light range (x 2.5 reach in the lighting; a hero is about 9 tall, a torch has 4..8)
    float hero_lift = 1.0f;       // above the body centre (which is 4.4 above the feet)
    float hero_energy = 0.25f;    // hero light energy at level 1 (level 2: x 1.8): set so it never flattens the baked pools around the hero
    float hero_tint = 0.38f;      // how far the warm white leans to the class colour
    float hero_follow = 0.09f;    // follow time constant, seconds
    float flame_amp = 0.22f;      // intensity swing of a torch
    float flame_move = 0.052f;    // wander & wind-lean of the source, x range
    float flame_temp = 0.24f;     // colour-temperature shift (dips deepen amber/red, flares brighten golden)
    float budget_ms = 1.0f;       // light-map reading per frame in the game
};

inline void tune_from_env(LightTune& t) {
    const char* e = std::getenv("GDL_SCENE_LIGHTS_TUNE");
    if (!e) return;
    struct Field { const char* name; float LightTune::* p; };
    static const Field fields[] = {
        {"cell", &LightTune::cell}, {"hot_abs", &LightTune::hot_abs}, {"hot_rel", &LightTune::hot_rel}, {"hot_max", &LightTune::hot_max},
        {"min_contrast", &LightTune::min_contrast}, {"max_core", &LightTune::max_core}, {"max_half", &LightTune::max_half}, {"daylit", &LightTune::daylit}, {"min_area", &LightTune::min_area},
        {"scan", &LightTune::scan}, {"lift", &LightTune::lift}, {"lift_min", &LightTune::lift_min}, {"lift_max", &LightTune::lift_max},
        {"range_k", &LightTune::range_k}, {"range_min", &LightTune::range_min}, {"range_max", &LightTune::range_max},
        {"energy", &LightTune::energy}, {"sat", &LightTune::sat}, {"min_sat", &LightTune::min_sat}, {"merge", &LightTune::merge}, {"attach", &LightTune::attach}, {"attached", &LightTune::attached},
        {"view_far", &LightTune::view_far}, {"share", &LightTune::share},
        {"hero_range", &LightTune::hero_range}, {"hero_lift", &LightTune::hero_lift}, {"hero_energy", &LightTune::hero_energy}, {"hero_tint", &LightTune::hero_tint},
        {"hero_follow", &LightTune::hero_follow}, {"flame_amp", &LightTune::flame_amp}, {"flame_move", &LightTune::flame_move}, {"flame_temp", &LightTune::flame_temp},
        {"budget_ms", &LightTune::budget_ms}, {"lamp_wide", &LightTune::lamp_wide}, {"lamp_range", &LightTune::lamp_range}};
    std::string_view s(e);
    while (!s.empty()) {
        const size_t comma = s.find(',');
        const std::string_view item = s.substr(0, comma);
        const size_t eq = item.find('=');
        if (eq != item.npos)
            for (const Field& f : fields)
                if (item.substr(0, eq) == f.name) t.*(f.p) = static_cast<float>(std::atof(std::string(item.substr(eq + 1)).c_str()));
        if (comma == s.npos) break;
        s.remove_prefix(comma + 1);
    }
}

inline uint32_t hash32(uint32_t x) { x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; x ^= x >> 16; return x; }
inline float hash01(uint32_t x) { return static_cast<float>(hash32(x) >> 8) * (1.0f / 16777216.0f); }
// smooth value noise in [-1, 1]: cubic between hashed knots, so it has no step from one frame to the next
inline float vnoise(float t, uint32_t seed) {
    const float f = std::floor(t);
    const uint32_t i = static_cast<uint32_t>(static_cast<int32_t>(f));
    const float u = t - f, s = u * u * (3.0f - 2.0f * u);
    const float a = hash01(i * 0x9E3779B1u + seed), b = hash01((i + 1u) * 0x9E3779B1u + seed);
    return (a + (b - a) * s) * 2.0f - 1.0f;
}
inline float srgb_linear(float c) { return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); }
inline float det3(const Mat34& m) {
    return m[0] * (m[4] * m[8] - m[5] * m[7]) + m[1] * (m[5] * m[6] - m[3] * m[8]) + m[2] * (m[3] * m[7] - m[4] * m[6]);
}

// One cell of the world grid, per facing (six axis buckets): what the light maps say about the surface inside it.
struct Cell {
    int32_t x = 0, y = 0, z = 0;
    uint32_t facing = 0;
    float area = 0, level = 0, peak = 0;   // world area, sum of level x area, brightest texel
    float pos[3] = {}, nrm[3] = {};        // sums x area
    float rgb[3] = {}, rgb_w = 0;          // linear colour of the unclipped texels x area
    float shown[3] = {};                   // colour as stored (display space, all texels) x area: the light of a place (place_light)
};
inline uint64_t cell_key(int32_t x, int32_t y, int32_t z, uint32_t facing) {
    return (static_cast<uint64_t>(static_cast<uint32_t>(x + 131072) & 0x3FFFFu)) | (static_cast<uint64_t>(static_cast<uint32_t>(y + 131072) & 0x3FFFFu) << 18) |
           (static_cast<uint64_t>(static_cast<uint32_t>(z + 131072) & 0x3FFFFu) << 36) | (static_cast<uint64_t>(facing & 7u) << 54);
}

struct Emitter {                 // a luminous batch or sprite of the level, seen drawn
    float pos[3] = {};
    uint8_t torch = 0, moved = 0;
    uint8_t lamp = 0;            // lightfix: a lamp glow without a luminous name (light_sources_lamp_glow)
};

struct BakedLight {
    float pos[3] = {}, rgb[3] = {1, 1, 1};
    float energy = 0, range = 0;
    float pool[3] = {};          // centre of the baked pool on the surface
    float half = 0, lift = 0, contrast = 0;
    uint32_t id = 0;
    uint8_t attached = 0, torch = 0;
    uint8_t own_only = 0;        // lightfix: a lamp without a baked pool: only its stand-in (its own light while it is not drawn)
};

struct BuildStats {
    uint32_t cells = 0, hot_cells = 0, pools = 0, flat = 0, big = 0, small = 0, blocked = 0, merged = 0, attached = 0, lights = 0, sunlit = 0;
    float median = 0, hot = 0, p90 = 0, bright = 0;      // bright: share of the light-mapped area at or above the pool threshold
};
struct BuildResult { std::vector<BakedLight> lights; BuildStats stats; };

// The pools of the grid as lights. Pure function of its inputs (runs on a worker in the game).
inline BuildResult build_lights(std::vector<Cell> cells, std::vector<uint64_t> solid_keys, std::vector<Emitter> emitters, LightTune t) {
    BuildResult out;
    BuildStats& st = out.stats;
    st.cells = static_cast<uint32_t>(cells.size());
    if (cells.empty()) return out;
    std::unordered_map<uint64_t, uint32_t> at;
    at.reserve(cells.size() * 2);
    for (uint32_t i = 0; i < cells.size(); ++i) at.emplace(cell_key(cells[i].x, cells[i].y, cells[i].z, cells[i].facing), i);
    std::unordered_set<uint64_t> solid(solid_keys.begin(), solid_keys.end());
    auto level_of = [&](const Cell& c) { return c.area > 0 ? c.level / c.area : 0.0f; };
    // the level's median baked level, by area
    double hist[64] = {}, total = 0;
    for (const Cell& c : cells) { hist[std::min(63, static_cast<int>(level_of(c) * 64.0f))] += c.area; total += c.area; }
    double run = 0;
    int med = 0;
    for (; med < 63 && run + hist[med] < total * 0.5; ++med) run += hist[med];
    st.median = (static_cast<float>(med) + 0.5f) / 64.0f;
    const float hot = std::max(t.hot_abs, st.median * t.hot_rel);
    st.hot = hot;
    run = 0;
    int p90 = 0;
    for (; p90 < 63 && run + hist[p90] < total * 0.9; ++p90) run += hist[p90];
    st.p90 = (static_cast<float>(p90) + 0.5f) / 64.0f;
    run = 0;
    for (int i = std::min(63, static_cast<int>(hot * 64.0f)); i < 64; ++i) run += hist[i];
    st.bright = static_cast<float>(run / total);
    if (hot > t.hot_max) return out;
    const float G = t.cell;
    std::vector<int32_t> comp(cells.size(), -1);
    std::vector<uint32_t> stamp(cells.size(), 0), stack, ring;
    uint32_t stamp_now = 0;
    std::vector<BakedLight> raw;
    for (uint32_t seed = 0; seed < cells.size(); ++seed) {
        if (comp[seed] >= 0 || level_of(cells[seed]) < hot) continue;
        // ---- one connected hot core on one facing
        const int32_t id = static_cast<int32_t>(st.pools++);
        stack.assign(1, seed);
        comp[seed] = id;
        double area = 0, w_sum = 0, c[3] = {}, n[3] = {}, rgb[3] = {}, rgb_w = 0, lv = 0;
        float peak = 0;
        std::vector<uint32_t> members;
        while (!stack.empty()) {
            const uint32_t i = stack.back();
            stack.pop_back();
            members.push_back(i);
            const Cell& k = cells[i];
            const float l = level_of(k);
            ++st.hot_cells;
            const double w = static_cast<double>(k.area) * (l - hot + 0.04);
            area += k.area; w_sum += w; lv += static_cast<double>(k.level);
            peak = std::max(peak, l);
            for (int a = 0; a < 3; ++a) { c[a] += w * (k.pos[a] / k.area); n[a] += k.nrm[a]; rgb[a] += k.rgb[a]; }
            rgb_w += k.rgb_w;
            for (int dz = -1; dz <= 1; ++dz) for (int dy = -1; dy <= 1; ++dy) for (int dx = -1; dx <= 1; ++dx) {
                if (!dx && !dy && !dz) continue;
                const auto it = at.find(cell_key(k.x + dx, k.y + dy, k.z + dz, k.facing));
                if (it == at.end() || comp[it->second] >= 0 || level_of(cells[it->second]) < hot) continue;
                comp[it->second] = id;
                stack.push_back(it->second);
            }
        }
        if (area < t.min_area) { ++st.small; continue; }
        const float core = std::sqrt(static_cast<float>(area) / 3.14159265f);
        if (core > t.max_core) { ++st.big; continue; }
        float centre[3], normal[3];
        for (int a = 0; a < 3; ++a) centre[a] = static_cast<float>(c[a] / w_sum);
        const float nl = static_cast<float>(std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]));
        if (nl < 1e-4f) { ++st.small; continue; }
        for (int a = 0; a < 3; ++a) normal[a] = static_cast<float>(n[a]) / nl;
        const float core_level = static_cast<float>(lv / area);
        // ---- the falloff around it: mean level in rings, walking the surface from the core
        const int rings = std::max(4, static_cast<int>(t.scan / G));
        std::vector<double> ring_l(rings, 0.0), ring_a(rings, 0.0);
        ++stamp_now;
        ring.assign(members.begin(), members.end());
        for (uint32_t i : members) stamp[i] = stamp_now;
        while (!ring.empty()) {
            const uint32_t i = ring.back();
            ring.pop_back();
            const Cell& k = cells[i];
            float d2 = 0;
            for (int a = 0; a < 3; ++a) { const float d = k.pos[a] / k.area - centre[a]; d2 += d * d; }
            const float d = std::sqrt(d2);
            if (d >= t.scan) continue;
            const int r = std::min(rings - 1, static_cast<int>(d / G));
            ring_l[r] += k.level; ring_a[r] += k.area;
            for (int dz = -1; dz <= 1; ++dz) for (int dy = -1; dy <= 1; ++dy) for (int dx = -1; dx <= 1; ++dx) {
                if (!dx && !dy && !dz) continue;
                const auto it = at.find(cell_key(k.x + dx, k.y + dy, k.z + dz, k.facing));
                if (it == at.end() || stamp[it->second] == stamp_now) continue;
                stamp[it->second] = stamp_now;
                ring.push_back(it->second);
            }
        }
        float floor_level = 1.0f;
        int floor_ring = -1;
        const int first = std::max(1, static_cast<int>(core / G));
        for (int r = first; r < rings; ++r) {
            // a ring counts when a fair part of it exists (the wall may end, the pool may sit at a corner)
            if (ring_a[r] < 0.12 * 2.0 * 3.14159265 * (r + 0.5) * G * G) continue;
            const float l = static_cast<float>(ring_l[r] / ring_a[r]);
            if (l < floor_level) { floor_level = l; floor_ring = r; }
        }
        if (floor_ring < 0) floor_level = st.median;
        const float contrast = std::max(peak, core_level) - floor_level;
        if (contrast < t.min_contrast || core_level - floor_level < t.min_contrast * 0.5f) { ++st.flat; continue; }
        // half-level radius: where the ring mean falls to the middle between the core and the floor
        const float mid = floor_level + 0.5f * (core_level - floor_level);
        float half = core * 1.4f, prev = core_level;
        for (int r = first; r < rings; ++r) {
            if (ring_a[r] <= 0) continue;
            const float l = static_cast<float>(ring_l[r] / ring_a[r]);
            if (l <= mid) { half = (static_cast<float>(r) + (prev > l ? (prev - mid) / (prev - l) : 0.5f)) * G; break; }
            prev = l;
            half = (static_cast<float>(r) + 1.0f) * G;
        }
        half = std::clamp(half, 0.7f * G, t.scan);
        // ---- the source: above the surface by the height that falloff implies; other world geometry on the way stops it
        float lift = std::clamp(t.lift * half, t.lift_min, t.lift_max);
        bool cut = false;
        for (float s = G; s < lift + G * 0.5f; s += G * 0.5f) {
            int32_t q[3];
            float above = 0;
            for (int a = 0; a < 3; ++a) {
                const float p = centre[a] + normal[a] * s;
                q[a] = static_cast<int32_t>(std::floor(p / G));
                above += ((static_cast<float>(q[a]) + 0.5f) * G - centre[a]) * normal[a];
            }
            if (above <= 1.25f * G || !solid.count(cell_key(q[0], q[1], q[2], 7))) continue;
            lift = s - G;
            cut = true;
            break;
        }
        if (cut && lift < t.lift_min * 0.8f) {
            // lightfix: a pool with a resting emitter beside it (a lamp hung on the wall above its own pool) takes the emitter as
            // its source, so the way off the surface does not matter
            bool lamp = false;
            for (const Emitter& e : emitters) {
                if (e.moved || lamp) continue;
                float d2 = 0;
                for (int a = 0; a < 3; ++a) { const float d = e.pos[a] - centre[a]; d2 += d * d; }
                const float r = std::clamp(1.2f * half, t.attach, 14.0f);
                lamp = d2 < r * r;
            }
            if (!lamp) { ++st.blocked; continue; }
        }
        BakedLight b;
        for (int a = 0; a < 3; ++a) { b.pool[a] = centre[a]; b.pos[a] = centre[a] + normal[a] * lift; }
        float col[3] = {1, 1, 1};
        if (rgb_w > 0) for (int a = 0; a < 3; ++a) col[a] = static_cast<float>(rgb[a] / rgb_w);
        const float cmax = std::max({col[0], col[1], col[2], 1e-4f});
        const float grey = (0.2126f * col[0] + 0.7152f * col[1] + 0.0722f * col[2]) / cmax;
        float top = 1e-4f;
        for (int a = 0; a < 3; ++a) { b.rgb[a] = std::max(0.0f, grey + (col[a] / cmax - grey) * t.sat); top = std::max(top, b.rgb[a]); }
        for (int a = 0; a < 3; ++a) b.rgb[a] = std::max(b.rgb[a] / top, 0.05f);
        b.half = half; b.lift = lift; b.contrast = contrast;
        b.energy = t.energy * std::clamp(0.35f + 0.8f * contrast, 0.35f, 1.0f);
        b.range = std::clamp(t.range_k * std::max(half, lift / t.lift), t.range_min, t.range_max);
        raw.push_back(b);
    }
    // ---- lights that describe one source (a torch pool on the wall and on the floor below it): the strongest keeps it
    std::sort(raw.begin(), raw.end(), [](const BakedLight& a, const BakedLight& b) {
        const float sa = a.energy * a.range, sb = b.energy * b.range;
        return sa != sb ? sa > sb : std::lexicographical_compare(a.pos, a.pos + 3, b.pos, b.pos + 3);
    });
    std::vector<BakedLight>& lights = out.lights;
    std::vector<float> weight;
    for (const BakedLight& b : raw) {
        bool joined = false;
        for (size_t i = 0; i < lights.size() && !joined; ++i) {
            BakedLight& o = lights[i];
            float d2 = 0;
            for (int a = 0; a < 3; ++a) { const float d = b.pos[a] - o.pos[a]; d2 += d * d; }
            const float reach = t.merge * (b.half + o.half) + 1.5f;
            if (d2 >= reach * reach) continue;
            const float wb = b.energy * b.range * b.range, w = weight[i];
            for (int a = 0; a < 3; ++a) {
                o.pos[a] = (o.pos[a] * w + b.pos[a] * wb) / (w + wb);
                o.rgb[a] = (o.rgb[a] * w + b.rgb[a] * wb) / (w + wb);
            }
            weight[i] = w + wb;
            ++st.merged;
            joined = true;
        }
        if (!joined) { lights.push_back(b); weight.push_back(b.energy * b.range * b.range); }
    }
    // ---- a detected emitter in reach is the source
    std::vector<int32_t> owner(emitters.size(), -1);
    for (size_t i = 0; i < lights.size(); ++i) {
        BakedLight& b = lights[i];
        float best = 1e30f;
        int32_t pick = -1;
        for (size_t e = 0; e < emitters.size(); ++e) {
            if (emitters[e].moved) continue;
            if (emitters[e].torch && b.rgb[2] > b.rgb[0]) continue;      // lightfix: a flame or lamp does not take a cool (window, sky) pool
            float d2 = 0, p2 = 0;
            for (int a = 0; a < 3; ++a) {
                const float d = emitters[e].pos[a] - b.pos[a], p = emitters[e].pos[a] - b.pool[a];
                d2 += d * d; p2 += p * p;
            }
            const float d = std::sqrt(std::min(d2, p2));
            if (d < std::clamp(1.2f * b.half, t.attach, 14.0f) && d < best) { best = d; pick = static_cast<int32_t>(e); }
        }
        if (pick < 0) {
            // no emitter: a wide pool is fill light; in a daylit level every bright patch is the sun; and a white or
            // cool pool (red its weakest channel: sky blue, moonlight, the sheen baked on water) is not a lamp
            const float low = std::min({b.rgb[0], b.rgb[1], b.rgb[2]});
            const bool sky = b.rgb[0] <= b.rgb[1] && b.rgb[0] <= b.rgb[2];
            if (b.half > t.max_half) { b.energy = 0; ++st.big; }
            else if (st.bright > t.daylit || 1.0f - low < t.min_sat || sky) { b.energy = 0; ++st.sunlit; }
            continue;
        }
        if (owner[pick] >= 0) { b.energy = 0; ++st.merged; continue; }      // a second pool of the same emitter
        owner[pick] = static_cast<int32_t>(i);
        std::copy_n(emitters[pick].pos, 3, b.pos);
        b.attached = 1; b.torch = emitters[pick].torch;
        b.range = std::min(b.range, 14.0f);
        ++st.attached;
    }
    // lightfix: a lamp glow that no baked pool took still keeps burning while it is not drawn (its stand-in), like the lamps that
    // own a pool; it adds no wide part of its own
    for (size_t e = 0; e < emitters.size(); ++e) {
        if (owner[e] >= 0 || emitters[e].moved || !emitters[e].lamp) continue;
        BakedLight b;
        std::copy_n(emitters[e].pos, 3, b.pos); std::copy_n(emitters[e].pos, 3, b.pool);
        b.energy = 1.0f; b.range = t.lamp_range; b.half = 0.5f * t.lamp_range;   // [art-light] range of its wide part (was 8, unused)
        b.rgb[0] = 1.0f; b.rgb[1] = 0.70f; b.rgb[2] = 0.38f;                     // [art-light] warm until its own light is seen
        b.attached = 1; b.torch = emitters[e].torch; b.own_only = 1;
        lights.push_back(b);
    }
    lights.erase(std::remove_if(lights.begin(), lights.end(), [](const BakedLight& b) { return !(b.energy > 0); }), lights.end());
    for (BakedLight& b : lights) {
        const float q = 2.0f * G;
        const float* p = b.attached ? b.pos : b.pool;
        b.id = hash32(static_cast<uint32_t>(static_cast<int32_t>(std::floor(p[0] / q))) * 73856093u ^
                      static_cast<uint32_t>(static_cast<int32_t>(std::floor(p[1] / q))) * 19349663u ^
                      static_cast<uint32_t>(static_cast<int32_t>(std::floor(p[2] / q))) * 83492791u);
    }
    st.lights = static_cast<uint32_t>(lights.size());
    return out;
}

// torch class: a flame that stands in the level. Not lava, glows, runes, beams, spells, pickups or death effects.
inline uint8_t torch_class(std::string_view name) {
    while (!name.empty() && name.back() >= '0' && name.back() <= '9') name.remove_suffix(1);
    for (auto prefix : {"TORCH", "CNDL", "CANDLE", "FIRE_BOWL", "H_FIREWOOD", "LANTERN", "BRAZIER"})
        if (name.starts_with(prefix)) return 1;
    for (auto whole : {"FLAME", "FLAMES", "FIRE", "FIRECUT", "FIREX"})
        if (name == whole) return 1;
    return 0;
}

} // namespace light_sources_detail

class LightSources {
public:
    using LightTune = light_sources_detail::LightTune;
    using BakedLight = light_sources_detail::BakedLight;
    using BuildStats = light_sources_detail::BuildStats;

    // -1 = from the environment (unset = off). baked / flames: 0 off, 1 on. hero: 0 off, 1 soft, 2 strong.
    void configure(int baked, int hero, int flames) {
        auto env = [](const char* name, int top) {
            const char* v = std::getenv(name);
            if (!v || !*v) return 0;
            const std::string s(v);
            if (s == "off" || s == "0") return 0;
            if (s == "strong" || s == "high" || s == "2") return std::min(top, 2);
            return 1;
        };
        baked_ = baked >= 0 ? std::min(baked, 1) : env("GDL_SCENE_BAKED_LIGHTS", 1);
        hero_ = hero >= 0 ? std::min(hero, 2) : env("GDL_SCENE_HERO_LIGHT", 2);
        flames_ = flames >= 0 ? std::min(flames, 1) : env("GDL_SCENE_LIVING_FLAMES", 1);
        if (!any()) return;
        light_sources_detail::tune_from_env(tune_);
        debug_ = std::getenv("GDL_SCENE_LIGHTS_DEBUG") != nullptr;
        if (const char* d = std::getenv("GDL_SCENE_LIGHTS_DUMP")) dump_ = d;
        force_budget_ = std::getenv("GDL_SCENE_LIGHTS_BUDGET") != nullptr;     // development: the game's per-frame budget in the offline tools
        if (const char* e = std::getenv("GDL_SCENE_LIGHTS_STEP")) step_ = static_cast<float>(std::atof(e));   // development: seconds per frame added to the clock (a still snapshot has none)
    }
    bool any() const { return baked_ || hero_ || flames_; }
    int baked() const { return baked_; }
    int hero() const { return hero_; }
    int flames() const { return flames_; }
    const BuildStats& build_stats() const { return stats_; }
    uint32_t baked_total() const { return static_cast<uint32_t>(lights_.size()); }
    uint32_t frame_baked() const { return frame_baked_; }
    uint32_t frame_hero() const { return frame_hero_; }
    uint32_t frame_flames() const { return frame_flames_; }

    // level change (flush_caches): the grid, the emitters and the lights belong to the level that is going away
    void flush() {
        if (job_.valid()) job_.wait();
        job_ = {};
        cells_.clear(); cell_at_.clear(); solid_.clear(); solid_list_.clear(); seen_.clear(); emitters_.clear(); runs_.clear();
        tex_flags_.clear(); tex_names_.clear(); tex_retry_.clear(); lights_.clear(); dirty_ = false; scan_behind_ = false; level_read_ = false; scanned_ = 0; texels_ = 0; scan_ms_ = 0; built_at_ = 0;
        for (Hero& h : heroes_) h = Hero{};
        stats_ = BuildStats{};
        epoch_ = 0; builds_ = 0;
    }
    // a mesh the geometry cache freed without a flush (the renderer's forget_mesh): runs_ is keyed by its address, which
    // another mesh may get next
    void forget_mesh(const gdl::scene::Mesh* mesh) { runs_.erase(mesh); }
    void forget_model(uint32_t model) { tex_flags_.erase(model); tex_names_.erase(model); tex_retry_.erase(model); }   // its slot has another model now

    // The light maps of the level as a map of how light every place is (scene_prop_light.h: the props standing there). Called at the
    // start of a frame, with or without ray tracing: reads what is new under the budget of the inventory above, which then finds
    // nothing left to read in its own turn, so the maps are read once whoever needs them.
    void read_level(const gdl::scene::GuestRam& ram, const gdl::scene::SceneFrame& f, const gdl::scene::ViewState& v, gdl::scene::GeometryCache& geo,
                    gdl::scene::TextureSource* tsrc, bool unbudgeted) {
        const float sxy = (v.xscale * v.yscale) < 0 ? -1.0f : 1.0f;
        scan(ram, f, geo, tsrc, -sxy * (light_sources_detail::det3(v.view_matrix) < 0 ? -1.0f : 1.0f), unbudgeted && !force_budget_);
        level_read_ = true;
    }
    size_t cells_read() const { return cells_.size(); }
    bool paced() const { return force_budget_; }           // the offline tools are asked to read at the pace of the game

    // The baked light at a point of the floor: the mean of the floor's own light map round `foot`, fading out over `reach` (world
    // units). The floor is the highest up-facing surface under the foot (or just above it: a prop sunk into the ground), with the
    // slope and the steps that belong to it; walls, ceilings, table tops above and storeys below never count, and texels the bake
    // left black (floor under fittings and behind walls) hardly do. No such floor: false. rgb: as stored in the maps, 0..1.
    struct PlaceLight { float rgb[3] = {1, 1, 1}, floor_y = 0; };
    bool place_light(const float foot[3], float reach, PlaceLight& out) const {
        using namespace light_sources_detail;
        if (cells_.empty() || !(std::abs(foot[0]) < 3e5f && std::abs(foot[1]) < 3e5f && std::abs(foot[2]) < 3e5f)) return false;
        constexpr float kBelow = 10.0f, kAbove = 4.0f, kStep = 2.5f;
        const float G = tune_.cell, r = std::clamp(reach, 2.0f * G, 6.0f * G);
        const int32_t cx = static_cast<int32_t>(std::floor(foot[0] / G)), cy = static_cast<int32_t>(std::floor(foot[1] / G)), cz = static_cast<int32_t>(std::floor(foot[2] / G));
        const int32_t n = static_cast<int32_t>(std::ceil(r / G)), y0 = static_cast<int32_t>(std::floor((foot[1] - kBelow) / G)) - cy, y1 = static_cast<int32_t>(std::floor((foot[1] + kAbove) / G)) - cy;
        struct Near { float w, y, rgb[3]; };
        std::array<Near, 512> near_;
        size_t count = 0;
        float under = -1e9f, over = 1e9f;
        for (int32_t dz = -n; dz <= n; ++dz) for (int32_t dx = -n; dx <= n; ++dx) {
            const float hx = (std::abs(static_cast<float>(dx)) - 1.0f) * G, hz = (std::abs(static_cast<float>(dz)) - 1.0f) * G;
            if (hx > 0 && hz > 0 && hx * hx + hz * hz > r * r) continue;
            for (int32_t dy = y0; dy <= y1; ++dy) {
                const auto it = cell_at_.find(cell_key(cx + dx, cy + dy, cz + dz, 2u));          // 2: facing up
                if (it == cell_at_.end() || count == near_.size()) continue;
                const Cell& c = cells_[it->second];
                if (!(c.area > 0)) continue;
                const float inv = 1.0f / c.area, px = c.pos[0] * inv - foot[0], py = c.pos[1] * inv - foot[1], pz = c.pos[2] * inv - foot[2];
                const float h = 1.0f - (px * px + pz * pz) / (r * r);
                if (h <= 0 || py < -kBelow || py > kAbove) continue;
                Near& q = near_[count++];
                for (int k = 0; k < 3; ++k) q.rgb[k] = c.shown[k] * inv;
                const float lit = std::clamp((std::max({q.rgb[0], q.rgb[1], q.rgb[2]}) - 0.02f) / 0.08f, 0.0f, 1.0f);
                q.y = py; q.w = std::min(c.area, 1.5f * G * G) * h * h * (0.05f + 0.95f * lit);
                if (h > 0.25f) { if (py <= 1.5f) under = std::max(under, py); else over = std::min(over, py); }
            }
        }
        const float floor_ = under > -1e8f ? under : over;
        if (std::abs(floor_) > 1e8f) return false;
        double sum = 0, rgb[3] = {}, y = 0;
        for (size_t i = 0; i < count; ++i) {
            const Near& q = near_[i];
            const float u = 1.0f - (q.y - floor_) * (q.y - floor_) / (kStep * kStep);
            if (u <= 0) continue;
            const double w = static_cast<double>(q.w) * u;
            sum += w; y += w * (q.y + foot[1]);
            for (int k = 0; k < 3; ++k) rgb[k] += w * q.rgb[k];
        }
        if (sum < 1e-3) return false;
        for (int k = 0; k < 3; ++k) out.rgb[k] = static_cast<float>(rgb[k] / sum);
        out.floor_y = static_cast<float>(y / sum);
        return true;
    }

    // The hook: called once per ray-traced frame after the light list of the frame is complete. `luminous(tid, object)` is the
    // renderer's own verdict on a texture: 1 = a luminous name (finish_for(...).second), 2 = a lamp glow without one
    // (light_sources_lamp_glow; object null for sprites), 0 = neither; `unbudgeted` = the offline tool (everything at once).
    template <class Luminous>
    void apply(const gdl::scene::GuestRam& ram, const gdl::scene::SceneFrame& f, const gdl::scene::ViewState& v, gdl::scene::GeometryCache& geo,
               gdl::scene::TextureSource* tsrc, gdl::rt::Params& p, bool unbudgeted, Luminous&& luminous) {
        using namespace light_sources_detail;
        ++frame_;
        ++epoch_;
        unbudgeted = unbudgeted && !force_budget_;
        frame_baked_ = frame_hero_ = frame_flames_ = 0;
        constexpr unsigned budgets[] = {0, 4, 8, 16, 24};
        constexpr unsigned pt_budgets[] = {0, 40, 72, 128};
        const unsigned limit = std::min<unsigned>(gdl::rt::kMaxLights, p.pt_level > 0 ? pt_budgets[std::clamp(p.pt_level, 0, 3)]
                                                                                       : budgets[std::clamp(std::max(p.level, p.gi_level), 0, 4)]);
        if (!limit) return;
        // a smooth clock: the game time, eased, so a capture shown over several display frames still moves a little each
        const float gt = f.state.game_time + step_ * static_cast<float>(frame_);
        const float step = std::abs(gt - clock_) > 0.25f || frame_ == 1 ? gt - clock_ : (gt - clock_) * 0.5f;
        const float dt = std::clamp(step, 0.0f, 0.1f);
        clock_ += step;
        const float sxy = (v.xscale * v.yscale) < 0 ? -1.0f : 1.0f;
        const float facing_sign = -sxy * (det3(v.view_matrix) < 0 ? -1.0f : 1.0f);
        std::array<uint8_t, gdl::rt::kMaxLights> tag{};       // per light of the list: 1 emitter, 2 torch emitter, 4 hero, 8 baked
        std::array<uint32_t, gdl::rt::kMaxLights> ident{};
        const unsigned live_count = std::min<unsigned>(p.light_count, limit);

        // ---- the emitters drawn this frame (the batches and sprites gather_dynamic_lights turned into lights)
        frame_emitters_.clear();
        if (baked_ || flames_) {
            for (auto index : f.draw_order) {
                const SceneObject& o = f.objects[index];
                const Mesh* mesh = geo.get(ram, o);
                if (!mesh || mesh->tris.empty()) continue;
                for (const Run& run : runs_of(mesh)) {
                    uint32_t tid = run.tex;
                    if (o.tex_override && tid != kNoTexture && (o.tex_sel < -1 || (o.tex_sel >= 0 && (tid & 0xffff) == static_cast<unsigned>(o.tex_sel))))
                        tid = o.tex_override;
                    // 1: a luminous texture name; 2 (lightfix): a lamp glow without one (an additive draw of compact, bright,
                    // warm texels, the light gather_dynamic_lights already makes of it: temple-e1's hanging lanterns)
                    const int kind = tid == kNoTexture ? 0 : luminous(tid, &o);
                    if (!kind) continue;
                    FrameEmitter e;
                    mat_xform(o.model_view, run.centre, e.view);
                    mat_xform(o.world, run.centre, e.world);
                    e.key = (static_cast<uint64_t>(o.node) << 16) ^ static_cast<uint64_t>(&run - runs_of(mesh).data());
                    e.torch = kind == 2 ? 1 : torch_flag(ram, tsrc, tid);
                    e.lamp = kind == 2 ? 1 : 0;
                    if (debug_ && kind == 2 && frame_ <= 2)
                        std::fprintf(stderr, "lights: lamp glow without a luminous name: node %u tex %08x radius %.1f at %.1f %.1f %.1f\n", static_cast<unsigned>(o.node), tid, o.radius, e.world[0], e.world[1], e.world[2]);
                    e.tid = tid;
                    frame_emitters_.push_back(e);
                }
            }
            for (const SpriteNode& s : f.sprites) {
                if (!s.blit.address || luminous(s.blit.tex, static_cast<const SceneObject*>(nullptr)) != 1) continue;
                FrameEmitter e;
                std::copy_n(s.view_pos, 3, e.view);
                std::copy_n(s.world_pos, 3, e.world);
                e.key = (static_cast<uint64_t>(s.node) << 16) ^ 0xFFFFu;
                e.torch = torch_flag(ram, tsrc, s.blit.tex);
                e.tid = s.blit.tex;
                frame_emitters_.push_back(e);
            }
            for (const FrameEmitter& e : frame_emitters_) {
                auto [it, added] = emitters_.try_emplace(e.key);
                Emitter& m = it->second;
                if (added) { std::copy_n(e.world, 3, m.pos); m.torch = e.torch; m.lamp = e.lamp; dirty_ = dirty_ || baked_; continue; }
                if (e.torch && !m.torch) { m.torch = e.torch; dirty_ = dirty_ || baked_; }       // its names became readable after it was first seen
                float d2 = 0;
                for (int a = 0; a < 3; ++a) { const float d = e.world[a] - m.pos[a]; d2 += d * d; }
                if (d2 > 9.0f && !m.moved) { m.moved = 1; dirty_ = dirty_ || baked_; }   // carried or flying: not a source of the level
            }
            for (unsigned i = 0; i < live_count; ++i) {
                const float* lp = p.lights[i].position_range;
                const float tol = std::max(0.4f, 0.03f * lp[3]);
                for (const FrameEmitter& e : frame_emitters_) {
                    float d2 = 0;
                    for (int a = 0; a < 3; ++a) { const float d = e.view[a] - lp[a]; d2 += d * d; }
                    if (d2 > tol * tol) continue;
                    const auto it = emitters_.find(e.key);
                    const bool still = it != emitters_.end() && !it->second.moved;
                    tag[i] = static_cast<uint8_t>(1 | (e.torch && still ? 2 : 0));
                    ident[i] = hash32(static_cast<uint32_t>(e.key) ^ static_cast<uint32_t>(e.key >> 32));
                    break;
                }
            }
        }

        // ---- hero lights first: they are never pushed out by a baked light
        // [art-light] play (0x400F) and the level start (0x400B, the one capture that already shows the level: scene_relight.h
        // lit_as_play); with play alone the hero light faded in over a third of a second after every level start
        const bool play = f.state.game_state == 0x400fu || f.state.game_state == 0x400bu;
        if (hero_ && f.heroes_valid && play) hero_lights(f, v, p, limit, tag, dt);
        else for (Hero& h : heroes_) h = Hero{};

        // ---- the baked lights of the level
        if (baked_) {
            if (!level_read_) scan(ram, f, geo, tsrc, facing_sign, unbudgeted);      // (read_level did it at the start of the frame)
            level_read_ = false;
            rebuild(unbudgeted);
            baked_lights(v, p, limit, live_count, tag, ident, dt);
        }

        // ---- living flames: torch-class lights breathe, shift colour temperature, and lean with wind gusts
        if (flames_) {
            const SceneWind& wind = scene_wind();
            const float wind_mag = std::min(wind.speed, 3.0f) * 0.42f;
            for (unsigned i = 0; i < p.light_count; ++i) {
                const bool is_torch = (tag[i] & 2) != 0;
                const bool is_warm_lamp = !is_torch && (tag[i] & 1) != 0 && p.lights[i].color_intensity[0] > p.lights[i].color_intensity[2] * 1.15f;
                if (!is_torch && !is_warm_lamp) continue;
                gdl::rt::DynamicLight& l = p.lights[i];
                const uint32_t id = ident[i];
                const float t0 = clock_ + hash01(id) * 64.0f;
                float world_pos[3];
                mat_xform(v.cam_matrix, l.position_range, world_pos);
                const float gust = scene_wind_gust(clock_, world_pos[0], world_pos[2]);
                if (is_torch) {
                    // slow breath, faster lick, and a low draft swell; gusts whip the flame harder
                    const float gust_boost = 0.85f + 0.55f * gust;
                    const float n = 0.52f * vnoise(t0 * 2.1f, id) + 0.33f * vnoise(t0 * 5.6f, id ^ 0x51ED27u) + 0.15f * vnoise(t0 * 0.65f, id ^ 0xA53C9u);
                    const float var = (0.85f + 0.45f * hash01(id ^ 0x77u)) * gust_boost * n;
                    l.color_intensity[3] *= std::max(0.45f, 1.0f + tune_.flame_amp * var);
                    // blackbody colour-temperature shift: dips deepen into rich ember orange-red, flares brighten golden
                    const float temp = std::clamp(tune_.flame_temp * var, -0.35f, 0.35f);
                    l.color_intensity[0] = std::max(0.01f, l.color_intensity[0] * (1.0f + 0.06f * temp));
                    l.color_intensity[1] = std::max(0.01f, l.color_intensity[1] * (1.0f + 0.45f * temp));
                    l.color_intensity[2] = std::max(0.01f, l.color_intensity[2] * (1.0f + 0.90f * temp));
                    // position wander + downwind lean so RT shadows and volumetric fog sway organically across stone walls
                    const float r = tune_.flame_move * l.position_range[3];
                    const float lean = r * (0.40f + 0.95f * gust) * wind_mag;
                    const float world_step[3] = {
                        r * vnoise(t0 * 1.8f, id ^ 0x1111u) * gust_boost + wind.dir[0] * lean,
                        r * (0.85f * vnoise(t0 * 2.4f, id ^ 0x2222u) - 0.15f * gust * wind_mag),
                        r * vnoise(t0 * 2.0f, id ^ 0x3333u) * gust_boost + wind.dir[1] * lean};
                    float view_step[3];
                    mat_rotate(v.view_matrix, world_step, view_step);
                    for (int a = 0; a < 3; ++a) l.position_range[a] += view_step[a];
                    ++frame_flames_;
                } else {
                    // hanging lantern / warm brazier: gentle slow pendulum sway in drafts, subtle breath
                    const float sway = std::sin(t0 * 1.15f + hash01(id ^ 0x4444u) * 6.2831f) * (0.35f + 0.65f * gust);
                    const float r = tune_.flame_move * 0.38f * l.position_range[3];
                    const float world_step[3] = {wind.dir[0] * r * sway, 0.0f, wind.dir[1] * r * sway};
                    float view_step[3];
                    mat_rotate(v.view_matrix, world_step, view_step);
                    for (int a = 0; a < 3; ++a) l.position_range[a] += view_step[a];
                    l.color_intensity[3] *= 1.0f + 0.045f * vnoise(t0 * 1.2f, id ^ 0x9999u);
                }
            }
        }
        if (debug_ && (frame_ <= 2 || frame_ % 120 == 0))
            std::fprintf(stderr, "lights: frame %llu list %u (live %u, baked %u, hero %u, flames %u) inventory %u of %u pools (flat %u big %u small %u blocked %u merged %u attached %u) "
                                 "cells %u hot %u median %.2f threshold %.2f scanned %u objects %llu texels %.1f ms emitters %zu\n",
                         static_cast<unsigned long long>(frame_), p.light_count, live_count, frame_baked_, frame_hero_, frame_flames_, stats_.lights, stats_.pools,
                         stats_.flat, stats_.big, stats_.small, stats_.blocked, stats_.merged, stats_.attached, stats_.cells, stats_.hot_cells, stats_.median, stats_.hot,
                         scanned_, static_cast<unsigned long long>(texels_), scan_ms_, emitters_.size());
        if (!dump_.empty()) dump(v, p, tag);
    }

private:
    struct Run { float centre[3] = {}; uint32_t tex = 0; };
    struct FrameEmitter { float view[3] = {}, world[3] = {}; uint64_t key = 0; uint32_t tid = 0; uint8_t torch = 0, lamp = 0; };
    struct Hero { float pos[3] = {}; float level = 0; bool live = false; float up[3] = {}, height = 0; };
    struct Live {                 // a baked light as shown: eased towards the inventory's values, so a rebuild cannot pop
        BakedLight b;
        float pos[3] = {};
        float level = 0;          // 0..1 fade
        bool gone = false;
        // the emitter's own light, learnt while it is drawn
        float seen_rgb[3] = {}, seen_energy = 0, seen_range = 0;
    };

    int baked_ = 0, hero_ = 0, flames_ = 0;
    bool debug_ = false, dirty_ = false, force_budget_ = false, scan_behind_ = false, level_read_ = false;
    uint64_t epoch_ = 0;          // frames since the level began (flush): what exists on the first one appears without a fade
    uint32_t builds_ = 0;         // inventories taken since then
    std::string dump_;
    LightTune tune_;
    uint64_t frame_ = 0, built_at_ = 0, texels_ = 0;
    float clock_ = 0, step_ = 0;
    double scan_ms_ = 0;
    uint32_t scanned_ = 0, frame_baked_ = 0, frame_hero_ = 0, frame_flames_ = 0;
    std::vector<light_sources_detail::Cell> cells_;
    std::unordered_map<uint64_t, uint32_t> cell_at_;
    std::unordered_set<uint64_t> solid_, seen_;
    std::vector<uint64_t> solid_list_;
    std::unordered_map<uint64_t, light_sources_detail::Emitter> emitters_;
    std::unordered_map<const gdl::scene::Mesh*, std::vector<Run>> runs_;
    std::unordered_map<uint32_t, std::vector<uint8_t>> tex_flags_;
    std::unordered_map<uint32_t, std::vector<std::string>> tex_names_;    // dump only
    std::unordered_map<uint32_t, uint64_t> tex_retry_;                    // model -> frame its names were last found unreadable
    std::vector<FrameEmitter> frame_emitters_;
    std::vector<Live> lights_;
    std::future<light_sources_detail::BuildResult> job_;
    BuildStats stats_;
    std::array<Hero, 4> heroes_{};

    // the batches of a mesh as the renderer splits them (texture, light map, second texture): centre of each
    const std::vector<Run>& runs_of(const gdl::scene::Mesh* mesh) {
        auto [it, added] = runs_.try_emplace(mesh);
        if (!added) return it->second;
        using namespace gdl::scene;
        std::vector<Run>& out = it->second;
        uint32_t tex = 0, tex2 = 0;
        int32_t lm = 0;
        uint8_t mode2 = 0, param2 = 0, env2 = 0;
        unsigned n = 0;
        for (const MeshTri& t : mesh->tris) {
            const bool two = t.tex2 != kNoTexture && (t.tex2_mode <= 7 || t.tex2_mode == 9 || t.tex2_mode == 10);
            const uint32_t t2 = two ? t.tex2 : kNoTexture;
            const uint8_t m2 = two ? t.tex2_mode : 0xFF, p2 = two ? t.tex2_param : 0, e2 = two ? t.tex2_env : 0;
            if (!n || t.tex != tex || t.lightmap != lm || t2 != tex2 || m2 != mode2 || p2 != param2 || e2 != env2) {
                out.emplace_back();
                out.back().tex = tex = t.tex;
                lm = t.lightmap; tex2 = t2; mode2 = m2; param2 = p2; env2 = e2;
                n = 0;
            }
            ++n;
            for (int a = 0; a < 3; ++a) {
                const float c = (mesh->pos[3 * t.i0 + a] + mesh->pos[3 * t.i1 + a] + mesh->pos[3 * t.i2 + a]) / 3.f;
                out.back().centre[a] += (c - out.back().centre[a]) / static_cast<float>(n);
            }
        }
        return out;
    }
    uint8_t torch_flag(const gdl::scene::GuestRam& ram, gdl::scene::TextureSource* tsrc, uint32_t tid) {
        if (!tsrc || tid == gdl::scene::kNoTexture) return 0;
        auto it = tex_flags_.find(tid >> 16);
        if (it == tex_flags_.end()) {
            if (const auto r = tex_retry_.find(tid >> 16); r != tex_retry_.end() && frame_ - r->second < 30) return 0;
            const auto names = tsrc->texture_names(ram, tid >> 16);
            if (names.empty()) { tex_retry_[tid >> 16] = frame_; return 0; }      // not readable yet: not kept, asked again
            it = tex_flags_.try_emplace(tid >> 16).first;
            for (const auto& name : names) it->second.push_back(light_sources_detail::torch_class(name));
            if (!dump_.empty()) tex_names_[tid >> 16] = names;
        }
        const size_t index = tid & 0xffff;
        return index < it->second.size() ? it->second[index] : 0;
    }

    void add_sample(const float pos[3], const float nrm[3], const uint8_t* texel, float area) {
        using namespace light_sources_detail;
        const float G = tune_.cell;
        const int32_t x = static_cast<int32_t>(std::floor(pos[0] / G)), y = static_cast<int32_t>(std::floor(pos[1] / G)), z = static_cast<int32_t>(std::floor(pos[2] / G));
        const float ax = std::abs(nrm[0]), ay = std::abs(nrm[1]), az = std::abs(nrm[2]);
        const uint32_t facing = ax >= ay && ax >= az ? (nrm[0] < 0 ? 1u : 0u) : ay >= az ? (nrm[1] < 0 ? 3u : 2u) : (nrm[2] < 0 ? 5u : 4u);
        const uint64_t key = cell_key(x, y, z, facing);
        auto [it, added] = cell_at_.try_emplace(key, static_cast<uint32_t>(cells_.size()));
        if (added) { cells_.emplace_back(); Cell& c = cells_.back(); c.x = x; c.y = y; c.z = z; c.facing = facing; }
        Cell& c = cells_[it->second];
        const float level = static_cast<float>(std::max({texel[0], texel[1], texel[2]})) * (1.0f / 255.0f);
        c.area += area; c.level += level * area; c.peak = std::max(c.peak, level);
        for (int a = 0; a < 3; ++a) { c.pos[a] += pos[a] * area; c.nrm[a] += nrm[a] * area; c.shown[a] += static_cast<float>(texel[a]) * (area / 255.0f); }
        if (std::max({texel[0], texel[1], texel[2]}) < 250 || c.rgb_w <= 0) {
            static const std::array<float, 256> lut = [] { std::array<float, 256> t{}; for (int i = 0; i < 256; ++i) t[i] = srgb_linear(static_cast<float>(i) / 255.0f); return t; }();
            const float w = area * (0.05f + level);
            for (int a = 0; a < 3; ++a) c.rgb[a] += lut[texel[a]] * w;
            c.rgb_w += w;
        }
        const uint64_t place = cell_key(x, y, z, 7);
        if (solid_.insert(place).second) solid_list_.push_back(place);
    }

    // put the light-map texels of one world object back on its triangles
    void scan_object(const gdl::scene::GuestRam& ram, const gdl::scene::SceneObject& o, const gdl::scene::Mesh& mesh, gdl::scene::TextureSource* tsrc, float facing_sign) {
        using namespace gdl::scene;
        std::vector<Image> maps(mesh.lightmaps.size());
        std::vector<uint8_t> state(mesh.lightmaps.size(), 0);      // 0 not read, 1 read, 2 missing
        const size_t nv = mesh.vertex_count();
        if (mesh.uv2.size() < nv * 2 || mesh.pos.size() < nv * 3) return;
        for (const MeshTri& t : mesh.tris) {
            if (t.lightmap < 0 || static_cast<size_t>(t.lightmap) >= maps.size() || t.i0 >= nv || t.i1 >= nv || t.i2 >= nv) continue;
            uint8_t& got = state[t.lightmap];
            Image& img = maps[t.lightmap];
            if (!got) got = tsrc->load_lightmap(ram, mesh.lightmaps[t.lightmap], img) && img.width && img.height && img.rgba.size() >= size_t(img.width) * img.height * 4 ? 1 : 2;
            if (got != 1) continue;
            float P[3][3];
            const uint32_t idx[3] = {t.i0, t.i1, t.i2};
            for (int k = 0; k < 3; ++k) mat_xform(o.world, &mesh.pos[3 * idx[k]], P[k]);
            const float e1[3] = {P[1][0] - P[0][0], P[1][1] - P[0][1], P[1][2] - P[0][2]}, e2[3] = {P[2][0] - P[0][0], P[2][1] - P[0][1], P[2][2] - P[0][2]};
            float n[3] = {e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0]};
            const float len = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
            if (!(len > 1e-5f)) continue;
            const float world_area = 0.5f * len;
            // front = counter-clockwise on screen, y up (the renderer's winding rule): i0 i1 i2 when the sign is set
            const float flip = facing_sign * ((t.cull && !t.sign) ? -1.0f : 1.0f) / len;
            for (float& c : n) c *= flip;
            const float s = static_cast<float>(std::max(img.width, img.height)) / 256.0f;
            const float a[2] = {mesh.uv2[2 * t.i0] * s, mesh.uv2[2 * t.i0 + 1] * s}, b[2] = {mesh.uv2[2 * t.i1] * s, mesh.uv2[2 * t.i1 + 1] * s},
                        c[2] = {mesh.uv2[2 * t.i2] * s, mesh.uv2[2 * t.i2 + 1] * s};
            // corrupt guest UVs (NaN/inf/huge) would make the float->int casts below undefined
            bool uv_ok = true;
            for (const float* q : {a, b, c}) uv_ok = uv_ok && std::abs(q[0]) <= 1e9f && std::abs(q[1]) <= 1e9f;
            if (!uv_ok) continue;
            const float den = (b[0] - a[0]) * (c[1] - a[1]) - (c[0] - a[0]) * (b[1] - a[1]);
            auto texel = [&](int x, int y) {
                return &img.rgba[(static_cast<size_t>(std::clamp(y, 0, img.height - 1)) * img.width + static_cast<size_t>(std::clamp(x, 0, img.width - 1))) * 4];
            };
            unsigned placed = 0;
            if (std::abs(den) > 1e-3f) {
                const int x0 = static_cast<int>(std::floor(std::min({a[0], b[0], c[0]}))), x1 = static_cast<int>(std::ceil(std::max({a[0], b[0], c[0]})));
                const int y0 = static_cast<int>(std::floor(std::min({a[1], b[1], c[1]}))), y1 = static_cast<int>(std::ceil(std::max({a[1], b[1], c[1]})));
                if (x1 - x0 <= 512 && y1 - y0 <= 512) {
                    const float per_texel = world_area / (0.5f * std::abs(den));
                    // a texel wider than a grid cell is spread over the cells it covers (terrain with coarse maps)
                    const int sub = std::clamp(static_cast<int>(std::ceil(std::sqrt(per_texel) * 1.3f / tune_.cell)), 1, 6);
                    const float inv_sub = 1.0f / static_cast<float>(sub), part = per_texel * inv_sub * inv_sub;
                    for (int y = y0; y < y1; ++y) for (int x = x0; x < x1; ++x) {
                        const uint8_t* value = texel(x, y);
                        for (int j = 0; j < sub; ++j) for (int i = 0; i < sub; ++i) {
                            const float px = static_cast<float>(x) + (static_cast<float>(i) + 0.5f) * inv_sub, py = static_cast<float>(y) + (static_cast<float>(j) + 0.5f) * inv_sub;
                            const float w1 = ((px - a[0]) * (c[1] - a[1]) - (c[0] - a[0]) * (py - a[1])) / den;
                            const float w2 = ((b[0] - a[0]) * (py - a[1]) - (px - a[0]) * (b[1] - a[1])) / den;
                            const float w0 = 1.0f - w1 - w2;
                            if (w0 < -1e-3f || w1 < -1e-3f || w2 < -1e-3f) continue;
                            const float pos[3] = {w0 * P[0][0] + w1 * P[1][0] + w2 * P[2][0], w0 * P[0][1] + w1 * P[1][1] + w2 * P[2][1], w0 * P[0][2] + w1 * P[1][2] + w2 * P[2][2]};
                            add_sample(pos, n, value, part);
                            ++placed;
                        }
                    }
                }
            }
            if (!placed) {       // smaller than a texel: its centre
                const float pos[3] = {(P[0][0] + P[1][0] + P[2][0]) / 3.f, (P[0][1] + P[1][1] + P[2][1]) / 3.f, (P[0][2] + P[1][2] + P[2][2]) / 3.f};
                add_sample(pos, n, texel(static_cast<int>((a[0] + b[0] + c[0]) / 3.f), static_cast<int>((a[1] + b[1] + c[1]) / 3.f)), world_area);
                ++placed;
            }
            texels_ += placed;
        }
    }

    // world objects not read yet: the drawn ones and the level around the camera (rt_world)
    void scan(const gdl::scene::GuestRam& ram, const gdl::scene::SceneFrame& f, gdl::scene::GeometryCache& geo, gdl::scene::TextureSource* tsrc, float facing_sign, bool unbudgeted) {
        using namespace gdl::scene;
        if (!tsrc) return;
        const auto t0 = std::chrono::steady_clock::now();
        bool out_of_time = false;
        auto visit = [&](const SceneObject& o) {
            if (out_of_time || (o.mesh_type != 7 && o.path != kPathMesh)) return;
            const uint64_t key = (static_cast<uint64_t>(o.node) << 32) | o.obj_id;
            if (seen_.count(key) || o.step > 0.01f) return;      // a light-mapped object on the move (a lift, a door) is read once it rests
            const Mesh* mesh = geo.get(ram, o);
            seen_.insert(key);
            if (mesh && !mesh->lightmaps.empty() && !mesh->tris.empty()) {
                scan_object(ram, o, *mesh, tsrc, facing_sign);
                ++scanned_;
                dirty_ = true;
            }
            if (!unbudgeted && std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t0).count() > tune_.budget_ms) out_of_time = true;
        };
        for (auto index : f.draw_order) visit(f.objects[index]);
        if (f.rt_world) for (const SceneObject& o : *f.rt_world) visit(o);
        scan_ms_ += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        scan_behind_ = out_of_time;       // more objects wait: an inventory built now would show half-read pools
    }

    void rebuild(bool unbudgeted) {
        using namespace light_sources_detail;
        auto take = [&](BuildResult&& r) {
            stats_ = r.stats;
            // keep what is shown: a light of the new inventory continues the nearest old one
            std::vector<Live> next;
            next.reserve(r.lights.size());
            std::vector<uint8_t> used(lights_.size(), 0);
            for (const BakedLight& b : r.lights) {
                Live l;
                l.b = b;
                std::copy_n(b.pos, 3, l.pos);
                l.level = builds_ || epoch_ > 1 ? 0.0f : 1.0f;   // what the level's first frame knows is there from the start; later finds fade in
                float best = 0.5f * b.range;
                int pick = -1;
                for (size_t i = 0; i < lights_.size(); ++i) {
                    if (used[i] || lights_[i].gone) continue;
                    float d2 = 0;
                    for (int a = 0; a < 3; ++a) { const float d = lights_[i].b.pos[a] - b.pos[a]; d2 += d * d; }
                    if (d2 < best * best) { best = std::sqrt(d2); pick = static_cast<int>(i); }
                }
                if (pick >= 0) {
                    used[pick] = 1;
                    const Live& old = lights_[pick];
                    l.level = old.level;
                    std::copy_n(old.pos, 3, l.pos);
                    std::copy_n(old.seen_rgb, 3, l.seen_rgb); l.seen_energy = old.seen_energy; l.seen_range = old.seen_range;
                    l.b.id = old.b.id;
                }
                next.push_back(l);
            }
            for (size_t i = 0; i < lights_.size(); ++i)
                if (!used[i] && lights_[i].level > 0.02f) { next.push_back(lights_[i]); next.back().gone = true; }
            lights_ = std::move(next);
            ++builds_;
        };
        if (unbudgeted) {
            if (!dirty_) return;
            dirty_ = false;
            take(build_lights(cells_, solid_list_, static_emitters(), tune_));
            return;
        }
        if (job_.valid()) {
            if (job_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
            take(job_.get());
        }
        if (!dirty_ || scan_behind_ || (built_at_ && frame_ - built_at_ < 20)) return;
        dirty_ = false;
        built_at_ = frame_;
        job_ = std::async(std::launch::async, build_lights, cells_, solid_list_, static_emitters(), tune_);
    }
    std::vector<light_sources_detail::Emitter> static_emitters() const {
        std::vector<light_sources_detail::Emitter> out;
        out.reserve(emitters_.size());
        for (const auto& e : emitters_) out.push_back(e.second);
        // the map's order is not the same from run to run: the build must not depend on it
        std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return std::lexicographical_compare(a.pos, a.pos + 3, b.pos, b.pos + 3); });
        return out;
    }

    static float score_of(const gdl::rt::DynamicLight& l) {
        const float range = l.position_range[3];
        const float d = std::hypot(l.position_range[0], l.position_range[1], l.position_range[2]);
        return l.color_intensity[3] * std::max({l.color_intensity[0], l.color_intensity[1], l.color_intensity[2]}) * range / (d + range);
    }
    // a slot for a new light: a free one, or (displace) the weakest light of the frame that is not one of ours; returns limit
    // when there is none
    static unsigned slot_for(gdl::rt::Params& p, unsigned limit, const std::array<uint8_t, gdl::rt::kMaxLights>& tag, bool displace) {
        if (p.light_count < limit) return p.light_count++;
        unsigned slot = limit;
        float low = 1e30f;
        if (displace)
            for (unsigned i = 0; i < limit; ++i) {
                if (tag[i] & (4 | 8)) continue;
                const float s = score_of(p.lights[i]);
                if (s < low) { low = s; slot = i; }
            }
        return slot;
    }

    void hero_lights(const gdl::scene::SceneFrame& f, const gdl::scene::ViewState& v, gdl::rt::Params& p, unsigned limit,
                     std::array<uint8_t, gdl::rt::kMaxLights>& tag, float dt) {
        using namespace gdl::scene;
        // warm white leaning to the class: warrior ember, valkyrie ice, wizard violet, archer green, dwarf amber, knight steel,
        // sorceress magenta, jester lime
        static const float tint[8][3] = {{1.00f, 0.52f, 0.30f}, {0.60f, 0.82f, 1.00f}, {0.66f, 0.56f, 1.00f}, {0.55f, 1.00f, 0.50f},
                                         {1.00f, 0.74f, 0.30f}, {0.78f, 0.86f, 1.00f}, {1.00f, 0.50f, 0.86f}, {0.86f, 1.00f, 0.40f}};
        static const float warm[3] = {1.00f, 0.84f, 0.62f};
        const float strength = tune_.hero_energy * (hero_ >= 2 ? 1.8f : 1.0f) * light_sources_mood_scale();
        unsigned displaced = 0;
        for (unsigned i = 0; i < 4; ++i) {
            const SceneHero& h = f.heroes[i];
            Hero& s = heroes_[i];
            const bool live = h.present && h.health > 0.0f && h.node != 0;
            if (live) {
                // chest: the body centre, a little up along the body
                float up[3] = {h.centre[0] - h.feet[0], h.centre[1] - h.feet[1], h.centre[2] - h.feet[2]};
                const float ul = std::sqrt(up[0] * up[0] + up[1] * up[1] + up[2] * up[2]);
                float want[3];
                for (int a = 0; a < 3; ++a) s.up[a] = up[a];
                s.height = h.height;
                for (int a = 0; a < 3; ++a) want[a] = h.centre[a] + (ul > 0.5f ? up[a] / ul * tune_.hero_lift : 0.0f);
                float d2 = 0;
                for (int a = 0; a < 3; ++a) { const float d = want[a] - s.pos[a]; d2 += d * d; }
                if (!s.live || d2 > 50.0f * 50.0f) std::copy_n(want, 3, s.pos);      // new, or carried off by a teleporter
                else { const float k = 1.0f - std::exp(-dt / tune_.hero_follow); for (int a = 0; a < 3; ++a) s.pos[a] += (want[a] - s.pos[a]) * k; }
            }
            if (epoch_ <= 1) s.level = live ? 1.0f : 0.0f;
            else s.level = std::clamp(s.level + (live ? dt * 3.0f : -dt * 2.0f), 0.0f, 1.0f);
            s.live = live || s.level > 0.0f;
            if (!(s.level > 0.0f) || !(strength > 0.0f)) continue;
            // a full list (the direct tiers hold 4..24 lights): a hero light may take the place of the frame's weakest light,
            // for at most a quarter of the list; the lights of the frame's own effects keep the rest
            const bool full = p.light_count >= limit;
            const unsigned slot = slot_for(p, limit, tag, displaced < std::max(1u, limit / 4));
            if (slot >= limit) continue;
            if (full) ++displaced;
            gdl::rt::DynamicLight& l = p.lights[slot];
            l = gdl::rt::DynamicLight{};
            mat_xform(v.view_matrix, s.pos, l.position_range);
            l.position_range[3] = tune_.hero_range;
            const int kind = h.kind >= 0 && h.kind < 8 ? h.kind : -1;
            for (int a = 0; a < 3; ++a) l.color_intensity[a] = kind < 0 ? warm[a] : warm[a] + (tint[kind][a] - warm[a]) * tune_.hero_tint;
            l.color_intensity[3] = strength * s.level * s.level * (3.0f - 2.0f * s.level);
            tag[slot] = 4;
            ++frame_hero_;
        }
    }

    void baked_lights(const gdl::scene::ViewState& v, gdl::rt::Params& p, unsigned limit, unsigned live_count, std::array<uint8_t, gdl::rt::kMaxLights>& tag,
                      std::array<uint32_t, gdl::rt::kMaxLights>& ident, float dt) {
        using namespace gdl::scene;
        struct Pick { float score; uint32_t index; float view[3], rgb[3], energy, range; };
        std::vector<Pick> picks;
        picks.reserve(lights_.size());
        const float ease = 1.0f - std::exp(-dt * 5.0f);
        for (size_t i = 0; i < lights_.size(); ++i) {
            Live& l = lights_[i];
            for (int a = 0; a < 3; ++a) l.pos[a] += (l.b.pos[a] - l.pos[a]) * ease;
            l.level = std::clamp(l.level + (l.gone ? -dt * 2.0f : dt * 2.0f), 0.0f, 1.0f);
            if (!(l.level > 0.0f)) continue;
            Pick k;
            k.index = static_cast<uint32_t>(i);
            mat_xform(v.view_matrix, l.pos, k.view);
            std::copy_n(l.b.rgb, 3, k.rgb);
            k.energy = l.b.energy; k.range = l.b.range;
            // A pool with an emitter in it. The emitter's own light (short and bright: the flame) is in the list while the
            // emitter is drawn and is left as it is; this light adds the wide part the baked pool shows, from the same point.
            // When the emitter is not drawn (behind the camera, culled) its own light is missing from the list: a stand-in
            // with the values it had when last seen keeps the source burning, so nothing goes out at the picture's edge.
            int live = -1;
            float best = l.b.attached ? std::max(4.0f, 0.3f * k.range) : 0.3f * k.range;
            for (unsigned j = 0; j < live_count; ++j) {
                if (!(tag[j] & 1)) continue;
                const float* lp = p.lights[j].position_range;
                float d2 = 0;
                for (int a = 0; a < 3; ++a) { const float d = lp[a] - k.view[a]; d2 += d * d; }
                if (d2 < best * best) { best = std::sqrt(d2); live = static_cast<int>(j); }
            }
            if (!l.b.attached && live >= 0) continue;      // an emitter the inventory does not know yet stands in this pool
            Pick own = k;
            bool with_own = false;
            if (l.b.attached) {
                k.energy *= l.b.own_only ? tune_.lamp_wide : tune_.attached;   // [art-light] a poolless lamp's own wide part
                if (live >= 0) {
                    const gdl::rt::DynamicLight& o = p.lights[live];
                    std::copy_n(o.color_intensity, 3, l.seen_rgb); l.seen_energy = o.color_intensity[3]; l.seen_range = o.position_range[3];
                    ident[live] = l.b.id;                  // one flame, one flicker
                } else if (l.seen_energy > 0) {
                    std::copy_n(l.seen_rgb, 3, own.rgb); own.energy = l.seen_energy; own.range = l.seen_range;
                    with_own = true;
                }
            }
            // [art-light] a poolless lamp's wide part takes the colour of its own light (seen while drawn), not the map's
            if (l.b.own_only && l.seen_energy > 0) {
                const float pk = std::max({l.seen_rgb[0], l.seen_rgb[1], l.seen_rgb[2]});
                if (pk > 1e-4f) for (int a = 0; a < 3; ++a) k.rgb[a] = l.seen_rgb[a] / pk;
            }
            const float d = std::hypot(k.view[0], k.view[1], k.view[2]);
            const float fade = std::clamp((tune_.view_far - d) / (0.25f * tune_.view_far), 0.0f, 1.0f) * l.level * l.level * (3.0f - 2.0f * l.level);
            for (Pick* q : {&k, &own}) {
                if (q == &own && !with_own) continue;
                if (q == &k && l.b.own_only && !(tune_.lamp_wide > 0.0f)) continue;   // lightfix: a poolless lamp had no wide part

                if (q->view[2] + q->range * 2.5f <= 0) continue;                 // wholly behind the camera
                q->energy *= fade;
                q->score = q->energy * std::max({q->rgb[0], q->rgb[1], q->rgb[2]}) * q->range / (d + q->range);
                if (q->score > 0) picks.push_back(*q);
            }
        }
        std::sort(picks.begin(), picks.end(), [&](const Pick& a, const Pick& b) { return a.score != b.score ? a.score > b.score : lights_[a.index].b.id < lights_[b.index].b.id; });
        // the best of them, and the last ones fade towards the first that is left out: the set changes without a pop
        const unsigned cap = std::max(1u, static_cast<unsigned>(static_cast<float>(limit) * tune_.share));
        const float cut = picks.size() > cap ? picks[cap].score : 0.0f;
        for (unsigned i = 0; i < picks.size() && i < cap; ++i) {
            Pick& k = picks[i];
            const float w = cut > 0 ? std::clamp((k.score / cut - 1.0f) / 0.35f, 0.0f, 1.0f) : 1.0f;
            if (w < 0.02f) break;
            const unsigned slot = slot_for(p, limit, tag, false);     // free slots only: a baked light never puts out a light of the frame
            if (slot >= limit) break;
            gdl::rt::DynamicLight& d = p.lights[slot];
            d = gdl::rt::DynamicLight{};
            std::copy_n(k.view, 3, d.position_range);
            d.position_range[3] = k.range;
            std::copy_n(k.rgb, 3, d.color_intensity);
            d.color_intensity[3] = k.energy * w;
            const Live& l = lights_[k.index];
            tag[slot] = static_cast<uint8_t>(8 | (l.b.attached ? 1 : 0) | (l.b.attached && l.b.torch ? 2 : 0));
            ident[slot] = l.b.id;
            ++frame_baked_;
        }
        lights_.erase(std::remove_if(lights_.begin(), lights_.end(), [](const Live& l) { return l.gone && !(l.level > 0.0f); }), lights_.end());
    }

    // one line per light of the frame: kind, screen x y (0..1 of the picture), view depth, range on screen, colour, energy, range
    void dump(const gdl::scene::ViewState& v, const gdl::rt::Params& p, const std::array<uint8_t, gdl::rt::kMaxLights>& tag) const {
        FILE* out = std::fopen(dump_.c_str(), "wb");
        if (!out) return;
        std::fprintf(out, "# frame %llu lights %u inventory %u pools %u flat %u big %u small %u blocked %u sunlit %u merged %u attached %u median %.3f threshold %.3f p90 %.3f bright %.3f scanned %u texels %llu scan_ms %.2f cells %u emitters %zu\n",
                     static_cast<unsigned long long>(frame_), p.light_count, stats_.lights, stats_.pools, stats_.flat, stats_.big, stats_.small, stats_.blocked, stats_.sunlit, stats_.merged,
                     stats_.attached, stats_.median, stats_.hot, stats_.p90, stats_.bright, scanned_, static_cast<unsigned long long>(texels_), scan_ms_, stats_.cells, emitters_.size());
        for (const Hero& h : heroes_)
            if (h.live) std::fprintf(out, "# hero %.2f %.2f %.2f up %.2f %.2f %.2f height %.2f level %.2f\n", h.pos[0], h.pos[1], h.pos[2], h.up[0], h.up[1], h.up[2], h.height, h.level);
        {   // the emitter textures of the frame and their class
            std::vector<uint32_t> tids;
            for (const FrameEmitter& e : frame_emitters_) tids.push_back(e.tid);
            std::sort(tids.begin(), tids.end());
            tids.erase(std::unique(tids.begin(), tids.end()), tids.end());
            for (uint32_t tid : tids) {
                const auto it = tex_names_.find(tid >> 16);
                const char* name = it != tex_names_.end() && (tid & 0xffff) < it->second.size() ? it->second[tid & 0xffff].c_str() : "?";
                std::fprintf(out, "# emitter %s %s\n", name, light_sources_detail::torch_class(name) ? "torch" : "other");
            }
        }
        for (unsigned i = 0; i < p.light_count; ++i) {
            const gdl::rt::DynamicLight& l = p.lights[i];
            const float* q = l.position_range;
            const char* kind = (tag[i] & 4) ? "hero" : (tag[i] & 8) ? ((tag[i] & 2) ? "baked_torch" : (tag[i] & 1) ? "baked_emitter" : "baked") : (tag[i] & 2) ? "torch" : (tag[i] & 1) ? "emitter" : "other";
            const float z = std::max(q[2], 1e-3f);
            const float sx = (q[0] * p.viewp[0] / z + p.viewp[2]) / std::max(p.screen[0], 1.0f), sy = 1.0f - (q[1] * p.viewp[1] / z + p.viewp[3]) / std::max(p.screen[1], 1.0f);
            const float sr = q[3] * std::abs(p.viewp[0]) / z / std::max(p.screen[0], 1.0f);
            std::fprintf(out, "%s %.5f %.5f %.2f %.5f %.3f %.3f %.3f %.3f %.2f %d\n", kind, sx, sy, q[2], sr, l.color_intensity[0], l.color_intensity[1], l.color_intensity[2],
                         l.color_intensity[3], q[3], q[2] > 0 ? 1 : 0);
        }
        // the whole inventory: screen position and depth of the source and of the pool it came from, then world values
        auto screen = [&](const float world[3], float s[3]) {
            float q[3];
            gdl::scene::mat_xform(v.view_matrix, world, q);
            const float z = std::max(q[2], 1e-3f);
            s[0] = (q[0] * p.viewp[0] / z + p.viewp[2]) / std::max(p.screen[0], 1.0f);
            s[1] = 1.0f - (q[1] * p.viewp[1] / z + p.viewp[3]) / std::max(p.screen[1], 1.0f);
            s[2] = q[2];
        };
        for (const Live& l : lights_) {
            float a[3], b[3];
            screen(l.b.pos, a);
            screen(l.b.pool, b);
            std::fprintf(out, "src %.5f %.5f %.2f %.5f %.5f %.2f %d %d %.2f %.3f\n", a[0], a[1], a[2], b[0], b[1], b[2], l.b.attached, l.b.torch, l.b.range, l.b.energy);
        }
        for (const Live& l : lights_)
            std::fprintf(out, "inv %.2f %.2f %.2f pool %.2f %.2f %.2f half %.2f lift %.2f range %.2f energy %.3f contrast %.3f rgb %.3f %.3f %.3f attached %d torch %d id %08X\n",
                         l.b.pos[0], l.b.pos[1], l.b.pos[2], l.b.pool[0], l.b.pool[1], l.b.pool[2], l.b.half, l.b.lift, l.b.range, l.b.energy, l.b.contrast, l.b.rgb[0], l.b.rgb[1],
                         l.b.rgb[2], l.b.attached, l.b.torch, l.b.id);
        std::fclose(out);
    }
};

} // namespace gdl::scene_render
