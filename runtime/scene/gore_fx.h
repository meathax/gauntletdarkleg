#pragma once
// Next-generation gore effects (docs/NEXTGEN_GORE.md sections 6 and 8): plain data records the gore tracker
// (scene_gore.cpp) emits and the scene renderer (scene_render/gore_fx_draw.inl) draws. Dependency-free on purpose:
// only <cstdint>, <cstddef> and <vector>. Every record is closed form in game time (`born` + its own motion), so an
// interpolated frame never needs history and nothing here ever touches guest RAM.
//
// Ownership: records are written by gore-core (GoreState::fx), read-only for the renderer. Every vector is bounded
// (GoreFx::kMax*); push through GoreFx::add(), which drops the record when the vector is full (resource priority 5..7
// of the spec: decorative records lose first, so emit them last).

#include <cstddef>
#include <cstdint>
#include <vector>

namespace gdl::scene {

// Fluid material table (spec 6.3). The renderer turns the id into colour, gloss, translucency, ageing and glow
// (scene_render/gore_fx_material.h). Spectral residue is additive; everything else is alpha blended and unlit-but-
// shaded (never self-illuminating), except acid, which carries a faint luminous core and rising vapour.
enum class GoreFluid : uint8_t {
    kBlood = 0,       // humanlike flesh: deep crimson, glossy highlights
    kDemon,           // dark ruby with subtle infernal accents
    kZombie,          // thick, brown-red, opaque
    kInsect,          // translucent green ichor
    kAcid,            // luminous yellow-green with vapour
    kSap,             // viscous amber (treefolk)
    kSpectralCyan,    // additive cyan residue (ghost, wraith)
    kSpectralViolet,  // additive violet residue (sorcerer, IT, death, lich)
    kCount
};

// Destruction light kinds (spec 8). Colour/intensity in the record win; the kind picks the flicker and falloff shape.
enum class GoreLightKind : uint8_t {
    kGeneric = 0,
    kInfernal,        // brief orange-red flash from demons, flickers
    kIce,             // blue-white crystalline flash, sharp attack, fast decay
    kAcid,            // green eruption glow, slow decay
    kSpectral,        // cyan/violet rim light, smooth pulse
    kSparks,          // fractured armour: tiny, flickering, short
    kShockwave,       // boss-scale coloured shockwave: radius grows over the duration
};

// --- airborne fluids (spec 6.1) ---

// Directional liquid sheet: the first, force-communicating slab of fluid thrown along the blow. A fan of fluid that
// leaves `origin` along `velocity`, opens to `spread` (half-angle, radians) and breaks into droplets over `life`.
struct GoreFxSheet {
    float origin[3] = {}, velocity[3] = {};
    float spread = 0.55f;             // half-angle of the fan, radians
    float width = 0.6f;               // world width at full extension
    float gravity = 20.0f, floor_y = 0.0f;
    float born = 0.0f, life = 0.32f;
    uint32_t seed = 1;
    GoreFluid fluid = GoreFluid::kBlood;
};

// Large ballistic droplet (the existing GoreDrop covers small ones). Leaves a secondary splash where it lands when
// `splash` is set (the renderer draws it; gore-core may also add a GoreFxSplash for a stain).
struct GoreFxDroplet {
    float origin[3] = {}, velocity[3] = {};
    float gravity = 20.0f, floor_y = 0.0f;
    float radius = 0.12f, born = 0.0f, flight = 0.5f;   // flight: seconds until it reaches floor_y
    uint32_t seed = 1;
    GoreFluid fluid = GoreFluid::kBlood;
    bool splash = true;
};

// Fine suspended mist puff. Drawn at reduced cost (fewer, larger, softer sprites) on the lower gore levels.
struct GoreFxMist {
    float origin[3] = {}, velocity[3] = {};
    float radius = 0.6f, rise = 0.2f;   // rise: world units it drifts up over its life
    float born = 0.0f, life = 0.9f;
    float density = 0.5f;               // 0..1 peak opacity
    uint32_t seed = 1;
    GoreFluid fluid = GoreFluid::kBlood;
};

// Wound-directed arterial pulses that follow a moving wound. The wound moves closed form: ballistic from `wound`
// with `wound_vel` / `gravity` (clamped at floor_y) until `settle` seconds after `born`, then stays at `rest`.
// Every `period` seconds (up to `pulses` times) a jet of `speed` leaves the wound along `dir`, weakening each beat.
struct GoreFxPulse {
    float wound[3] = {}, wound_vel[3] = {};
    float gravity = 0.0f, floor_y = 0.0f, settle = 0.0f;
    float rest[3] = {};
    float dir[3] = {0.0f, 1.0f, 0.0f};  // unit jet direction (world)
    float speed = 4.0f, width = 0.10f;
    float born = 0.0f, period = 0.28f;
    uint8_t pulses = 4;
    uint32_t seed = 1;
    GoreFluid fluid = GoreFluid::kBlood;
};

// Trailing ribbon attached to a moving fragment: the same closed-form arc as the fragment (origin, velocity,
// gravity) until `flight` (its landing), drawn as a tapered ribbon over the last `length` seconds of the path.
struct GoreFxTrail {
    float origin[3] = {}, velocity[3] = {};
    float gravity = 24.0f, floor_y = 0.0f;
    float born = 0.0f, flight = 0.6f;
    float length = 0.12f, width = 0.10f;
    uint32_t seed = 1;
    uint32_t fragment_seed = 0;         // GoreFragment::seed it follows (informative; 0 = none)
    GoreFluid fluid = GoreFluid::kBlood;
};

// Impact-generated secondary splash: a crown of droplets thrown up and out where something wet lands.
struct GoreFxSplash {
    float position[3] = {}, normal[3] = {0.0f, 1.0f, 0.0f};
    float radius = 0.35f, born = 0.0f, life = 0.45f;
    uint8_t droplets = 8;
    uint32_t seed = 1;
    GoreFluid fluid = GoreFluid::kBlood;
};

// --- environmental blood (spec 6.2) ---

// Wall / vertical-surface decal (also directional floor splatter when kind = kSplatter on a floor).
// Either gore-core resolves the surface itself (resolved = true, position + normal valid) or it posts a ray request
// (origin, dir, reach) and the renderer resolves it once against the captured scene geometry, caching the result by
// `id`; invalid hits, back-facing surfaces, moving / character / translucent geometry are rejected (no decal).
struct GoreFxDecal {
    enum Kind : uint8_t { kSplat = 0, kSplatter = 1, kRun = 2 };
    uint32_t id = 0;                    // unique per level epoch, nonzero (cache key of the resolved surface)
    float origin[3] = {}, dir[3] = {};  // ray request
    float reach = 3.0f;
    float floor_y = 0.0f;               // the dying creature's floor (drips from a run fall to it)
    bool floor_known = false;
    float position[3] = {}, normal[3] = {};
    bool resolved = false;
    float radius = 0.5f, stretch = 1.0f;   // stretch >= 1: elongation along the ray's in-surface direction
    float born = 0.0f, alpha = 0.85f;
    uint8_t kind = kSplat;
    uint32_t seed = 1;
    GoreFluid fluid = GoreFluid::kBlood;
};

// Sliding / impact smear on the floor: a streak from `start` to `end` that is painted over `grow` seconds.
struct GoreFxSmear {
    float start[3] = {}, end[3] = {};
    float width = 0.35f, born = 0.0f, grow = 0.25f, alpha = 0.8f;
    uint32_t seed = 1;
    GoreFluid fluid = GoreFluid::kBlood;
};

// Drips from a valid elevated surface (a ledge, a hanging body part, a wall decal's lower edge): drops fall from
// `anchor` to `floor_y` every `period` seconds for `life` seconds, each adding to a small puddle under the anchor.
struct GoreFxDrip {
    float anchor[3] = {}, floor_y = 0.0f;
    float born = 0.0f, life = 4.0f, period = 0.7f, radius = 0.05f;
    uint32_t seed = 1;
    GoreFluid fluid = GoreFluid::kBlood;
};

// Temporary footprint left by a character that walked through a fresh pool.
struct GoreFxFootprint {
    float position[3] = {};
    float yaw = 0.0f;                   // facing, radians around +Y (0 = +Z)
    float size = 0.35f, born = 0.0f, life = 12.0f, alpha = 0.7f;
    uint8_t side = 0;                   // 0 left, 1 right
    uint8_t actor = 0;                  // player index or creature slot (informative)
    uint32_t seed = 1;
    GoreFluid fluid = GoreFluid::kBlood;
};

// Nearby character staining: a bounded, fading stain sphere on the actor meshes inside it (world space).
struct GoreFxActorStain {
    uint32_t id = 0;                    // unique per epoch, nonzero
    uint32_t node = 0;                  // actor root node (0 = any actor inside the sphere)
    float center[3] = {}, radius = 0.4f;
    float born = 0.0f, life = 10.0f, alpha = 0.5f;
    GoreFluid fluid = GoreFluid::kBlood;
};

// Wetness / age of an existing GorePool or GoreDrop stain, matched by its seed. Pools without an entry use the
// renderer's default drying curve for their GoreMaterial.
struct GoreFxStainAge {
    uint32_t seed = 0;                  // GorePool::seed / GoreDrop::seed
    float wet = 1.0f;                   // initial wetness 0..1
    float dry_time = 15.0f;             // seconds to dry fully (thicker fluids dry slower)
    uint16_t merge_group = 0;           // pools of one group bridge into one stain (0 = none)
    GoreFluid fluid = GoreFluid::kBlood;
};

// --- lighting (spec 8) ---

// Short destruction light, merged into the frame's existing dynamic-light budget (never a full-screen flash).
struct GoreFxLight {
    float position[3] = {}, colour[3] = {1.0f, 1.0f, 1.0f};
    float radius = 4.0f, intensity = 1.0f;
    float born = 0.0f, duration = 0.25f;
    GoreLightKind kind = GoreLightKind::kGeneric;
    uint8_t priority = 1;               // higher wins when the budget is exhausted (boss = 3)
    uint32_t seed = 1;
};

// Short luminous fracture traced across a sampled triangle of the final pose.
struct GoreFxFracture {
    float points[4][3] = {};
    float born = 0, life = 0.08f, width = 0.025f;
    uint8_t element = 0;
};

struct GoreFx {
    static constexpr size_t kMaxFractures = 96;
    std::vector<GoreFxFracture> fractures;
    static constexpr size_t kMaxSheets = 192, kMaxDroplets = 1024, kMaxMists = 192, kMaxPulses = 96, kMaxTrails = 256,
                            kMaxSplashes = 192, kMaxDecals = 384, kMaxSmears = 192, kMaxDrips = 96, kMaxFootprints = 256,
                            kMaxActorStains = 48, kMaxStainAges = 2048, kMaxLights = 32;
    std::vector<GoreFxSheet> sheets;
    std::vector<GoreFxDroplet> droplets;
    std::vector<GoreFxMist> mists;
    std::vector<GoreFxPulse> pulses;
    std::vector<GoreFxTrail> trails;
    std::vector<GoreFxSplash> splashes;
    std::vector<GoreFxDecal> decals;
    std::vector<GoreFxSmear> smears;
    std::vector<GoreFxDrip> drips;
    std::vector<GoreFxFootprint> footprints;
    std::vector<GoreFxActorStain> actor_stains;
    std::vector<GoreFxStainAge> stain_ages;
    std::vector<GoreFxLight> lights;

