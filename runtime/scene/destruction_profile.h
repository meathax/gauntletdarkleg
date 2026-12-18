#pragma once
// Next-generation destruction (docs/NEXTGEN_GORE.md sections 3, 5, 9, 10 and 11):
//   DestructionProfile   enemy-specific signature, variants, materials, anatomy hints and stage timing (41 types)
//   attack classification from verified game-state evidence, overkill intensity and variant selection
//   GoreBudget           per-level bounded resources, including Carnage, with the section 11 priority order
// Header-only; read by scene_gore.cpp (the tracker), scene_limbs.cpp and the renderer.

#include "scene_gore.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace gdl::scene {

enum class DestructionSignature : uint8_t {
    // flesh
    kBodySplit, kHeavyCollapse, kInfernalBurst, kCompactBurst, kSegmented, kArcaneDetonation, kTailShed,
    kRottingCollapse, kMomentumBreak, kFingerBurst, kSparkBurst, kMultiNode,
    // insects, parasites, acid
    kClawTail, kRadialLegs, kPressureBurst, kToxicChain, kLiquidCollapse,
    // undead, supernatural
    kBoneScatter, kUnravel, kSpectralImplosion, kSoulCollapse, kUnstableVoid,
    // armoured, elemental
    kArmourEject, kSplinter, kCrackShatter, kFrostExplosion, kRubble, kStructuralCollapse, kWingStone,
    // boss finales
    kDragonFinale, kChimeraFinale, kGenieFinale, kDriderFinale, kPlagueFinale, kYetiFinale, kWraithFinale,
    kLichFinale, kSkorneFinale, kGarmFinale,
};

// Fluid identity for the renderer's material table (section 6.3).
enum class FluidKind : uint8_t { kNone, kBlood, kDemonBlood, kRotBlood, kIchor, kAcid, kSap, kSpectral };

// Anatomy hints (section 4.1) for the limb classifier: what this creature is known to have.
namespace anatomy {
inline constexpr uint16_t kHead = 1u << 0, kArms = 1u << 1, kLegs = 1u << 2, kQuadruped = 1u << 3,
    kEightLegs = 1u << 4, kTail = 1u << 5, kWings = 1u << 6, kClaws = 1u << 7, kHorns = 1u << 8,
    kArmour = 1u << 9, kHelmet = 1u << 10, kSegments = 1u << 11, kFingers = 1u << 12, kBranches = 1u << 13,
    kBandages = 1u << 14, kMultiNode = 1u << 15;
}

// Signature accents the tracker emits on top of the material effects.
namespace accent {
inline constexpr uint16_t kEmbers = 1u << 0,      // burning infernal fragments and drifting embers
    kSparks = 1u << 1,                            // metal / infernal sparks
    kLingerMist = 1u << 2,                        // lingering cloud after the burst (decay, toxin, dust, frost)
    kShockwave = 1u << 3,                         // expanding ring / detonation at the rupture
    kImplode = 1u << 4,                           // pulls in before it releases (spectral)
    kDust = 1u << 5,                              // descending dust at the impacts
    kVapour = 1u << 6,                            // rising vapour from the residue
    kSpiral = 1u << 7,                            // fragments spiral (tangential launch)
    kSoulRise = 1u << 8,                          // escaping spirit rising from the remains
    kGeyser = 1u << 9,                            // upward eruption of fluid at the rupture
    kShards = 1u << 10,                           // extra small glinting shards (scales, crystals)
    kFrost = 1u << 11,                            // frost cloud
    kRibbons = 1u << 12,                          // elongated airborne trails
    kSplinters = 1u << 13;                        // splinters and bark
}

