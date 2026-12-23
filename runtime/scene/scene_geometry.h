#pragma once
// Object-space geometry and texture descriptors for the MBOX models, decoded from guest RAM.
// Formats: docs/render_pipeline_2.md (mesh streams), docs/render_pipeline_3.md (0xA/0xE grammar,
// light maps), docs/scene_export.md. Python reference: tools/scene_export/export_scene.py.

#include "scene_capture.h"

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <vector>

namespace gdl::scene {

inline constexpr uint32_t kNoTexture = 0xFFFFFFFFu;
inline constexpr uint32_t kLimbCapFleshTex = 0xFFFFFFFBu; // procedural raw-meat cross-section on severed flesh limbs
inline constexpr uint32_t kLimbCapIchorTex = 0xFFFFFFFAu; // procedural toxic ichor cross-section on severed slime/bug limbs

enum MeshNote : uint32_t {
    kNoteEmpty = 1u << 0,            // 0 vertices and 0 triangles
    kNoteImplausible = 1u << 1,      // C-path LOD record fails the sanity limits
    kNoteIndexRange = 1u << 2,       // C-path triangle index out of range
    kNoteChromeUv = 1u << 3,         // LOD flag 0x10: UVs generated at run time, stored UVs kept
    kNoteTwoTexture = 1u << 4,       // two-texture item in a float stream
    kNoteTwoTextureIndexed = 1u << 5,// two-texture item in an indexed stream
    kNoteNoPacket3 = 1u << 6,        // strip start without a packet-3 header
    kNoteEmptySlot = 1u << 7,        // vertex reuses an empty cache slot
    kNoteNoEnd = 1u << 8,            // stream did not reach its end marker
    kNoteAttrUnknown = 1u << 9,      // types 0xD / 0xF: attribute semantics not decoded
    kNoteEnvMapped = 1u << 10,       // types 0xE / 0xF: run-time environment UVs not reproduced
};

struct LightMapDesc {                // one per type-7 strip-start block
    uint32_t model = 0;
    uint32_t offset_word_address = 0;// guest address of the texel-offset word (rewritten at load)
    uint32_t texture_mode = 0, tlod = 0;
    uint16_t width = 0, height = 0;
    uint8_t format = 0;
    bool operator==(const LightMapDesc& o) const {
        return model == o.model && offset_word_address == o.offset_word_address && texture_mode == o.texture_mode && tlod == o.tlod;
    }
};

struct MeshTri {
    uint32_t i0, i1, i2;
    uint32_t tex;                    // model << 16 | index, or kNoTexture
    uint32_t tex2;                   // second texture of a two-texture item, or kNoTexture
    int32_t lightmap;                // index into Mesh::lightmaps, or -1
    uint8_t cull;                    // Voodoo culling enabled for this triangle
    uint8_t sign;                    // effective culling sign (strip ping-pong already folded in)
    // combine mode of a two-texture item (the command's third byte, MBMeshTexChange2 0x800B9EE0); 0xFF = none.
    // Modes 9 and 10 (combine_words: TMU0 textureMode 0x85841009) draw TMU0's colour with alpha = TMU0 alpha x TMU1
    // alpha; MBMeshTexChange2 turns the TMU1 texture's intensity-8 format into alpha-8, so tex2 is a soft alpha mask
    // read with the raw (unscrolled) coordinates (MBMeshNewUvFloat2: s2/t2). The black and green smoke cards.
    uint8_t tex2_mode = 0xFF;
    uint8_t tex2_param = 0;          // the item's parameter byte (detail factor of modes 0/1/3/4)
    uint8_t tex2_env = 0;            // type E: TMU1 takes environment coordinates from the vertex normal (env_coords)
    uint8_t bent = 0;                // a piece of a curved patch that stands for an arcade triangle (mesh_round.h)
};

enum : uint8_t { kVertexHasNormal = 1, kVertexHasUv2 = 2,
                 kVertexInsideFlesh = 4 };   // severed pieces: the back of the triangle is the inside of a body, not of a sheet (cloth, plate, card)

// An open end of a severed piece, recorded by limb_submesh (scene_limbs.h) so that the renderer can close it with a modelled
// stump (scene_render/gore_caps.h). Object space of the piece.
enum class CutKind : uint8_t {
    kSeam,                           // the cut went through the body mesh here
    kJoint,                          // where a limb sat in another piece (separate shells in the arcade models), both sides
    kOpening,                        // any other hole of a body shell
};
enum class CutSite : uint8_t { kSmall, kArm, kLeg, kNeck, kWaist, kShoulder, kTail };
struct CutLoop {
    std::vector<float> ring;         // corners in order, xyz each, counter-clockwise seen from outside
    std::vector<float> skin;         // per edge i -> i + 1, 7 floats: the way along the skin away from the opening (unit), the
                                     // skin's outward normal (unit), how far that triangle of skin reaches
    float centre[3] = {};
    float normal[3] = {0, 1, 0};     // unit, out of the piece
    float axis[3] = {0, 1, 0};       // unit, the way a bone sticks out of it
    float radius = 0;                // mean distance of the outline from the centre, seen along the normal
    float min_radius = 0;            // smallest one
    float room[2] = {};              // free depth behind the cut: in the middle, half way to the outline
    CutKind kind = CutKind::kSeam;
    CutSite site = CutSite::kSmall;
};

struct Mesh {
    uint8_t path = kPathC;           // kPathC or kPathMesh
    int8_t mesh_type = -1;
    bool complete = true;
    uint32_t notes = 0;              // MeshNote bits
    uint32_t strips = 0;
    uint32_t two_texture_items = 0;
    uint32_t model = 0, lodrec = 0, model_base = 0;
    // vertex buffer (structure of arrays, one entry per emitted vertex)
    std::vector<float> pos;          // 3 per vertex, object space
    std::vector<float> uv;           // 2 per vertex, Glide units (0..256 spans the larger side)
    std::vector<float> uv2;          // 2 per vertex, light-map coordinates (type 7)
    std::vector<float> nrm;          // 3 per vertex
    std::vector<int16_t> shade;      // pre-lit shade 0..255, or -1
    std::vector<uint32_t> gain;      // what the light map is multiplied with (mesh_round.h pack_gain); empty = 1
    std::vector<uint8_t> vflags;     // kVertexHasNormal | kVertexHasUv2
    // index buffer: independent triangles in draw order
    std::vector<MeshTri> tris;
    std::vector<LightMapDesc> lightmaps;
    std::vector<CutLoop> cut_loops;  // severed pieces only (limb_submesh)
    size_t vertex_count() const { return shade.size(); }
};

// Decoders (free functions; no caching).
void decode_c_path(const GuestRam& s, uint32_t model, uint32_t lodrec, Mesh& out);
void decode_float_stream(const GuestRam& s, uint32_t model, uint32_t lodrec, int mesh_type, Mesh& out);
void decode_indexed_stream(const GuestRam& s, uint32_t model, uint32_t lodrec, int mesh_type, Mesh& out);
// Dispatch for one LOD record. Returns false for an unsupported mesh type (out is left empty).
bool decode_lod(const GuestRam& s, uint32_t model, uint32_t lodrec, Mesh& out);

// Cache keyed by LOD record address. An entry is dropped when the base pointer of its model
// (0x80247F30[model]) changed, i.e. the model was reloaded at that address range.
class GeometryCache {
public:
    // Returns nullptr when the object has no usable LOD record or an unsupported mesh type.
    const Mesh* get(const GuestRam& s, const SceneObject& o);
    const Mesh* get(const GuestRam& s, uint32_t model, uint32_t lodrec);
    void clear() { cache_.clear(); retired_.clear(); }
    // A mesh decoded elsewhere (worker thread) for this LOD record; null = the record cannot be decoded.
    // Returns the mesh it replaces (the caller may hold data keyed by that pointer), or null.
    std::unique_ptr<Mesh> put(uint32_t lodrec, std::unique_ptr<Mesh> mesh) {
        std::unique_ptr<Mesh>& slot = cache_[lodrec];
        std::unique_ptr<Mesh> old = std::move(slot);
        slot = std::move(mesh);
        return old;
    }
    size_t size() const { return cache_.size(); }
    uint64_t hits = 0, misses = 0;
private:
    std::unordered_map<uint32_t, std::unique_ptr<Mesh>> cache_;
    // Meshes get() replaced after their model moved (base pointer changed) without a clear(). Callers key their own
    // caches by Mesh pointer (the renderer's GPU meshes, ray-tracing BLAS): freeing the old mesh here would leave those
    // entries dangling and let the new mesh reuse the address and hit the old GPU data. Kept alive until clear().
    std::vector<std::unique_ptr<Mesh>> retired_;
};

// Signature of what the loaded models are: the directory name (0x80244F40 + model * 0x30) and the base
// pointer of every model below the model count. MBOX_LoadModel (0x800A7168) reloads a reserved model in
// place: same index, same base, same model count, only the directory and the bytes change (a player who
// continues with another hero, a levelled model). Caches keyed by model index / LOD record / texture id
// are stale after that, so a changed signature must flush them like a level change.
uint64_t model_set_signature(const GuestRam& s);

// ---- textures -------------------------------------------------------------------------------

struct TextureDesc {                 // 0x50-byte texture record (tail of objects.rom, in RAM)
    uint32_t id = 0, record = 0;
    uint8_t lod_large = 0, lod_small = 0, format = 0, flags = 0;
    uint16_t width = 0, height = 0;
    uint32_t file_offset = 0;        // record +8: texel offset in <model dir>/textures.rom
    uint32_t tex_base_addr = 0, texture_mode = 0, tlod = 0;
    uint32_t tmem_address = 0;       // record +0x1C & ~1
    uint8_t tmu = 0;                 // record +0x1C & 1
    uint16_t uv_slot = 0;            // record +0x1A: texture scroll slot (flag 0x20)
    uint32_t ncc[12] = {};
};

// Texel source. Paths are fsys paths such as "/models/sky/textures.rom"; lookup must be
// case-insensitive (the game is). scene_fsys_adapter.h adapts gdl::FsysDisk (runtime/fsys.h).
class FileSource {
public:
    virtual ~FileSource() = default;
    virtual int64_t file_size(std::string_view path) = 0;            // -1 when missing
    virtual size_t pread(std::string_view path, uint64_t offset, void* out, size_t length) = 0;
};

struct Image { uint16_t width = 0, height = 0; std::vector<uint8_t> rgba; };

const char* texture_format_name(unsigned format);
bool texture_format_has_alpha(unsigned format);
// Largest-mip texels to RGBA8. ncc may be null for formats without NCC. Returns false for
// formats that cannot be decoded (palettised: the palette is not in the record).
bool decode_texels(const uint8_t* raw, size_t count, unsigned format, const uint32_t* ncc, std::vector<uint8_t>& rgba);

// Where the texels of a texture come from, after the alias rule: what decides the picture of a texture.
// Two texture ids with equal keys have equal texels (the NCC words only count for the YIQ formats).
struct TextureKey {
    std::string path;                // <model dir>/textures.rom
    uint32_t file_offset = 0;
    uint16_t width = 0, height = 0;
    uint8_t format = 0;
    uint32_t ncc[12] = {};
    std::string character_model;       // requesting outfit, before texture-memory alias resolution
    bool operator==(const TextureKey& o) const {
        return character_model == o.character_model && file_offset == o.file_offset && width == o.width && height == o.height && format == o.format && path == o.path &&
               std::equal(ncc, ncc + 12, o.ncc);
    }
};

class TextureSource {
public:
    // Resolve a mutable guest texture slot to the uploaded frame it currently references.
    uint32_t frame_id(const GuestRam& s, uint32_t tid);
    // load() in two steps: where the texels are (reads RAM only, follows aliases), and reading them.
    bool resolve(const GuestRam& s, uint32_t tid, TextureKey& key);
    bool read(const TextureKey& key, Image& out);
    explicit TextureSource(FileSource* files) : files_(files) {}
    std::string model_dir(const GuestRam& s, uint32_t model) const;          // 0x80244F40 + model * 0x30
    bool describe(const GuestRam& s, uint32_t tid, TextureDesc& out) const;  // false if the id is out of range
    // Fills width/height/format from the mode words (LoadLightMaps 0x800A7CE0 layout).
    static void describe_lightmap(LightMapDesc& lm);
    // Texel offset of a light map in textures.rom: read from objects.rom on disk, because the
    // word in RAM was rewritten to a texture-memory address at load. Returns false if unavailable.
    bool lightmap_file_offset(const GuestRam& s, const LightMapDesc& lm, uint32_t& offset);
    std::vector<std::string> texture_names(const GuestRam& s, uint32_t model) const;
    std::vector<std::string> read_texture_names(const std::string& path) const;   // uncached disk read
    bool load(const GuestRam& s, uint32_t tid, Image& out);                  // follows aliases
    bool load_lightmap(const GuestRam& s, const LightMapDesc& lm, Image& out);
    bool read_lightmap(const std::string& model_path, const LightMapDesc& lm, uint32_t offset, Image& out);
    // Another record with the same texture-memory address, format and size whose texels are
    // inside its own textures.rom (shared effect textures). kNoTexture if none.
    uint32_t alias(const GuestRam& s, const TextureDesc& d);
    void reset() { alias_index_.clear(); alias_built_ = false; originals_.clear(); tried_.clear(); frames_.clear(); }
private:
    struct Original { uint32_t offset; uint16_t skip; };
    // Per model index (below 0x700, the model count clamp of frame_id): the disk records of its textures, and
    // whether index_model has read them (an empty list then marks a model that could not be read). frame_id runs
    // per textured batch on the render thread, and for an animated texture it checks every model below the
    // count: a flat table makes those checks a byte read each instead of a hash lookup (s_rcpu-4; every texture
    // id of the 74 gameplay snapshots, plain and animated: 57-66 ns -> 30 ns per call, same results, 2026-12-17).
    static constexpr uint32_t kMaxModels = 0x700;
    std::vector<std::vector<Original>> originals_;
    std::vector<uint8_t> tried_;
    std::unordered_multimap<uint32_t, uint32_t> frames_;
    void index_model(const GuestRam& s, uint32_t model);
    FileSource* files_;
    bool alias_built_ = false;
    std::map<std::tuple<uint32_t, uint8_t, uint8_t, uint16_t, uint16_t>, uint32_t> alias_index_;
};

} // namespace gdl::scene
