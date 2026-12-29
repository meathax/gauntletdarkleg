#pragma once
// Scene capture for Gauntlet Dark Legacy (MBOX engine): reads one logic frame out of guest RAM.
//
// Everything here is read-only with respect to the guest: the functions take a pointer to the
// 8 MiB of guest RAM (guest address 0x80000000 = ram[0]) taken at a frame boundary and copy the
// data the renderer and the interpolator need. Addresses and offsets are documented in
// docs/scene_capture.md and docs/render_pipeline*.md. The Python reference for every reader is
// tools/scene_export/export_scene.py + preview.py; tools/scene_export/compare_capture.py checks
// the two against each other.
//
// Storage: a SceneFrame owns std::vectors that are cleared, never shrunk, on each capture, so a
// frame object that is reused allocates nothing once it has seen the largest frame
// (reserve_default() makes that true from the first capture for every frame of the test replay).

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "scene_gore.h"

namespace gdl::scene {

inline constexpr uint32_t kGuestBase = 0x80000000u;
#ifndef GDL_GUEST_RAM_SIZE          // hero_view keeps its heroes behind the memory of a level (tools/hero_studio/next)
#define GDL_GUEST_RAM_SIZE 0x800000u
#endif
inline constexpr uint32_t kGuestRamSize = GDL_GUEST_RAM_SIZE;

// 3x4 matrix as the engine stores it: X basis [0..2], Y basis [3..5], Z basis [6..8],
// translation [9..11]. p_out = X*x + Y*y + Z*z + T.
using Mat34 = std::array<float, 12>;

Mat34 mat_concat(const Mat34& parent, const Mat34& local);                              // MatConcat3x4 0x800C698C
Mat34 mat_concat_scaled(const Mat34& parent, const Mat34& local, const float scale[3]); // 0x800C6ABC
Mat34 mat_rigid_inverse(const Mat34& m);   // inverse of an orthonormal rotation + translation
void mat_xform(const Mat34& m, const float v[3], float out[3]);
void mat_rotate(const Mat34& m, const float v[3], float out[3]);

// Bounds-checkable little-endian reader over guest RAM.
class GuestRam {
public:
    explicit GuestRam(const uint8_t* ram) : r_(ram) {}
    bool ok(uint32_t a, uint32_t n = 4) const {
        return a >= kGuestBase && n <= kGuestRamSize && a - kGuestBase <= kGuestRamSize - n;
    }
    uint8_t u8(uint32_t a) const { return r_[a - kGuestBase]; }
    int8_t s8(uint32_t a) const { return static_cast<int8_t>(r_[a - kGuestBase]); }
    uint16_t u16(uint32_t a) const { uint16_t v; std::memcpy(&v, r_ + (a - kGuestBase), 2); return v; }
    int16_t s16(uint32_t a) const { return static_cast<int16_t>(u16(a)); }
    uint32_t u32(uint32_t a) const { uint32_t v; std::memcpy(&v, r_ + (a - kGuestBase), 4); return v; }
    int32_t i32(uint32_t a) const { return static_cast<int32_t>(u32(a)); }
    float f32(uint32_t a) const { float v; std::memcpy(&v, r_ + (a - kGuestBase), 4); return v; }
    void floats(uint32_t a, float* out, unsigned n) const { std::memcpy(out, r_ + (a - kGuestBase), 4u * n); }
    const uint8_t* ptr(uint32_t a) const { return r_ + (a - kGuestBase); }
private:
    const uint8_t* r_;
};

struct ViewState {                 // MBView, 0x138 bytes at 0x8024AF60 + index * 0x138
    uint32_t address = 0, active = 0;
    float xscale = 0, yscale = 0, xcenter = 0, ycenter = 0, wscale = 0;
    float width = 0, height = 0, hfov = 0, vfov = 0, tan_h = 0, tan_v = 0, cos_h = 0, cos_v = 0;
    float clip_xmin = 0, clip_xmax = 0, clip_ymax = 0, clip_ymin = 0;
    float vp[4] = {0, 0, 0, 0};    // +0x4C..+0x58 viewport rectangle (MBSetViewport)
    float near_z = 0, far_z = 0;
    Mat34 cam_matrix{};            // +0x64 camera to world
    Mat34 view_matrix{};           // +0x94 world to camera
};

struct CameraState {               // game camera record 0x8022C290 + index * 0x140
    uint32_t index = 0, address = 0, active = 0, mode = 0;
    float rotation[9] = {}, position[3] = {}, eye[3] = {}, angles[3] = {}, target[3] = {};
};

struct SceneLight {                // MBLight, transformed to the active view
    uint32_t flags = 0, address = 0;
    float pos[3] = {};             // world position
    float pos_local[3] = {};       // position in the active view
    float dir[3] = {};             // world direction
    float dir_local[3] = {};       // direction in the active view
    float intensity = 0, intensity_scaled = 0, range = 0;
};

struct FrameState {
    uint32_t game_state = 0;       // 0x8021CC00
    float game_time = 0;           // 0x8021CF58
    float dt = 0;                  // 0x8021CF5C
    uint32_t fields = 0;           // 0x8021CC98: fields the logic frame lasted (2 or 3)
    uint32_t vbl_count = 0;        // 0x8021CC94
    uint32_t psys_tick = 0;        // 0x80157EE8
    uint32_t screen_w = 0, screen_h = 0;   // 0x8021D1F0 / 0x8021D1F8
    uint32_t clear_colour = 0;     // 0x80244EC4
    uint32_t fog_mode_var = 0;     // 0x8015729C
    uint32_t fog_colour = 0;       // Glide context +0x27C
    uint8_t fog_table[64] = {};    // 0x802042F0
    bool fog_on = false;           // mode variable non-zero and table not all zero
    uint32_t glide_fbz_colour_path = 0, glide_fog_mode = 0, glide_alpha_mode = 0, glide_fbz_mode = 0;
    uint32_t glide_color0 = 0, glide_color1 = 0;   // Glide shadow at the capture instant
    float shade[8] = {};           // 0x80244EA0: lit scale, lit offset, pre-lit scale, pre-lit offset, flat, chrome scale, chrome offset, env
    float light_vec[3] = {};       // active light +0x28
    float light_intensity = 0;     // active light +0x38
    float gamma[3] = {1, 1, 1};    // (*0x8021D404) + 0x70
    float billboard_rot[9] = {};   // 0x801572A4 (billboard mode 4)
    uint32_t tex_mode_presets[10] = {};   // 0x80208770 + 0x160
    uint32_t model_count = 0;      // 0x8021D1E8
    // Texture scroll table 0x8023FE60, 20 entries: scale u, offset u, scale v, offset v. Used by
    // MBWriteTextureState 0x800B9630 for textures whose record flag (+3) has bit 0x20, slot = record +0x1A;
    // offsets are fractions of the larger texture side.
    float tex_uv_anim[20][4] = {};
};

enum : uint8_t { kPathC = 0, kPathMesh = 1 };

// One object draw (node type 2 that passed the cull of the game: node byte +1 bit 0x10).
struct SceneObject {
    uint32_t node = 0;             // guest address of the 0x70-byte node
    uint32_t generation = 0;       // port-side counter, see SceneCapture
    uint32_t parent = 0;           // node +0x18
    uint32_t obj_id = 0;           // node +0x10: model << 16 | object index
    uint32_t objdef = 0;           // node +0x14 object record
    uint32_t lodrec = 0;           // objdef + 0xC + lod * 0x20 (0 when the record is implausible)
    uint32_t lod_flags = 0;        // lodrec +4
    uint32_t flags = 0;            // node +4
    uint32_t colour = 0;           // node +8
    uint32_t tex_override = 0;     // node +0x28
    int16_t tex_sel = 0;           // node +0x2C
    int16_t transparency = 0;      // node +2
    int16_t bias = 0;              // node +0xC
    int16_t bright = 0;            // node +0xE
    uint8_t vis = 0;               // node +1
    uint8_t lod = 0;               // vis & 7
    uint8_t path = kPathC;         // LOD flag bit 3
    int8_t mesh_type = -1;         // lodrec +0x1C for the mesh path
    uint8_t billboard = 0;         // node flags bits 24..27 left unapplied (modes other than 1 and 4)
    uint8_t billboard_applied = 0; // 1 or 4 when the matrix was turned by the traversal rule
    uint8_t in_alpha_subtree = 0;  // below a type-10 node
    uint8_t deferred = 0;          // alpha-sorted pass (MBDrawObjectNode rule)
    uint8_t uv_anim_slot = 0;      // node +0x2E, used when flag 0x10000000 is set
    uint8_t has_scale = 0;         // node flag 0x8
    uint8_t limb_piece = 0;        // port-side: 0 = whole mesh; a dismembered piece (scene_limbs.h limb_piece_code)
    bool first_person_arm = false; // display only: visible in the local player's view
    // Keyframe meshes (port-side). GDL creatures animate as flipbooks: the node switches to the next object of its
    // model (one whole-body mesh per key) every one or two logic frames. key_prev_lodrec is the LOD record drawn before
    // the last switch, key_age the captures since that switch, key_period the captures the previous key was held
    // (1..2; 0 = no switch seen while the node was drawn continuously). SceneInterpolator turns them into a morph.
    // Severed pieces (node >= 0xC0000000, key_prev_lodrec 0) have no key frames: there key_period is the enemy type + 1 and
    // key_age the age of the piece in 1/8 s, at most 255.
    uint8_t key_age = 0;
    uint8_t key_period = 0;
    uint8_t limb_mat = 0;          // port-side: GoreMaterial of a severed limb piece (uses existing struct padding)
    uint8_t fracture_element = 0, fracture_glow = 0;  // held death pose, in existing padding
    uint32_t key_prev_lodrec = 0;
    // Set by SceneInterpolator only: draw the mesh with its vertex positions and normals blended towards the
    // same-topology mesh of morph_lodrec by morph_w (0 = as it is). Renderers that cannot blend ignore it.
    uint32_t morph_lodrec = 0;
    float morph_w = 0;
    uint16_t depth = 0;            // tree depth
    int16_t alpha_list = -1;       // index into SceneFrame::alpha_entries of the entry the game stored, or -1
    float radius = 0;              // object record +4
    float sort_key = 0;            // MBAlphaSortAdd key
    float step = -1;               // world distance moved since the previous capture; -1 if not drawn then
    float uv_anim[4] = {};         // 0x8023FFA0 + slot * 16
    float scale[3] = {1, 1, 1};    // node +0x30
    Mat34 local{};                 // node +0x3C
    Mat34 mv_raw{};                // parent o local before the billboard rule
    Mat34 model_view{};            // what MBDrawObject / MBDrawMeshObject receive in a0
    Mat34 world{};                 // cam_matrix o model_view
};

struct AlphaEntry {                // deferred lists of the game, 0x40 bytes per entry
    Mat34 matrix{};
    float key = 0;
    uint32_t lod = 0, node = 0, clip = 0;
    uint8_t list = 0;              // 0 = sorted list 0x80237E60, 1 = distance list 0x8023BE60
};

enum BlitClass : uint8_t { kBlitHud = 0, kBlitText = 1, kBlitMovie = 2, kBlitAttractLogo = 3 };

struct BlitRecord {                // the 0x28 bytes MBDrawBlit 0x800ACBFC uses
    uint32_t address = 0;          // record address (pool 0x8024B4B0) or glyph record
    uint32_t tex = 0;
    uint8_t state = 0, alpha = 0;
    uint16_t flags = 0;
    int32_t x = 0, y = 0, w = 0, h = 0;
    float z = 0, t0 = 0, t1 = 0, s0 = 0, s1 = 0;
    uint32_t colour = 0;
    uint8_t cls = kBlitHud;
    uint8_t late = 0;              // text: second pass (flag 0x40)
    uint16_t owner = 0;            // hud: index into other_nodes of the blit-list node; text: queue entry
};

struct TextRun {                   // one G_TEXT_QUEUE entry captured alongside its kBlitText blits
    uint16_t owner = 0;            // queue entry index (matches BlitRecord::owner)
    int32_t font = -1;             // G_TEXT_QUEUE entry +0x20
    bool exact_ascii = false;      // every char is printable ASCII and non-space chars match emitted blits 1:1
    std::string text;
};

struct SpriteNode {                // node type 8 (world sprite, MBDrawBillboardBlit 0x800AD18C)
    uint32_t node = 0, generation = 0, flags = 0;
    int16_t transparency = 0;
    float view_pos[3] = {}, world_pos[3] = {};
    BlitRecord blit;
    float size[2] = {}, anchor[2] = {};   // record +0x34/+0x38, +0x3C/+0x40 (from reading the code; no instance seen)
};

struct PolyVertex { float pos[3]; float uv[2]; };
struct Poly {                      // MBNodePolyList 0x800A4FA8 header, 0x24 bytes, linked at +0x1C
    uint32_t header = 0, node = 0, tex = 0, colour = 0;
    uint8_t alpha = 0, hidden = 0;
    int8_t count = 0;
    uint32_t first_vertex = 0;     // index into SceneFrame::poly_vertices (count entries, world space)
    uint32_t first_index = 0;      // header +0x10 & 0xFFFF
};

struct Particle {
    uint16_t slot = 0;             // ring index; identity together with the birth tick
    uint16_t entry = 0;            // raw ring word
    float age = 0;                 // ticks (1/30 s)
    float vel[3] = {}, org[3] = {};
    float pos[3] = {};             // world
    float size = 0, alpha_raw = 0;
    uint8_t bgra[4] = {};
};

struct ParticleSystem {            // node type 12, record at node +0x14
    uint32_t node = 0, psys = 0, node_flags = 0;
    uint16_t flags = 0, capacity = 0;
    uint8_t state = 0, age_bits = 0, vel_bits = 0, phase_split = 0, life_tail = 0;
    uint8_t evaluator = 0;         // 0 linear, 1 gravity, 2 scaled, 3 scaled + gravity, 255 unknown
    uint32_t eval_fn = 0, texture_record = 0;
    uint32_t tick_last = 0;        // psys +0x88: g_mbPsysTick at the last draw; ages are relative to it
    uint16_t newest_age = 0;
    float gravity = 0, speed = 0;
    float params[5][4] = {};       // blue, green, red, alpha, size: value1, slope1, value2, slope2
    uint32_t first_particle = 0, particle_count = 0;   // into SceneFrame::particles, newest first
};

struct OtherNode { uint32_t node = 0, flags = 0, payload = 0; uint8_t type = 0; float translation[3] = {}; };

// Player record of one hero (special_fx, docs/EFFECTS_OVERHAUL_PLAN.md §6.1): a read-only copy of the fields the effect
// layers need. G_PLAYERS 0x8021E3F0, 4 records of 0x964 bytes; offsets src/game/player_action.h and player.h.
struct SceneHero {
    uint8_t present = 0;           // record in play (state != 0 and a model node)
    uint8_t slot = 0;              // player number +0x000 (colour set: 0 red, 1 blue, 2 yellow, 3 green)
    int8_t kind = -1;              // +0x004 character kind 0..7
    int8_t character = -1;         // +0x008 character (twins: kind + 8; 12: the large model)
    int32_t state = 0;             // +0x0C8
    uint32_t node = 0;             // +0x00C MBNode
    float centre[3] = {};          // +0x044
    float anim_frame = 0;          // +0x078
    float heading = 0;             // +0x0A8
    uint32_t power_flags = 0;      // +0x0F4
    uint32_t weapon_flags = 0;     // +0x0FC
    int32_t power_kind[10] = {};   // +0x108 + 16 k: kind of the timed power-up (0 when the slot is free or expired)
    float power_time[10] = {};     // +0x108 + 16 k + 8: seconds left
    int32_t action = 0;            // +0x228
    int32_t request = 0;           // +0x22C
    float rage = 0;                // +0x75C
    int32_t potions = 0;           // +0x778
    uint32_t potion_kinds[4] = {}; // +0x77C
    int32_t action_class = 0;      // +0x87C
    uint16_t magic_flags = 0;      // +0x8F2
    float height = 0;              // +0x7E4 body height
    uint32_t partner = 0;          // +0x610 PA_PARTNER: grabbed / grabbing player record (guest address, 0 none)
    uint32_t partner_new = 0;      // +0x614 PA_PARTNER_NEW: partner taken over at the start of a grab action (0x47 / 0x48)
    uint32_t flags_f8 = 0;         // +0x0F8 kind-6 power-up flags: shields, reflective armour, invulnerability, anti-death
    float health = 0;              // +0x758
    int32_t gold = 0;              // +0x7B0
    float hit_damage = 0;          // +0x85C pending incoming damage (EN_PL_HIT_AMOUNT), cleared by PlayerHitReact
    float feet[3] = {};            // +0x034 position on the ground (fxcore3; +0x044 is ~4.4 u higher, +0x050 = feet + body height)
    int32_t transport_fade = 0;    // +0x8D8 EN_PL_FADE: transporter fade counter (60..30 depart, 29..0 arrive)
    float transport_dest[3] = {};  // +0x8DC EN_PL_DEST: destination world position of the active transport
    int16_t exit_timer = 0;        // +0x1AE exit_timer: level-exit portal countdown (50..0)
    uint8_t performed = 0;         // the body shows a motion of the port (BodyMotion), not the arcade's clip
    char clip[17] = {};            // the clip the arcade plays (AnimState at +0x60), for the first-person viewmodel
    uint32_t clip_play = 0;        // changes when a clip starts
    float clip_end = 0;            // when it ends, on the clock of SceneState::game_time
};

// One joint of a player's body, whether or not the game draws it now. The game hides single joints (the arm under a
// power-up shield) and culls others at the edge of the view; the fitted hero models still need where they are.
struct HeroPart {
    uint32_t node = 0, obj_id = 0;
    uint8_t slot = 0;              // player
    uint8_t hidden = 0;            // the game switched it off (node flag 1, or 2 on it or above it); not set by the view cull
    Mat34 world{};
};

struct CaptureStats {
    uint32_t nodes = 0, object_nodes = 0, hidden_subtrees = 0, truncated = 0, generation_bumps = 0;
};

struct SceneFrame {
    uint64_t serial = 0;           // capture counter of the SceneCapture that produced it
    FrameState state;
    ViewState view;
    CameraState camera;
    CaptureStats stats;
    std::vector<SceneObject> objects;      // tree order
    std::vector<uint16_t> draw_order;      // indices into objects: opaque in tree order, then deferred far to near
    std::vector<AlphaEntry> alpha_entries;
    std::vector<OtherNode> other_nodes;    // types 6, 8, 9, 12 in tree order
    std::vector<SpriteNode> sprites;
    std::vector<Poly> polys;
    std::vector<PolyVertex> poly_vertices;
    std::vector<ParticleSystem> psys;
    std::vector<Particle> particles;
    std::vector<SceneLight> lights;        // all active MBLight records, or the default light when the table is empty
    std::vector<BlitRecord> blits;         // HUD lists in tree order, then text in draw order
    std::vector<TextRun> text_runs;        // captured G_TEXT_QUEUE entries for blits (runtime-only, not serialized)
    // Ray-traced lighting only (docs/raytracing.md section 11): the objects of the node tree the game culled, nearest to
    // the camera, with the LOD chosen by distance. Filled by collect_rt_world() (SceneDriver / the preparation thread)
    // from a capture made with include_culled; shared between the copies of a frame (copying a frame must stay cheap).
    // Never drawn. Null when the capture carries no culled objects.
    std::shared_ptr<const std::vector<SceneObject>> rt_world;
    // Active nodes outside the arcade view, shared by water reflections and weather
    // cover. Includes alpha-tested meshes that the ray-tracing world omits.
    std::shared_ptr<const std::vector<SceneObject>> water_world;
    void retain_water_world(bool strip_culled);
    GoreState gore;
    int32_t movie_frame = -1;              // frame index substituted into the movie blit, or -1
    // special_fx hero state (read-only, filled by SceneCapture::capture; not part of recorded streams: false there)
    std::array<SceneHero, 4> heroes{};
    bool heroes_valid = false;
    int first_person_slot = -1;  // display only, show this hero's arms and equipment
    Mat34 first_person_view{}; // one shared world-to-view transform for the original pose
    float first_person_zoom = 0; // display only: focal length of the viewmodel's lens against that of a whole picture
    float first_person_lift = 0; // display only: how far up the hands are moved, in halves of the picture's height
    std::vector<HeroPart> hero_rig;        // every joint of every player's body; like `heroes` not part of recorded streams
    // G_ITEMS_FROZEN 0x8021CC6C: non-zero (the player state, 1) while a playing player holds the STOP TIME power-up (power
    // kind 9, flag 8 -> +0xFC bit 8; GameMiscPerFrame 0x800148E8). Creatures only animate, spawns are refused with the
    // reason "STOP TIME", class-8 items reset. 0 also when the capture has no hero state (streams).
    int32_t items_frozen = 0;
    // Split screen (runtime/splitscreen.h, experimental): each tracked player's own game camera, camera-to-world in the
    // layout of view.cam_matrix, from the records published at 0x8000E040 + 0x140 * player. split_mask 0: not split.
    // The drawn view (view.*) is split_owner's camera.
    uint32_t split_mask = 0, split_owner = 0;
    bool split_mode = false;   // split-screen co-op is on (header +0x10), split or not right now
    std::array<Mat34, 4> split_cam{};
    std::array<float, 4> split_depth{};   // distance along each pane's own view axis to its follow target
    // The help scroll of this frame (missiles.c HelpMessageShow/Draw): G_HELP_ACTIVE, its blit record (G_HELP_BLITS
    // [G_HELP_BLIT_SLOT]), G_HELP_PLAYER, G_HELP_COLOUR (its glyphs' colour) and whether it is for everyone (the global
    // colour HELP_COLOURS[4] or G_HELP_FORCED). Captured with the frame: split screen moves it into its player's pane.
    uint32_t help_active = 0, help_blit = 0, help_player = 0, help_colour = 0;
    bool help_global = false;
    // Split screen only (set per pane by the scene source, never captured or streamed): per blit {scale, dx, dy}, the
    // placed rectangle in 512 x 384 HUD pixels (y up) becomes rect * scale + (dx, dy). Empty or scale 0: as placed.
    std::vector<std::array<float, 3>> blit_place;

