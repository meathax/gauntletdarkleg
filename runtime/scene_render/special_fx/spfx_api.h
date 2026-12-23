#pragma once
// Special-attack effects ("special_fx", docs/EFFECTS_OVERHAUL_PLAN.md): the shared contract between the core (fxcore:
// classifier, hero state, budgets, L1 emissive, L2 lights) and the layers that later agents add (L3 particles, L4
// ribbons, L5 distortion, L6 decals, L7 echo, L8 screen accents).
//
// STABLE CONTRACT. Layers include only this header (and their own files). Adding a field at the END of a struct is
// allowed; renaming, reordering or removing one is not without telling every layer owner.
//
// Renderer only: everything here is read from the captured SceneFrame (draws, texture names, hero records); nothing is
// written to guest state. With special_fx off no emitter is built, no layer is created and the picture is the arcade one.
//
// How a layer plugs in (no renderer edit needed):
//   1. Implement SpfxLayer in special_fx/spfx_layer_<name>.h (one of the six stub files, owned by the layer agent).
//   2. Return it from that file's factory make_spfx_layer_<name>() (the stub returns nullptr).
//   3. spfx_layers.h already lists the six factories; the core calls init() once at renderer creation, prepare() once per
//      frame after the emitters are built, record() at each stage the layer asked for in stages(), mask() for the reactive
//      mask of an upscaler, resolve()/read_ms() for its GPU timer, shutdown() before the device goes.
//   4. GDL_SPFX_LAYERS=<mask of SpfxLayerId bits> enables only those layers (A/B tests); unset = all.

#include <windows.h>
#include <d3d12.h>

#include <array>
#include <cstddef>
#include <cstdint>

namespace gdl::scene_render { class GpuFx; }