struct DestructionProfile {
    const char* name = "";
    DestructionSignature signature{};
    FluidKind fluid = FluidKind::kBlood;
    uint16_t anatomy = 0;
    std::array<DeathStyle, 3> variants{};          // [0] signature style, [1] and [2] secondary variations
    std::array<uint8_t, 3> weights = {60, 25, 15};
    DeathStyle overkill = DeathStyle::kBlast;      // overkill variant
    // stage timing, seconds after the hit (section 7)
    float separation = 0.05f;                      // primary separation, 0.04..0.10
    float rupture = 0.0f;                          // secondary rupture (0 = none); > 0.25 is a delayed rupture
    uint8_t aftershocks = 0;                       // delayed secondary bursts after the rupture
    float aftershock_gap = 0.0f;
    float sequential = 0.0f;                       // spread of sequential separation along the body (s)
    // motion shaping (multipliers on the material motion)
    float mass = 1.0f;                             // heavy bodies keep remains close; light ones fly and spin
    float out = 1.0f, up = 1.0f, gravity = 1.0f;
    float radial = 0.0f;                           // 0 blow-led .. 1 fully radial
    float low = 0.0f;                              // 0 .. 1 keep it low and forward
    // light (section 8): flash colour and strength, 0 = none
    std::array<float, 3> flash{};
    float flash_power = 0.0f;
    uint16_t accents = 0;
    std::array<float, 3> accent_colour{};
    bool boss = false;
    float finale = 0.0f;                           // bosses: finale length in seconds (<= 3)
};

