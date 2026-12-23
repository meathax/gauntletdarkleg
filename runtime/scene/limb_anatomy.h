#pragma once
// Anatomical destruction engine (docs/NEXTGEN_GORE.md section 4): a cached anatomical reading of a dismembered mesh.
//
// The deterministic topological partition of limb_split (scene_limbs.cpp) stays the cut: it is a pure function of
// the mesh, so the capture side (centres, wounds) and the renderer (piece sub-meshes) agree without sharing state.
// On top of it this module derives, once per mesh content and piece count (AnatomyCache, bounded, thread safe):
//   - per piece shape: area-weighted centre of mass, principal axis and half extents, approximate volume / mass;
//   - a secondary-breakage split of every piece (two halves on its narrowest pinch, used when a brittle piece breaks
//     on its first heavy landing);
//   - an anatomical role per piece (head, torso, arm, leg, wing, tail, ...) from proportions, height, symmetry and a
//     per-enemy body plan table (manual overrides). Unreliable readings keep role kUnknown and the old size heuristic.
// Nothing here runs per frame: limb_split hits the cache on every repeat of the same keyframe mesh, and the tracker
// looks analyses up by LOD record without decoding meshes.

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

#include "scene_gore.h"

namespace gdl::scene {

struct Mesh;

enum class LimbRole : uint8_t {
    kUnknown,
    kHead, kNeck,
    kTorso, kUpperTorso, kLowerTorso,
    kArm, kLeg, kHand, kFoot,
    kWing, kTail,
    kHorn, kClaw,
    kArmour, kAccessory,       // armour plates / helmets; weapons, bombs and other carried items
    kAppendage,                // creature-specific: tentacle, finger, robe tatter, root, branch
    kSegment,                  // serpent / larva body segment
};
const char* limb_role_name(LimbRole role);

enum class LimbBodyPlan : uint8_t {
    kGeneric,      // no anatomical reading: roles stay unknown, old behaviour
    kBiped,
    kQuadruped,
    kArachnid,     // spider, scorpion, drider: radial legs around a body
    kSerpent,      // snake, maggot: a chain of segments
    kFloating,     // ghost, death, wraith, genie, IT: head and tatters
    kBlob,         // acid, plague: amorphous
    kTree,         // treefolk: crown, branch arms, root legs
    kHand,         // the hand: palm and fingers
};

// Manual per-enemy overrides (arcade types 0..40; others use the statue entry 25).
struct LimbKindInfo {
    LimbBodyPlan plan = LimbBodyPlan::kGeneric;
    bool tail = false, wings = false, horns = false, claws = false;
    bool armoured = false;     // cut seams show a metal lip (knight)
    bool heavy = false;        // big body: pieces stay closer, land harder
};
const LimbKindInfo& limb_kind_info(uint32_t enemy_kind);

// Shape of one piece in the mesh's object space.
struct LimbPieceShape {
    float com[3] = {};         // area-weighted centre of mass
    float axis[3] = {0, 1, 0}; // principal (longest) axis
    float ext[3] = {};         // principal half extents, descending
    float volume = 0.0f;       // ellipsoid volume of the half extents (thin parts clamped), object units^3
    float area = 0.0f;
    uint32_t tris = 0;
    bool elongated() const { return ext[0] > 2.1f * ext[1]; }
    bool flat() const { return ext[2] < 0.28f * ext[1]; }
};

// Most arms, legs and heads of the arcade's bodies are closed shells of their own, pushed into the torso: between them there
// is no cut edge. A joint opens both sides when such a limb comes off: the limb across its end, the other piece along the
// limb's outline.
struct LimbJoint {
    uint8_t limb = 0, other = 0;       // pieces
    float at[3] = {}, out[3] = {};     // the plane of the limb's cut; out: from the limb into the other piece
    std::vector<std::pair<uint32_t, uint8_t>> limb_tris;    // triangle of the limb, bit k: its corner k goes
    std::vector<float> hole;           // outline in that plane (xyz, convex, counter-clockwise looking along -out) ...
    std::vector<uint32_t> other_tris;  // ... cut into these triangles of the other piece, along out
};

struct LimbAnalysis {
    uint64_t hash = 0;          // mesh content (positions + topology + textures)
    uint32_t lodrec = 0, model = 0;
    unsigned pieces = 0;        // requested count (the variant)
    unsigned used = 0;          // pieces actually produced
    std::vector<uint8_t> assign;     // piece per triangle
    std::vector<uint8_t> half;       // secondary-breakage half (0/1) per triangle (0 where the piece cannot break)
    float centres[kLimbMaxPieces][4] = {};
    float wounds[kLimbMaxPieces][4] = {};
    LimbPieceShape shape[kLimbMaxPieces];
    bool breakable[kLimbMaxPieces] = {};
    float half_com[kLimbMaxPieces][2][3] = {};
    float half_mass[kLimbMaxPieces][2] = {};   // fraction of the piece's volume in each half
    float bmin[3] = {}, bmax[3] = {};
    float total_volume = 0.0f;
    std::vector<LimbJoint> joints;
    std::vector<uint8_t> second_layer;   // per triangle: 1 = the same triangle again, turned round (left out of the pieces)
};

// Analysis of a mesh split into `pieces` (cached; the first call per mesh content and count runs limb_split's
// partition). Never null.
std::shared_ptr<const LimbAnalysis> limb_analyse(const Mesh& mesh, unsigned pieces);
// The analysis most recently produced or reused for this LOD record (mesh.lodrec, mesh.model) and piece count,
// or null. The gore tracker analyses every dismembered mesh on the death capture, so the limb tracker finds it here
// without decoding the mesh again.
std::shared_ptr<const LimbAnalysis> limb_analysis_lookup(uint32_t lodrec, uint32_t model, unsigned pieces);
// The enemy type of a body mesh, noted by the limb tracker on the death capture: limb_submesh, which only sees the mesh,
// reads the roles of its pieces from it. Unknown bodies are read as a biped or a quadruped by their proportions.
void limb_note_kind(uint32_t lodrec, uint32_t model, uint32_t enemy_kind, uint16_t anatomy_hint);
// roles[kLimbMaxPieces]: the anatomical reading of an analysed mesh in its own object space.
void limb_piece_roles(const Mesh& mesh, const LimbAnalysis& analysis, LimbRole* roles);
struct LimbCacheStats { size_t entries = 0; uint64_t hits = 0, misses = 0; };
LimbCacheStats limb_cache_stats();
void limb_cache_clear();
inline constexpr size_t kLimbCacheEntries = 256;

// Classification input: one piece of one death, in world space (+Y up).
struct LimbPieceIn {
    float com[3] = {};
    float axis[3] = {0, 1, 0};
    float ext[3] = {};          // world half extents, descending
    float mass = 0.0f;          // relative (volume x material density)
    bool from_split = false;    // a piece cut from a single mesh (false: a whole articulated sub-mesh)
    bool split_torso = false;   // limb_split put it at index 0 (its torso pick)
};
struct LimbClassification {
    bool reliable = false;
    LimbBodyPlan plan = LimbBodyPlan::kGeneric;
};
// roles[i] for pieces[i]. floor_y / height / centre: the creature (DismemberEvent). anatomy_hint: the event's
// destruction_profile.h anatomy:: bits (0 = none); when set they refine the body plan and features of the table.
// Deterministic.
LimbClassification limb_classify(uint32_t enemy_kind, const LimbPieceIn* pieces, size_t count, float floor_y,
                                 float height, const float centre[3], LimbRole* roles, uint16_t anatomy_hint = 0);
// The per-kind table entry refined by an anatomy hint (see limb_classify).
LimbKindInfo limb_kind_info(uint32_t enemy_kind, uint16_t anatomy_hint);

// Material response of a severed piece (fragment physics, closed form in scene_limbs.cpp).
struct LimbMaterialPhysics {
    float density = 1.0f;       // relative mass per volume
    float gravity = 1.0f;       // gravity response
    float drag = 0.3f;          // horizontal exponential drag rate (1/s) for a reference-size piece
    float restitution = 0.34f;  // first bounce
    float restitution2 = 0.24f; // second bounce
    float friction = 0.48f;     // bounce slide fraction (1 = keeps all horizontal speed)
    bool brittle = false;       // may break on a heavy landing
};
LimbMaterialPhysics limb_material_physics(GoreMaterial material);

// Wound-cap cross-section textures beyond the renderer's flesh / ichor ones. The renderer must generate them
// (limb_cap_texture) before limb_submesh may emit them: kLimbExtendedCapTextures stays false until it does.
inline constexpr bool kLimbExtendedCapTextures = true;
inline constexpr uint32_t kLimbCapBoneTex = 0xFFFFFFE0u;
inline constexpr uint32_t kLimbCapWoodTex = 0xFFFFFFE1u;
inline constexpr uint32_t kLimbCapStoneTex = 0xFFFFFFE2u;
inline constexpr uint32_t kLimbCapIceTex = 0xFFFFFFE3u;
inline constexpr uint32_t kLimbCapMetalTex = 0xFFFFFFE4u;
inline constexpr uint32_t kLimbCapSpectralTex = 0xFFFFFFE5u;
inline bool limb_cap_extended_tex(uint32_t tid) { return tid >= kLimbCapBoneTex && tid <= kLimbCapSpectralTex; }
// size x size RGBA8 for one of the ids above (radial UVs: centre 128,128, rim radius 116 Glide units).
bool limb_cap_texture(uint32_t tid, unsigned size, uint8_t* rgba);

}  // namespace gdl::scene