namespace gdl::spfx {

// ------------------------------------------------------------------------------------------------ classification
enum class Category : uint8_t {
    kNone = 0,
    kTurbo,      // A: rage attacks (actions 0x3D..0x46) and the rage aura
    kCombo,      // B: team combos (0x47..0x49, 0x6F..0x7A)
    kMagic,      // C: magic blasts, shots, shields, potions
    kShot,       // D: thrown shots, weapon specials, breath, boss gauntlets
    kPowerUp,    // E: pick-ups and active power-ups
    kImpact,     // F: hits by special moves, block
    kDeath,      // F: element deaths
    kCount
};
enum class Element : uint8_t {
    kNone = 0, kFire, kElectric, kLight, kAcid, kIce, kArcane, kNature, kEarth, kSteel, kVenom, kCartoon, kBlood, kCount
};
// Character classes (player kind & 7; twins load the base class sets).
enum : int8_t { kClassNone = -1, kWarrior = 0, kValkyrie, kWizard, kArcher, kDwarf, kKnight, kSorceress, kJester };

// Weight classes (§3). Every number a layer uses comes from kBudget[weight], never from a per-move value.
enum Weight : uint8_t { kW0 = 0, kW1, kW2, kW3, kW4, kWeightCount };

struct WeightBudget {
    const char* name;
    float light_peak_min, light_peak;   // peak intensity range (W0 is a range; the others use light_peak)
    float light_radius;                 // in spfx units (kUnit, see SpfxFrame::unit)
    float particles_std, particles_high;
    bool particles_per_second;          // W0/W1: a rate; W2..W4: a burst per hit
    uint8_t distortion;                 // 0 none, 1 small, 2 ring, 3 ring + haze
    float distortion_frames;
    float decal_size;                   // 0 none; units
    float decal_life;                   // seconds
    float flash_frames, flash_cover;    // frames at 60 Hz, max screen fraction
    float kick;
    float hit_scale;                    // §4F impact / hit-reaction scale
};
inline constexpr WeightBudget kBudget[kWeightCount] = {
    // name        lpmin lpeak  rad  p_std  p_high  rate  dist dfr  decal life  flfr  flcov kick  hit
    {"W0 ambient",  0.15f, 0.4f, 1.5f,   4.0f,  12.0f, true,  0, 0.0f, 0.0f, 0.0f, 0.0f, 0.00f, 0.0f, 0.0f},
    {"W1 light",    0.5f,  0.5f, 2.5f,  10.0f,  30.0f, true,  0, 0.0f, 0.0f, 0.0f, 0.0f, 0.00f, 0.0f, 0.5f},
    {"W2 medium",   1.0f,  1.0f, 4.0f,  40.0f, 120.0f, false, 1, 4.0f, 1.0f, 4.0f, 0.0f, 0.00f, 0.0f, 1.0f},
    {"W3 heavy",    1.8f,  1.8f, 6.0f,  90.0f, 260.0f, false, 2, 6.0f, 2.0f, 6.0f, 2.0f, 0.15f, 0.3f, 1.4f},
    {"W4 finisher", 3.0f,  3.0f, 9.0f, 180.0f, 520.0f, false, 3, 10.0f, 3.0f, 10.0f, 3.0f, 0.25f, 0.6f, 1.8f},
};

// Global caps per frame (§3), index 0 standard, 1 high.
struct GlobalCaps {
    float light_sum;            // sum of light peaks
    uint32_t shadowed_lights;   // ray-traced shadowed lights (nearest first)
    uint32_t particles;         // live particles
    float coverage;             // screen fraction covered by added particles
    uint32_t rings;             // active distortion rings
    uint32_t decals;            // live effect decals
    float flash;                // flash at any moment (screen fraction x strength)
};
inline constexpr GlobalCaps kCaps[2] = {
    {4.0f, 0, 8192, 0.12f, 2, 32, 0.25f},
    {6.0f, 4, 24576, 0.18f, 4, 64, 0.25f},
};
// Effect-map "tier" values (assets/fx/effect_map.json), one distinct code each.
enum SpfxTier : uint8_t {
    kTierNone = 0, kTierA = 1, kTierB = 2, kTierC = 3, kTierAThrow = 4, kTierAura = 5, kTierSetup = 6, kTierThrown = 7,
    kTierFinal = 8, kTierArea = 9, kTierShot = 10, kTierShield = 11, kTierTrail = 12, kTierPickup = 13, kTierActive = 14,
    kTierImpact = 15, kTierCount
};
inline const char* tier_name(uint8_t t) {
    static const char* const n[kTierCount] = {"none", "A", "B", "C", "A_throw", "aura", "setup", "thrown", "final", "area", "shot",
                                              "shield", "trail", "pickup", "active", "impact"};
    return t < kTierCount ? n[t] : "?";
}
inline constexpr float kW4Floor = 0.6f;          // W4 effects keep at least 60 %
inline constexpr uint32_t kMaxSamples = 16;     // sample points per emitter (source mesh vertices, world space)
inline constexpr uint32_t kTrail = 12;          // position history per emitter
inline constexpr uint32_t kMaxEmitters = 256;   // per frame
inline constexpr uint32_t kMaxLights = 32;      // L2 lights per frame (before the cap scaler)

// ------------------------------------------------------------------------------------------------ data
struct SpfxPalette {           // extracted once per texture from its texels (§6.5), linear 0..1
    float core[3] = {1, 1, 1};  // hot core: mean of the brightest 5 %
    float rim[3] = {1, 1, 1};   // dominant hue at 30..70 % brightness
    float smoke[3] = {0.3f, 0.3f, 0.3f};   // dim, low-saturation tint
    float core_luma = 1.0f;     // luma of the hot core
    bool valid = false;
    // (fxcore4) peak-brightness histogram of the visible texels (max channel, 16 bins of 1/16, alpha-weighted, sums to 1;
    // all 0 = unknown): the core estimates from it what the L1 lift adds at a given hot threshold (lift_floor)
    float peak_hist[16] = {};
};

// Recipe of an effect (docs/spfx_recipes.md): data from assets/fx/tune/*.json, matched by category + class + tier + part
// (wildcards, the most specific wins). Every value is already clamped to the emitter's weight class (§3): a recipe shapes an
// effect, it can never make it exceed its weight. The core applies the palette override, the light multipliers and the flash
// multiplier itself (SpfxEmitter::palette / SpfxFrame::lights / SpfxFrame::flash already include them); the layers read the
// rest. kRecipeKinds kinds at most; names are those of spfx_particles_kinds.h and the decal kinds of spfx_layer_decals.h.
inline constexpr uint32_t kRecipeKinds = 6;
struct SpfxRecipeKind { char name[16] = {}; float share = 0.0f; };
struct SpfxRecipe {
    uint32_t layers = 0xFFFFFFFFu;  // SpfxLayerId bits this effect may use (a layer whose bit is clear adds nothing)
    uint32_t kind_count = 0;        // 0 = the layer's own element mix
    SpfxRecipeKind kinds[kRecipeKinds];   // particle kind mix; shares sum to 1 when kind_count > 0
    float count = 1.0f;             // particle count multiplier (0..1: never above the weight's particle budget)
    float size = 1.0f, life = 1.0f, speed = 1.0f;   // particle shape (0.25..2)
    float light_intensity = 1.0f, light_radius = 1.0f;   // (0..1; applied by the core to SpfxFrame::lights)
    uint8_t palette_mask = 0;       // 1 core, 2 rim, 4 smoke overridden (applied by the core to SpfxEmitter::palette)
    float core[3] = {1, 1, 1}, rim[3] = {1, 1, 1}, smoke[3] = {0.3f, 0.3f, 0.3f};
    float hue_shift = 0.0f;         // degrees, applied to the palette (-180..180)
    char decal[32] = {};            // decal kind name (31 characters), "" = the layer's element default, "none" = no decal
    float decal_size = 1.0f;        // (0..1 of the weight's decal size; 0 for weights without decals)
    int8_t ribbon = -1;             // -1 layer default, 0 off, 1 on (W1 and up)
    float ribbon_width = 1.0f;      // (0.25..2)
    float ribbon_length = 1.0f;     // share of the history used (0..1)
    float ring = 1.0f, haze = 1.0f; // distortion ring / haze strength (0..1; 0 for weights without distortion)
    int8_t echo = -1;               // -1 layer default, 0 off, 1 on (W3 / W4, combos and power-ups only)
    float flash = 1.0f;             // flash and kick multiplier (0..1; applied by the core to SpfxFrame::flash / kick)
    int16_t source = -1;            // index of the recipe in its tune set, -1 = the default recipe
    // (fxlayers_b, additive) team-combo energy tether (L4, spfx_layer_ribbons.h), read from the starter's combo art:
    int8_t tether = -1;             // -1 layer default (on during a team combo), 0 off, 1 on
    float tether_width = 1.0f;      // (0.25..2)
    // (coordinator, for fxlayers_b L8) god-ray star burst for light/holy W3+ effects:
    int8_t shafts = -1;             // -1 layer default (on for light/holy W3+), 0 off, 1 on (any W3+)
    float shafts_strength = 1.0f;   // (0..1)
    // (fxcore3) L1 emissive strength: multiplier of the weight's emissive gain (0..1; applied by the core in gain_of)
    float emissive = 1.0f;
    // (fxcore3) one budget per move (owner + category + tier, pieces born within SpfxCore::kMoveWindow): the move's particle
    // budget in pieces' budgets (1..4, never above its piece count), and how many of its pieces may lay a decal / start a ring
    float move_particles = 1.0f;
    int8_t move_decals = 1, move_rings = 1;   // (0..8)
    // (fxcore3) hero rim light of a virtual aura (0..1, default 0 = none): a light on the owner's body, towards the camera
    float hero_rim = 0.0f;
    // (fxcore4) additive fields, every default keeps the previous behaviour:
    float hold = 0.0f;              // virtual / follower emitters: intensity over the life = (1 - hold) x fall-off + hold (0..1)
    float lift_floor = 0.0f;        // L1: also lift mid-bright texels (0..1; hot threshold 0.45 -> 0.10), the added light clamped
                                    // to the weight's L1 budget (SpfxCore::kL1RefLift); soft pale art (yellow combo card)
    float ribbon_min_px = 0.0f;     // L4: minimum ribbon width in pixels at 1080p (0..4, 0 = off; x the budget scale)
    float normalize = 0.0f;         // per-move weight-target normaliser (0..1, 0 = off; SpfxCore::normalise, gain 0.5..2, §3 caps kept)
    float min_px = 0.0f;            // L3: minimum particle size in pixels at 1080p (0..4, 0 = off; counted in the coverage cap)
    // (fxcore5) per-move floor (0..1, 0 = off; SpfxCore::normalise): lifts the move towards floor x its weight's common target,
    // with decals and the light in the estimate; gain 1..2, every §3 cap kept (the log says when the caps stop it short)
    float floor = 0.0f;
    // (fxfinal) cap_boost 1..1.5 (default 1): scales THIS move's floor-lever caps (light peak, decal size, particle budget,
    // the floor gain limit) by that factor. Reserved for moves the balance shows are capped. Flash and contrast limits stay.
    float cap_boost = 1.0f;
    // (fxfinal) volley_share 0..1 (default 0 = off): multi-shot power-ups (3WAY / 5WAY). The per-shot intensity (particles,
    // L1, light) is multiplied by n^-volley_share, n = the live same-owner pieces of the same part (1 = divide by n).
    float volley_share = 0.0f;
};

struct SpfxEmitter {
    uint64_t id = 0;            // stable across frames: node, generation and texture family of the draw
    int8_t owner = -1;          // player 0..3, -1 none (enemy, world, unowned)
    Category category = Category::kNone;
    Element element = Element::kNone;
    int8_t cls = kClassNone;    // character class of the art set 0..7, -1 shared art
    uint8_t tier = 0;           // SpfxTier (effect-map "tier"): A=1 B=2 C=3 ... (kTier*), 0 = none
    uint8_t part = 0;           // part code of the effect map entry (EffectMap::part_name; 0 = none)
    uint8_t weight = kW0;
    uint8_t source = 0;         // 0 object batch, 1 polygon list, 2 particle system, 3 sprite, 4 virtual (action-keyed, no draw)
    uint8_t additive = 0;       // the arcade draw: 1 additive (ONE or SRC_ALPHA / ONE), 2 alpha-blended translucent, 0 other
    uint8_t flags = 0;          // kEmitterNew | kEmitterMoving | kEmitterCulled ...
    uint16_t entry = 0;         // index of the effect-map entry that matched (debugging)
    uint32_t node = 0, tex = 0; // guest node (0 for polys / particles) and texture id of the draw
    float world[12] = {};       // world matrix of the object (Mat34 layout: X, Y, Z basis, translation)
    float centre[3] = {};       // world centre of the effect's geometry
    float view_centre[3] = {};  // the same in view space (z = depth)
    float radius = 0.0f;        // world radius of the effect's geometry
    float velocity[3] = {};     // world units per second (from the history)
    float intensity = 0.0f;     // 0..1, follows the brightness of the current flip-book frame and the draw's alpha
    float age = 0.0f;           // seconds since first seen
    float screen_radius = 0.0f; // projected radius in target pixels
    SpfxPalette palette;        // of the effect's own texture
    float accent[3] = {1, 1, 1};// player-slot colour (thin rim / accent only)
    float scale = 1.0f;         // final scale after the budget scaler, smoothed (0..1)
    float particle_scale = 1.0f;// scale x 1/sqrt(rate) for repeating streams
    uint32_t sample_count = 0;
    float samples[kMaxSamples][3] = {};   // world-space points from the source mesh vertices
    uint32_t history_count = 0;           // newest first
    float history[kTrail][3] = {};
    float history_time[kTrail] = {};      // game time of each history sample
    const SpfxRecipe* recipe = nullptr;   // never null after the core's finish(): the matched recipe, clamped, or the default
    // (fxcore2) the arcade draw is replaced by scene_pickup_fx (pfx_hides, 3D pickups on), which has its own glow and light
    // pool: the core gives such an emitter no L1 lift and no L2 light (also kEmitterPickupHidden in flags)
    bool hidden_by_pickup_fx = false;
    float life = 0.0f;          // (fxcore3) kEmitterOneShot: the rule's life in seconds (0 otherwise)
    // (fxcore3) move grouping (one shared budget per move): pieces in the move, this piece's rank (0 = oldest, the one that
    // may lay the decal / start the ring), and its share of the move's particle budget (already in particle_scale)
    uint8_t move_size = 1, move_rank = 0;
    float move_share = 1.0f;
    float norm_bright = 1.0f;   // (fxcore4) normaliser: particle brightness factor (the up-gain the capped count could not carry, <= 2)
    float brightness = 0.0f;    // (fxcore4) the draw's raw brightness this frame (mean texel luma x alpha; before the envelope)
};
enum : uint8_t { kEmitterNew = 1, kEmitterMoving = 2, kEmitterHasMesh = 4, kEmitterOwnerAction = 8,
                 kEmitterVirtual = 16,   // source 4: made by a trigger rule from a hero state change (no art drawn; node = tex = 0)
                 kEmitterContext = 32,   // category / weight / recipe taken from the owner's running combo or turbo action
                 kEmitterPickupHidden = 64,     // hidden_by_pickup_fx
                 kEmitterOneShot = 128 };       // (fxcore3) virtual one-shot (trigger rule with a life, not a level rule): W0 / W1 spawn
                                                // their whole life's budget as a burst like W2+, not a rate (SpfxEmitter::life)

// Passive drain costs one HP. A hit can land and clear between captures,
// or be visible in the damage accumulator before the health total changes.
inline bool hero_took_hit(float health,float previous_health,float damage,float previous_damage){
    return previous_health-health>1.f || (damage>1.f&&damage>previous_damage);
}

struct SpfxHero {              // per player (§6.1), read-only copy of the player record
    bool present = false;
    int8_t kind = -1;           // character kind (+0x04): 0..7
    int8_t cls = kClassNone;    // kind & 7
    int8_t slot = -1;           // colour set 0 red, 1 blue, 2 yellow, 3 green (P1 yellow, P2 blue, P3 red, P4 green)
    float slot_rgb[3] = {1, 1, 1};
    int32_t state = 0;          // +0xC8
    int32_t action = 0, request = 0;   // +0x228 / +0x22C
    int32_t action_class = 0;   // +0x87C
    float rage = 0.0f;          // +0x75C, 0..100
    float anim_frame = 0.0f;    // +0x78
    float heading = 0.0f;       // +0xA8
    float centre[3] = {};       // +0x44, world
    float height = 0.0f;        // +0x7E4 body height
    uint32_t node = 0;          // +0x0C
    uint32_t power_flags = 0, weapon_flags = 0;   // +0xF4 / +0xFC
    int32_t power_kinds[10] = {};                 // active timed power-ups (+0x108 x 10; 0 = free slot)
    float power_time[10] = {};
    int32_t potions = 0;        // +0x778
    uint32_t potion_kinds[4] = {};   // +0x77C
    uint16_t magic_flags = 0;   // +0x8F2
    uint8_t action_weight = 0xFF;    // weight the running action gives its effects (0xFF: none)
    Category action_category = Category::kNone;
    int8_t partner = -1;        // (fxcore2) player index of the grabbed / grabbing partner (+0x610, else +0x614), -1 none
    uint32_t flags_f8 = 0;      // (fxcore2) +0xF8 kind-6 power-up flags: shields 0x200000 fire / 0x400000 lightning, 0x20000
                                // reflective armour, 0x10000 invulnerability (0x110000 gold), 0x80000 anti-death
    float health = 0.0f;        // (fxcore2) +0x758
    int32_t gold = 0;           // (fxcore2) +0x7B0
    float hit_damage = 0.0f;    // +0x85C EN_PL_HIT_AMOUNT, cleared by PlayerHitReact
    float feet[3] = {};         // (fxcore3) +0x34, world: the position on the ground (centre +0x44 is ~4.4 u above it)
};

struct SpfxCapsUsed {
    float light_sum = 0.0f;
    uint32_t lights = 0, shadowed = 0;
    uint32_t particles = 0;     // demand of the frame (budget table x scale)
    float coverage = 0.0f;
    uint32_t rings = 0, decals = 0;
    float flash = 0.0f;
    float weight_scale[kWeightCount] = {1, 1, 1, 1, 1};   // what the scaler granted each weight this frame
    uint32_t culled = 0;        // emitters removed before any work (off screen, past the draw distance)
};

struct SpfxLight {             // L2 light of the frame (after the scaler)
    float view_pos[3] = {};
    float world_pos[3] = {};
    float rgb[3] = {1, 1, 1};
    float intensity = 0.0f;
    float range = 0.0f;         // world units
    uint32_t emitter = 0;       // index into SpfxFrame::emitters
    bool shadowed = false;      // high only, inside the shadowed-light cap
};

// (fxperf) adaptive_quality (plan §7.6): factors the layers apply when the renderer's GPU time runs over its target, in this
// order as the pressure rises: shadowed lights -> particle counts -> distortion resolution -> decal size. All 1 (and the
// picture unchanged) with adaptive_quality off or no pressure. The original effect draws and L1 are never scaled.
struct SpfxAdapt {
    float pressure = 0.0f;      // 0 none .. 1 the adaptive minimum
    float shadowed = 1.0f;      // share of the shadowed-light cap kept (the lights stay, unshadowed)
    float particles = 1.0f;     // particle count factor (1 .. 0.5)
    uint8_t distortion_step = 0;// 1: the distortion field one resolution step down (high: half, standard: quarter)
    float decals = 1.0f;        // decal size factor (1 .. 0.6)
};
inline SpfxAdapt spfx_adapt_of(float pressure) {
    SpfxAdapt a;
    const float p = pressure > 0.0f ? (pressure < 1.0f ? pressure : 1.0f) : 0.0f;
    auto stage = [p](int k) { const float x = (p - 0.25f * static_cast<float>(k)) / 0.25f; return x < 0.0f ? 0.0f : x > 1.0f ? 1.0f : x; };
    a.pressure = p;
    a.shadowed = 1.0f - stage(0);
    a.particles = 1.0f - 0.5f * stage(1);
    a.distortion_step = stage(2) >= 0.5f ? 1 : 0;
    a.decals = 1.0f - 0.4f * stage(3);
    return a;
}

struct SpfxFrame {
    uint32_t emitter_count = 0;
    SpfxAdapt adapt;            // (fxperf) adaptive_quality factors of this frame (§7.6)
    std::array<SpfxEmitter, kMaxEmitters> emitters;
    std::array<SpfxHero, 4> heroes;
    uint32_t light_count = 0;
    std::array<SpfxLight, kMaxLights> lights;
    uint8_t quality = 0;        // 0 standard, 1 high
    bool flash_enabled = true, distortion_enabled = true;   // settings, reduced motion folded in
    float game_time = 0.0f, dt = 0.0f;   // seconds; dt = 0 on a paused or repeated frame
    // Split screen: dt is 0 in the later panes of a picture (its time passed in the first). Emission uses the picture's
    // step instead, once per emitter and picture, so an effect only a later pane shows emits as well.
    float spawn_dt = 0.0f;
    uint64_t picture = 0;       // frame number of the picture's first pane
    float unit = 2.0f;          // world units per spfx unit ("u" of the budget table)
    uint64_t frame = 0;
    SpfxCapsUsed used;
    // screen accents (L8), accumulated by the core from W3/W4 emitter births, already capped (§3) and zero when off
    float flash = 0.0f;         // strength x coverage 0..kCaps.flash
    float flash_rgb[3] = {1, 1, 1};
    float flash_centre[2] = {0.5f, 0.5f};   // target uv of the source
    float kick = 0.0f;          // camera kick amount 0..0.6
    float kick_dir[2] = {0, 0};
    float tint = 0.0f;          // stop-time tint 0..1
    float tint_rgb[3] = {0.8f, 0.9f, 1.0f};
    // (fxlayers_b, additive) STOP TIME for L8: true while the game's freeze runs (to be filled by the capture glue; false
    // until wired); owner = the player who started it, -1 unknown (the ripple then starts at the screen centre).
    bool time_stopped = false;
    int8_t time_stop_owner = -1;
    // Enemy Death (kind 27) ghost afterimage targets for L7 SpfxEchoLayer.
    struct DeathGhost {
        uint64_t key = 0;
        uint32_t node = 0;
        int8_t hero = -1;
        float centre[3] = {};
        float ext[2] = {};
        float band = 2.0f;
        float strength = 1.0f;
    };
    uint32_t death_ghost_count = 0;
    std::array<DeathGhost, 4> death_ghosts{};
    // Enhanced Magic Potion attack sites (scene_magic_fx.h) for SpfxMagicLayer (3D rings, novas, class crests & full-colour craters).
    struct MagicFxSite {
        uint64_t key = 0;
        uint8_t element = 0;     // 0 Fire, 1 Electric, 2 Light, 3 Acid
        uint8_t mode = 0;        // 0 Blast, 1 Shot, 2 Shield, 3 Cast, 4 Orbit
        int8_t hero_slot = -1;
        int8_t char_kind = -1;   // 0..15 (8 base classes + 8 alter-ego twins)
        bool onset = false;
        float pos[3] = {};
        float feet[3] = {};
        float vel[3] = {};
        float heading = 0.0f;
        float radius = 6.0f;
        float area_radius = 20.0f;
        float age = 0.0f;
        float phase = 0.0f;
        float intensity = 1.0f;
    };
    uint32_t magic_site_count = 0;
    std::array<MagicFxSite, 16> magic_sites{};
    // Explosions (explosion_draw.inl): the pressure wave of the distortion layer
    struct BlastSite { float pos[3] = {}; float age = 0.0f, radius = 4.0f; };
    uint32_t blast_count = 0;
    std::array<BlastSite, 6> blasts{};
    // Enhanced Turbo, Team Combo, Rage Aura & Power-Up attack sites (scene_turbo_fx.h) for SpfxTurboLayer.
    struct TurboFxSite {
        uint64_t key = 0;
        uint8_t kind = 0;         // static_cast<uint8_t>(TurboKind)
        uint8_t tier = 0;         // 0..3
        int8_t hero_slot = -1;
        int8_t char_kind = -1;    // 0..15 (8 base classes + 8 alter-ego twins)
        int8_t partner_slot = -1;
        bool onset = false;
        float pos[3] = {};
        float feet[3] = {};
        float partner_pos[3] = {};
        float vel[3] = {};
        float heading = 0.0f;
        float radius = 4.0f;
        float age = 0.0f;
        float phase = 0.0f;
        float intensity = 1.0f;
    };
    uint32_t turbo_site_count = 0;
    std::array<TurboFxSite, 24> turbo_sites{};
};

// ------------------------------------------------------------------------------------------------ layers
enum SpfxLayerId : uint32_t {
    kLayerEmissive = 1u << 0,    // L1 (core)
    kLayerLights = 1u << 1,      // L2 (core)
    kLayerParticles = 1u << 2,   // L3
    kLayerRibbons = 1u << 3,     // L4
    kLayerDistortion = 1u << 4,  // L5
    kLayerDecals = 1u << 5,      // L6
    kLayerEcho = 1u << 6,        // L7
    kLayerScreen = 1u << 7,      // L8
    kLayerMagic = 1u << 8,       // Bespoke Magic Potion 3D VFX, class crests & elemental crater decals
    kLayerTurbo = 1u << 9,       // Bespoke Turbo, Team Combo, Rage Aura & Power-Up 3D VFX & class craters
};
// Points in the frame where layers record. A layer asks for the ones it needs in stages().
enum SpfxStage : uint32_t {
    kStageAfterOpaque = 1u << 0,     // opaque scene (and ray-traced lighting) done, before translucent draws: decals, light pools
    kStageAfterParticles = 1u << 1,  // after the game's particles and the gpu_fx particles: particles, ribbons, echoes
    kStagePostScene = 1u << 2,       // whole 3D picture done, before bloom and the HUD: distortion, screen accents
};

struct SpfxView {
    float view[3][4] = {};       // world -> view rows (view = row . (world, 1)); x right, y up, z forward
    float cam_to_world[12] = {}; // Mat34 of the camera
    float camera_pos[3] = {};
    float vproj[4] = {};         // xscale, yscale, xcenter (wide offset included), ycenter of the game projection
    float game_w = 512.0f, game_h = 384.0f;   // game pixels across / down the target
    float near_z = 1.0f;         // reverse-Z: depth = near_z / view z
    float far_z = 0.0f;
    float jitter[2] = {};        // projection jitter in NDC (add to clip.xy / w)
    uint32_t width = 0, height = 0;   // target size in pixels
    uint32_t window[4] = {};     // 3D window in target pixels
    float game_time = 0.0f, dt = 0.0f;
    bool later_pane = false;     // split screen: pane 2..4 of the picture whose first pane came just before
};
// Project a view-space point like the renderer: returns false behind the near plane.
inline bool spfx_project(const SpfxView& v, const float vp[3], float& px, float& py) {
    if (vp[2] <= v.near_z) return false;
    const float nx = (vp[0] * v.vproj[0] + v.vproj[2] * vp[2]) * 2.0f / (v.game_w * vp[2]) - 1.0f + v.jitter[0];
    const float ny = (vp[1] * v.vproj[1] + v.vproj[3] * vp[2]) * 2.0f / (v.game_h * vp[2]) - 1.0f + v.jitter[1];
    px = (nx + 1.0f) * 0.5f * static_cast<float>(v.width);
    py = (1.0f - ny) * 0.5f * static_cast<float>(v.height);
    return true;
}

struct SpfxInitContext {
    ID3D12Device* device = nullptr;
    unsigned msaa = 1;           // sample count of colour / depth
    uint8_t quality = 0;         // 0 standard, 1 high
    const char* shader_cache_dir = "";   // compiled shaders may be cached here ("" = none)
    DXGI_FORMAT colour_format = DXGI_FORMAT_R8G8B8A8_UNORM, depth_srv_format = DXGI_FORMAT_R32_FLOAT;
    DXGI_FORMAT mask_format = DXGI_FORMAT_R8_UNORM;
    gdl::scene_render::GpuFx* gpu_fx = nullptr;   // the gpu_fx pools when that option is on, else null (own pool)
    bool ray_tracing = false;    // ray-traced lighting may run (lights then go through its light list)
};

// What a layer gets while recording. Valid only inside record() / mask().
struct SpfxRecordContext {
    ID3D12GraphicsCommandList* cmd = nullptr;
    ID3D12Device* device = nullptr;
    unsigned ctx_index = 0;      // 0 .. kFrameContexts-1: per-frame resource ring (frames in flight)
    unsigned msaa = 1;
    SpfxStage stage = kStageAfterOpaque;
    // Bound on entry: colour alone, no depth view; viewport and the 3D-window scissor of the scene are set.
    D3D12_CPU_DESCRIPTOR_HANDLE colour_rtv{}, motion_rtv{}, mask_rtv{};   // mask_rtv.ptr = 0 when there is none
    D3D12_CPU_DESCRIPTOR_HANDLE dsv{};          // not usable while the depth is a shader resource (it is, inside record())
    // Shader-visible descriptors of the renderer's heap (it is the bound heap; a layer must not bind another one).
    ID3D12DescriptorHeap* srv_heap = nullptr;
    D3D12_GPU_DESCRIPTOR_HANDLE depth_srv{};    // scene depth, reverse-Z (near_z / z), Texture2D(MS)<float>, PIXEL_SHADER_RESOURCE
    D3D12_GPU_VIRTUAL_ADDRESS frame_cb = 0;     // the renderer's frame constants (fog, gamma, ...; scene_shaders.h Frame)
    // Copies the picture so far (resolved to one sample) and returns its SRV (Texture2D<float4>), for distortion. Each call
    // costs one full-target copy; call it once per stage at most. Null in kStageAfterOpaque.
    D3D12_GPU_DESCRIPTOR_HANDLE (*copy_scene_colour)(void* user) = nullptr;
    // Descriptor helpers: a layer's own block of kSrvPerLayer descriptors in the renderer's heap (fixed for its lifetime).
    D3D12_CPU_DESCRIPTOR_HANDLE (*srv_cpu)(void* user, uint32_t layer_slot, uint32_t index) = nullptr;
    D3D12_GPU_DESCRIPTOR_HANDLE (*srv_gpu)(void* user, uint32_t layer_slot, uint32_t index) = nullptr;
    // Redraws every object of the frame whose node or an ancestor node (up to 16 levels) is in nodes[0..count) into the R8
    // render target `rtv` (render size, one sample), max-blended, coverage = texel alpha, no depth test: e.g. a hero's whole
    // mesh for an echo (nodes = SpfxHero::node). The caller clears the target. It changes the bound pipeline, root signature,
    // render targets and vertex buffers: rebind your own state afterwards.
    void (*draw_node_mask)(void* user, const uint32_t* nodes, uint32_t count, D3D12_CPU_DESCRIPTOR_HANDLE rtv) = nullptr;
    void* user = nullptr;        // pass to the helpers
    uint32_t layer_slot = 0;     // this layer's descriptor block
    // Upload ring for per-frame data (constant buffers, instances): returns a CPU pointer and its GPU address, 256-byte
    // aligned; nullptr when the frame's 1 MiB is used up.
    void* (*upload)(void* user, uint32_t bytes, D3D12_GPU_VIRTUAL_ADDRESS* gpu) = nullptr;
    const SpfxFrame* frame = nullptr;
    const SpfxView* view = nullptr;
};
inline constexpr uint32_t kSrvPerLayer = 8;

class SpfxLayer {
public:
    virtual ~SpfxLayer() = default;
    virtual const char* name() const = 0;
    virtual SpfxLayerId id() const = 0;
    virtual uint32_t stages() const = 0;                 // SpfxStage bits
    // Renderer creation: build every pipeline here (no stutter at first use). false: the layer is not available.
    virtual bool init(const SpfxInitContext& ctx) = 0;
    // Once per frame, CPU, after the emitters are classified, culled and scaled.
    virtual void prepare(const SpfxFrame& frame, const SpfxView& view) { (void)frame; (void)view; }
    // After prepare, a fitted surface can consume its own aura instead of
    // compositing the arcade node mask in the after-opaque pass.
    virtual bool take_hero_rim(uint32_t, float[3]) { return false; }
    virtual void record(const SpfxRecordContext& ctx) = 0;  // called once per stage in stages()
    // The layer's added pixels into the upscaler reactive mask (R8, max blend is the convention); optional.
    virtual void mask(const SpfxRecordContext& ctx) { (void)ctx; }
    // GPU timer: resolve after the frame's last record(); read after the GPU finished that frame.
    virtual void resolve(ID3D12GraphicsCommandList* cmd, unsigned ctx_index) { (void)cmd; (void)ctx_index; }
    virtual double read_ms(ID3D12CommandQueue* queue, unsigned ctx_index) { (void)queue; (void)ctx_index; return 0.0; }
    virtual void shutdown() {}
};

// Names for logs.
inline const char* category_name(Category c) {
    static const char* const n[] = {"none", "turbo", "combo", "magic", "shot", "powerup", "impact", "death"};
    return static_cast<size_t>(c) < sizeof n / sizeof n[0] ? n[static_cast<size_t>(c)] : "?";
}
inline const char* element_name(Element e) {
    static const char* const n[] = {"none", "fire", "electric", "light", "acid", "ice", "arcane", "nature", "earth", "steel", "venom", "cartoon", "blood"};
    return static_cast<size_t>(e) < sizeof n / sizeof n[0] ? n[static_cast<size_t>(e)] : "?";
}

} // namespace gdl::spfx
