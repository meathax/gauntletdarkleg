#pragma once
// Round shapes: the arcade's low-polygon objects drawn as the round things they stand for.
//
// The arcade models carry no surface normals (a few lit characters excepted) and few polygons: a barrel is a six-sided
// prism, a limb has four sides, a mushroom eight, and every triangle is lit as a flat plate. RoundShape finds out which
// edges of a mesh are folds of a round surface and which are real edges, gives the round parts smooth normals and bends
// them: every triangle becomes a curved (PN) patch over the arcade's own corners, which stay where they are.
//
//   plan()  looks at the topology once: which edges are folds of something round, how finely each edge is cut. For the
//           creatures' flipbooks one plan serves every key, so all keys have the same triangles and can be blended.
//   pose()  takes the corner positions (the planned mesh, or another key of it) and works out normals and curves.
//   emit()  writes the refined mesh of one part.
//
// Watertight by construction: the points on an edge depend on that edge only, so both sides get the same ones. The meshes of
// a level are planned together (RoundKind::kWorld): a pillar and the floor cut around it share the edge between them.
// Nothing here changes the game: collision and simulation use the arcade's own data.

#include "scene_geometry.h"

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace gdl::scene {

enum class RoundKind : uint8_t {
    kCreature,      // living things and what they carry: a fold is flesh or cloth
    kProp,          // barrels, chests, urns: folds count as round where several follow each other
    kWorld,         // the level: as props; ground keeps its height, large architecture its edges
};

struct RoundPart {
    const Mesh* mesh = nullptr;
    const float* world = nullptr;    // Mat34 (3 axes, translation) that puts the parts of one plan together; null = identity
    const uint8_t* hard = nullptr;   // per triangle: 1 = crystal, gem, glass, ice: facets are its nature; null = none
    bool shared = false;             // drawn in several places: its outline must fit any neighbour, so it stays straight
    const float* light = nullptr;    // the baked light at the corners of each triangle: 3 x rgb, 0..1, first one negative = none
};

// What the corners and triangles of a mesh have to do with each other, wherever the corners are: equal for all keys of a
// flipbook that one plan can serve.
uint64_t mesh_connectivity(const Mesh& mesh);

// Mesh::gain: rgb, 8 bits each, 128 = 1, 64 steps an octave (1/4 .. 4).
uint32_t pack_gain(const float rgb[3]);

// Where a point of an arcade triangle is in the refined mesh (wounds and other things fixed to a body).
struct RoundMap {
    std::vector<uint32_t> first;                 // per arcade triangle: its first refined triangle; one more at the end
    std::vector<std::array<float, 6>> weights;   // per refined triangle: weights of arcade corners 1 and 2 at its corners
    // Refined triangle and weights in it of the point with these weights in an arcade triangle.
    uint32_t find(uint32_t tri, const float weight[3], float out[3]) const;
};

class RoundShape {
public:
    void plan(std::span<const RoundPart> parts, RoundKind kind);
    // Positions of the same parts (same triangles) in another pose. plan() ends with a pose() of its own parts.
    void pose(std::span<const RoundPart> parts);
    // True if the part has a curved or smoothly lit surface; false: draw the arcade mesh as it is.
    bool changes(size_t part) const { return part < part_changed_.size() && part_changed_[part] != 0; }
    // Whether a mesh has as many corners and triangles as the planned part.
    bool fits(size_t part, const Mesh& mesh) const {
        return part + 1 < first_tri_.size() && first_tri_[part + 1] - first_tri_[part] == mesh.tris.size() && first_vertex_[part + 1] - first_vertex_[part] == mesh.vertex_count();
    }
    // The refined part in its own object space, with normals. src: the mesh plan() or pose() was given for this part.
    void emit(size_t part, const Mesh& src, Mesh& out, RoundMap* map = nullptr) const;

    struct Stats {
        uint32_t triangles = 0, edges = 0, folds = 0, smooth = 0, curved = 0, locked = 0;
        uint32_t open_pieces = 0;    // border edges of the refined shape: what a crack test may find
    };
    const Stats& stats() const { return stats_; }

    using V3 = std::array<float, 3>;

private:
    static constexpr uint32_t kNone = 0xFFFFFFFFu;
    struct Tri {
        uint32_t v[3];               // vertex (all parts in a row), in the order of the arcade triangle
        uint32_t w[3];               // welded corner
        uint32_t e[3];               // edge w[k] - w[k + 1], or kNone
        uint32_t group[3];           // normal group of each corner, or kNone
        uint32_t facet = kNone;
        uint32_t part = 0;
        uint32_t twin = kNone;       // the same three corners as an earlier triangle (the back of a sheet): follows that one
        bool dead = false;           // no area
        bool flip = false;           // the front is the side from which the corners run clockwise
        bool cull = false, sign = false, hard = false, shared = false;
    };
    struct Edge {
        uint32_t a = 0, b = 0;       // welded corners, a < b
        uint32_t t0 = kNone, t1 = kNone;
        uint8_t s0 = 0, s1 = 0;      // side of the edge in each triangle
        uint16_t count = 0;          // triangles that share it
        uint8_t cuts = 1;            // pieces it is drawn in
        bool smooth = false;         // lit as one surface across it
        bool fold = false;           // two triangles that face the same way, with an angle between them
        bool convex = false;
        bool straight = false;       // never bent (hold_edges, lock_touching)
        float angle = 0.0f;          // degrees
        V3 ca{}, cb{};               // control points of its curve next to a and b
    };

    void place(std::span<const RoundPart> parts);
    void weld(std::span<const RoundPart> parts);
    void link(std::span<const RoundPart> parts);
    void orient();
    void measure();
    void find_facets();
    void judge_folds();
    void make_groups();
    void sharpen_tips();
    void set_normals();
    void set_shades(std::span<const RoundPart> parts);
    void set_lights(std::span<const RoundPart> parts);
    void set_curves();
    void hold_edges();
    void lock_touching();
    void set_cuts();
    void mark_parts(size_t parts);
    void curve(Edge& e) const;
    uint32_t find_edge(uint32_t a, uint32_t b) const;
    uint32_t group_at(uint32_t tri, uint32_t corner) const;
    V3 edge_point(const Edge& e, float t) const;
    V3 patch_point(const Tri& t, float w0, float w1, float w2) const;

    RoundKind kind_ = RoundKind::kProp;
    float size_ = 1.0f;              // largest extent of all parts
    std::vector<uint32_t> first_vertex_, first_tri_;
    std::vector<std::array<float, 12>> inverse_;     // per part: common space -> object space
    std::vector<uint8_t> has_world_, part_changed_;
    std::vector<V3> pos_;            // per vertex, common space
    std::vector<uint32_t> weld_;     // per vertex
    std::vector<uint32_t> same_;     // per vertex: the first one of its part with the same place and texture coordinates
    std::vector<uint32_t> origin_;   // per welded corner: the first vertex there
    std::vector<V3> corner_;         // per welded corner
    std::vector<Tri> tris_;
    std::vector<Edge> edges_;
    std::vector<uint64_t> edge_keys_;    // open-addressed (a << 32 | b) -> edge
    std::vector<uint32_t> edge_slots_;
    std::vector<V3> tri_normal_;     // of the front
    std::vector<float> tri_area_;
    std::vector<float> facet_area_;
    std::vector<V3> group_normal_;
    std::vector<float> group_shade_;     // -1: the vertex's own
    std::vector<uint32_t> light_id_;     // per triangle corner: its entry in gain_, or kNone; empty without light maps
    std::vector<V3> gain_;               // what the light map is multiplied with there
    uint32_t facets_ = 0, groups_ = 0;
    Stats stats_;
};

} // namespace gdl::scene
