#pragma once
// 3D heroes on the character-select screen: the heroes' own models and animations,
// rebuilt on the host from the player's disk image. Plain C++, no Direct3D: the renderer side is select3d_renderer.*.
//
// What the game does when a hero enters play (src/game/player_load.c PlayerModelLoad / PlayerLoad, src/game/anim_tree.c
// AtreeAlloc / AtreeBuild, src/game/anim_decode.c AtreePoseDecode) is repeated here into a private 8 MiB "guest RAM"
// image that only the select-screen renderer reads:
//   - the model "players/<dir>/<colour>[<level/10>0]" (objects.rom verbatim at a heap address, with the model tables
//     the scene geometry / texture readers look at: base 0x80247F30, texture records 0x80249B30, directory 0x80244F40,
//     count 0x8021D1E8; MBModelFixup's object table 0x8024A760);
//   - the animation file "players/<dir of class & 7>/anim/anim.rom" relocated as AtreeAlloc does (classes 8..15 use the
//     animations of class - 8);
//   - the animation tree "<ABBR>" of that file (AtreeBuild: one MBNode per node definition, named objects looked up as
//     "<ABBR>_<COL>" + name, else set name + name, DUMMY hidden, every node flag 0x800), its root under a player node,
//     the held weapon (WEAP_HOLD or WEAP_<COL>_HD<n>) under the right wrist with flags 0x810, as PlayerLoad does;
//   - a player record (0x8021E3F0 + p * 0x964: +0x0C node, +0xC8 = 1) so the renderer's character shading treats the
//     model as a hero (scene_character.inl character_begin_frame).
// Nothing is written to the game's own RAM, nothing derived from the disk is stored on disk or shipped.
#include "scene_capture.h"
#include "scene_geometry.h"

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace gdl::scene { class HeroPerformer; struct HeroClock; }

