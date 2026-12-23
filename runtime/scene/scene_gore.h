#pragma once

#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <span>
#include <memory>
#include <unordered_map>
#include <vector>

#include "destruction_sequence.h"
#include "gore_fx.h"

namespace gdl::scene {

// At fixed gravity, 70% upward speed gives 49% of the rise above the wound.
inline constexpr float kGoreLaunchLift = 0.70f;

class GuestRam;
class GroundProbe;
struct FrameState;
struct Mesh;
struct SceneObject;

enum SceneEnhancement : unsigned {
    kDamageReactions = 1u, kDeathSpectacle = 2u,
    // 4u: retired (the former "living dungeon" ambient motes); kept unused so the other bits keep their numbers.
    kRealmAtmosphere = 8u, kBattleMarks = 16u, kGroundMist = 32u,
    // 64u: retired (the former "moving scenery" option); kept unused so the other bits keep their numbers.
};

inline constexpr unsigned kProjectileFeedback = 128u;
// A hero keeps its own hand weapon in the scene while a weapon power-up (super shot, hammer, boss gauntlet) hides it in the game.
inline constexpr unsigned kKeepHeroWeapon = 256u;
// Enemy generators telegraph their next spawn (glow, embers, converging ring) and spawned creatures materialise.
inline constexpr unsigned kSummoningEffects = 512u;
// Standalone body splitting when Blood & Guts is off (scene_limbs.h).
inline constexpr unsigned kDismemberment = 1024u;
inline constexpr unsigned kSceneEnhancementMask = 1983u;   // every bit except the retired 64u

enum class GoreMaterial : uint8_t {
    kFlesh,
    kIchor,
    kBone,
    kWood,
    kStone,
    kIce,
    kEctoplasm,
    kAcid,
    kCharred,
    kGlow,
};

enum class GoreLevel : uint8_t {
    kOff,
    kLow,
    kMedium,
    kHigh,
    kExtreme,
    kCarnage,   // docs/NEXTGEN_GORE.md section 9: maximum spectacle, overkill variants, extended aftermath
};

struct GoreProfile {
    const char* name = "";
    GoreMaterial material = GoreMaterial::kFlesh;
    std::array<float, 3> fluid = {0.48f, 0.012f, 0.012f};
    std::array<float, 3> debris = {0.34f, 0.035f, 0.025f};
    uint8_t pools = 1;
    uint8_t drops = 18;
    uint8_t fragments = 6;
    float scale = 1.0f;
    bool explosive = false;
};

struct GorePool {
    float center[3] = {};
    float radius_x = 1.0f, radius_z = 0.8f, angle = 0.0f;
    float colour[3] = {};
    float alpha = 0.78f;
    float born = -1.0e9f, grow = 0.0f; // spreads from 28% to full size over `grow` seconds
    uint32_t seed = 0;
    GoreMaterial material = GoreMaterial::kFlesh;
    uint32_t carrier = 0;              // guest node the remains ride on (the creature's parent), 0 = static world
    float spray = 0.0f;                // how far the killing blow threw blood over the floor (world units, 0 = none) ...
    float fan = 3.1415927f;            // ... and the half angle round `angle` it went to
};

// Motion is closed form (see gore_motion.h): `flight` is the time until the chunk rests
// (fragments) or first touches the floor (drops).
// Order matches the Blender export in art_sources/viscera/sculpt.py.
enum class Organ : uint8_t { None, Heart, Kidney, Liver, Brain, Eye, Lung, Stomach, Bladder, Ribcage, Marrow, Bowel };
// The path of one intestine. The tracker solves it a few steps per capture as its time comes (viscera.h advance_bowel; all
// 210 steps at the death took 1 to 3 ms per kill on the game thread, 60 ms for a room cleared at once). The renderer reads
// the finished frames meanwhile, so `count` is raised only after a frame is written and frames never move.
struct BowelTrack {
    static constexpr unsigned nodes = 73, hz = 60, capacity = 211;
    using Frame = std::array<std::array<float, 3>, nodes>;
    std::span<const Frame> frames() const { return {data.get(), count.load(std::memory_order_acquire)}; }   // relative to launch
    std::unique_ptr<Frame[]> data{new Frame[capacity]};
    std::atomic<unsigned> count{0};
    struct Solver {   // capture thread only
        Frame p, last;
        std::array<float, nodes> length, floors, probe_x, probe_z;
        bool settled = false;
    } solver;
};

struct GoreFragment {
    bool operator==(const GoreFragment&) const = default; // validate cached geometry
    float origin[3] = {}, velocity[3] = {};
    float floor_y = 0.0f;
    float radius = 0.12f, born = 0.0f, flight = 0.8f;
    float gravity = 24.0f, bounce = 0.32f;
    float rotation[3] = {}, spin[3] = {};
    float colour[3] = {};
    uint32_t seed = 0;
    uint8_t shape = 0;
    uint8_t element = 0;               // killing element: 1 fire (embers cool), 2 lightning (crackles), 3 ice, 4 acid (dissolves)
    GoreMaterial material = GoreMaterial::kFlesh;
    uint32_t carrier = 0;
    bool fall = false;                 // no floor under its landing point (gore_ground.h): it drops out of the world
    Organ organ = Organ::None;
    float cm = 0;                      // signed for mirrored organs
    std::shared_ptr<BowelTrack> bowel; // shared by the interpolated scene copies; only the tracker advances it
};

struct GoreDrop {
    float origin[3] = {}, velocity[3] = {};
    float floor_y = 0.0f;
    float radius = 0.08f, born = 0.0f, flight = 0.5f;
    float gravity = 20.0f;
    float colour[3] = {};
    uint32_t seed = 0;
    GoreMaterial material = GoreMaterial::kFlesh;
    uint32_t carrier = 0;
    bool fall = false;                 // no floor under its landing point: it drops out of the world without a splat
};

// Closed-form whipping arterial blood ribbon arcing through the air from a severed wound or tumbling limb.
struct GoreRibbon {
    float origin[3] = {}, velocity[3] = {};
    float floor_y = 0.0f, gravity = 20.0f;
    float born = 0.0f, flight = 0.5f, duration = 0.24f, width = 0.14f;
    float colour[3] = {};
    uint32_t seed = 0;
    GoreMaterial material = GoreMaterial::kFlesh;
};

// kind: 0-4 elemental death blast, 6 hit flash (legacy), 7 death flash, 8 liquid death mist (unlit),
// 9 hit puff: a short material puff (blood mist, stone dust, splinters, slime, ectoplasm wisp) thrown out of the
// side of the body facing away from the attacker along `dir` (unlit, no light flash),
// 10 kamikaze barrel-carrier (AI 0x12) detonation: over-the-top fireball, shockwaves, pyroclastic smoke, mist & crater.
inline constexpr uint8_t kGoreMistBurst = 8;
inline constexpr uint8_t kGoreHitPuff = 9;
inline constexpr uint8_t kGoreKamikazeBlast = 10;
inline constexpr float kGoreHitPuffLife = 0.34f;
// Shared by the volumetric, GPU particle and lightweight mist paths.
struct GorePlume {
    float lift = 1.0f, spread = 1.0f, duration = 1.0f, density = 1.0f;
    float impulse = 0.0f;
    bool dust = false;
};

struct GoreBurst {
    float origin[3] = {}, colour[3] = {};
    float dir[3] = {};                 // unit, horizontal; kind 9 and directed death mist (kind 8)
    float radius = 1.0f, born = 0.0f;
    float life = 0.0f;                 // kind 9 / directed mist: seconds (0 = kGoreHitPuffLife)
    float rise = 0.0f;                 // kind 9: world units it drifts up over its life (smoke, vapour)
    uint8_t kind = 0;
    GoreMaterial material = GoreMaterial::kFlesh;
    GorePlume plume{};
};

enum class CombatCue { Shot, Chips, SpellImpact, Ring, WeaponPulse };
struct CombatAccent {
    CombatCue cue{};
    float position[3]{}, velocity[3]{};
    std::array<float, 3> colour{};
    float age{}, scale{1};
    bool luminous = false; // elemental or empowered projectile
};

// Body flash of a non-lethal hit and the victim's reaction (scene_render/hit_reaction.h): a short hit-stop
// (pose held), then a squash and recoil lean along `dir` that springs back. Visual only; the guest is never written.
inline constexpr float kHitFlashLife = 0.14f;

// Where a blow came from: the last flight direction of a projectile that reached the body, else the direction from a
// player in melee reach, else from the nearest player. `dir` is the horizontal unit direction the blow travels
// (out of the far side of the body); `strength` is the share of health removed (> 1 for overkill, up to 2).
enum class BlowSource : uint8_t { kNone, kNearestPlayer, kMelee, kProjectile };
struct GoreBlow {
    float dir[2] = {};
    float strength = 0.0f;
    BlowSource source = BlowSource::kNone;
    float confidence() const {
        return source == BlowSource::kProjectile ? 1.0f : source == BlowSource::kMelee ? 0.9f :
               source == BlowSource::kNearestPlayer ? 0.5f : 0.0f;
    }
};
// An elemental kill, for the effects that follow it (GPU flames, embers and smoke for fire, crackle for lightning,
// vapour for acid, a cold mist for ice). Kept for kElementalDeathLife seconds.
inline constexpr float kElementalDeathLife = 1.35f;
struct ElementalDeath {
    float position[3] = {};            // body centre
    float height = 2.0f, born = 0.0f;
    uint8_t element = 0;
    uint32_t seed = 0;
};

struct SceneHit {
    uint32_t node = 0;
    float born = 0.0f;
    float colour[3] = {};
    float dir[2] = {};                 // unit horizontal (x, z) away from the attacker
    float pivot[3] = {};               // creature position on its floor (feet stay planted)
    float height = 2.0f;
    float strength = 0.0f;             // 0..1 share of health removed by the hit
    uint8_t element = 0;               // 0 a plain blow, 1 fire, 2 lightning, 3 ice, 4 acid
    GoreMaterial material = GoreMaterial::kFlesh;   // of the struck body
    BlowSource source = BlowSource::kNone;
    uint8_t kind = 0;                  // of the struck creature (gore_profile)
};
// What a hit leaves on the struck body for a while (character shading). Blood needs Blood & Guts and a body with red blood.
enum class HitWear : uint8_t { kNone, kBlood, kFrost, kEmber };
inline HitWear hit_wear(const SceneHit& hit, bool gore) {
    switch (hit.element) {
        case 0: return gore && hit.material == GoreMaterial::kFlesh ? HitWear::kBlood : HitWear::kNone;
        case 1: return HitWear::kEmber;
        case 3: return HitWear::kFrost;
        default: return HitWear::kNone;
    }
}

// ---- summoning (kSummoningEffects). Read from the class-3 generator items (Item.u at +C4) and the creature
// table; the guest is never written, so spawn timing stays exactly the arcade's.
inline constexpr float kSummonForm = 0.55f;    // seconds a spawned creature takes to materialise
inline constexpr float kSummonLife = 1.10f;    // lifetime of the spawn burst (shockwave, pillar, sparks)
struct GeneratorGlow {
    uint32_t node = 0;              // generator item node (its model glows)
    float position[3] = {};         // world position (item +2C, the node translation)
    float radius = 1.0f;            // item radius (definition size)
    float charge = 0.0f;            // 0..1: progress of the spawn timer towards the next creature
    float active = 0.0f;            // 0..1: smoothed "the timer is counting" (players near, room for a creature)
    float flare = 0.0f;             // 1 at a spawn, decays over 0.6 s
    std::array<float, 3> colour{};
    uint32_t seed = 0;
};
// The generator's heartbeat: the beat count is a function of the charge itself (12 beats over a full charge,
// four times as fast at the end as at the start), so it accelerates towards the spawn without a phase jump when
// the arcade's delay changes. 1 on a beat, near 0 between beats.
inline float generator_pulse(float charge) {
    const float beats = 6.0f * (charge + charge * charge * charge);
    const float wave = 0.5f + 0.5f * std::cos(6.28318531f * beats);
    return wave * wave * wave * wave;
}
// Telegraph strength: 0 while the timer does not count, rising with the square of the charge.
inline float generator_intensity(const GeneratorGlow& g) {
    return g.active * (0.22f + 0.78f * g.charge * g.charge);
}
struct SummonEvent {
    uint32_t creature = 0;          // creature root node; 0 until the new creature is matched
    uint32_t generator = 0;         // generator node
    float origin[3] = {};           // where the creature stands (its floor point)
    float source[3] = {};           // generator position
    float height = 2.0f;            // creature height
    float radius = 1.0f;            // generator radius
    float born = 0.0f;
    std::array<float, 3> colour{};
    uint32_t seed = 0;
};

// Short-lived deposition events; the renderer retains stains on actual mesh surfaces.
struct GoreSplash {
    float center[3] = {}, colour[3] = {};
    float radius = 1, born = 0;
    uint32_t id = 0;
};

struct GoreState {
    uint64_t epoch = 0;
    std::vector<GoreSplash> splashes;
    // Sorted identities from the previous draw set for deaths observed in this capture.
    std::vector<uint64_t> departing_parts;
    std::array<uint32_t, 29> actor_nodes{};
    std::array<SceneHit, 25> hits{};
    int realm = -1;
    float floor_y = 0.0f;
    bool has_floor = false;
    std::vector<GorePool> marks;
    std::vector<GoreBurst> impacts;
    std::vector<CombatAccent> combat;
    unsigned combat_sounds{};
    std::vector<GeneratorGlow> generators;
    std::vector<ElementalDeath> elemental;
    std::vector<SummonEvent> summons;