inline const DestructionProfile& destruction_profile(uint32_t kind) {
    using S = DestructionSignature; using D = DeathStyle; using F = FluidKind;
    namespace A = anatomy; namespace X = accent;
    static const DestructionProfile table[] = {
        {.name = "SCORPION", .signature = S::kClawTail, .fluid = F::kIchor, .anatomy = A::kTail | A::kClaws | A::kEightLegs,
         .variants = {D::kCleave, D::kBlast, D::kRupture}, .separation = 0.05f, .rupture = 0.16f, .mass = 0.9f, .up = 0.9f,
         .accents = X::kGeyser, .accent_colour = {0.30f, 0.62f, 0.08f}},
        {.name = "TROLL", .signature = S::kHeavyCollapse, .anatomy = A::kHead | A::kArms | A::kLegs,
         .variants = {D::kCleave, D::kRupture, D::kSkid}, .separation = 0.08f, .rupture = 0.42f, .mass = 1.6f, .out = 0.75f,
         .up = 0.7f, .gravity = 1.15f, .accents = X::kDust, .accent_colour = {0.40f, 0.34f, 0.28f}},
        {.name = "DEMON", .signature = S::kInfernalBurst, .fluid = F::kDemonBlood, .anatomy = A::kHead | A::kHorns | A::kArms | A::kLegs,
         .variants = {D::kBlast, D::kRupture, D::kFountain}, .separation = 0.04f, .rupture = 0.12f, .out = 1.15f, .up = 1.1f,
         .flash = {1.0f, 0.35f, 0.08f}, .flash_power = 1.0f, .accents = X::kEmbers | X::kShockwave, .accent_colour = {1.0f, 0.45f, 0.10f}},
        {.name = "RAT", .signature = S::kCompactBurst, .anatomy = A::kHead | A::kTail | A::kQuadruped,
         .variants = {D::kSkid, D::kRupture, D::kBlast}, .overkill = D::kSkid, .separation = 0.04f, .mass = 0.6f, .out = 1.2f,
         .up = 0.45f, .low = 0.8f},
        {.name = "GRUNT", .signature = S::kBodySplit, .anatomy = A::kHead | A::kArms | A::kLegs,
         .variants = {D::kCleave, D::kRupture, D::kFountain}, .separation = 0.05f, .out = 1.05f, .accents = X::kRibbons},
        {.name = "KNIGHT", .signature = S::kArmourEject, .fluid = F::kNone, .anatomy = A::kHead | A::kHelmet | A::kArmour | A::kArms | A::kLegs,
         .variants = {D::kBlast, D::kCleave, D::kRupture}, .separation = 0.05f, .mass = 1.3f, .out = 1.1f, .up = 1.2f,
         .flash = {1.0f, 0.85f, 0.55f}, .flash_power = 0.35f, .accents = X::kSparks, .accent_colour = {1.0f, 0.82f, 0.45f}},
        {.name = "SNAKE", .signature = S::kSegmented, .anatomy = A::kHead | A::kTail | A::kSegments,
         .variants = {D::kCleave, D::kSkid, D::kRupture}, .separation = 0.05f, .sequential = 0.18f, .mass = 0.8f, .up = 0.7f},
        {.name = "SORCERER", .signature = S::kArcaneDetonation, .anatomy = A::kHead | A::kArms,
         .variants = {D::kFountain, D::kBlast, D::kRupture}, .separation = 0.06f, .rupture = 0.22f, .up = 0.8f, .gravity = 0.45f,
         .flash = {0.62f, 0.30f, 1.0f}, .flash_power = 0.8f, .accents = X::kShockwave, .accent_colour = {0.62f, 0.30f, 1.0f}},
        {.name = "MUMMY", .signature = S::kUnravel, .fluid = F::kNone, .anatomy = A::kHead | A::kArms | A::kLegs | A::kBandages,
         .variants = {D::kRupture, D::kCleave, D::kFountain}, .separation = 0.07f, .rupture = 0.30f, .mass = 0.9f, .out = 0.8f,
         .up = 0.8f, .accents = X::kDust | X::kRibbons, .accent_colour = {0.62f, 0.55f, 0.40f}},
        {.name = "SPIDER", .signature = S::kRadialLegs, .fluid = F::kIchor, .anatomy = A::kEightLegs,
         .variants = {D::kBlast, D::kRupture, D::kFountain}, .separation = 0.05f, .rupture = 0.18f, .mass = 0.8f, .radial = 0.85f,
         .accents = X::kGeyser, .accent_colour = {0.25f, 0.55f, 0.06f}},
        {.name = "LIZARDMAN", .signature = S::kTailShed, .anatomy = A::kHead | A::kArms | A::kLegs | A::kTail,
         .variants = {D::kCleave, D::kSkid, D::kRupture}, .separation = 0.05f, .accents = X::kShards,
         .accent_colour = {0.24f, 0.40f, 0.18f}},
        {.name = "TREEFOLK", .signature = S::kSplinter, .fluid = F::kSap, .anatomy = A::kArms | A::kLegs | A::kBranches,
         .variants = {D::kRupture, D::kCleave, D::kBlast}, .separation = 0.06f, .rupture = 0.20f, .mass = 1.3f, .out = 0.95f,
         .up = 0.95f, .accents = X::kSplinters | X::kDust, .accent_colour = {0.85f, 0.55f, 0.12f}},
        {.name = "MAGGOT", .signature = S::kPressureBurst, .fluid = F::kAcid, .anatomy = A::kSegments,
         .variants = {D::kRupture, D::kFountain, D::kBlast}, .separation = 0.10f, .rupture = 0.14f, .radial = 0.7f, .low = 0.3f,
         .accents = X::kVapour, .accent_colour = {0.60f, 0.80f, 0.10f}},
        {.name = "ZOMBIE", .signature = S::kRottingCollapse, .fluid = F::kRotBlood, .anatomy = A::kHead | A::kArms | A::kLegs,
         .variants = {D::kRupture, D::kCleave, D::kSkid}, .separation = 0.07f, .mass = 1.1f, .out = 0.7f, .up = 0.6f,
         .gravity = 1.1f, .accents = X::kLingerMist, .accent_colour = {0.32f, 0.30f, 0.16f}},
        {.name = "PLAGUE", .signature = S::kToxicChain, .fluid = F::kAcid, .anatomy = A::kHead | A::kArms,
         .variants = {D::kBlast, D::kRupture, D::kFountain}, .separation = 0.05f, .rupture = 0.18f, .aftershocks = 3,
         .aftershock_gap = 0.17f, .flash = {0.45f, 0.90f, 0.15f}, .flash_power = 0.5f, .accents = X::kVapour | X::kLingerMist,
         .accent_colour = {0.50f, 0.80f, 0.15f}},
        {.name = "WOLF", .signature = S::kMomentumBreak, .anatomy = A::kHead | A::kQuadruped | A::kTail,
         .variants = {D::kSkid, D::kCleave, D::kRupture}, .separation = 0.04f, .out = 1.25f, .up = 0.8f, .low = 0.3f,
         .accents = X::kRibbons},
        {.name = "ICE GRUNT", .signature = S::kCrackShatter, .fluid = F::kNone, .anatomy = A::kHead | A::kArms | A::kLegs,
         .variants = {D::kRupture, D::kBlast, D::kCleave}, .separation = 0.09f, .out = 1.05f, .flash = {0.70f, 0.85f, 1.0f},
         .flash_power = 0.5f, .accents = X::kFrost | X::kShards, .accent_colour = {0.78f, 0.90f, 1.0f}},
        {.name = "ICE DEMON", .signature = S::kFrostExplosion, .fluid = F::kNone, .anatomy = A::kHead | A::kHorns | A::kArms | A::kLegs,
         .variants = {D::kBlast, D::kRupture, D::kFountain}, .separation = 0.05f, .rupture = 0.14f, .mass = 1.3f, .out = 1.25f,
         .flash = {0.60f, 0.82f, 1.0f}, .flash_power = 0.9f, .accents = X::kFrost | X::kShockwave | X::kLingerMist,
         .accent_colour = {0.75f, 0.88f, 1.0f}},
        {.name = "DOG", .signature = S::kMomentumBreak, .anatomy = A::kHead | A::kQuadruped | A::kTail,
         .variants = {D::kSkid, D::kRupture, D::kCleave}, .separation = 0.04f, .mass = 0.75f, .out = 1.3f, .up = 0.8f,
         .low = 0.35f, .accents = X::kRibbons},
        {.name = "SKELETON", .signature = S::kBoneScatter, .fluid = F::kNone, .anatomy = A::kHead | A::kArms | A::kLegs,
         .variants = {D::kBlast, D::kRupture, D::kFountain}, .separation = 0.04f, .mass = 0.7f, .out = 1.2f, .up = 1.1f,
         .accents = X::kDust, .accent_colour = {0.62f, 0.58f, 0.48f}},
        {.name = "GHOST", .signature = S::kSpectralImplosion, .fluid = F::kSpectral,
         .variants = {D::kRupture, D::kFountain, D::kBlast}, .separation = 0.08f, .rupture = 0.16f, .gravity = 0.35f,
         .radial = 1.0f, .flash = {0.30f, 0.90f, 1.0f}, .flash_power = 0.7f, .accents = X::kImplode | X::kShockwave,
         .accent_colour = {0.30f, 0.90f, 1.0f}},
        {.name = "ACID", .signature = S::kLiquidCollapse, .fluid = F::kAcid,
         .variants = {D::kRupture, D::kSkid, D::kFountain}, .separation = 0.05f, .up = 0.5f, .radial = 0.8f, .low = 0.4f,
         .flash = {0.45f, 0.95f, 0.15f}, .flash_power = 0.45f, .accents = X::kVapour | X::kLingerMist,
         .accent_colour = {0.55f, 0.90f, 0.12f}},
        {.name = "HAND", .signature = S::kFingerBurst, .anatomy = A::kFingers,
         .variants = {D::kBlast, D::kRupture, D::kFountain}, .separation = 0.04f, .mass = 0.7f, .radial = 0.6f},
        {.name = "IMP", .signature = S::kSparkBurst, .fluid = F::kDemonBlood, .anatomy = A::kHead | A::kWings | A::kArms | A::kLegs,
         .variants = {D::kBlast, D::kFountain, D::kRupture}, .separation = 0.04f, .mass = 0.65f, .out = 1.3f, .up = 1.2f,
         .flash = {1.0f, 0.45f, 0.10f}, .flash_power = 0.6f, .accents = X::kEmbers | X::kSparks, .accent_colour = {1.0f, 0.55f, 0.12f}},
        {.name = "GARM2", .signature = S::kMultiNode, .anatomy = A::kHead | A::kQuadruped | A::kTail | A::kMultiNode,
         .variants = {D::kRupture, D::kBlast, D::kCleave}, .separation = 0.06f, .rupture = 0.20f, .aftershocks = 2,
         .aftershock_gap = 0.18f, .mass = 1.7f, .out = 0.9f, .flash = {0.85f, 0.35f, 1.0f}, .flash_power = 0.6f,
         .accents = X::kShockwave, .accent_colour = {0.85f, 0.35f, 1.0f}},
        // Type 25 is absent from the arcade type table: the statue is the unknown-type fallback.
        {.name = "STATUE", .signature = S::kRubble, .fluid = F::kNone,
         .variants = {D::kRupture, D::kBlast, D::kCleave}, .separation = 0.06f, .mass = 1.5f, .out = 0.8f, .up = 0.7f,
         .accents = X::kDust | X::kLingerMist, .accent_colour = {0.45f, 0.42f, 0.38f}},
        {.name = "GOLEM", .signature = S::kStructuralCollapse, .fluid = F::kNone, .anatomy = A::kHead | A::kArms | A::kLegs | A::kMultiNode,
         .variants = {D::kRupture, D::kCleave, D::kBlast}, .separation = 0.08f, .rupture = 0.30f, .aftershocks = 2,
         .aftershock_gap = 0.20f, .mass = 1.8f, .out = 0.7f, .up = 0.65f, .gravity = 1.2f, .accents = X::kDust,
         .accent_colour = {0.46f, 0.43f, 0.38f}},
        {.name = "DEATH", .signature = S::kSoulCollapse, .fluid = F::kSpectral, .anatomy = A::kHead,
         .variants = {D::kRupture, D::kFountain, D::kBlast}, .separation = 0.07f, .rupture = 0.20f, .gravity = 0.4f,
         .radial = 0.7f, .flash = {0.45f, 0.25f, 0.80f}, .flash_power = 0.6f, .accents = X::kImplode | X::kSoulRise,
         .accent_colour = {0.45f, 0.30f, 0.85f}},
        {.name = "IT", .signature = S::kUnstableVoid, .fluid = F::kSpectral,
         .variants = {D::kBlast, D::kRupture, D::kFountain}, .separation = 0.05f, .rupture = 0.15f, .aftershocks = 2,
         .aftershock_gap = 0.14f, .radial = 0.8f, .flash = {0.62f, 0.25f, 1.0f}, .flash_power = 0.8f,
         .accents = X::kShockwave, .accent_colour = {0.62f, 0.25f, 1.0f}},
        {.name = "GARGOYLE", .signature = S::kWingStone, .fluid = F::kNone, .anatomy = A::kHead | A::kWings | A::kArms | A::kLegs,
         .variants = {D::kRupture, D::kBlast, D::kCleave}, .separation = 0.06f, .mass = 1.3f, .out = 0.9f,
         .accents = X::kDust | X::kLingerMist, .accent_colour = {0.40f, 0.39f, 0.37f}},
        // Bosses 30..40: finales at the confirmed terminal disappearance (scene_gore.cpp observe_bosses).
        {.name = "DRAGON", .signature = S::kDragonFinale, .anatomy = A::kHead | A::kWings | A::kTail | A::kLegs,
         .variants = {D::kRupture, D::kBlast, D::kCleave}, .separation = 0.06f, .rupture = 0.35f, .aftershocks = 3,
         .aftershock_gap = 0.45f, .sequential = 0.9f, .mass = 2.2f, .flash = {1.0f, 0.38f, 0.08f}, .flash_power = 1.0f,
         .accents = X::kEmbers | X::kShockwave, .accent_colour = {1.0f, 0.45f, 0.10f}, .boss = true, .finale = 3.0f},
        {.name = "CHIMERA", .signature = S::kChimeraFinale, .anatomy = A::kHead | A::kWings | A::kTail | A::kMultiNode,
         .variants = {D::kRupture, D::kBlast, D::kCleave}, .separation = 0.06f, .rupture = 0.30f, .aftershocks = 3,
         .aftershock_gap = 0.50f, .mass = 2.0f, .flash = {1.0f, 0.55f, 0.20f}, .flash_power = 0.7f, .accents = X::kShockwave,
         .accent_colour = {1.0f, 0.55f, 0.20f}, .boss = true, .finale = 2.8f},
        {.name = "GENIE", .signature = S::kGenieFinale, .fluid = F::kSpectral,
         .variants = {D::kFountain, D::kRupture, D::kBlast}, .separation = 0.08f, .rupture = 0.50f, .aftershocks = 3,
         .aftershock_gap = 0.34f, .gravity = 0.3f,
         .radial = 1.0f, .flash = {0.40f, 0.62f, 1.0f}, .flash_power = 1.0f, .accents = X::kImplode | X::kSpiral | X::kShockwave,
         .accent_colour = {0.40f, 0.62f, 1.0f}, .boss = true, .finale = 2.4f},
        {.name = "DRIDER", .signature = S::kDriderFinale, .fluid = F::kIchor, .anatomy = A::kHead | A::kArms | A::kEightLegs,
         .variants = {D::kBlast, D::kRupture, D::kFountain}, .separation = 0.06f, .rupture = 0.80f, .aftershocks = 4,
         .aftershock_gap = 0.26f, .sequential = 0.7f,
         .mass = 1.8f, .radial = 0.8f, .accents = X::kGeyser | X::kShockwave, .accent_colour = {0.25f, 0.55f, 0.06f},
         .boss = true, .finale = 2.6f},
        {.name = "PBOSS", .signature = S::kPlagueFinale, .fluid = F::kAcid,
         .variants = {D::kBlast, D::kRupture, D::kFountain}, .separation = 0.06f, .rupture = 0.25f, .aftershocks = 5,
         .aftershock_gap = 0.35f, .mass = 1.6f, .flash = {0.45f, 0.95f, 0.15f}, .flash_power = 0.7f,
         .accents = X::kVapour | X::kLingerMist, .accent_colour = {0.50f, 0.85f, 0.12f}, .boss = true, .finale = 3.0f},
        {.name = "YETI", .signature = S::kYetiFinale, .fluid = F::kNone, .anatomy = A::kHead | A::kArms | A::kLegs,
         .variants = {D::kBlast, D::kRupture, D::kFountain}, .separation = 0.06f, .rupture = 0.20f, .aftershocks = 2,
         .aftershock_gap = 0.38f, .mass = 2.0f, .out = 1.2f,
         .flash = {0.65f, 0.85f, 1.0f}, .flash_power = 1.0f, .accents = X::kFrost | X::kShards | X::kLingerMist | X::kShockwave,
         .accent_colour = {0.78f, 0.90f, 1.0f}, .boss = true, .finale = 2.4f},
        {.name = "WRAITH", .signature = S::kWraithFinale, .fluid = F::kSpectral,
         .variants = {D::kRupture, D::kFountain, D::kBlast}, .separation = 0.07f, .rupture = 0.40f, .aftershocks = 3,
         .aftershock_gap = 0.40f, .gravity = 0.3f,
         .radial = 1.0f, .flash = {0.30f, 1.0f, 0.50f}, .flash_power = 0.9f, .accents = X::kImplode | X::kSpiral | X::kShockwave,
         .accent_colour = {0.30f, 1.0f, 0.50f}, .boss = true, .finale = 2.6f},
        {.name = "LICH", .signature = S::kLichFinale, .fluid = F::kNone, .anatomy = A::kHead | A::kArms,
         .variants = {D::kFountain, D::kBlast, D::kRupture}, .separation = 0.06f, .rupture = 0.35f, .aftershocks = 2,
         .aftershock_gap = 0.48f, .up = 1.4f, .gravity = 0.6f,
         .flash = {0.55f, 0.40f, 1.0f}, .flash_power = 0.9f, .accents = X::kSoulRise | X::kShockwave | X::kDust,
         .accent_colour = {0.55f, 0.90f, 0.70f}, .boss = true, .finale = 2.8f},
        {.name = "SKORNE", .signature = S::kSkorneFinale, .fluid = F::kDemonBlood, .anatomy = A::kHead | A::kHorns | A::kArms | A::kLegs,
         .variants = {D::kBlast, D::kRupture, D::kFountain}, .separation = 0.05f, .rupture = 0.30f, .aftershocks = 3,
         .aftershock_gap = 0.55f, .mass = 2.0f, .flash = {1.0f, 0.30f, 0.06f}, .flash_power = 1.0f,
         .accents = X::kEmbers | X::kShockwave, .accent_colour = {1.0f, 0.38f, 0.08f}, .boss = true, .finale = 3.0f},
        {.name = "SKORNE", .signature = S::kSkorneFinale, .fluid = F::kDemonBlood, .anatomy = A::kHead | A::kHorns | A::kArms | A::kLegs,
         .variants = {D::kBlast, D::kRupture, D::kFountain}, .separation = 0.05f, .rupture = 0.30f, .aftershocks = 3,
         .aftershock_gap = 0.55f, .mass = 2.0f, .flash = {1.0f, 0.30f, 0.06f}, .flash_power = 1.0f,
         .accents = X::kEmbers | X::kShockwave, .accent_colour = {1.0f, 0.38f, 0.08f}, .boss = true, .finale = 3.0f},
        {.name = "GARM1", .signature = S::kGarmFinale, .fluid = F::kNone, .anatomy = A::kHead | A::kWings | A::kLegs,
         .variants = {D::kRupture, D::kCleave, D::kBlast}, .separation = 0.08f, .rupture = 0.40f, .aftershocks = 2,
         .aftershock_gap = 0.50f, .mass = 2.4f, .out = 0.7f, .up = 0.55f, .gravity = 1.25f, .accents = X::kDust | X::kLingerMist,
         .accent_colour = {0.42f, 0.40f, 0.36f}, .boss = true, .finale = 2.6f},
    };
    static_assert(sizeof(table) / sizeof(table[0]) == 41, "one destruction profile per arcade enemy type 0..40");
    return table[kind < 41 ? kind : 25];
}