    void clear();
    void reserve_default();
};

// MBAlphaSortAdd 0x800A11A8 key and the MBDrawObjectNode 0x800A18DC deferral rule.
float alpha_sort_key(const Mat34& model_view, uint32_t node_flags);
bool alpha_deferred(uint32_t node_flags, uint32_t lod_flags, int16_t transparency, bool in_alpha_subtree);
// Rebuilds SceneFrame::draw_order from the deferred flags and sort keys of the objects.
void rebuild_draw_order(SceneFrame& f);
// Billboard rules of MBTraverseNodes: mode 1 (yaw towards the camera, 0x800A1670) and mode 4
// (rotation replaced by the constant at 0x801572A4). Returns the mode applied (0 if none).
unsigned apply_billboard(Mat34& mv, unsigned mode, bool has_scale, const float billboard_rot[9]);
// Particle evaluation shared by capture and interpolation (0x800C01AC..0x800C0274): fills pos,
// size, alpha_raw and bgra from age, vel and org.
void particle_evaluate(const ParticleSystem& ps, Particle& p);

// Stateful capturer. What it keeps between calls is the port-side identity table: per node
// address the generation, the last object id, the last world position and the serial of the
// last capture in which the node was drawn.
} // namespace gdl::scene
#include "scene_limbs.h"
namespace gdl::scene {

// Another motion for bodies in place of the one the arcade's animation wrote (hero_perform.h). Display only.
class BodyMotion {
public:
    virtual ~BodyMotion() = default;
    virtual void step(const GuestRam& ram) = 0;                 // once per capture, before the tree is read
    virtual const Mat34* local_of(uint32_t node) const = 0;     // the node's local matrix; null: as in RAM
    virtual unsigned active() const = 0;                        // players it moves, one bit each
};

class SceneCapture {
public:
    SceneCapture();
    // ram: 8 MiB of guest RAM. include_culled: also record objects the game culled (bit 0x10 clear).
    void capture(const uint8_t* ram, SceneFrame& out, bool include_culled = false);
    void reset();                  // forget identities (level load / MBInitTree)
    void set_gore_enabled(bool enabled) { gore_.set_enabled(enabled); }
    // features: SceneEnhancement bits (scene_gore.h); kKeepHeroWeapon also switches set_keep_replaced_weapons.
    void set_enhancements(unsigned features) { gore_.set_enhancements(features); keep_weapons_ = (features & kKeepHeroWeapon) != 0; }
    void set_gore_level(GoreLevel level) { gore_.set_level(level); }
    // Keep a hero's own hand weapon in the scene while a weapon power-up replaces it. PlayerPowersUpdate (0x8001B554) sets
    // node flag 0x2 on the weapon node (player record +0x638) for as long as a power-up weapon (super shot crossbow, hammer,
    // boss gauntlet) is attached at +0x688, which hides the arcade's own weapon. With this switch on the node is walked and
    // recorded as if the flag were clear (its local matrix is still the one the animation wrote). Off (default) = arcade.
    // set_enhancements() with kKeepHeroWeapon sets it as well (the last call wins).
    void set_keep_replaced_weapons(bool keep) { keep_weapons_ = keep; }
    // Call when the game presented a frame that did not pass the capture point (a swap with no
    // capture event): the next capture is then not consecutive to the previous one, so no object
    // pairs across the gap and SceneInterpolator reports kCutNotConsecutive.
    void mark_gap() { ++serial_; }
    uint64_t serial() const { return serial_; }
    // Kept by the caller, stepped by capture(). Null (default): the arcade's animation.
    void set_motion(BodyMotion* motion) { motion_ = motion; }

private:
    struct Track { uint32_t node, obj_id, generation, parent; uint64_t last_drawn; float pos[3];
                   uint32_t key_lodrec, key_prev_lodrec; uint64_t key_changed; uint8_t key_period; };
    static constexpr uint32_t kTrackSize = 16384;     // initial power-of-two capacity; grows if active set exceeds half
    static constexpr uint32_t kTrackMaxSize = 1u << 20;
    std::vector<Track> track_;
    uint32_t tracked_ = 0;
    uint64_t serial_ = 0;
    std::vector<uint32_t> seen_;       // bitmap, one bit per 16 bytes of guest RAM
    std::vector<uint32_t> seen_list_;  // words of seen_ to clear
    std::vector<uint32_t> sort_tmp_;
    GoreTracker gore_;
    LimbTracker limbs_;
    bool keep_weapons_ = false;
    uint32_t kept_weapons_[4] = {};    // weapon nodes of this capture that are walked although the game hid them (set_keep_replaced_weapons)
    unsigned kept_count_ = 0;
    BodyMotion* motion_ = nullptr;

