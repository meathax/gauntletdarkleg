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

// GDL enemies draw as one keyframed mesh (one object per creature), so the body is cut into pieces of its own
// triangles: a torso around the mesh centre plus the extremities (head, hands, feet, tail) found by farthest-point
// seeding and a few k-means steps over triangle centroids. Deterministic for a given mesh, so the capture side
// (piece centres, scene_gore.cpp) and the renderer (triangle subsets) agree without sharing state.
inline constexpr unsigned kLimbMaxPieces = 6;
// Pieces for a mesh of this many triangles (0 = too small to cut).
inline unsigned limb_piece_count(size_t tris) { return tris < 40 ? 0u : tris < 120 ? 4u : kLimbMaxPieces; }
// SceneObject::limb_piece: high nibble = piece count, low nibble = piece index + 1. 0 = the whole mesh.
inline uint8_t limb_piece_code(unsigned pieces, unsigned index) { return static_cast<uint8_t>(pieces << 4 | (index + 1)); }
// assign (optional): piece per triangle. centres (optional): kLimbMaxPieces x {x, y, z, radius} in object space.
void limb_split(const Mesh& mesh, unsigned pieces, std::vector<uint8_t>* assign, float (*centres)[4]);
// The triangles of one piece (code from limb_piece_code), all vertices kept. Null for a code that does not apply.
std::unique_ptr<Mesh> limb_submesh(const Mesh& mesh, uint8_t code);

class LimbTracker {
public:
    // After GoreTracker::observe on the same capture: spawn pieces for this capture's deaths, hide the
    // severed originals and add the flying pieces to f.objects / f.draw_order. Pieces land on the level's real
    // floor (gore_ground.h), ride a moving one and fall away over a pit.
    void apply(const GoreTracker& gore, SceneFrame& f, const GuestRam& ram);
    void clear() { limbs_.clear(); severed_.clear(); bleed_.clear(); }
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
        float t1 = 0, t2 = 0;         // first contact, end of the bounce
        float bounce_vy = 0, slide = 0.45f;
        float last[3] = {};
        bool has_last = false;
        float pivot[3] = {};          // object-space point the piece tumbles about (its centre)
        uint32_t synthetic_node = 0;  // node used once the piece leaves its original identity
        bool synthetic = false;
        bool falls = false;           // no floor under it: it drops out of the world and goes
        uint32_t carrier = 0;         // moving collision node it landed on (0 = static floor)
        std::array<float, 12> carrier_world{};
    };
    struct Severed { uint64_t identity; float until; };
    std::vector<Limb> limbs_;
    std::vector<Severed> severed_;
    std::vector<LimbBleed> bleed_;
    uint64_t epoch_ = ~0ull;
    uint32_t serial_ = 0;
    void spawn(const DismemberEvent& ev, const SceneObject& part, float now, uint32_t seed, const float* piece, uint8_t code,
               const GuestRam& ram, const GroundProbe& ground);
    void carry(const GuestRam& ram);
    Mat34 pose(const Limb& l, float now) const;
};

}  // namespace gdl::scene