// ---- attack classification (section 5). Only verified evidence: the elemental flash base of the record, the
// bomber's AI code, and the BlowSource the tracker established (projectile path, melee reach, nearest player).
inline AttackClass classify_attack(BlowSource source, unsigned element, bool kamikaze, float* confidence = nullptr) {
    AttackClass a = AttackClass::kUnknown;
    float c = 0.0f;
    switch (element) {
        case 1: a = AttackClass::kFire; c = 1.0f; break;
        case 2: a = AttackClass::kLightning; c = 1.0f; break;
        case 3: a = AttackClass::kIce; c = 1.0f; break;
        case 4: a = AttackClass::kAcid; c = 1.0f; break;
        default:
            if (kamikaze) { a = AttackClass::kExplosive; c = 1.0f; }
            else if (source == BlowSource::kProjectile) { a = AttackClass::kProjectile; c = 1.0f; }
            else if (source == BlowSource::kMelee) { a = AttackClass::kMelee; c = 0.9f; }
            else if (source == BlowSource::kNearestPlayer) { a = AttackClass::kUnknown; c = 0.5f; }
            break;
    }
    if (confidence) *confidence = c;
    return a;
}

// How the attack shapes the remains (section 5 table), applied on top of the profile.
struct AttackResponse {
    float cone = 1.0f;       // share of the remains led by the blow direction (x blow confidence)
    float out = 1.0f, up = 1.0f;
    float exit_spray = 0.0f; // extra concentrated spray out of the far side (projectile)
    bool radial = false;     // omnidirectional fragmentation
};
inline AttackResponse attack_response(AttackClass a) {
    switch (a) {
        case AttackClass::kMelee:
        case AttackClass::kSlash: return {1.0f, 1.05f, 0.95f, 0.0f, false};        // directional separation, sweeping spray
        case AttackClass::kCrush: return {0.4f, 0.80f, 0.70f, 0.0f, true};         // compressed collapse, radial fragments
        case AttackClass::kProjectile: return {1.15f, 1.10f, 0.90f, 0.6f, false};  // displacement + concentrated exit spray
        case AttackClass::kExplosive: return {0.0f, 1.25f, 1.15f, 0.0f, true};     // omnidirectional
        case AttackClass::kFire:
        case AttackClass::kLightning: return {0.6f, 1.05f, 1.05f, 0.0f, false};
        case AttackClass::kIce: return {0.5f, 1.10f, 1.0f, 0.0f, true};            // crystalline shatter
        case AttackClass::kAcid: return {0.3f, 0.60f, 0.6f, 0.0f, false};          // dissolution
        default: return {};                                                        // category / direction / strength
    }
}

