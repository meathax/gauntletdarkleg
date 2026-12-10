#pragma once
// Dismemberment: on a qualifying death (gore_dismembers) the creature's real drawn meshes are removed from
// the capture and replaced by copies that fly apart from the killing blow, tumble, bounce and come to rest
// on the floor. Port-side only: guest state is never changed. Motion is closed form in game time, so the
// pieces are independent of frame rate and interpolate like any other object (stable synthetic nodes).
//
// Included from scene_capture.h after SceneObject, SceneFrame and GoreTracker are defined.

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

namespace gdl::scene {

struct Mesh;

// GDL enemies either draw as one keyframed mesh made of connected anatomical sub-parts (head, torso, arms, legs,
// tail, weapon) or as a multi-node articulated rig (Golem, Garm2). Single-mesh bodies are split topologically by
// welding 3D positions into connected components, absorbing tiny accessories (ears, horns), min-cut splitting
// oversized fused trunks along their anatomical pinch, and merging excess sub-bones into coherent body parts.
// Deterministic for a given mesh, so the capture side (centres & wound sockets) and the renderer (sub-meshes &
// per-loop raw-meat cross-section caps) agree without sharing state.
// kLimbMaxPieces is defined in scene_gore.h (10; fits in the 4-bit nibbles of SceneObject::limb_piece).
// Pieces for a mesh of this many triangles (0 = too small to cut).
inline unsigned limb_piece_count(size_t tris, bool explosive = false, bool extreme = false) {
    if (tris < 6) return 0u;
    if (tris < 16) return 3u;
    if (tris < 36) return (explosive || extreme) ? 5u : 4u;
    if (tris < 90) return (explosive || extreme) ? 6u : 5u;
    if (tris < 170) return (explosive || extreme) ? 8u : 6u;
    if (tris < 240) return (explosive || extreme) ? 9u : 7u;
    return (explosive || extreme) ? 10u : 8u;
}
// SceneObject::limb_piece: high nibble = piece count, low nibble = piece index + 1. 0 = the whole mesh.
inline uint8_t limb_piece_code(unsigned pieces, unsigned index) { return static_cast<uint8_t>(pieces << 4 | (index + 1)); }
// assign (optional): piece per triangle.
// centres (optional): kLimbMaxPieces x {x, y, z, radius} in object space.
// wounds (optional): kLimbMaxPieces x {wx, wy, wz, valid} in object space (severed cut seam / socket centroid).
void limb_split(const Mesh& mesh, unsigned pieces, std::vector<uint8_t>* assign, float (*centres)[4],
                float (*wounds)[4] = nullptr);
// The triangles of one piece (code from limb_piece_code), all vertices kept + per-loop solid raw-meat cut caps.
std::unique_ptr<Mesh> limb_submesh(const Mesh& mesh, uint8_t code, uint8_t limb_mat = 0);
// SceneObject::limb_mat bit 7 (the GoreMaterial is in the low bits): the piece is cut from the mesh without its bomb.
inline constexpr uint8_t kLimbNoBomb = 0x80;
// A bomber (creature AI 0x12) carries its bomb as one connected part of its single body mesh: a 12-sided drum, 24 wall
// triangles of one texture and 4..12 cap triangles of a second one, neither texture used anywhere else in the mesh (the
// red barrel of the grunt, skeleton, troll, lizard man; the kegs of the others). The bomb bursts when the bomber dies
// (EnemyKill 0x80026F84), so it is never a severed piece: removes its triangles. False (mesh unchanged) unless exactly
// one such part is found.
bool limb_strip_bomb(Mesh& mesh);

class LimbTracker {
public:
    // After GoreTracker::observe on the same capture: spawn pieces for this capture's deaths, hide the
    // severed originals and add the flying pieces to f.objects / f.draw_order. Pieces land on the level's real
    // floor (gore_ground.h), ride a moving one and fall away over a pit.
    void apply(const GoreTracker& gore, SceneFrame& f, const GuestRam& ram);
    void clear() { limbs_.clear(); prev_objects_.clear(); bleed_.clear(); }
    // flights of the pieces spawned by the last apply() (GoreTracker::add_limb_bleed makes them bleed)
    const std::vector<LimbBleed>& bleed() const { return bleed_; }
    size_t count() const { return limbs_.size(); }

private:
    struct Limb {
        SceneObject obj;
        float basis[9] = {};          // columns X, Y, Z of the part at death (with scale)
        float origin[3] = {}, velocity[3] = {};
        float axis[3] = {0, 1, 0};
        float spin = 0, born = 0;
        float rest_y = 0, gravity = 18;
        float t1 = 0, t2 = 0, t3 = 0; // first contact, first bounce duration, second bounce duration
        float bounce_vy = 0, bounce2_vy = 0;
        float slide = 0.50f, slide2 = 0.28f;
        float skid = 0.0f;            // post-bounce ground skid duration
        float last[3] = {};
        bool has_last = false;
        float pivot[3] = {};          // object-space point the piece tumbles about (its centre)
        bool falls = false;           // no floor under it: it drops out of the world and goes
        uint32_t carrier = 0;         // moving collision node it landed on (0 = static floor)
        std::array<float, 12> carrier_world{};
    };
    std::vector<Limb> limbs_;
    std::vector<SceneObject> prev_objects_;
    std::vector<LimbBleed> bleed_;
    uint64_t epoch_ = ~0ull;
    uint32_t serial_ = 0;
    void spawn(const DismemberEvent& ev, const SceneObject& part, float birth_time, uint32_t seed,
               const float* piece, const float* wound, uint8_t code,
               const GuestRam& ram, const GroundProbe& ground, GoreLevel gore_level);
    void carry(const GuestRam& ram);
    Mat34 pose(const Limb& l, float now) const;
};

}  // namespace gdl::scene