    std::vector<GorePool> pools;
    std::vector<GoreFragment> fragments;
    std::vector<GoreDrop> drops;
    std::vector<GoreRibbon> ribbons;
    std::vector<GoreBurst> bursts;
    // Next-generation destruction (docs/NEXTGEN_GORE.md): staged effect records (gore_fx.h) and the deaths whose
    // sequences are still running (stable ids, chain groups, attack, intensity) for the renderer and audio.
    GoreFx fx;
    std::vector<DeathContext> deaths;

    void clear();
    void reserve_default();
    bool empty() const { return pools.empty() && fragments.empty() && drops.empty() && ribbons.empty() && bursts.empty(); }
};

const GoreProfile& gore_profile(uint32_t enemy_kind);

inline constexpr unsigned kLimbMaxPieces = 10;
inline constexpr unsigned kMaxPoseParts = 24;

enum class DeathStyle : uint8_t {
    kRupture = 0,   // balanced bloody burst & dismemberment
    kCleave = 1,    // sheared into 3-4 heavy chunks that tumble forward with wide arterial spray
    kBlast = 2,     // high-energy shred into more pieces flying wide and spinning fast
    kFountain = 3,  // skyward pop-up: pieces launch high and rain down with tall arterial geysers
    kSkid = 4,      // low, fast directional knockback: parts skip and smear bloody trails
};

// A death whose real body parts break apart (scene_limbs.h). Identities are (generation << 32) | node of the
// creature's drawn meshes; the limb tracker copies those objects (preferring the clean living pose right before
// death so no death-animation frame or white death flash ever leaks onto severed parts) and flies them apart.
struct DismemberEvent {
    uint32_t kind = 0, slot = 0;
    std::array<uint64_t, kMaxPoseParts> parts{};
    unsigned count = 0;
    GoreBlow blow;
    float floor_y = 0.0f, height = 2.0f;
    float center[3] = {};
    float shift[3] = {};            // small world translation from living pose to death frame (for seamless split)
    unsigned element = 0;
    bool explosive = false;
    bool overkill = false;
    bool use_prev_pose = false;     // true: look up parts in LimbTracker::prev_objects_ first (living pose)
    bool bomb_stripped = false;     // a bomber (AI 0x12): the cut was planned on the body without its bomb (limb_strip_bomb)
    DeathStyle style = DeathStyle::kRupture;
    float energy = 1.0f;
    // A single-mesh body is cut anatomically into splits[j] real body parts (limb_split);
    // piece[j][k] = object-space centre xyz and radius of piece k;
    // wound[j][k] = object-space severed seam / joint socket xyz and validity flag (>0) of piece k.
    // splits[j] == 0: articulated sub-mesh thrown whole (piece[j][0] / wound[j][0] hold its centroid & joint).
    std::array<uint8_t, kMaxPoseParts> splits{};
    float piece[kMaxPoseParts][kLimbMaxPieces][4] = {};
    float wound[kMaxPoseParts][kLimbMaxPieces][4] = {};
    // ---- next-generation destruction (appended; older readers ignore them) ----
    uint64_t event_id = 0;          // stable death identity (destruction_sequence.h death_event_id); 0 = legacy
    uint16_t anatomy = 0;           // destruction_profile.h anatomy:: hint bits of this enemy
    uint8_t signature = 0;          // DestructionSignature
    AttackClass attack = AttackClass::kUnknown;
    float intensity = 0.0f;         // 0..1 visual overkill intensity
    float separation = 0.0f;        // seconds after the hit the primary separation is scheduled (0.04..0.10)
};
// Enemy types whose models are cut into their real parts on death. Never bosses (types 30 and up).
bool gore_dismembers(uint32_t enemy_kind);

// The flight of one dismembered piece (scene_limbs.h), handed back to the gore tracker so the piece bleeds:
// arterial jets from its real severed stump at split time, spinning spray & ribbons whipping off the rotating
// stump along its arc, a splash where it lands, a skid smear, and post-landing blood spurts + an oozing pool
// spilling out of the severed end where it comes to rest. Closed form, like the piece.
struct LimbBleed {
    uint32_t kind = 0, element = 0, seed = 1;
    float height = 2.0f, floor_y = 0.0f;
    float born = 0.0f, flight = 0.0f, bounce_t = 0.0f, settle = 0.0f; // bounce_t: 2nd touch (0 if none), settle: rest
    float origin[3] = {}, velocity[3] = {}, gravity = 18.0f;
    float land[3] = {}, rest[3] = {}, radius = 0.3f;                 // first landing spot, rest spot, world radius
    float stump_offset[3] = {};     // world-space vector from piece pivot to severed stump at t = 0
    float stump_dir[3] = {};        // unit world-space outward direction from severed stump at t = 0
    float axis[3] = {0, 1, 0};      // Rodrigues tumble axis
    float spin = 0.0f;              // angular velocity (rad/s) during flight
    float rest_stump[3] = {};       // world-space position of severed stump once piece comes to rest
    float rest_stump_dir[3] = {};   // horizontal unit direction blood spills out of the resting stump
    bool torso = false;
    bool overkill = false;
    bool falls = false;
    float drag = 0.0f;              // appended: material air drag of the piece (filled by the limb tracker; 0 = none)
};

// Guest-frame tracker. It observes creature records without changing guest state and retains
// the remains until the level identity changes or gore is switched off.
struct BossPoseStore;   // scene_gore.cpp
class GoreTracker {
public:
    void set_enabled(bool enabled);
    void set_level(GoreLevel level);
    void set_enhancements(unsigned features);
    void reset();
    void observe(const GuestRam& ram, const FrameState& frame, GoreState& out,
                 std::span<const SceneObject> objects = {});
    const GoreState& state() const { return state_; }
    // After LimbTracker::apply on the same capture: blood from every piece spawned this capture, added to the
    // retained remains and to out (the capture's copy). Nothing at gore Off; dry materials and frozen kills skip.
    void add_limb_bleed(std::span<const LimbBleed> bleed, GoreState& out, const GuestRam& ram);
    // After LimbTracker::apply: one landing of a dismembered piece (LimbTracker::impacts(), future game time). Heavy
    // landings and secondary breakage get a layered destruction cue (destruction_audio.h) when the contact time
    // passes; light ones keep only the per-piece landing sound. Gore Off: ignored.
    void add_limb_impact(float time, const float pos[3], float speed, float mass, GoreMaterial material, bool breaks,
                         uint8_t contact);
    std::span<const DismemberEvent> dismember_events() const { return dismember_; }
    std::span<const uint32_t> dismembered_nodes() const { return dismembered_nodes_; }
    // Appends the node address of every creature part recorded by the last observe() (unsorted, may repeat). These
    // poses are the only ones a later capture's DismemberEvent with use_prev_pose names, so they bound what
    // LimbTracker must keep of this capture for find_part.
    void pose_nodes(std::vector<uint32_t>& out) const;
    uint64_t level_epoch() const { return epoch_; }
    bool dismembers() const { return level_ != GoreLevel::kOff || (enhancements_ & kDismemberment) != 0; }
    GoreLevel level() const { return level_; }

private:
    struct PosePart {
        uint32_t model = 0, lodrec = 0, model_base = 0;
        uint64_t identity = 0;
        std::array<float, 12> world{};
        bool billboard_card = false;
    };
    struct DeathPose {
        std::array<PosePart, kMaxPoseParts> parts{};
        unsigned count = 0;
    };
    struct Creature {
        uint32_t node = 0, kind = 0, state = 0;
        uint32_t carrier = 0;          // parent node of the creature (a boat or lift when it rides one)
        uint32_t shadow_node = 0, extra_node = 0;
        uint64_t shadow_identity = 0, extra_identity = 0;
        bool seen = false, death_seen = false, dismembered = false;
        float health = 0.0f, spray_at = -1.0f;
        SceneHit hit;
        GoreBlow blow;                 // last blow and when it landed: a death seen a frame later keeps its direction
        float blow_time = -1.0e9f;
        std::array<uint8_t, 0x368> record{};
        DeathPose pose;
    };
    GoreState state_;
    std::vector<DismemberEvent> dismember_;
    std::vector<uint32_t> dismembered_nodes_;
    struct WeaponState {
        uint32_t node{}, flags{};
        float acquired{-1};
    };
    std::array<WeaponState, 4> weapons_{};
    struct SoundIdentity { uint32_t node{}, end{}; CombatCue cue{}; int type{}, owner{}; bool projectile{}; };
    std::array<SoundIdentity, 48> last_sounds_{};
    void observe_combat(const GuestRam& ram, const FrameState& frame);
    // Last moving state of each attacking effect slot: contact clears a projectile's motion on the frame it lands.
    struct ProjectileTrack { uint32_t node{}; float pos[3]{}, vel[3]{}; float seen{-1.0e9f}; };
    std::array<ProjectileTrack, 48> projectiles_{};
    void track_projectiles(const GuestRam& ram, const FrameState& frame);
    GoreBlow blow_at(const GuestRam& ram, const FrameState& frame, const float point[3], float height) const;
    struct GeneratorTrack {
        uint32_t item{}, node{};
        int16_t timer{}, peak{};
        int8_t spawned{};
        float counting_at{-1.0e9f}, spawned_at{-1.0e9f}, active{};
        bool seen{};
    };
    std::vector<GeneratorTrack> generators_;
    void observe_generators(const GuestRam& ram, const FrameState& frame, uint32_t creature_count);
    std::array<Creature, 25> creatures_{};
    // Moving scenery carrying remains (the Sky boat): last world matrix of each carrier node. Remains keep
    // world coordinates and are moved rigidly by each carrier's frame-to-frame motion.
    struct Carrier {
        uint32_t node{};
        uint32_t parent{};
        uint32_t payload{};
        uint8_t type{};
        std::array<float, 12> world{};
    };
    std::vector<Carrier> carriers_;
    struct CarrierDelta { uint32_t node = 0; std::array<float, 12> d{}; float pool_turn = 0.0f; };
    std::vector<uint32_t> scratch_used_;
    std::vector<uint32_t> scratch_detach_;
    std::vector<CarrierDelta> scratch_deltas_;
    std::vector<uint32_t> scratch_hidden_roots_;
    std::shared_ptr<Mesh> scratch_mesh_;
    void move_carried(const GuestRam& ram);
    void add_carrier(const GuestRam& ram, uint32_t node);
    // Puts the remains spawned since the given counts on the level's real floor (gore_ground.h): arcs land on the
    // surface under their landing point, pools sit on it, and anything over a pit or off the edge falls away.
    void ground_new(const GuestRam& ram, size_t pools, size_t marks, size_t fragments, size_t drops);
    void tag_carried(const GuestRam& ram, uint32_t carrier, size_t pools, size_t marks, size_t fragments, size_t drops);
    const GroundProbe* ground_ = nullptr;   // the level's floor while observe() runs
    uint32_t realm_ = 0, level_data_ = 0, world_ = 0;
    GoreLevel level_ = GoreLevel::kOff;
    bool have_level_ = false;
    uint32_t deaths_ = 0, sprays_ = 0;
    // Next-generation destruction: scheduled stages of every running death, and the life counter of each creature
    // slot (bumped when a new creature occupies it) that makes the stable death identity.
    DeathSequencer sequencer_;
    std::array<uint32_t, 25> life_{};
    uint32_t fx_ids_ = 0;              // unique ids of decal / stain records in this level epoch
    struct Footsteps { float last[3]{}; float wet_until = -1.0f; uint8_t fluid = 0, side = 0; bool have = false; };
    std::array<Footsteps, 4> steps_{};
    void observe_footprints(const GuestRam& ram, const FrameState& frame);
    void run_stage(const DeathSequence& seq, DeathStage stage, float now);
    // Signature accents, wound fluids, environmental records and the secondary rupture / aftershock bursts of a
    // sequenced death (spawn_death's next-generation tail).
    void spawn_signature(const GuestRam& ram, const DeathSequence& seq, const std::array<float, 3>& body,
                         const float pos[3], float height, float scale, float lift, const GoreProfile& p, bool wet,
                         float conf, float now, float t_sep, uint32_t& random,
                         std::span<const std::array<float, 3>> surface, const std::array<float, 3>& exit, size_t first_chunk);
    void run_beat(const DeathSequence& seq, unsigned beat, float now);
    void retire_fx(float now);
    float sound_time_ = -1.0f;         // game time of the previous capture (landing sound window)
    struct LimbLand { float at = 0.0f; GoreMaterial material = GoreMaterial::kFlesh; bool first = true; float pos[3] = {}; };
    std::vector<LimbLand> limb_lands_;
    struct LimbHeavy { float at = 0.0f; float pos[3] = {}; float intensity = 0.0f; GoreMaterial material = GoreMaterial::kFlesh; bool breaks = false; uint32_t seed = 1; };
    std::vector<LimbHeavy> limb_heavy_;
    void observe_landings(const FrameState& frame);
    unsigned enhancements_ = 0;
    uint64_t epoch_ = 0;