// Visual overkill intensity 0..1 (section 5): blow strength over the remaining health (the share of the
// remaining health the killing blow removed, > 1 beyond it), enemy size, elemental and explosive kills and
// confirmed simultaneous nearby deaths. Cosmetic only: never feeds back into the game.
inline float overkill_intensity(float strength, float height, unsigned element, bool explosive_attack, unsigned chain_size) {
    const float s = std::isfinite(strength) ? std::clamp(strength, 0.0f, 2.0f) : 1.0f;
    const float h = std::isfinite(height) ? std::clamp(height, 0.4f, 10.0f) : 2.0f;
    float k = std::max(0.0f, s - 1.0f) * 0.75f;                 // damage beyond the remaining health
    k *= std::clamp(2.2f / h, 0.55f, 1.25f);                     // a big body needs a bigger blow to read as overkill
    if (explosive_attack) k += 0.45f;
    if (element) k += 0.10f;
    if (chain_size > 1) k += std::min(0.30f, 0.07f * static_cast<float>(chain_size - 1u));
    return std::clamp(k, 0.0f, 1.0f);
}

// Deterministic variant: the overkill variant past the level's threshold, an explosive or radial attack prefers
// the blast, otherwise the profile's weighted signature / secondary variations.
inline DeathStyle select_destruction_variant(const DestructionProfile& p, AttackClass attack, float intensity,
                                             float overkill_threshold, uint32_t pick) {
    if (intensity >= overkill_threshold) return p.overkill;
    if (attack == AttackClass::kExplosive) return DeathStyle::kBlast;
    const unsigned total = std::max(1u, static_cast<unsigned>(p.weights[0]) + p.weights[1] + p.weights[2]);
    unsigned r = pick % total;
    for (unsigned i = 0; i < 3; ++i) {
        if (r < p.weights[i]) return p.variants[i];
        r -= p.weights[i];
    }
    return p.variants[0];
}

