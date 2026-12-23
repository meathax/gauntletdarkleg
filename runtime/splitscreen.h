// SPDX-License-Identifier: BSD-3-Clause
// Split-screen co-op (experimental, branch `splitscreen`): every player gets the game's own gameplay camera.
//
//  * Off (default): the arcade camera frames all local humans together. AI companions are excluded from
//    follow, zoom and edge tests. Bots and a lone human with bots can leave each other's screen.
//    Without companions or split screen the camera hooks stay off.
//  * On, in level play (game state 0x400F, no movie / boss camera, camera 0 in gameplay mode 3) with two or more
//    players on the camera's tracked list:
//      - CameraUpdateAll (0x80060DC8) runs once per tracked player. Before each pass that player's camera context
//        (the six camera records, look-at history, zoom / offset / edge / clamp state: kDefaultSwap) is swapped in and
//        the other players' tracked entries are hidden, so the game's own follow, zoom, wall-avoidance and turning
//        logic frames that player alone. The lowest-numbered player runs last, so camera 0 and the engine view keep
//        that player's camera for the rest of the frame (arcade draw, activation, culling).
//      - PlayerActionUpdate (0x80033D14): the stick heading is relative to the moving player's own camera yaw
//        (camera 0 yaw 0x8022C310 is swapped for the call and restored at the next CameraUpdateAll).
//      - PlayerScreenEdgeLimit: the screen-edge leash is off (game flag 0x20 forced in v0 at 0x8005D834, after its load),
//        so every player walks the whole level on their own.
//      - Activation: MBSphereInView (0x800A48F0) and EnemyIsOnScreen (0x8003D6D4, also its drawn-node answer) report
//        "on screen" when any player's camera sees the sphere (outside the camera passes), so creatures, generators
//        and items near every player wake as they would for the drawn view.
//        Placed spawns (also within 50 of the drawn camera's target, 0x8003F890) take the nearest player camera.
//      - Sound: world-emitter volume (0x80040370) and AudioPan (0x80045AC4) use the nearest player's camera; the host
//        sound engine (sound_engine.cpp) hears each positional voice from the nearest published camera target.
//      - Each player's camera record is published at 0x8000E040 + 0x140 * player (header 0x8000E000: magic "SPL1",
//        owner, player mask) for the renderer; the region is zero in the game image and never used by it.
//    Outside level play (level end, movies, boss camera, scripted camera modes) the single shared camera runs as in
//    the arcade (owner's context stays resident) and the header's player mask is 0 (no panes); the other players'
//    cameras re-seed from the shared one when split resumes. A player who joins or respawns starts from the
//    camera resident before their pass and follows them from there.
//  * CameraInitAll (level start) re-seeds every player's camera from the shared one.
//  * Companion sight: while an AI hero is in play (split screen or not), a creature or generator within 16 units of it on
//    the same floor counts as in view, so the fight around a companion off the humans' screen is a real one: creatures
//    strike and are not given up for new ones, generators run and can be hurt. Only the creature view test of
//    EnemyFrameUpdate and the two generator tests of EnemyUpdateAll; drawing, placed creatures, pickups, transporters,
//    aim assist and the count of creatures on screen keep the cameras' answer. No AI hero: no hook, nothing changes.
//    Local play only: off in a party, which has no AI heroes.
//    GDL_COMPANION_OFFSCREEN=0 turns it off for local play (comparison runs).
//  * First person (first_person.h): the overhead camera sees about 28 units ahead of a hero but only 8 to 11 behind, and an
//    eye can look that way too. The same three tests count what a first-person player can see: anything within 16 units,
//    and up to 28 units ahead of the eye. AudioPan turns with the eye. Online the eyes come with the party's inputs.
// Diagnostics: GDL_SPLITSCREEN_SWAP="addr:bytes,..." replaces the swap set; GDL_SPLITSCREEN_PROBE=FILE writes every
// guest word CameraUpdateAll changes (stack excluded), marked in / out of the swap set.
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

struct recomp_context;

namespace gdl::splitscreen {
// Before the instruction at pc runs (hooked blocks only, see gdl_block_hooked in recomp.h).
void pre(uint8_t* ram, size_t size, recomp_context* ctx, uint32_t pc, uint32_t raw);
// The same call for one first-person player without split screen or companions: only sight and sound follow the eye.
void eye(uint8_t* ram, size_t size, recomp_context* ctx, uint32_t pc, uint32_t raw);
// After it ran.
void post(uint8_t* ram, size_t size, recomp_context* ctx, uint32_t pc, uint32_t raw);
// Run-time switch (main menu "Continue (Splitscreen)"; not saved). On takes effect at once (every camera re-seeds);
// off is applied by the game thread at the next CameraUpdateAll (the shared camera stays, the header says no split),
// then the hooks stop. GDL_SPLITSCREEN=1 switches it on from the start (tests).
void set_enabled(bool on);
// Local AI seats, including heroes still leaving. The UI publishes ownership and the simulation
// samples it at input decode. Online all peers run identical per-seat cameras.
void set_ai_players(uint32_t mask);
void latch_ai_players();
bool enabled();
// The board restarts (Exit to Menu, the game's own reboot): forget the session, write nothing into the new boot.
void board_reset(uint8_t* ram, size_t size);

// Online party (docs/multiplayer.md "Every player has their own camera"): the hooks run on every PC of the party, so
// their effect on the game (each player's camera, leash off, activation, spawns, sound) is the same everywhere and
// each PC draws only the panes of its own seats. Nothing a PC chooses for itself reaches the hooks then: the
// activation reach is the widest any pane layout shows (2 x 1.41), and set_enabled() is ignored.
// Simulation thread, at the party checkpoint (main.cpp capture_party / restore_party):
//   party_begin()  restore any local companion filter before the host saves, then turn on per-seat cameras
//   party_save()   every host-side field of the hooks (camera contexts, pass state, counters), appended to the checkpoint
//   party_load()   the same fields on every PC (the host loads its own); false: malformed
//   party_end()    the party is over: off at the next camera update, as set_enabled(false)
void party_begin(uint8_t* ram);
std::vector<uint8_t> party_save();
bool party_load(const uint8_t* data, size_t size);
void party_end();
bool party();
}