    // Boss critter records (0x80236990, stride 0x288; the bosses of levels with type 0x1E..0x28 and their parts)
    // are not creature records. Each one is tracked here, and its hits and death go through the creature effects
    // with body_ pointing at a creature-layout copy (kind = level type = enemy type 30..40, node, position,
    // height, health) instead of a guest creature record.
    struct BossTrack {
        uint32_t record = 0, type = 0, node = 0;
        bool seen = false, dead = false;
        bool confirmed_kill = false;
        float spray_origin[3] = {};
        bool main = false;              // the boss itself (its type file says boss), not one of its parts
        uint32_t life = 0;              // finale identity
        float health = 0.0f, spray_at = -1.0e9f, blow_time = -1.0e9f;
        GoreBlow blow;
    };
    // A boss main record that died and then disappeared: confirmed as terminal when no boss main record is alive
    // again within kBossConfirm seconds (a phase change / second form brings one back and cancels it).
    struct BossFinale {
        bool pending = false;
        unsigned slot = 0;
        uint32_t kind = 0, life = 0;
        float vanished_at = 0.0f;
        GoreBlow blow;
        std::array<uint8_t, 0x368> body{};
    };
    BossFinale finale_;
    uint32_t boss_lives_ = 0;
    std::shared_ptr<BossPoseStore> boss_store_;   // final valid pose per boss slot (SceneObject copies)
    void fire_boss_finale(const GuestRam& ram, const FrameState& frame);
    std::array<BossTrack, 8> bosses_{};
    std::array<uint8_t, 0x368> body_buf_{};
    const uint8_t* body_ = nullptr;
    float spray_boost_ = 1.0f;          // size and count factor of a hit spray (1 for creatures, raised for a boss)
    void observe_bosses(const GuestRam& ram, const FrameState& frame, std::span<const SceneObject> objects);
    uint32_t body_u32(const GuestRam& ram, uint32_t cr, unsigned offset) const;
    float body_f32(const GuestRam& ram, uint32_t cr, unsigned offset) const;

    void clear_level();
    void spawn_impact(const GuestRam& ram, const FrameState& frame, unsigned slot, bool death, const GoreBlow& blow);
    void spawn_death(const GuestRam& ram, const FrameState& frame, unsigned slot,
                     const DeathPose& pose, const GoreBlow& blow,
                     DeathStyle style = DeathStyle::kRupture, float energy = 1.0f,
                     const DeathSequence* sequence = nullptr, const DismemberEvent* split = nullptr);
    void spawn_hit_spray(const GuestRam& ram, const FrameState& frame, unsigned slot,
                         float severity, const float wound[3], const GoreBlow& blow);
};

} // namespace gdl::scene