// ---- budgets (sections 9 and 11)
enum class GorePriority : uint8_t {
    kBodyFragments = 1,      // recognisable body fragments
    kPrimaryWound = 2,       // primary impact and wound effects
    kSignature = 3,          // enemy-specific signature destruction
    kLargeSplash = 4,        // large splashes and landing effects
    kStains = 5,             // persistent environmental stains
    kSecondaryFragments = 6, // secondary fragments
    kMist = 7,               // fine mist and decorative particles
};

struct GoreBudget {
    uint16_t fragments = 512, drops = 2048, pools = 448, marks = 96, ribbons = 160, bursts = 128, impacts = 40,
             splashes = 160;
    uint8_t death_pools = 1;      // pools per death before boss / overkill extras
    float overkill_threshold = 2.0f; // intensity at which the overkill variant is chosen (> 1 = never)
    bool signature = false;       // enemy-specific timing, motion and secondary bursts
    bool accents = false;         // signature accents (embers, sparks, shockwaves, frost, vapour ...)
    bool aftershocks = false;     // delayed secondary bursts
    bool chain = false;           // coordinated chain kills
    bool linger = false;          // lingering mist / aftermath clouds
    bool boss_finale = false;     // boss finale at the confirmed terminal disappearance
};

// Off keeps the former caps (the tracker's legacy path does not consult the new switches at Off).
inline GoreBudget gore_budget(GoreLevel level) {
    GoreBudget b;
    switch (level) {
        case GoreLevel::kOff:
            break;
        case GoreLevel::kLow:
            b.death_pools = 1;
            break;
        case GoreLevel::kMedium:
            b.death_pools = 3; b.signature = true; b.accents = true; b.chain = true; b.boss_finale = true;
            break;
        case GoreLevel::kHigh:
            b.fragments = 768; b.drops = 3584; b.pools = 768; b.ribbons = 256;
            b.death_pools = 5; b.signature = b.accents = b.aftershocks = b.chain = b.boss_finale = true;
            b.overkill_threshold = 0.85f;
            break;
        case GoreLevel::kExtreme:
            b.fragments = 1536; b.drops = 7168; b.pools = 1536; b.ribbons = 384;
            b.death_pools = 7; b.signature = b.accents = b.aftershocks = b.chain = b.linger = b.boss_finale = true;
            b.overkill_threshold = 0.65f;
            break;
        case GoreLevel::kCarnage:
            b.fragments = 2048; b.drops = 8960; b.pools = 1920; b.marks = 128; b.ribbons = 480; b.bursts = 176;
            b.impacts = 48; b.splashes = 192;
            b.death_pools = 9; b.signature = b.accents = b.aftershocks = b.chain = b.linger = b.boss_finale = true;
            b.overkill_threshold = 0.30f;
            break;
    }
    return b;
}

// Fill (0..1+) of the retained container a priority competes for: secondary fragments for the fragment pool,
// stains for the floor pools, mist and decorative particles for the bursts. Priorities 1..4 report 0: they are
// always emitted and the caps evict the oldest remains instead.
inline float budget_pressure(const GoreState& s, const GoreBudget& b, GorePriority p) {
    auto r = [](size_t n, unsigned cap) { return cap ? static_cast<float>(n) / static_cast<float>(cap) : 1.0f; };
    switch (p) {
        case GorePriority::kSecondaryFragments: return r(s.fragments.size(), b.fragments);
        case GorePriority::kStains: return r(s.pools.size(), b.pools);
        case GorePriority::kMist: return r(s.bursts.size(), b.bursts);
        default: return 0.0f;
    }
}

// Section 11 order: under pressure the lowest priorities go first; 1..4 are always kept (the retained caps
// then evict the oldest remains instead).
inline bool budget_allows(GorePriority p, float pressure) {
    switch (p) {
        case GorePriority::kMist: return pressure < 0.80f;
        case GorePriority::kSecondaryFragments: return pressure < 0.90f;
        case GorePriority::kStains: return pressure < 0.96f;
        default: return true;
    }
}

} // namespace gdl::scene