    Track* track(uint32_t node);
    void prune_stale_tracks();
    void find_replaced_weapons(const GuestRam& s);
    bool is_kept_weapon(uint32_t node) const {
        for (unsigned i = 0; i < kept_count_; ++i) if (kept_weapons_[i] == node) return true;
        return false;
    }
    void visit(const GuestRam& s, SceneFrame& f, uint32_t node, const Mat34& parent, unsigned depth,
               bool in_alpha, bool include_culled, bool in_scale = false);
    void read_state(const GuestRam& s, SceneFrame& f);
    void read_alpha_lists(const GuestRam& s, SceneFrame& f);
    void read_special(const GuestRam& s, SceneFrame& f);
    void read_heroes(const GuestRam& s, SceneFrame& f);
    void read_hero_rigs(const GuestRam& s, SceneFrame& f);
    // A node's local matrix as shown.
    void local_of(const GuestRam& s, uint32_t node, Mat34& local) const {
        if (const Mat34* m = motion_ ? motion_->local_of(node) : nullptr) local = *m;
        else s.floats(node + 0x3C, local.data(), 12);
    }
    void read_psys(const GuestRam& s, SceneFrame& f, const OtherNode& n);
    void read_poly_list(const GuestRam& s, SceneFrame& f, const OtherNode& n);
    void read_blit_list(const GuestRam& s, SceneFrame& f, uint32_t node, uint16_t owner);
    void read_text(const GuestRam& s, SceneFrame& f);
};

BlitRecord read_blit_record(const GuestRam& s, uint32_t address);

} // namespace gdl::scene