namespace gdl::select3d {

using gdl::scene::Mat34;

// ---- names (pure; unit tested)
const char* class_dir(int cls);     // "war", "val", ... (STR_CHAR_DIRS 0x801270A8); "war" outside 0..15
const char* class_abbr(int cls);    // "WAR", ... (STR_CHAR_NAMES_UC 0x801270E8)
const char* colour_dir(int colour); // "yel", "blu", "red", "gre" (G_COLOUR_NAMES 0x80152DEC)
const char* colour_abbr(int colour);// "YEL", ...
bool class_levelled(int cls);       // G_LEVELLED_MODELS 0x80152F00: classes 0..7 have a model per ten levels
int anim_class(int cls);            // classes 8..15 share the animations of class - 8
// The disk paths of a hero (no leading slash, as the game's own strings).
struct HeroFiles {
    std::string model_dir;   // "players/war/red00"
    std::string anim_path;   // "players/war/anim/anim.rom"
    std::string prefix;      // "WAR_RED": object name prefix (STR_TREE_NAME_FMT "%s_%s")
    std::string tree;        // "WAR": the tree set of the animation file
    std::string weapon;      // "WEAP_HOLD" or "WEAP_RED_HD1"
    std::string wrist;       // "R_WRIST", "RIGHTHAN", "RHEND"
};
// skin: a secret code character's model directory (G_PASSPORT_MODELS +0x10,
// e.g. "sum" = players/wiz/sum, objects "WIZ_SUM...") replaces the colour model of the base classes 0..7. "" = none.
HeroFiles hero_files(int cls, int colour, int level, const std::string& skin = {});

// Key-frame track decode as AtreePoseDecode does it, from a reset pose, for one frame (fractional frames interpolate).
// keys: the track's bit array then key records; flags/stride: AnimTrack +0 / +2. rot/pos/scale: out.
struct Pose { float rot[3] = {0, 0, 0}, pos[3] = {0, 0, 0}, scale[3] = {1, 1, 1}; };
void decode_track(const scene::GuestRam& ram, uint32_t keys, uint32_t delta_tables[3], uint16_t flags, uint16_t stride, int frames,
                  float frame, Pose& out);
// MatFromAngles3 0x800C78F8 (default) and MatFromAngles2 0x800C77F0 (track flag 0x8000): rotation part only.
void mat_from_angles3(float m[9], const float a[3]);
void mat_from_angles2(float m[9], const float a[3]);

// File access (gdl::scene::FileSource: the disk image, or a test double).
using scene::FileSource;

class HeroStore;

// One posed hero: the nodes of its tree in the private RAM.
class HeroRig {
public:
    int cls = 0, colour = 0, level = 0;
    std::string skin;                  // hero_files()
    bool ok = false;
    std::string error;
    int model = -1;
    uint32_t player_node = 0;          // the player's node (root of the tree's MBNode); its matrix is the placement
    struct Node {
        uint32_t mbnode = 0;
        int parent = -1, kind = 0;
        uint32_t track = 0;            // kind 1: AnimTrack array (8 bytes per sequence)
        uint32_t swap = 0;             // kind 2: object-swap records (0x28 bytes per sequence)
        float offset[3] = {0, 0, 0};
        bool has_object = false;
        std::string name;
    };
    std::vector<Node> nodes;
    uint32_t weapon_node = 0;
    uint32_t cfglow_node = 0;
    struct Seq { std::string name; int frames = 0, fps = 30, loop = 0; };
    std::vector<Seq> seqs;
    int idle_seq = -1, victory_seq = -1;
    uint32_t data_header = 0;          // relocated AnimData header (keys base = word 3)
    float height = 0;                  // rest-pose height of the tree (feet to head), units
    float bounds_min[3] = {0, 0, 0}, bounds_max[3] = {0, 0, 0};   // posed-at-rest object-space bounds of the drawn parts
    int find_seq(const char* name) const;
};

class HeroStore {
public:
    // Separate preview stores can share a renderer if their model slots
    // do not overlap. The normal select screen starts at zero.
    explicit HeroStore(int first_model = 0);
    // The private guest RAM (8 MiB, guest 0x80000000 at offset 0) the renderer reads.
    const uint8_t* ram() const { return ram_.data(); }
    scene::GuestRam guest() const { return scene::GuestRam(ram_.data()); }
    // Loads (or returns the cached) hero of a class in a player colour at a level. Player slot p (0..3) gets the
    // player record that marks it as a hero. Null on failure (error()).
    HeroRig* hero(FileSource& files, int cls, int colour, int level, const std::string& skin = {});
    // Build an exact monster tree in this store's private RAM. No guest enemy slots.
    bool monster(FileSource& files, HeroRig& rig, const std::string& dir, const std::string& tree);
    // The player record p points at this rig (only one rig per slot is a "hero" for the character shading).
    void bind_player(int p, const HeroRig* rig);
    // Poses the rig: sequence seq at a fractional frame (wrapped / clamped by the caller), placed by `placement`
    // (the player node's local matrix).
    void pose(HeroRig& rig, int seq, float frame, const Mat34& placement);
    void salute(const HeroRig& rig, float chest, float head, float turn);
    // Shows a new performance in place of the arcade pose just written (runtime/scene/hero_perform.h): `clock` is the state of
    // the clip pose() was called with, `slot` keeps the memory of one hero between calls. False: the arcade pose stays.
    // In hero_rig_perform.cpp, for the programs that use it.
    bool perform(scene::HeroPerformer& performer, unsigned slot, HeroRig& rig, const scene::HeroClock& clock);
    // The object draws of a posed rig as the scene capture would record them (view = world-to-camera matrix,
    // cam = camera-to-world), appended to out (draw order is rebuilt by the caller).
    void collect(const HeroRig& rig, const Mat34& view, const Mat34& cam, std::vector<scene::SceneObject>& out) const;
    const std::string& error() const { return error_; }
    size_t heap_used() const { return heap_ - kHeapBase; }
    // No room for some more heroes: the owner starts a new store (and its renderer forgets the models of this one).
    bool nearly_full() const { return heap_used() > (kHeapEnd - kHeapBase) / 4 * 3 || node_next_ - kNodeBase > (kNodeEnd - kNodeBase) / 4 * 3 || models_ > 200; }
    // Every rig built so far (a model per class / colour / ten levels).
    size_t rig_count() const { return rigs_.size(); }

    static constexpr uint32_t kAbove = scene::kGuestRamSize - 0x800000u;       // behind a level's own memory (hero_view), else 0
    static constexpr uint32_t kHeapBase = kAbove + 0x80300000u, kHeapEnd = kAbove + 0x807F0000u;
    static constexpr uint32_t kNodeBase = kAbove + 0x80290000u, kNodeEnd = kAbove + 0x802F0000u;
private:
    std::vector<uint8_t> ram_;
    uint32_t heap_ = kHeapBase, node_next_ = kNodeBase;
    int models_ = 0;
    std::string error_;
    struct AnimFile { std::string path; uint32_t addr = 0; };
    std::vector<AnimFile> anims_;
    std::vector<std::unique_ptr<HeroRig>> rigs_;
    uint8_t* p(uint32_t a) { return ram_.data() + (a - scene::kGuestBase); }
    void w32(uint32_t a, uint32_t v);
    void wf(uint32_t a, float v);
    uint32_t r32(uint32_t a) const;
    uint32_t alloc(uint32_t bytes, uint32_t align = 16);
    int load_model(FileSource& files, const std::string& dir);
    uint32_t load_anim(FileSource& files, const std::string& path);
    int find_object(int model, const std::string& name) const;   // object index or -1 (15 characters, as MBObjectNameCompare)
    uint32_t new_node(uint32_t parent, int object_id, int model);
    bool build(FileSource& files, HeroRig& rig, const HeroFiles& hf, bool exact);
};

// Scene state of the select stage (light, shade globals and gamma of a lit gameplay frame; fog off).
void stage_state(scene::FrameState& st);

} // namespace gdl::select3d
