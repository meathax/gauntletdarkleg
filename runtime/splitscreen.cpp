// SPDX-License-Identifier: BSD-3-Clause
// Split-screen co-op: one game camera per player. Design and limits: splitscreen.h.
#include "splitscreen.h"
#include "recomp.h"
#include "first_person.h"
#include "scene_render/split_signal.h"
#include "scene_render/split_layout.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <atomic>
#include <cstring>
#include <string>
#include <vector>

extern "C" {
uint8_t gdl_splitscreen = 0;
uint8_t gdl_companion_camera = 0;
uint8_t gdl_companion_sight = 0;
}

namespace gdl::splitscreen {
namespace {

// Hooked guest addresses (kseg0).
constexpr uint32_t kCamUpdateAll = 0x80060DC8u, kCamUpdateRet = 0x8006112Cu;   // CameraUpdateAll entry, its `jr ra`
constexpr uint32_t kCamInitAll = 0x800551C8u;                                    // CameraInitAll entry
constexpr uint32_t kPlayerAction = 0x80033D14u;                                  // PlayerActionUpdate entry (a0 = player)
// PlayerScreenEdgeLimit: `lw v0, G_GAME_FLAGS` at 0x8005D830; the flag is forced at the NEXT instruction (addiu a0, a0, -0x1C10).
// The instruction hook runs before the translated instruction it names, so a value written "after" the load itself
// was overwritten by the load and the leash stayed on (found 2026-12-10: players could not leave each other's screen).
constexpr uint32_t kEdgeFlagsUse = 0x8005D834u, kEdgeFlagsUseWord = 0x2484E3F0u;
constexpr uint32_t kEdgeRet = 0x8005E320u;
// These camera loops read player state directly, bypassing the tracked list. Intercept
// the loaded register only, leaving the actual hero available to the simulation.
constexpr uint32_t kTargetState = 0x8001F56Cu, kTargetWord = 0x54480014u; // PlayerCameraTargetIndex
constexpr uint32_t kFollowState = 0x8005F618u, kFollowWord = 0x54570026u; // CameraGameplayFollow
constexpr uint32_t kProbeState = 0x8005E698u, kProbeWord = 0x24020001u;   // CameraProbeFit
// CameraTrackAdd/Remove have already updated the list. These branches decide whether
// to reset the follow history and recenter, even for a hero excluded from the view.
constexpr uint32_t kTrackAdded = 0x8005692Cu, kAddedWord = 0x1200000Bu;
constexpr uint32_t kTrackRemoved = 0x80056A40u, kRemovedWord = 0x10E00003u;
// Activation (stage 3): what the game asks "is it on screen" must count every player's view.
constexpr uint32_t kSphereInView = 0x800A48F0u, kSphereRet = 0x800A4934u, kSphereWord = 0x27BDFFD0u;   // MBSphereInView
constexpr uint32_t kOnScreen = 0x8003D6D4u, kOnScreenOut = 0x8003D744u, kOnScreenWord = 0x27BDFFE8u, kOnScreenOutWord = 0x8FBF0010u;   // EnemyIsOnScreen
// Placed spawns (EnemyPlacedSpawn, enemy_update.c): within 50 of the drawn camera's target (+0xF8); at the compare f2 is
// that distance and s2 the spawn point + 4 (y).
constexpr uint32_t kSpawnDistCmp = 0x8003F890u, kSpawnDistWord = 0x4602003Cu;   // c.lt.s f0, f2 (f0 = 50)
// Sound: each positional sound is heard from the nearest player's camera. World emitters (item_emitter,
// enemy_update.c) take their volume from the distance to the drawn camera's target: at `lh v0, 0xA0(s2)` f0 is that
// distance and s2 the item position + 4 (y). AudioPan (game_sound_core.c) pans from where the sound lands on the drawn
// view: a1 = sp+0x10 marks its positional path (a3 = the position), v0 is the pan at its `jr ra`.
constexpr uint32_t kEmitDist = 0x80040370u, kEmitDistWord = 0x864200A0u;
// Ambient sound posts (item_post, enemy_update.c) play while the drawn camera's target is within 40: at the compare
// f2 is that distance and s2 the post position + 4 (y).
constexpr uint32_t kPostDist = 0x8003F4E4u, kPostDistWord = 0x4600103Cu;   // c.lt.s f2, f0 (f0 = 40)
constexpr uint32_t kPanEntry = 0x80045AC4u, kPanEntryWord = 0x27BDFFE0u, kPanPos = 0x80045AECu, kPanPosWord = 0x27A50010u;
constexpr uint32_t kPanRet = 0x80045B38u;
constexpr uint32_t kCurView = 0x8021D1F4u;   // G_MB_CUR_VIEW: MBView (+0x24 tan_h, +0x28 tan_v, +0x34 cos_h, +0x38 cos_v, +0x5C near_z)
// Companion sight (splitscreen.h): where EnemyFrameUpdate takes its two view answers (v0, creature in s2) and tests the
// first for the on-screen count (v1), and where EnemyUpdateAll takes EnemyIsOnScreen's for the on-screen flag of an item
// and for a generator's run (v0, item in s4). Return sites, so every other caller keeps its answer.
constexpr uint32_t kFoeNear = 0x800288D0u, kFoeNearWord = 0x4616A800u, kFoeFar = 0x800288E8u, kFoeFarWord = 0x86230000u;
constexpr uint32_t kFoeCount = 0x800288ECu, kFoeCountWord = 0x10600004u;
constexpr uint32_t kItemFlag = 0x8003EBBCu, kItemFlagWord = 0x8FA900B8u, kGenRun = 0x8003F1B8u, kGenRunWord = 0x3C098022u;
constexpr uint32_t kThingPos = 0x2Cu, kPlayerPos = 0x34u, kPlayerState = 0xC8u;   // creature and item position: the feet
constexpr uint32_t kGeneratorClass = 3;
constexpr float kCompanionReach = 16.f;    // units across the floor
constexpr float kCompanionStorey = 4.f;    // units up or down: ramps and steps, not the next floor
constexpr float kEyeReach = 28.f;          // units ahead of a first-person eye: what the overhead camera shows ahead of a hero
constexpr float kEyeStorey = 8.f;          // units up or down from it
constexpr uint32_t kRetWord = 0x03E00008u, kEntryWord = 0x27BDFFC0u, kActionWord = 0x27BDFE40u, kInitWord = 0x27BDFF50u;

// Guest data (src/game/camera.h, game_main.h).
constexpr uint32_t kGameState = 0x8021CC00u, kMovieCamera = 0x8021CC4Cu, kBossCamera = 0x80157168u;
constexpr uint32_t kCameras = 0x8022C290u, kCamStride = 0x140u, kCamMode = 0xBCu, kCamYaw = kCameras + 0x80u;
constexpr uint32_t kTracked = 0x8022CA20u, kTrkStride = 0x34u, kTrkMax = 15, kTrackedCount = 0x8021CF00u;
constexpr uint32_t kPlayers = 0x8021E3F0u, kPlayerStride = 0x964u, kPlayerNode = 0x0Cu;
// G_FRAME_COUNT: +1 per GameStateUpdate. Boss fights run BossCamUpdate instead of CameraUpdateAll (game_main.c), so the
// header is not rewritten then: readers take the split mask only while +0x14 is this frame's (or the last one's).
constexpr uint32_t kFrameCount = 0x8021CC18u;
constexpr uint32_t kOut = 0x8000E000u, kOutMagic = 0x314C5053u, kOutRecords = kOut + 0x40u;   // "SPL1"

// Per-player camera context (camera.h [C] globals the follow camera owns).
constexpr const char* kDefaultSwap =
    "0x8022C290:0x78C,"                       // GameCamera[6] + G_CAM_FIXED_TARGET (ends before the tracked list)
    "0x8022C210:0x54,0x8021CEA8:4,"           // look-at history + count
    "0x8021CEB0:8,0x8021CEC4:4,0x8021CED8:4,0x8021CEE0:4,0x8021CEE8:4,0x8021CEF4:0xC,0x8021CF08:4,0x8021CF20:4,"
    "0x8021CF2C:4,0x8021CF3C:4,"              // zoom/offset flags, edge state, focus timer, settle, pitch goal, offsets
    "0x80192524:8,0x80192534:8,0x80192558:0x40,0x801925B4:0xC,0x801925C4:4,0x80192608:4,"  // turn hold, zoom state,
                                              // pitch dir/cur, yaw history, clamp + path, zoom rate/goal, timers
    "0x8021CEDC:4,0x8021CEE4:4";               // transmitter, base yaw. Not 0x8021CF04 / 0x8021CF40 (drawn camera,
                                              // freeze): swapping them ends the level at once (shared with level logic)

struct Range { uint32_t addr, bytes; };
std::vector<Range> g_set;
size_t g_bytes = 0, g_yaw_off = 0;
struct Ctx { bool valid = false; std::vector<uint8_t> data; } g_ctx[4];
int g_owner = -1;                      // player whose context is in guest RAM (-1: the shared camera)
bool g_reseed = true, g_split = false;
uint32_t g_frame_seen = 0;   // G_FRAME_COUNT at the last CameraUpdateAll (live())
bool g_looping = false; uint32_t g_real_ra = 0; int g_order[4] = {}; int g_npass = 0, g_ipass = 0;
struct Hidden { uint32_t slot, active; } g_hid[kTrkMax]; int g_nhid = 0; uint32_t g_count_saved = 0;
bool g_yaw_over = false; uint32_t g_yaw_resident = 0;
// probe
std::string g_probe_path; std::vector<uint8_t> g_probe_snap; std::vector<uint8_t> g_probe_hit; uint32_t g_probe_sp = 0;
uint64_t g_frames = 0, g_split_frames = 0, g_passes = 0, g_seen_tests = 0, g_seen_other = 0, g_spawn_moved = 0;
std::atomic<bool> g_off_request{false};   // set_enabled(false): applied at the next CameraUpdateAll
bool g_in_pass = false;                   // between a CameraUpdateAll entry of a pass and its end_pass
uint32_t g_entry_ra = 0;                  // return address of that entry
uint64_t g_abandoned = 0, g_repeats = 0;
uint32_t g_panes = 0;                     // players with a pane this frame (tracked, or held while defeated)
uint32_t g_play_mask = 0;                 // players in play (tracked by the camera) this frame
std::atomic<bool> g_restart{false};       // set_enabled(true): the game thread resets its state at its next camera update
uint32_t g_entry_frame = 0;                // G_FRAME_COUNT at that entry (a repeat is in the same game frame)
std::atomic<bool> g_on_request{false};    // set_enabled(true) while an off was pending: apply_off switches back on
bool g_activation = true;   // GDL_SPLITSCREEN_ACTIVATION=0: the drawn view alone (A/B checks)
uint32_t g_sphere_pos = 0, g_sphere_radius = 0, g_onscreen_item = 0, g_pan_pos = 0;
uint64_t g_sound_moved = 0, g_edge_off = 0, g_seen_own_pane = 0, g_post_moved = 0;
float g_reach_x = 1.f, g_reach_y = 1.f;   // what each pane shows, in widths / heights of the normal view (split_layout.h)
std::atomic<uint32_t> g_ai_players{0};     // AI team-mates (set_ai_players): no pass, no pane
bool g_companion_only = false;            // the creature just tested is in view only through a companion
bool g_sight_on = true;                   // GDL_COMPANION_OFFSCREEN=0: the cameras alone (A/B checks)
uint64_t g_sight_tests = 0, g_sight_foes = 0, g_sight_gens = 0;
unsigned g_eyes = 0;                      // first-person players and where they look, from the last input decode
float g_eye_yaw[4] = {};
std::atomic<bool> g_party{false};         // online party: deterministic (party_begin / party_load), see splitscreen.h

inline uint32_t phys(uint32_t a) { return a & 0x1FFFFFFFu; }
inline uint32_t rd(const uint8_t* ram, uint32_t a) { uint32_t v; std::memcpy(&v, ram + phys(a), 4); return v; }
inline void wr(uint8_t* ram, uint32_t a, uint32_t v) { std::memcpy(ram + phys(a), &v, 4); }
inline uint64_t sext(uint32_t v) { return uint64_t(int64_t(int32_t(v))); }

void save(const uint8_t* ram, Ctx& c) {
    c.data.resize(g_bytes);
    size_t o = 0;
    for (const Range& r : g_set) { std::memcpy(c.data.data() + o, ram + phys(r.addr), r.bytes); o += r.bytes; }
    c.valid = true;
}
void load(uint8_t* ram, const Ctx& c) {
    size_t o = 0;
    for (const Range& r : g_set) { std::memcpy(ram + phys(r.addr), c.data.data() + o, r.bytes); o += r.bytes; }
}
void switch_to(uint8_t* ram, int k) {
    if (g_owner == k) return;
    if (g_owner >= 0) save(ram, g_ctx[g_owner]);
    if (g_ctx[k].valid) load(ram, g_ctx[k]);   // else: seeded from the camera now in RAM
    g_owner = k;
}
int player_of(uint32_t rec) {
    if (rec < kPlayers) return -1;
    const uint32_t d = rec - kPlayers;
    return d % kPlayerStride == 0 && d / kPlayerStride < 4 ? int(d / kPlayerStride) : -1;
}
int tracked_player(const uint8_t* ram, uint32_t slot) {
    if (rd(ram, slot) == 0) return -1;
    const uint32_t node = rd(ram, slot + 4);
    if (node < kPlayers + kPlayerNode) return -1;
    return player_of(node - kPlayerNode);
}
bool eligible(const uint8_t* ram) {
    return (rd(ram, kGameState) & 0xFFFFu) == 0x400Fu && rd(ram, kMovieCamera) == 0 && rd(ram, kBossCamera) == 0 &&
           rd(ram, kCameras + kCamMode) == 3;
}
// BossCamUpdate and movies can skip CameraUpdateAll. Stop using split yaw,
// activation and audio immediately, even while the old header is still fresh.
inline bool live(const uint8_t* ram) {
    return g_split && rd(ram, kFrameCount) - g_frame_seen <= 2u && eligible(ram);
}
void restore_yaw(uint8_t* ram) {
    if (g_yaw_over) { wr(ram, kCamYaw, g_yaw_resident); g_yaw_over = false; }
}
uint32_t tracked_players(const uint8_t* ram) {
    uint32_t mask = 0;
    for (uint32_t i = 0; i < kTrkMax; ++i) {
        const int p = tracked_player(ram, kTracked + i * kTrkStride);
        if (p >= 0) mask |= 1u << p;
    }
    return mask;
}
bool ignored_by_camera(const uint8_t* ram, uint32_t rec) {
    const int k = player_of(rec);
    if (k < 0) return false;
    if (g_split && g_in_pass && g_npass) return k != g_owner;
    return (gdl_companion_camera & (1u << k)) && eligible(ram);
}
void unhide(uint8_t* ram);
void hide_players(uint8_t* ram, uint32_t exclude) {
    unhide(ram);   // never hide on top of a hidden list (the saved states would be lost)
    for (uint32_t i = 0; i < kTrkMax; ++i) {
        const uint32_t slot = kTracked + i * kTrkStride;
        const int p = tracked_player(ram, slot);
        if (p >= 0 && (exclude & (1u << p))) { g_hid[g_nhid++] = {slot, rd(ram, slot)}; wr(ram, slot, 0); }
    }
    g_count_saved = rd(ram, kTrackedCount);
    if (g_nhid) wr(ram, kTrackedCount, g_count_saved - std::min(g_count_saved, uint32_t(g_nhid)));
}
void unhide(uint8_t* ram) {
    for (int i = 0; i < g_nhid; ++i) wr(ram, g_hid[i].slot, g_hid[i].active);
    if (g_nhid) wr(ram, kTrackedCount, g_count_saved);
    g_nhid = 0;
}
void start_pass(uint8_t* ram) {
    const int k = g_order[g_ipass];
    switch_to(ram, k);
    if (g_split || gdl_companion_camera) hide_players(ram, ~(1u << k));
    g_in_pass = true;
    ++g_passes;
}
void publish(uint8_t* ram) {
    uint32_t mask = 0;
    for (int k = 0; k < 4; ++k) {
        const uint32_t dst = kOutRecords + uint32_t(k) * kCamStride;
        if (g_split && k == g_owner && (g_panes >> k & 1u)) { std::memmove(ram + phys(dst), ram + phys(kCameras), kCamStride); mask |= 1u << k; }
        else if (g_split && (g_panes >> k & 1u) && g_ctx[k].valid) { std::memcpy(ram + phys(dst), g_ctx[k].data.data(), kCamStride); mask |= 1u << k; }
    }
    wr(ram, kOut, kOutMagic); wr(ram, kOut + 4, uint32_t(g_owner)); wr(ram, kOut + 8, mask);
    wr(ram, kOut + 12, uint32_t(g_frames)); wr(ram, kOut + 0x10, 1); wr(ram, kOut + 0x14, rd(ram, kFrameCount));
    wr(ram, kOut + 0x18, g_play_mask & mask);   // +0x18: panes whose player is in play (sound listeners)
}
// Outside split frames the renderer must see no split: the header says so (mask 0) whenever no pass runs.
void publish_none(uint8_t* ram) {
    wr(ram, kOut, kOutMagic); wr(ram, kOut + 4, uint32_t(g_owner < 0 ? 0 : g_owner)); wr(ram, kOut + 8, 0);
    wr(ram, kOut + 12, uint32_t(g_frames)); wr(ram, kOut + 0x10, 1);   // +0x10: split mode on (shared stretches too)
    wr(ram, kOut + 0x14, rd(ram, kFrameCount));   // +0x14: the game frame it was written in (boss fights skip the camera)
    wr(ram, kOut + 0x18, 0);
}
// set_enabled(false) on the game thread: the resident (owner's) camera stays the shared one, nothing is split.
bool apply_off(uint8_t* ram) {
    if (!g_off_request.exchange(false)) return false;
    if (!live(ram)) g_yaw_over = false;   // a scripted camera ran since: its yaw stays
    restore_yaw(ram); unhide(ram);
    g_split = false; g_looping = false; g_npass = 0; g_ipass = 0; g_reseed = true;
    publish_none(ram);
    wr(ram, kOut + 0x10, 0);
    __atomic_store_n(&gdl_splitscreen, uint8_t(0), __ATOMIC_SEQ_CST);
    // chosen again while this off was on its way (Exit to Menu, then Continue (Splitscreen)): on again, re-seeded
    if (g_on_request.exchange(false)) { __atomic_store_n(&gdl_splitscreen, uint8_t(1), __ATOMIC_SEQ_CST); std::fprintf(stderr, "SPLITSCREEN off, then on again\n"); }
    else std::fprintf(stderr, "SPLITSCREEN off\n");
    return true;
}
void begin_frame(uint8_t* ram, recomp_context* ctx) {
    if (!gdl_splitscreen) {
        // One ordinary camera pass. Keep the game's shared follow and zoom, and
        // leave the split header, camera contexts and return address untouched.
        if (gdl_companion_camera && eligible(ram)) hide_players(ram, gdl_companion_camera);
        else unhide(ram);
        return;
    }
    if (g_restart.exchange(false)) {   // switched on from the menu (set_enabled): start from nothing
        unhide(ram);
        g_reseed = true; g_split = false; g_looping = false; g_in_pass = false; g_npass = 0; g_ipass = 0;
        g_yaw_over = false; for (Ctx& c : g_ctx) c.valid = false; g_owner = -1; g_frame_seen = rd(ram, kFrameCount);
        g_panes = 0; g_play_mask = 0;
    }
    if (apply_off(ram)) {
        if (gdl_companion_camera && eligible(ram)) hide_players(ram, gdl_companion_camera);
        return;
    }
    // frames without the camera update (a boss fight): its camera owns the yaw, a swap from before it is not restored
    if (!live(ram)) g_yaw_over = false;
    restore_yaw(ram);
    ++g_frames;
    if (g_nhid) {   // the last camera pass never reached its return: its hidden players are still hidden
        std::fprintf(stderr, "SPLITSCREEN frame %llu: %d tracked players were left hidden (pass %d of %d, looping %d); restored\n",
                     (unsigned long long)g_frames, g_nhid, g_ipass, g_npass, int(g_looping));
        unhide(ram);
    }
    {   // back after frames without the camera update (a boss fight): start over as from a shared stretch
        const uint32_t fc = rd(ram, kFrameCount);
        if (fc - g_frame_seen > 2u && g_split) { g_split = false; std::fprintf(stderr, "SPLITSCREEN camera update resumes after %u frames\n", fc - g_frame_seen); }
        g_frame_seen = fc;
    }
    if (g_reseed) { for (Ctx& c : g_ctx) c.valid = false; g_owner = -1; g_reseed = false; }
    const uint32_t tracked = tracked_players(ram);
    const uint32_t mask = tracked & ~uint32_t(gdl_companion_camera);
    {   // diagnostic: a player in play (record +0xC8 == 1) the camera does not track
        static uint32_t last_missing = 0;
        uint32_t missing = 0;
        for (int k = 0; k < 4; ++k) if (rd(ram, kPlayers + uint32_t(k) * kPlayerStride + 0xC8u) == 1u && !(tracked >> k & 1u)) missing |= 1u << k;
        if (missing != last_missing && (rd(ram, kGameState) & 0xFFFFu) == 0x400Fu) {
            std::fprintf(stderr, "SPLITSCREEN frame %llu: playing but untracked 0x%x (tracked 0x%x, count %u):", (unsigned long long)g_frames, missing, tracked, rd(ram, kTrackedCount));
            for (uint32_t i = 0; i < kTrkMax; ++i) std::fprintf(stderr, " %u:%08x", rd(ram, kTracked + i * kTrkStride), rd(ram, kTracked + i * kTrkStride + 4));
            std::fprintf(stderr, "\n");
        }
        last_missing = missing;
    }
    // Panes: every tracked player, and (while split) a player the camera no longer tracks who is still in the game
    // (record +0xC8 != 0: dying, on the continue count-down, waiting at the exit): their pane stays, frozen, with their
    // status on its HUD strip, so the layout does not jump whenever somebody is defeated and continues. Out of the
    // game (0), the pane goes.
    uint32_t hold = 0;
    if (g_split)
        for (int k = 0; k < 4; ++k)
            if (!((mask | gdl_companion_camera) >> k & 1u) && (g_panes >> k & 1u) && (g_ctx[k].valid || k == g_owner) &&
                rd(ram, kPlayers + uint32_t(k) * kPlayerStride + 0xC8u) != 0u) hold |= 1u << k;
    // (with nobody tracked, everybody on the count-down, the frozen panes stay and no camera pass runs)
    const bool split = eligible(ram) && __builtin_popcount(mask | hold) >= 2;
    const bool one = !split && mask && __builtin_popcount(mask) == 1 && eligible(ram);
    g_panes = split ? mask | hold : 0;
    {   // the activation frustum follows the panes' reach (split_layout.h), as the renderer's culling does
        const int n = __builtin_popcount(g_panes);
        g_reach_x = g_reach_y = 1.f;
        if (n >= 2 && g_party.load(std::memory_order_relaxed)) {
            // every PC must wake the same creatures: the widest reach of any layout (stacked halves / the 3-player
            // bottom pane: 2 widths; side by side: 1.41 heights), whatever this PC's window and layout setting
            g_reach_x = 2.f; g_reach_y = 1.41421356f;
        } else if (n >= 2) {
            float aspect = gdl::scene_render::split::g_picture_aspect.load(std::memory_order_relaxed);   // split_signal.h
            if (!(aspect > 0.1f)) aspect = 16.f / 9.f;   // not published yet (no picture: headless runs)
            gdl::scene_render::split::reach(n, gdl::scene_render::split::side_by_side(n, aspect), g_reach_x, g_reach_y);
        }
    }
    // re-seed after a shared stretch (no camera passes last frame: boss fight, movie, map) from the shared camera
    if (!g_split && (split || (one && g_npass == 0))) for (int k = 0; k < 4; ++k) if (k != g_owner) g_ctx[k].valid = false;
    // A player out of play (defeated, out of continues) keeps the pane they had (the split HUD shows their continue
    // count-down there) but is no listener, wakes nothing and spawns nothing; back in play, their camera re-seeds.
    for (int k = 0; k < 4; ++k) if (k != g_owner && (mask >> k & 1u) && !(g_play_mask >> k & 1u)) g_ctx[k].valid = false;
    g_play_mask = mask;
    {   // why split is on or off: one line whenever an input of the decision changes (diagnostic)
        static uint64_t last = ~0ull;
        const uint64_t sig = uint64_t(rd(ram, kGameState) & 0xFFFFu) << 32 | uint64_t(rd(ram, kMovieCamera) != 0) << 24 |
                             uint64_t(rd(ram, kBossCamera) != 0) << 20 | uint64_t(rd(ram, kCameras + kCamMode) & 0xFFu) << 8 | mask;
        if (sig != last && (sig >> 32) == 0x400Fu)
            std::fprintf(stderr, "SPLITSCREEN inputs at frame %llu: state %04x movie %u boss %u camera mode %u tracked 0x%x -> %s\n",
                         (unsigned long long)g_frames, rd(ram, kGameState) & 0xFFFFu, rd(ram, kMovieCamera), rd(ram, kBossCamera),
                         rd(ram, kCameras + kCamMode), mask, split ? "split" : "shared");
        last = sig;
    }
    if (split != g_split)   // why split starts / stops (diagnostic, one line per change)
        std::fprintf(stderr, "SPLITSCREEN %s at frame %llu: state %04x movie %u boss %u camera mode %u tracked 0x%x\n",
                     split ? "split" : "shared", (unsigned long long)g_frames, rd(ram, kGameState) & 0xFFFFu,
                     rd(ram, kMovieCamera), rd(ram, kBossCamera), rd(ram, kCameras + kCamMode), mask);
    g_split = split;
    g_npass = 0;
    if (split && mask) {
        const int first = __builtin_ctz(mask);
        for (int k = 0; k < 4; ++k) if ((mask >> k & 1) && k != first) g_order[g_npass++] = k;
        g_order[g_npass++] = first;
        ++g_split_frames;
    } else if (one) {
        g_order[g_npass++] = __builtin_ctz(mask);   // one player left in play: their own camera
    }
    if (!g_probe_path.empty()) { g_probe_snap.assign(ram, ram + 0x800000); g_probe_sp = uint32_t(ctx->r29); }
    if (split && !g_npass) {
        ++g_split_frames;
        // All remaining panes are frozen. If their resident owner declined a
        // continue, install a surviving camera before publishing. SceneCapture
        // needs the drawn owner to be a member of the published mask.
        if (g_owner < 0 || !(g_panes & (1u << g_owner)))
            switch_to(ram, __builtin_ctz(g_panes));
    }
    if (!g_npass) {
        if (split) publish(ram); else publish_none(ram);
        // All humans down or waiting at an exit. Don't promote the remaining bots to camera targets.
        if (gdl_companion_camera && eligible(ram)) hide_players(ram, gdl_companion_camera);
        g_looping = !g_probe_path.empty(); g_in_pass = g_looping; g_ipass = 0; g_real_ra = uint32_t(ctx->r31);
        return;
    }
    g_real_ra = uint32_t(ctx->r31);
    g_looping = true; g_ipass = 0;
    start_pass(ram);
}
void probe_diff(const uint8_t* ram) {
    if (g_probe_hit.empty()) g_probe_hit.assign(0x800000 / 4, 0);
    const uint32_t lo = phys(g_probe_sp) - 0x8000u, hi = phys(g_probe_sp) + 0x100u;
    for (uint32_t o = 0; o < 0x800000; o += 4) {
        if (o >= lo && o < hi) continue;
        if (std::memcmp(ram + o, g_probe_snap.data() + o, 4)) g_probe_hit[o / 4] = 1;
    }
}
void probe_write() {
    if (g_probe_path.empty() || g_probe_hit.empty()) return;
    FILE* f = std::fopen(g_probe_path.c_str(), "w");
    if (!f) return;
    std::fprintf(f, "# words changed by CameraUpdateAll over %llu frames (%llu split); S = in swap set\n",
                 (unsigned long long)g_frames, (unsigned long long)g_split_frames);
    for (uint32_t i = 0; i < g_probe_hit.size();) {
        if (!g_probe_hit[i]) { ++i; continue; }
        uint32_t j = i; while (j < g_probe_hit.size() && g_probe_hit[j]) ++j;
        const uint32_t a = 0x80000000u + i * 4, b = 0x80000000u + j * 4;
        bool in = false;
        for (const Range& r : g_set) if (a >= r.addr && a < r.addr + r.bytes) in = true;
        std::fprintf(f, "%08X..%08X %4u %s\n", a, b, (b - a) / 4, in ? "S" : "-");
        i = j;
    }
    std::fclose(f);
}
void end_pass(uint8_t* ram, recomp_context* ctx) {
    if (!g_looping) { unhide(ram); return; }
    if (!g_in_pass) { ++g_repeats; return; }   // the `jr ra` ran twice (restarted after an interrupt): already ended
    g_in_pass = false;
    unhide(ram);
    if (g_npass && ++g_ipass < g_npass) { ctx->r31 = sext(kCamUpdateAll); return; }   // run CameraUpdateAll again
    g_looping = false;
    ctx->r31 = sext(g_real_ra);
    publish(ram);
    if (!g_probe_path.empty()) { probe_diff(ram); if (g_frames % 600 == 0) probe_write(); }
}
inline float rdf(const uint8_t* ram, uint32_t a) { float f; std::memcpy(&f, ram + phys(a), 4); return f; }
// MBFrustumCullSphere 0x800A47F0 (visible = not outside the near or a side plane) with a camera record (+4 rot[9],
// columns, camera-to-world; +0x28 pos) and the drawn view's projection widened by what a pane shows (g_reach_x / _y:
// a stacked half or the 3-player bottom pane shows twice the normal width, a side-by-side pane 1.41 times its height);
// the sphere is in world space.
bool sphere_in_view_of(const uint8_t* ram, const uint8_t* record, const float w[3], float r) {
    float rec[13];
    std::memcpy(rec, record, sizeof rec);
    const float* rot = rec + 1; const float* pos = rec + 10;
    const float d[3] = {w[0] - pos[0], w[1] - pos[1], w[2] - pos[2]};
    const float x = rot[0] * d[0] + rot[1] * d[1] + rot[2] * d[2];
    const float y = rot[3] * d[0] + rot[4] * d[1] + rot[5] * d[2];
    const float z = rot[6] * d[0] + rot[7] * d[1] + rot[8] * d[2];
    const uint32_t v = rd(ram, kCurView);
    if (v < 0x80000000u || phys(v) + 0x60 > 0x800000u) return false;
    float tan_h = rdf(ram, v + 0x24), tan_v = rdf(ram, v + 0x28), cos_h = rdf(ram, v + 0x34), cos_v = rdf(ram, v + 0x38);
    if (g_reach_x > 1.f) { tan_h *= g_reach_x; cos_h = 1.f / std::sqrt(1.f + tan_h * tan_h); }
    if (g_reach_y > 1.f) { tan_v *= g_reach_y; cos_v = 1.f / std::sqrt(1.f + tan_v * tan_v); }
    const float near_z = rdf(ram, v + 0x5C);
    if (!(z + r > near_z)) return false;
    const float eh = z * tan_h, ev = z * tan_v;
    if (r <= -((x + eh) * cos_h) || r <= -((eh - x) * cos_h)) return false;
    if (r <= -((y + ev) * cos_v) || r <= -((ev - y) * cos_v)) return false;
    return true;
}
// True when a pane shows the sphere although the drawn view does not (split frames, outside the camera passes: the
// camera's own visibility tests keep seeing its own view only): another player's camera, or the drawn player's own
// camera with the wider reach of their pane.
bool seen_by_other(const uint8_t* ram, uint32_t pos_addr, float r) {
    if (!g_activation || !live(ram) || g_looping || pos_addr < 0x80000000u || phys(pos_addr) + 12 > 0x800000u) return false;
    ++g_seen_tests;
    const float w[3] = {rdf(ram, pos_addr), rdf(ram, pos_addr + 4), rdf(ram, pos_addr + 8)};
    for (int k = 0; k < 4; ++k)
        if (k != g_owner && (g_play_mask >> k & 1u) && g_ctx[k].valid && g_ctx[k].data.size() >= kCamStride && sphere_in_view_of(ram, g_ctx[k].data.data(), w, r)) { ++g_seen_other; return true; }
    if ((g_reach_x > 1.f || g_reach_y > 1.f) && g_owner >= 0 && (g_play_mask >> g_owner & 1u) && sphere_in_view_of(ram, ram + phys(kCameras), w, r)) { ++g_seen_own_pane; return true; }
    return false;
}

// The other player (not the drawn one) whose camera target is nearer p than d (d becomes that distance); -1 if none.
int nearest_other(float px, float py, float pz, float& d) {
    int best = -1;
    for (int k = 0; k < 4; ++k) {
        if (k == g_owner || !(g_play_mask >> k & 1u) || !g_ctx[k].valid || g_ctx[k].data.size() < kCamStride) continue;
        float t[3]; std::memcpy(t, g_ctx[k].data.data() + 0xF8, sizeof t);
        const float dx = t[0] - px, dy = t[1] - py, dz = t[2] - pz;
        const float dk = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (dk < d) { d = dk; best = k; }
    }
    return best;
}

// Placed-spawn distance: the nearest player camera target counts (each player's camera frames that player).
void spawn_distance(const uint8_t* ram, recomp_context* ctx) {
    if (!g_activation || !live(ram) || g_looping) return;
    const uint32_t y = uint32_t(ctx->r18);
    if (y < 0x80000004u || phys(y) + 8 > 0x800000u) return;
    if (nearest_other(rdf(ram, y - 4), rdf(ram, y), rdf(ram, y + 4), GDL_FPR_S(ctx, 2)) >= 0) ++g_spawn_moved;
}

// Ambient sound post: plays while the nearest player's camera target is within 40.
void post_distance(const uint8_t* ram, recomp_context* ctx) {
    if (!live(ram) || g_looping) return;
    const uint32_t y = uint32_t(ctx->r18);
    if (y < 0x80000004u || phys(y) + 8 > 0x800000u) return;
    if (nearest_other(rdf(ram, y - 4), rdf(ram, y), rdf(ram, y + 4), GDL_FPR_S(ctx, 2)) >= 0) ++g_post_moved;
}

// World-emitter volume: the distance to the nearest player's camera target.
void emitter_distance(const uint8_t* ram, recomp_context* ctx) {
    if (!live(ram) || g_looping) return;
    const uint32_t y = uint32_t(ctx->r18);
    if (y < 0x80000004u || phys(y) + 8 > 0x800000u) return;
    if (nearest_other(rdf(ram, y - 4), rdf(ram, y), rdf(ram, y + 4), GDL_FPR_S(ctx, 0)) >= 0) ++g_sound_moved;
}

// Pan: when another player's camera target is nearer the sound than the drawn one's, pan it as that player's camera
// sees it (lateral offset over depth, scaled by the view's horizontal half-tangent: the screen x AudioPan uses).
// A first-person player hears it from their eye: the overhead camera can face the other way.
void pan_result(const uint8_t* ram, recomp_context* ctx) {
    const uint32_t a = g_pan_pos;
    g_pan_pos = 0;
    const bool split = live(ram);
    if ((!split && !g_eyes) || g_looping || a < 0x80000000u || phys(a) + 12 > 0x800000u) return;
    const float px = rdf(ram, a), py = rdf(ram, a + 4), pz = rdf(ram, a + 8);
    if (!std::isfinite(px) || !std::isfinite(py) || !std::isfinite(pz)) return;
    int k = -1;
    if (split) {
        const float tx = rdf(ram, kCameras + 0xF8) - px, ty = rdf(ram, kCameras + 0xFC) - py, tz = rdf(ram, kCameras + 0x100) - pz;
        float d = std::sqrt(tx * tx + ty * ty + tz * tz);
        if (!std::isfinite(d)) d = 1e30f;
        k = nearest_other(px, py, pz, d);
    }
    const int listener = k >= 0 ? k : split ? g_owner : (g_eyes & (g_eyes - 1)) ? -1 : __builtin_ctz(g_eyes);
    if (listener >= 0 && (g_eyes >> listener & 1u) && (rd(ram, kGameState) & 0xFFFFu) == 0x400Fu) {
        const uint32_t p = kPlayers + uint32_t(listener) * kPlayerStride;
        ctx->r2 = uint64_t(gdl::fp::pan(px - rdf(ram, p + kPlayerPos), pz - rdf(ram, p + kPlayerPos + 8), g_eye_yaw[listener]));
        ++g_sound_moved;
        return;
    }
    if (k < 0) return;
    const uint8_t* rec = g_ctx[k].data.data();
    float c[3], yaw; std::memcpy(c, rec + 0x28, sizeof c); std::memcpy(&yaw, rec + 0x80, 4);
    const float dx = px - c[0], dz = pz - c[2];
    if (!std::isfinite(yaw)) return;
    // The result is guest state on every PC of a party: no C library sine, which may round differently on another PC.
    const auto [sine, cosine] = gdl::fp::heading_vector(std::remainder(yaw, 6.2831853f));
    const float right = dz * sine - dx * cosine, front = -dx * sine - dz * cosine;
    float tan_h = 1.f;
    const uint32_t view = rd(ram, kCurView);
    if (view >= 0x80000000u && phys(view) + 0x28 <= 0x800000u) {
        const float t = rdf(ram, view + 0x24);
        if (std::isfinite(t) && t > 0.05f && t < 20.f) tan_h = t;
    }
    // 2/3: the flat (pitch-free) depth is shorter than the view depth; checked against the guest's own pan for the
    // drawn camera (same sign, ~1.5x its swing without it).
    const float s = 0.67f * right / (std::max(front, 1.f) * tan_h);
    if (!std::isfinite(s)) return;
    ctx->r2 = uint64_t(std::clamp(int(std::lround(127.5f * (1.f + s))), 0, 255));
    ++g_sound_moved;
}

// A first-person player in play can see this creature or item, or it stands close to them.
bool eye_sees(const uint8_t* ram, uint32_t thing) {
    if (!g_eyes || thing < 0x80000000u || phys(thing) + 0x100u > 0x800000u || (rd(ram, kGameState) & 0xFFFFu) != 0x400Fu) return false;
    const uint32_t at = thing + kThingPos;
    for (uint32_t k = 0; k < 4; ++k) {
        const uint32_t p = kPlayers + k * kPlayerStride;
        if (!(g_eyes >> k & 1u) || rd(ram, p + kPlayerState) != 1u) continue;
        const float dx = rdf(ram, at) - rdf(ram, p + kPlayerPos), dz = rdf(ram, at + 8) - rdf(ram, p + kPlayerPos + 8);
        if (!(std::fabs(rdf(ram, at + 4) - rdf(ram, p + kPlayerPos + 4)) <= kEyeStorey)) continue;
        const float d = std::sqrt(dx * dx + dz * dz);
        if (d <= kCompanionReach) return true;
        const auto [s, c] = gdl::fp::heading_vector(g_eye_yaw[k]);
        if (d <= kEyeReach && -dx * s - dz * c >= .5f * d) return true;   // 60 degrees to a side
    }
    return false;
}

// An AI hero in play stands close to this creature or item, on its floor.
bool companion_near(const uint8_t* ram, uint32_t thing) {
    ++g_sight_tests;
    if (thing < 0x80000000u || phys(thing) + 0x100u > 0x800000u || (rd(ram, kGameState) & 0xFFFFu) != 0x400Fu) return false;
    const uint32_t at = thing + kThingPos;
    for (uint32_t k = 0; k < 4; ++k) {
        const uint32_t p = kPlayers + k * kPlayerStride;
        if (!(gdl_companion_sight >> k & 1u) || rd(ram, p + kPlayerState) != 1u) continue;
        const float dx = rdf(ram, at) - rdf(ram, p + kPlayerPos), dz = rdf(ram, at + 8) - rdf(ram, p + kPlayerPos + 8);
        if (std::fabs(rdf(ram, at + 4) - rdf(ram, p + kPlayerPos + 4)) <= kCompanionStorey &&
            dx * dx + dz * dz <= kCompanionReach * kCompanionReach) return true;
    }
    return false;
}
bool in_sight(const uint8_t* ram, uint32_t thing) { return companion_near(ram, thing) || eye_sees(ram, thing); }
void companion_sight(const uint8_t* ram, recomp_context* ctx, uint32_t pc, uint32_t raw) {
    const bool seen = uint32_t(ctx->r2) != 0;
    switch (pc) {
    case kFoeNear:
        if (raw != kFoeNearWord) break;
        g_companion_only = !seen && in_sight(ram, uint32_t(ctx->r18));
        if (g_companion_only) { ctx->r2 = 1; ++g_sight_foes; }
        break;
    // The wider sphere contains the first one: only a creature no camera sees at all needs the companion's answer again.
    case kFoeFar: if (raw == kFoeFarWord && !seen && g_companion_only) ctx->r2 = 1; break;
    case kFoeCount: if (raw == kFoeCountWord && g_companion_only) ctx->r3 = 0; break;   // the count stays what is on screen
    case kItemFlag: {
        const uint32_t item = uint32_t(ctx->r20);
        if (raw != kItemFlagWord || seen || item < 0x80000000u || phys(item) + 0x100u > 0x800000u) break;
        const uint32_t def = rd(ram, item);
        if (def < 0x80000000u || phys(def) + 4u > 0x800000u || rd(ram, def) != kGeneratorClass) break;
        if (in_sight(ram, item)) { ctx->r2 = 1; ++g_sight_gens; }
        break;
    }
    case kGenRun: if (raw == kGenRunWord && !seen && in_sight(ram, uint32_t(ctx->r20))) ctx->r2 = 1; break;
    default: break;
    }
}

void set_player_yaw(uint8_t* ram, uint32_t rec) {
    // not live (a boss camera took over, a shared stretch): that camera owns the yaw now, so a swap left from the frame
    // before is dropped, never written back over it later
    if (!live(ram)) { g_yaw_over = false; return; }
    const int k = player_of(rec);
    if (k < 0) return;
    // A bot has no pane. Never let it inherit the preceding human's swapped yaw.
    if (k == g_owner || !g_ctx[k].valid || !(g_play_mask >> k & 1u) || (gdl_companion_camera >> k & 1u)) {
        restore_yaw(ram);
        return;
    }
    if (!g_yaw_over) { g_yaw_resident = rd(ram, kCamYaw); g_yaw_over = true; }
    uint32_t y; std::memcpy(&y, g_ctx[k].data.data() + g_yaw_off, 4);
    wr(ram, kCamYaw, y);
}

void parse_set(const char* s) {
    g_set.clear(); g_bytes = 0;
    std::string t(s);
    size_t p = 0;
    while (p < t.size()) {
        size_t e = t.find(',', p); if (e == std::string::npos) e = t.size();
        const std::string item = t.substr(p, e - p); p = e + 1;
        const size_t c = item.find(':'); if (c == std::string::npos) continue;
        Range r{uint32_t(std::strtoul(item.c_str(), nullptr, 0)), uint32_t(std::strtoul(item.c_str() + c + 1, nullptr, 0))};
        if (!r.bytes || (r.addr & 3) || (r.bytes & 3)) continue;
        if (uint64_t(phys(r.addr)) + r.bytes > 0x800000u) continue;   // the swap runs on guest RAM: stay inside it
        g_set.push_back(r); g_bytes += r.bytes;
    }
    // record 0 must lead the context (publish / yaw read it at fixed offsets)
    g_yaw_off = 0;
    if (g_set.empty() || g_set[0].addr != kCameras || g_set[0].bytes < kCamStride) {
        std::fprintf(stderr, "SPLITSCREEN: swap set must start with 0x%08X:>=0x140; using the default\n", kCameras);
        if (s != kDefaultSwap) parse_set(kDefaultSwap);
        return;
    }
    g_yaw_off = kCamYaw - kCameras;
}

struct Init {
    Init() {
        const char* sw = std::getenv("GDL_SPLITSCREEN_SWAP");
        parse_set(sw && *sw ? sw : kDefaultSwap);
        if (const char* pr = std::getenv("GDL_SPLITSCREEN_PROBE")) g_probe_path = pr;
        if (const char* ac = std::getenv("GDL_SPLITSCREEN_ACTIVATION")) g_activation = *ac != '0';
        if (const char* cs = std::getenv("GDL_COMPANION_OFFSCREEN")) g_sight_on = *cs != '0';
        const char* on = std::getenv("GDL_SPLITSCREEN");
        if (!on || !*on || *on == '0') return;
        gdl_splitscreen = 1;
        std::fprintf(stderr, "SPLITSCREEN on: %zu ranges, %zu bytes per player context\n", g_set.size(), g_bytes);
    }
    ~Init() {
        if (g_sight_tests)
            std::fprintf(stderr, "COMPANION SIGHT: %llu tests, in view only near a companion or to a first-person player: creatures %llu, generators %llu\n",
                         (unsigned long long)g_sight_tests, (unsigned long long)g_sight_foes, (unsigned long long)g_sight_gens);
        if (!g_frames) return;
        probe_write();
        std::fprintf(stderr, "SPLITSCREEN: frames %llu split %llu passes %llu; view tests %llu seen only by another player %llu; spawn distances from another camera %llu; sounds from another camera %llu; repeated hook entries %llu, abandoned passes %llu; edge limits switched off %llu; seen only by the drawn player's wider pane %llu (reach %.2f x %.2f); sound posts from another camera %llu\n",
                     (unsigned long long)g_frames, (unsigned long long)g_split_frames, (unsigned long long)g_passes,
                     (unsigned long long)g_seen_tests, (unsigned long long)g_seen_other, (unsigned long long)g_spawn_moved,
                     (unsigned long long)g_sound_moved, (unsigned long long)g_repeats, (unsigned long long)g_abandoned, (unsigned long long)g_edge_off, (unsigned long long)g_seen_own_pane, double(g_reach_x), double(g_reach_y), (unsigned long long)g_post_moved);
    }
} g_init;

} // namespace

void set_ai_players(uint32_t mask) { g_ai_players.store(mask & 0xFu, std::memory_order_relaxed); }
void latch_ai_players() {
    // InputDecodeMoves runs on the game thread. The UI can hand a bot to a human
    // mid-pass, but the return hook must still run to restore the tracking list.
    if (!g_nhid) gdl_companion_camera = g_party.load() ? 0 : uint8_t(g_ai_players.load(std::memory_order_relaxed));
    // Never in a party: whatever this PC's menus say, peers must run the same game.
    gdl_companion_sight = g_sight_on && !g_party.load() ? gdl_companion_camera : uint8_t(0);
    // First person: this PC's displayed views, or in a party the headings that came with this tick's inputs.
    const bool party = g_party.load();
    g_eyes = (party ? gdl::fp::party_aim.mask : gdl::fp::active.load(std::memory_order_acquire) & gdl::fp::requested.load()) & 0xFu;
    for (int k = 0; k < 4; ++k) if (g_eyes >> k & 1u) g_eye_yaw[k] = party ? gdl::fp::party_aim.yaw[k] : gdl::fp::views[k].yaw.load();
    gdl_companion_sight |= uint8_t(g_eyes << 4);
}
void set_enabled(bool on) {
    if (g_party.load()) return;   // a party's hooks follow the party (party_begin / party_end), never a menu
    gdl::scene_render::split::g_split_wanted.store(on);
    if (!on) { g_on_request.store(false); if (__atomic_load_n(&gdl_splitscreen, __ATOMIC_SEQ_CST)) g_off_request.store(true); return; }
    g_off_request.store(false);
    g_on_request.store(true);   // an off the game thread already took switches back on (apply_off)
    if (__atomic_load_n(&gdl_splitscreen, __ATOMIC_SEQ_CST)) return;
    g_on_request.store(false);
    // the game thread resets its own state at its next camera update (begin_frame), never this thread
    g_restart.store(true);
    __atomic_store_n(&gdl_splitscreen, uint8_t(1), __ATOMIC_RELEASE);
    std::fprintf(stderr, "SPLITSCREEN on (menu)\n");
}
void board_reset(uint8_t* ram, size_t size) {
    gdl_companion_camera = 0; gdl_companion_sight = 0; g_companion_only = false; g_eyes = 0;
    g_yaw_over = false; g_nhid = 0; g_in_pass = false; g_looping = false; g_npass = 0; g_ipass = 0; g_split = false;
    for (Ctx& c : g_ctx) c.valid = false;
    g_owner = -1; g_reseed = true; g_frame_seen = 0; g_entry_ra = 0; g_panes = 0; g_play_mask = 0;
    // no header from the session before; written only if split wrote one (a standard game's RAM stays untouched)
    if (ram && size >= 0x800000 && rd(ram, kOut) == kOutMagic) wr(ram, kOut, 0);
    if (g_off_request.exchange(false)) {
        if (g_on_request.exchange(false)) g_restart.store(true);
        else __atomic_store_n(&gdl_splitscreen, uint8_t(0), __ATOMIC_SEQ_CST);
    }
}
namespace {
// Every host-side field the hooks read or write, in one fixed order (party_save / party_load).
template <class F> void each_field(F&& f) {
    f(&g_owner, sizeof g_owner); f(&g_reseed, sizeof g_reseed); f(&g_split, sizeof g_split);
    f(&g_frame_seen, sizeof g_frame_seen); f(&g_looping, sizeof g_looping); f(&g_real_ra, sizeof g_real_ra);
    f(g_order, sizeof g_order); f(&g_npass, sizeof g_npass); f(&g_ipass, sizeof g_ipass);
    f(g_hid, sizeof g_hid); f(&g_nhid, sizeof g_nhid); f(&g_count_saved, sizeof g_count_saved);
    f(&g_yaw_over, sizeof g_yaw_over); f(&g_yaw_resident, sizeof g_yaw_resident);
    f(&g_frames, sizeof g_frames); f(&g_split_frames, sizeof g_split_frames);
    f(&g_in_pass, sizeof g_in_pass); f(&g_entry_ra, sizeof g_entry_ra); f(&g_entry_frame, sizeof g_entry_frame);
    f(&g_panes, sizeof g_panes); f(&g_play_mask, sizeof g_play_mask);
    f(&g_sphere_pos, sizeof g_sphere_pos); f(&g_sphere_radius, sizeof g_sphere_radius);
    f(&g_onscreen_item, sizeof g_onscreen_item); f(&g_pan_pos, sizeof g_pan_pos);
    f(&g_reach_x, sizeof g_reach_x); f(&g_reach_y, sizeof g_reach_y);
}
constexpr uint32_t kPartyMagic = 0x50544C53u;   // "SLTP"
void reset_state() {
    g_reseed = true; g_split = false; g_looping = false; g_in_pass = false; g_npass = 0; g_ipass = 0; g_nhid = 0;
    g_yaw_over = false; for (Ctx& c : g_ctx) c.valid = false; g_owner = -1; g_frame_seen = 0;
    g_panes = 0; g_play_mask = 0; g_frames = 0; g_split_frames = 0; g_entry_ra = 0; g_entry_frame = 0; g_real_ra = 0;
    g_sphere_pos = g_sphere_radius = g_onscreen_item = g_pan_pos = 0; g_reach_x = g_reach_y = 1.f; g_count_saved = 0;
    for (int& o : g_order) o = 0;
    for (Hidden& h : g_hid) h = Hidden{0, 0};
}
} // namespace

void party_begin(uint8_t* ram) {
    if (gdl_companion_camera) unhide(ram);
    gdl_companion_camera = 0;
    gdl_companion_sight = 0; g_companion_only = false; g_eyes = 0;
    g_off_request.store(false); g_on_request.store(false);
    if (!g_party.exchange(true) && !__atomic_load_n(&gdl_splitscreen, __ATOMIC_SEQ_CST)) { g_restart.store(false); reset_state(); }
    else if (g_restart.exchange(false)) reset_state();   // a menu switch-on the game thread never applied
    gdl::scene_render::split::g_split_wanted.store(true);
    __atomic_store_n(&gdl_splitscreen, uint8_t(1), __ATOMIC_SEQ_CST);
}
std::vector<uint8_t> party_save() {
    std::vector<uint8_t> out;
    const auto put = [&](const void* p, size_t n) { const auto* b = static_cast<const uint8_t*>(p); out.insert(out.end(), b, b + n); };
    const uint32_t magic = kPartyMagic, bytes = uint32_t(g_bytes);
    put(&magic, 4); put(&bytes, 4);
    each_field(put);
    for (const Ctx& c : g_ctx) {
        const uint8_t v = c.valid && c.data.size() == g_bytes;
        put(&v, 1);
        if (v) put(c.data.data(), g_bytes);
    }
    return out;
}
bool party_load(const uint8_t* data, size_t size) {
    size_t at = 0;
    const auto get = [&](void* p, size_t n) { if (at + n > size) { at = size + 1; return; } std::memcpy(p, data + at, n); at += n; };
    uint32_t magic = 0, bytes = 0;
    get(&magic, 4); get(&bytes, 4);
    if (magic != kPartyMagic || bytes != g_bytes) return false;
    each_field(get);
    for (Ctx& c : g_ctx) {
        uint8_t v = 0; get(&v, 1);
        c.valid = v != 0;
        if (c.valid) { c.data.resize(g_bytes); get(c.data.data(), g_bytes); }
    }
    // The checkpoint comes from another PC: every loaded value the hooks index with must be in range
    // (g_ctx[g_owner], g_order[g_ipass], g_hid[0..g_nhid) and the guest words unhide() writes back).
    bool sane = at == size && g_owner >= -1 && g_owner < 4 && g_nhid >= 0 && g_nhid <= int(kTrkMax) &&
                g_npass >= 0 && g_npass <= 4 && g_ipass >= 0 && g_ipass <= g_npass &&
                (!g_looping || (g_npass > 0 && g_ipass < g_npass)) &&
                (!g_in_pass || g_owner >= 0);
    for (int o : g_order) if (o < 0 || o > 3) sane = false;
    for (int i = 0; sane && i < g_nhid; ++i)
        if (g_hid[i].slot < kTracked || g_hid[i].slot >= kTracked + kTrkMax * kTrkStride || (g_hid[i].slot - kTracked) % kTrkStride) sane = false;
    if (!sane) { reset_state(); return false; }
    gdl_companion_camera = 0; gdl_companion_sight = 0; g_companion_only = false; g_eyes = 0;
    g_off_request.store(false); g_on_request.store(false); g_restart.store(false);
    g_party.store(true);
    gdl::scene_render::split::g_split_wanted.store(true);
    __atomic_store_n(&gdl_splitscreen, uint8_t(1), __ATOMIC_SEQ_CST);
    return true;
}
void party_end() {
    if (!g_party.exchange(false)) return;
    set_enabled(false);
}
bool party() { return g_party.load(); }

bool enabled() { return __atomic_load_n(&gdl_splitscreen, __ATOMIC_ACQUIRE) != 0 && !g_off_request.load(); }

void eye(uint8_t* ram, size_t size, recomp_context* ctx, uint32_t pc, uint32_t raw) {
    if (size < 0x800000) return;
    pc &= ~0x20000000u;
    companion_sight(ram, ctx, pc, raw);
    switch (pc) {
    case kPanEntry: if (raw == kPanEntryWord) g_pan_pos = 0; break;
    case kPanPos: if (raw == kPanPosWord) g_pan_pos = uint32_t(ctx->r7); break;
    case kPanRet: if (raw == kRetWord) pan_result(ram, ctx); break;
    default: break;
    }
}

void pre(uint8_t* ram, size_t size, recomp_context* ctx, uint32_t pc, uint32_t raw) {
    if (size < 0x800000) return;
    if (gdl_companion_sight) companion_sight(ram, ctx, pc & ~0x20000000u, raw);
    switch (pc & ~0x20000000u) {
    case kCamUpdateAll:
        if (raw != kEntryWord) break;
        // The entry instruction can run twice (it restarts after an interrupt taken on it), and so does this hook:
        // a second entry of the pass that is already running, with the same return address, is that repeat.
        if (g_in_pass && uint32_t(ctx->r31) == g_entry_ra && rd(ram, kFrameCount) == g_entry_frame) { ++g_repeats; break; }
        if (g_in_pass) {   // a pass that never returned through end_pass: start the frame over
            std::fprintf(stderr, "SPLITSCREEN frame %llu: camera pass %d of %d abandoned (ra %08x, was %08x); starting over\n",
                         (unsigned long long)g_frames, g_ipass, g_npass, uint32_t(ctx->r31), g_entry_ra);
            ++g_abandoned;
            unhide(ram);
            g_in_pass = false; g_looping = false; g_ipass = 0;
        }
        g_entry_ra = uint32_t(ctx->r31); g_entry_frame = rd(ram, kFrameCount);
        if (g_looping && g_ipass) start_pass(ram); else begin_frame(ram, ctx);
        break;
    case kCamUpdateRet: if (raw == kRetWord) end_pass(ram, ctx); break;
    case kPlayerAction: if (raw == kActionWord) set_player_yaw(ram, uint32_t(ctx->r4)); break;
    case kTrackAdded: // s1 holds the node word address, s0 the added flag
        if (raw == kAddedWord && gdl_companion_camera && ignored_by_camera(ram, uint32_t(ctx->r17) - kPlayerNode))
            ctx->r16 = 0;
        break;
    case kTrackRemoved: // a0 still holds the node word address, a3 the removed flag
        if (raw == kRemovedWord && gdl_companion_camera && ignored_by_camera(ram, uint32_t(ctx->r4) - kPlayerNode))
            ctx->r7 = 0;
        break;
    case kCamInitAll: if (raw == kInitWord) g_reseed = true; break;
    case kSphereInView: if (raw == kSphereWord) { g_sphere_pos = uint32_t(ctx->r4); g_sphere_radius = uint32_t(ctx->r5); } break;
    case kSphereRet:   // v0 = the drawn view's answer (sltiu just before)
        if (raw == kRetWord && uint32_t(ctx->r2) == 0) {
            float r; std::memcpy(&r, &g_sphere_radius, 4);
            if (seen_by_other(ram, g_sphere_pos, r)) ctx->r2 = 1;
        }
        break;
    case kSpawnDistCmp: if (raw == kSpawnDistWord) spawn_distance(ram, ctx); break;
    case kEmitDist: if (raw == kEmitDistWord) emitter_distance(ram, ctx); break;
    case kPostDist: if (raw == kPostDistWord) post_distance(ram, ctx); break;
    case kPanEntry: if (raw == kPanEntryWord) g_pan_pos = 0; break;
    case kPanPos: if (raw == kPanPosWord) g_pan_pos = uint32_t(ctx->r7); break;
    case kPanRet: if (raw == kRetWord) pan_result(ram, ctx); break;
    case kEdgeFlagsUse: {   // s3 = zero-based player index saved at 0x8005D800
        if (raw != kEdgeFlagsUseWord || !eligible(ram)) break;
        const uint32_t k = uint32_t(ctx->r19);
        if (k >= 4) break;
        bool free = live(ram);
        if (!free && gdl_companion_camera) {
            unhide(ram);
            const uint32_t tracked = tracked_players(ram);
            const uint32_t humans = tracked & ~uint32_t(gdl_companion_camera);
            free = (gdl_companion_camera & (1u << k)) ||
                   ((tracked & gdl_companion_camera) && humans == (1u << k));
            // Several humans share a screen. The stock limit, including its
            // predictive camera, must see the same group as CameraUpdateAll.
            if (!free && (tracked & gdl_companion_camera)) hide_players(ram, gdl_companion_camera);
        }
        if (free) { ctx->r2 = sext(uint32_t(ctx->r2) | 0x20u); ++g_edge_off; }
        break;
    }
    case kEdgeRet: if (raw == kRetWord && gdl_companion_camera) unhide(ram); break;
    case kTargetState:
        if (raw == kTargetWord && ignored_by_camera(ram, uint32_t(ctx->r4))) ctx->r2 = 0;
        break;
    case kFollowState:
        if (raw == kFollowWord && ignored_by_camera(ram, uint32_t(ctx->r16) - 0x44u)) ctx->r2 = 0;
        break;
    case kProbeState:
        if (raw == kProbeWord && ignored_by_camera(ram, uint32_t(ctx->r18) - 0x44u)) ctx->r3 = 0;
        break;
    case kOnScreen: if (raw == kOnScreenWord) g_onscreen_item = uint32_t(ctx->r4); break;
    case kOnScreenOut:   // also reached from the drawn-node answer (the arcade drew the drawn view only)
        if (raw == kOnScreenOutWord && uint32_t(ctx->r2) == 0 && g_onscreen_item >= 0x80000000u && phys(g_onscreen_item) + 0xC0 <= 0x800000u)
            if (seen_by_other(ram, g_onscreen_item + 0x3C, rdf(ram, g_onscreen_item + 0xBC))) ctx->r2 = 1;
        break;
    default: break;
    }
}

void post(uint8_t* ram, size_t size, recomp_context* ctx, uint32_t pc, uint32_t raw) {
    if (size < 0x800000) return;
    (void)ram; (void)ctx; (void)pc; (void)raw;   // nothing: the hook runs before the translated instruction, see kEdgeFlagsUse
}

} // namespace gdl::splitscreen