    // Bounded push: false (record dropped) when the vector already holds `cap` records.
    template <class T> static bool add(std::vector<T>& list, const T& record, size_t cap) {
        if (list.size() >= cap) return false;
        list.push_back(record);
        return true;
    }
    void clear() {
        sheets.clear(); droplets.clear(); mists.clear(); pulses.clear(); trails.clear(); splashes.clear();
        decals.clear(); smears.clear(); drips.clear(); footprints.clear(); actor_stains.clear(); stain_ages.clear();
        lights.clear(); fractures.clear();
    }
    // Reserve the caps once (no reallocation during combat).
    void reserve() {
        sheets.reserve(kMaxSheets); droplets.reserve(kMaxDroplets); mists.reserve(kMaxMists); pulses.reserve(kMaxPulses);
        trails.reserve(kMaxTrails); splashes.reserve(kMaxSplashes); decals.reserve(kMaxDecals); smears.reserve(kMaxSmears);
        drips.reserve(kMaxDrips); footprints.reserve(kMaxFootprints); actor_stains.reserve(kMaxActorStains);
        stain_ages.reserve(kMaxStainAges); lights.reserve(kMaxLights); fractures.reserve(kMaxFractures);
    }
    bool empty() const {
        return sheets.empty() && droplets.empty() && mists.empty() && pulses.empty() && trails.empty() &&
               splashes.empty() && decals.empty() && smears.empty() && drips.empty() && footprints.empty() &&
               actor_stains.empty() && stain_ages.empty() && lights.empty() && fractures.empty();
    }
};

// Default lifetimes the renderer uses to cull records (gore-core should erase records past these).
inline constexpr float kGoreFxStainLife = 45.0f;    // decals, smears, drip puddles
inline constexpr float kGoreFxStainFade = 6.0f;

} // namespace gdl::scene
