#pragma once
// Ray-traced volumetric fog (froxel grid) and contact shadows / contact occlusion for the native scene renderer.
// docs/raytracing.md, "Volumetric fog and contact shadows"; shaders: rt_volume.hlsl (DXIL in rt_volume_dxil.h, tools/gpu/rt/build_rt_volume.py).
//
// Header-only, used by runtime/scene_render/scene_renderer.cpp only. It is independent of RtLighting (no member of it
// is touched); with ray tracing on the renderer calls execute() right after RtLighting::execute() with the
// acceleration structure of that frame, with ray tracing off it calls execute_screen_space() for the contact term
// (depth buffer only). Nothing here reads or writes guest memory.

#include <d3d12.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>

#include "rt_lighting.h"
#include "rt_volume_dxil.h"
#include "rt_fog_dxil.h"      // living fog (rt_fog.hlsl)
#include "rt_fog_noise.h"

namespace gdl::rt {

// Per-realm look of the volume (docs/raytracing.md, "Volumetric fog and contact shadows"): authored fog stays the base, this only tunes how much
// light the air scatters. Realm ids as in the game's table (docs/game_state_map.md section 8); -1 = hub / menus.
struct VolumeLook {
    float density = 1.0f;        // extinction scale (dust amount)
    float gain = 1.0f;           // scattered light gain
    float anisotropy = 0.45f;    // Henyey-Greenstein g: forward scattering towards a light seen through the haze
    float tint[3] = {1, 1, 1};   // colour of the scattered light, multiplied with the light's own colour
    float air_tau = 0.10f;       // clear-air optical depth over the whole range
    float bank = 0.0f;           // ground bank strength (0 = none)
    float bank_height = 1.2f;    // ... its scale height in scene radii
    float key = 1.0f;            // key light shafts
};
inline VolumeLook volume_look(int realm) {
    VolumeLook l;
    switch (realm) {
    case 1:  l.density = 1.00f; l.gain = 1.00f; l.anisotropy = 0.50f; l.tint[0] = 1.00f; l.tint[1] = 0.93f; l.tint[2] = 0.82f; l.air_tau = 0.10f; break;                      // castle: torchlit dust
    case 2:  l.density = 1.00f; l.gain = 0.60f; l.anisotropy = 0.40f; l.tint[0] = 1.00f; l.tint[1] = 0.80f; l.tint[2] = 0.62f; l.air_tau = 0.12f; l.bank = 0.35f; break;     // mountain: haze lit by lava
    case 3:  l.density = 0.80f; l.gain = 1.10f; l.anisotropy = 0.60f; l.tint[0] = 1.00f; l.tint[1] = 0.92f; l.tint[2] = 0.74f; l.air_tau = 0.12f; l.key = 1.3f; break;       // desert: sun shafts in dust
    case 4:  l.density = 1.00f; l.gain = 0.75f; l.anisotropy = 0.60f; l.tint[0] = 0.90f; l.tint[1] = 1.00f; l.tint[2] = 0.82f; l.air_tau = 0.10f; l.bank = 0.55f; l.key = 1.2f; break;   // forest: ground mist, canopy shafts
    case 5:  l.density = 1.00f; l.gain = 1.00f; l.anisotropy = 0.50f; l.tint[0] = 1.00f; l.tint[1] = 0.90f; l.tint[2] = 0.78f; l.air_tau = 0.12f; break;                      // temple
    case 6:  l.density = 1.00f; l.gain = 0.80f; l.anisotropy = 0.35f; l.tint[0] = 1.00f; l.tint[1] = 0.62f; l.tint[2] = 0.45f; l.air_tau = 0.14f; l.bank = 0.30f; break;     // hell: ember haze, kept thin
    case 7:  l.density = 0.80f; l.gain = 0.95f; l.anisotropy = 0.50f; l.tint[0] = 1.00f; l.tint[1] = 0.95f; l.tint[2] = 0.85f; l.air_tau = 0.08f; l.key = 1.1f; break;       // town
    case 8:  l.density = 1.00f; l.gain = 1.00f; l.anisotropy = 0.45f; l.tint[0] = 1.00f; l.tint[1] = 0.90f; l.tint[2] = 0.80f; l.air_tau = 0.12f; break;                      // battleground: smoke and dust
    case 9:  l.density = 0.90f; l.gain = 1.05f; l.anisotropy = 0.55f; l.tint[0] = 0.80f; l.tint[1] = 0.92f; l.tint[2] = 1.00f; l.air_tau = 0.10f; l.bank = 0.45f; l.key = 1.2f; break; // ice: cold mist
    case 10: l.density = 1.00f; l.gain = 1.10f; l.anisotropy = 0.55f; l.tint[0] = 0.92f; l.tint[1] = 0.88f; l.tint[2] = 1.00f; l.air_tau = 0.12f; l.bank = 0.50f; break;     // dream
    case 11: l.density = 0.55f; l.gain = 1.00f; l.anisotropy = 0.65f; l.tint[0] = 1.00f; l.tint[1] = 0.97f; l.tint[2] = 0.90f; l.air_tau = 0.08f; l.key = 1.6f; break;       // sky: clean air, strong sun shafts
    case 12: l.density = 0.80f; l.gain = 0.95f; l.anisotropy = 0.50f; l.air_tau = 0.08f; break;                                                                               // secret levels
    default: l.density = 0.80f; l.gain = 0.90f; l.air_tau = 0.08f; break;
    }
    return l;
}

struct VolumeParams {
    int volume = 0;                // 0 off, 1 low, 2 medium, 3 high
    int contact = 0;               // 0 off, 1 low, 2 high
    int debug = 0;                 // 6 contact factor, 7 receiver classes, 8 scattered light x4, 9 transmittance
    int realm = -1;
    uint32_t width = 0, height = 0;
    uint32_t window[4] = {0, 0, 0, 0};
    float viewp[4] = {}, viewp_prev[4] = {}, screen[4] = {};
    float jitter[2] = {0, 0}, prev_jitter[2] = {0, 0};
    float light_vec[3] = {0, 0, 1}, light_intensity = 0;
    float shade[4] = {};
    float view_rot[9] = {};        // world -> view rotation, as RtLighting's Params
    float cam_y_world[3] = {0, 1, 0};
    float scene_scale = 10.0f;
    float ref_depth = 0.0f;        // median view depth of the scene's objects (volume range and density reference); 0 = from the scale
    DynamicLight lights[24] = {};
    uint32_t light_count = 0;
    float fog_rgb[3] = {0, 0, 0};
    bool fog_on = false;
    uint8_t fog_table[64] = {};
    float floor_y = 0.0f;
    bool has_floor = false;
    float time = 0.0f;             // seconds of game time
    float cur_to_prev[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};   // current view -> previous view, 3 rows of (xyz | t)
    float view_to_world[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0}; // current view -> world, 3 rows
    bool history_valid = false;
    uint32_t srv_depth = 0, srv_gbuf = 0, srv_albedo = 0, srv_motion = 0, srv_material = 0;
};

// The ray-traced scene of the frame (RtLighting accessors); tlas 0 = none
struct VolumeScene {
    D3D12_GPU_VIRTUAL_ADDRESS tlas = 0, geos = 0, vb = 0, ib = 0;
};

struct VolumeTimings { double volume_ms = 0, contact_ms = 0, apply_ms = 0; };

// ---------------------------------------------------------------- living fog (GDL_SCENE_LIVING_FOG, docs/NEXTGEN_OPTIONS_fog.md)
// Per-realm look of the living fog, on top of VolumeLook (which keeps the scatter gain, anisotropy, tint and key shafts).
struct FogLook {
    float ground = 0.28f;         // ground layer: optical depth of a full bank seen straight down
    float ground_height = 1.3f;   // its height in world units (the rolling top reaches 1.65 of it in the banks)
    float ground_cap = 0.30f;     // opacity the ground layer never exceeds (enemies and pickups stay readable)
    float cover = 0.55f;          // share of level floor the banks cover, 0..1 (pits below the ground level stay filled)
    float wisp = 0.95f;           // contrast of the wisps inside it, 0..1 (art pass: 0.85 -> 0.95)
    float air = 1.0f;             // air density scale
    float air_height = 14.0f;     // scale height of the air haze above the ground level (world units)
    float air_contrast = 2.8f;    // contrast of the drifting banks of the air (art pass: 2.2 -> 2.8, banks instead of a lift)
    float ambient = 3.60f;        // how much paler than its surroundings the ground mist lies (gain of the light it scatters; art pass 1.8 -> 3.6)
    float mist[3] = {0.92f, 0.95f, 1.0f};   // colour of the mist under white light
    float wind_speed = 1.0f;      // world units per second
    float wind_angle = 0.6f;      // direction in the ground plane, radians
    float source = 1.0f;          // strength of the local sources
    float pale_dark = 1.80f;      // how much paler than a dark surround the ground mist lies (ambient is for lit places; art pass 1.2 -> 1.8)
    float graze = 0.35f;          // share of the ground layer left at a grazing view (17 degrees; full from 67 degrees up)
    float glow_air = 0.24f;       // soft limit of the lights' glow in the air (brightness added; less where the picture is lit)
    float glow_ground = 0.34f;    // ... and in the ground layer (art pass: 0.20 -> 0.34)
    float art_clear = 0.85f;      // art pass: share of the ground layer cleared over glowing art (fire rings, runes, gems; 0 = none)
    float mist2[3] = {1, 1, 1};   // art pass: second hue of the ground mist (multiplier, normalised to luminance 1 when set) ...
    float mist2_mix = 0.0f;       // ... and how far the slow banks swing to it (0 = one colour)
    float air_glow_k = 1.0f;      // art pass: scale of the lights' scatter in the air (Underworld embers, dungeon torches)
    float air_pale = 1.25f;       // art pass: how much paler than what lies behind them the air's banks are (smoky realms less)
    float key_bound = 0.6f;       // art pass: the key light in the fog never brighter than this x the picture round it (lava-lit caves less)
    float glow_core = 0.15f;      // art pass 2: core of the lights' inverse-square glow fall-off (share of the glow's reach) ...
    float glow_gain = 1.5f;       // ... its gain (the old flat fall-off peaked at 1) ...
    float glow_hole = 0.14f;      // ... and the share of the reach where it is held back (the emitter's own art glows there)
    float glow_rel = 0.8f;        // art pass 2: the glow never adds more than this x the plain mean brightness of the picture round it
    float glow_card = 0.35f;      // art pass 2: scale of the glow of lights that sit on a flame card (torches, lanterns: the card paints its own halo)
    float glow_art = 0.6f;        // art pass 2: ... and on other small glowing art (a pixie, hand glows, spell cards)
    float pool_raise = 1.6f;      // art pass 2: how far the mist in a pool of light is raised towards the floor under it (1 = not: dark mist silhouetted on the pool)
    float air_max = 0.14f;        // art pass 2: most the air may take of the picture (was a constant; sky decks more)
    // art pass 3 (menu levels: Medium = moody + RT High, High = dark + path tracing). Daylight gets airy depth, not a milky lift:
    float day_pale = 1.35f;       // paleness of the mist over a daylit floor (the picture round it bright): `ambient` is held to it there (0 = off)
    float day_near = 1.0f;        // share of the ground layer left before the scene's focus (the floor at the player's feet; 1 = all)
    float haze = 0.0f;            // aerial haze: the air's light thins before the focus and grows beyond it (0 = even)
    float air_floor = 0.10f;      // density of the air between its banks (of the mean)
    float air_cap = 0.07f;        // soft limit of the air's ambient light (was a constant)
    // cloud wisps (sky decks): two sheets anchored to the heroes' floor, drifting with the wind
    float cloud = 0.0f;           // opacity of the lower sheet, under the decks (0 = no clouds)
    float cloud_level = 1.4f;     // their light against the brightest of the picture (sunlit white, at most 0.92)
    float cloud_below = 6.0f;     // depth of the lower sheet under the floor (units)
    float cloud_above = 3.5f;     // height of the upper sheet over the floor (units; over the heroes' heads)
    float cloud_upper = 0.3f;     // the upper sheet's share of the opacity (thin: the wisps cross the decks without hiding anyone)
    float cloud_cover = 0.50f;    // noise threshold of the wisps (lower = more of the sky covered)
    float cloud_size = 40.0f;     // units per noise tile (size of the banks)
    float cloud_far = 1.4f;       // the lower sheet shows where the surface lies beyond this x the focus depth (the island, a lower deck stay clear)
    float glow_nort = 1.0f;       // the lights' glow limits without a ray-traced scene (the world then shows less of the lights than the fog would)
    // smoke pass (agent smoke, 2026-12-03): thin wisps rising from fires and lava, leaning with the shared wind (0 = none)
    float plume = 1.0f;
};
// level: the level inside the realm (0x8021CBE8 & 255), -1 = unknown; per-level looks follow the realm's (art pass)
inline FogLook fog_look(int realm, int level = -1) {
    FogLook l;
    const auto set = [&](float ground, float height, float cap, float cover, float r, float g, float b, float wind, float angle) {
        l.ground = ground; l.ground_height = height; l.ground_cap = cap; l.cover = cover;
        l.mist[0] = r; l.mist[1] = g; l.mist[2] = b; l.wind_speed = wind; l.wind_angle = angle;
    };
    // art pass (2026-12-02): every realm judged under the High preset lighting. The banks read as structure (thicker, paler,
    // with clear lanes between them) instead of a thin lift; each realm has its own character; caps stay at or under 0.40 so
    // enemies, pickups, traps and exits read through.
    const auto hue2 = [&](float r, float g, float b, float mix) { l.mist2[0] = r; l.mist2[1] = g; l.mist2[2] = b; l.mist2_mix = mix; };
    // art pass 2: the darkest rooms (castle A2 / A6, battlefield H2): the mist is there but dark. It lies a little darker than the
    // dark round it and is not raised in the pools of light, so its banks read as shadow drifting across the lit floor; cold, with a
    // faint blue second hue; denser banks. Only the lights near it (torches, spells) make it glow.
    const auto dark_room = [&] {
        // (a thinner, taller layer under a higher cap: its banks vary instead of lying at the cap everywhere, so they read as shapes)
        l.pale_dark = 0.56f; l.ambient = 0.86f; l.pool_raise = 1.0f; l.ground = 0.30f; l.ground_height *= 1.25f; l.ground_cap = 0.44f; l.cover = 0.62f;
        l.mist[0] = 0.74f; l.mist[1] = 0.86f; l.mist[2] = 1.10f; l.air_pale = 0.85f;
        l.mist2[0] = 0.80f; l.mist2[1] = 0.95f; l.mist2[2] = 1.30f; l.mist2_mix = 0.5f;
    };
    // art pass 3: daylight and open lit places (judged at the menu's Medium = moody mood + RT High, and High = dark + path tracing).
    // The mist's paleness over a daylit floor is `day_pale` everywhere (it only acts where the picture round it is bright); here
    // also depth: the floor at the heroes' feet clear (the ground layer thins to a quarter before the focus), the air's light thin
    // near and as before in the distance (aerial haze), the air's ambient under a lower limit
    const auto daylight = [&] { l.day_near = 0.25f; l.haze = 0.6f; l.air_cap = 0.06f; };
    // smoke pass (agent smoke, 2026-12-03, user: the smoke about 30 % more visible): the smoke realms (lava caves, Underworld,
    // battlefield, the fire nebula) get 2.4 x the ground layer's depth and 2.5 x the air, under a cap at most 0.44 (enemies,
    // pickups and exits read through). Measured at the menu's Medium: mean |fog - off| over the ten smoke snapshots 3.01 -> 3.73
    // (+24 %, with the clear zones round characters and the Underworld's lower glow; without the Underworld 2.79 -> 3.65, +31 %)
    const auto smoky = [&] { l.ground *= 2.4f; l.air *= 2.5f; l.ground_cap = std::min(l.ground_cap * 1.32f, 0.44f); };
    switch (realm) {
    case 1:                                                                                              // castle: cold floor mist in the halls
        set(0.30f, 1.3f, 0.36f, 0.50f, 0.86f, 0.92f, 1.00f, 0.7f, 0.5f);
        if (level == 1) { l.air = 1.35f; l.air_glow_k = 1.3f; l.glow_ground = 0.40f; l.mist[0] = 0.84f; l.mist[1] = 0.90f; l.mist[2] = 0.96f; }  // A6 dungeon: torch-lit haze
        if (level == 0) { l.ambient = 3.0f; l.cover = 0.45f; }                                             // A1 courtyard by day: patches, no veil
        if (level == 5) { l.cover = 0.45f; l.graze = 0.30f; }                                              // A5 Chimera roof: low boss camera
        if (level == 1 || level == 2) dark_room();                                                         // art pass 2: A6 dungeon, A2 barracks
        if (level == 0 || level == 4) daylight();                                                          // art pass 3: A1 courtyard, A4 lightning hall (lit open floor)
        break;
    case 2:
        if (level <= 0) { set(0.32f, 1.4f, 0.36f, 0.52f, 0.92f, 0.97f, 1.00f, 1.0f, 2.1f); l.ambient = 3.8f; daylight(); }        // B1 valley: cool valley mist
        else { set(0.20f, 1.3f, 0.32f, 0.40f, 0.86f, 0.80f, 0.76f, 1.4f, 2.1f); l.ambient = 1.0f; l.pale_dark = 1.1f; l.air = 0.85f; l.air_pale = 0.6f; l.key_bound = 0.25f; l.glow_air = 0.10f; l.glow_ground = 0.18f;
               hue2(1.25f, 0.90f, 0.70f, 0.40f); l.glow_nort = 0.4f; smoky(); }                                                 // lava caves: smoke and steam, barely paler than the lava-lit rock (a pale veil brightened the caves; art pass 3: B5 without ray tracing +6 from the lights' glow)
        break;
    case 3:  set(0.24f, 0.9f, 0.32f, 0.45f, 1.00f, 0.94f, 0.84f, 2.6f, 0.2f); l.wisp = 1.0f; l.ambient = 3.2f; l.air = 1.1f;
             hue2(1.08f, 1.00f, 0.88f, 0.35f); daylight(); break;                                                     // desert: dust drifting low, fast
    case 4:  set(0.48f, 1.8f, 0.44f, 0.62f, 0.86f, 1.00f, 0.92f, 0.6f, 1.3f); l.air = 1.2f; l.ambient = 4.4f;
             hue2(0.95f, 1.05f, 0.86f, 0.30f); daylight();                                                            // forest: swamp mist, green to yellow
             if (level == 1) l.ambient = 2.6f;   // [verify] D2 clearing by day: the swamp mist's paleness laid a milky veil over the sunlit floor and its enemies (menu Medium +18 luma with RT, +19 without; now +12)
             break;
    case 5:  set(0.26f, 1.2f, 0.34f, 0.48f, 1.00f, 0.95f, 0.86f, 0.5f, 2.8f); l.air = 1.15f; l.air_glow_k = 1.2f; l.glow_core = 0.30f;   // (art pass 2: lamp-lit incense keeps a wider glow)
             hue2(1.10f, 1.00f, 0.78f, 0.30f); daylight(); break;                                                     // temple: incense, gold
    case 6:  set(0.30f, 1.6f, 0.36f, 0.52f, 0.78f, 0.70f, 0.66f, 1.0f, 4.0f); l.ambient = 1.2f; l.pale_dark = 1.2f; l.air = 1.1f; l.air_pale = 0.7f; l.key_bound = 0.3f; l.air_height = 9.0f;
             l.air_glow_k = 1.1f; l.glow_air = 0.18f; l.glow_ground = 0.28f; hue2(1.40f, 0.85f, 0.55f, 0.50f); smoky();
             // smoke pass (transparent-effects audit): the lava glow in the denser smoke washed the right half of desert_to_hell at
             // 36 s orange-white at High; the lights' glow in the Underworld is scaled back (the glow grows with the density)
             l.air_glow_k *= 0.45f; l.glow_air *= 0.55f; l.glow_ground *= 0.6f;
             break;  // Underworld: smoke and ember-lit haze
    case 7:  set(0.30f, 1.4f, 0.36f, 0.52f, 0.88f, 0.94f, 1.00f, 0.9f, 5.1f); l.ambient = 3.8f; break;             // province: cool evening mist (art pass 3: not a daylight look, the towns are dusk; it sank G4 / G5 near the camera)
    case 8:  set(0.30f, 2.2f, 0.38f, 0.50f, 0.92f, 0.90f, 0.88f, 1.3f, 3.3f); l.air = 1.0f; l.air_pale = 0.8f; l.key_bound = 0.3f; l.air_contrast = 3.2f; l.glow_air = 0.10f; l.ambient = 2.4f; l.pale_dark = 1.5f;
             hue2(1.12f, 1.00f, 0.84f, 0.40f);                                                                        // battlefield: smoke and dust, tall
             if (level == 1) dark_room();                                                                             // art pass 2: H2, the darkest
             else smoky();                                                                                            // smoke pass (H2 keeps its dark-room look)
             if (level == 2 || level == 3) { l.ambient = 1.6f; l.pale_dark = 1.2f; l.pool_raise = 1.2f; }           // art pass 2: H3 / H4 at night: the mist in the torch pools no white sheet
             break;
    case 9:  set(0.42f, 0.9f, 0.40f, 0.70f, 0.86f, 0.95f, 1.00f, 2.2f, 0.9f); l.wisp = 1.0f; l.ambient = 3.0f; daylight(); break;  // ice: low, breath-like blown fog
    case 10: set(0.34f, 1.6f, 0.34f, 0.58f, 0.92f, 0.86f, 1.00f, 0.5f, 1.9f); l.ambient = 2.6f; hue2(1.20f, 0.85f, 0.95f, 0.55f);
             l.glow_core = 0.32f; daylight();
             if (level == 0) l.glow_core = 0.15f;   // smoke pass (transparent-effects audit): J1's booth lamps laid a beige veil over the booth and its vendor (booth luma off 67.5, wide glow 75-78, 0.15: 68.7)
             break;                                                                   // dream: violet and rose, lighter than before (art pass 2: its lantern-lit banks keep a wider glow)
    // art pass 3: the sky decks get real cloud wisps: a sheet under the decks (over the void, the lake, the acid; full strength only
    // where the surface lies 9 units under it and far beyond the focus, so a lower deck or the island stays clear) and a thin one
    // over the heroes' heads (at most 0.10),
    // both drifting with the fast wind; the deck mist itself is lighter (it was the milky part) and the air is plain again
    case 11: set(0.24f, 1.4f, 0.30f, 0.44f, 1.00f, 1.00f, 1.00f, 3.0f, 0.4f); l.ambient = 3.4f; l.wisp = 1.0f; l.air = 1.2f; l.air_contrast = 3.2f; l.air_max = 0.16f;
             daylight(); l.cloud = 0.55f; l.cloud_level = 1.5f; l.cloud_below = 4.0f; l.cloud_above = 3.5f; l.cloud_upper = 0.18f; l.cloud_cover = 0.46f; l.cloud_size = 36.0f; l.cloud_far = 1.75f;
             break;
    // art pass 3: the hidden levels are each a world of their own; a look per level instead of one realm mist
    case 12:
        l.ground = 0.36f; l.ground_cap = 0.36f; l.cover = 0.58f;
        switch (level) {
        case 0: l.ground = 0.0f; l.air = 0.7f; l.air_height = 6.0f; l.mist[0] = 0.96f; l.mist[1] = 0.98f; l.mist[2] = 1.0f; break;   // S1 office: no smoke on the carpet, a faint dusty air
        case 1: set(0.30f, 1.2f, 0.34f, 0.55f, 1.00f, 0.86f, 1.00f, 0.6f, 1.2f); hue2(0.86f, 1.00f, 1.20f, 0.55f); daylight(); break;  // S2 mushroom land: pastel pink to lilac
        case 2: l.ground = 0.0f; l.air = 0.5f; l.mist[0] = 0.80f; l.mist[1] = 0.70f; l.mist[2] = 1.00f; break;             // S3 space: no floor mist, a faint violet air (a nebula sheet greyed the stars)
        case 3: set(0.34f, 1.1f, 0.36f, 0.60f, 0.80f, 0.92f, 1.10f, 0.4f, 0.8f); hue2(0.85f, 1.00f, 1.25f, 0.45f); break;   // S4 blue tile maze: cold dry-ice mist
        case 4: set(0.30f, 1.0f, 0.34f, 0.55f, 1.00f, 0.86f, 0.76f, 2.0f, 2.4f); l.wisp = 1.0f; hue2(1.15f, 0.95f, 0.80f, 0.35f); break;  // S5 red canyon: dust in the trenches
        case 5: set(0.36f, 1.0f, 0.36f, 0.62f, 0.88f, 0.96f, 1.00f, 1.2f, 0.3f); break;                                   // S6 canals: low mist over the water
        case 8: set(0.20f, 1.3f, 0.30f, 0.40f, 0.90f, 0.78f, 0.70f, 1.0f, 3.0f); l.ambient = 1.2f; l.air_pale = 0.7f; hue2(1.40f, 0.85f, 0.55f, 0.45f); smoky(); break;  // S9 fire nebula: ember smoke, no pale veil
        default: break;
        }
        break;
    default: l.ground = 0.25f; break;
    }
    return l;
}
struct FogActor { float pos[3] = {}; float radius = 1.0f; float vel[3] = {}; float strength = 1.0f; };     // world space; velocity in units per second
struct FogBlast { float pos[3] = {}; float radius = 1.0f; float strength = 1.0f; float age = 0.0f; };      // age 0..1 over its life
struct FogSource { float pos[3] = {}; float radius = 1.0f; float ground = 0.0f; float air = 0.0f;         // extra fog the ground layer rests at; haze dome
                  float plume = 0.0f; float plume_height = 0.0f; };                                          // smoke pass: a rising wisp of smoke (amount, height in units)
struct FogParams {
    int level = 0;                 // 1 standard, 2 high
    float mood_light = 1.0f;       // level of the key light in the fog: the lighting mood's level of the authored fog colour (1 arcade)
    float focus = 0.0f;            // art pass 3: view depth of the scene's focus, smoothed (0 = the frame's reference depth)
    int debug = 0;                // 20 density (red ground, green air), 21 flow (red / green velocity, blue amount), 22 ground level, 23 fog light
    int ablate = 0;               // diagnostic bits (GDL_SCENE_FOG_ABLATE): 1 / 2 air / ground ambient off, 4 / 8 air / ground lights off, 16 no light-pool raise, 32 plain-mean ambient
    float dt = 0.0f;               // seconds of game time since the previous frame (0: nothing moves)
    double time = 0.0;             // seconds of game time
    float wind[2] = {1.0f, 0.0f};  // unit direction of the wind (world x, z)
    double wind_travel = 0.0;      // distance the air has drifted along it (world units: the integral of the wind speed)
    FogLook look;
    FogActor actors[16];
    uint32_t actor_count = 0;
    FogBlast blasts[8];
    uint32_t blast_count = 0;
    FogSource sources[16];
    uint32_t source_count = 0;
    ID3D12Resource* colour = nullptr;   // the lit picture so far (render-target state, DXGI_FORMAT_R8G8B8A8_UNORM)
    uint32_t samples = 1;               // its sample count, which is the depth buffer's too
};

class RtVolume {
public:
    static constexpr uint32_t kSlots = 24;                  // descriptors used in the renderer's heap (0..6 volume and contact, 8..22 living fog)
    static constexpr uint32_t kMaxGridX = 200, kMaxGridY = 120, kMaxSlices = 64;

    // rt_pipelines false (living fog on a device without ray tracing): only execute_screen_space() and execute_fog() without a
    // scene may be called
    RtVolume(ID3D12Device* device, ID3D12DescriptorHeap* heap, uint32_t first_slot, uint32_t width, uint32_t height, bool rt_pipelines = true)
        : w_(width), h_(height), heap_(heap), first_(first_slot) {
        dev_ = device;
        inc_ = dev_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        check(dev_->CreateRootSignature(0, kVolCSVolInject, sizeof kVolCSVolInject, __uuidof(ID3D12RootSignature), reinterpret_cast<void**>(rs_.put())), "volume root signature");
        check(dev_->CreateRootSignature(0, kVolPSContactSS, sizeof kVolPSContactSS, __uuidof(ID3D12RootSignature), reinterpret_cast<void**>(rs_ss_.put())), "contact root signature");
        if (rt_pipelines) {            // these hold ray queries
            inject_ = compute(kVolCSVolInject, sizeof kVolCSVolInject);
            integrate_ = compute(kVolCSVolIntegrate, sizeof kVolCSVolIntegrate);
            contact_raw_ = compute(kVolCSContactRaw, sizeof kVolCSContactRaw);
            contact_temporal_ = compute(kVolCSContactTemporal, sizeof kVolCSContactTemporal);
        }
        apply_ = graphics(rs_.get(), kVolVSApply, sizeof kVolVSApply, kVolPSApply, sizeof kVolPSApply);
        contact_ss_ = graphics(rs_ss_.get(), kVolVSApplySS, sizeof kVolVSApplySS, kVolPSContactSS, sizeof kVolPSContactSS);
        // volume: two history grids and the integrated grid (RGBA16F), the footprint depth of each column (R32F)
        for (int i = 0; i < 3; ++i) {
            vol_[i] = committed(tex3d_desc(kMaxGridX, kMaxGridY, kMaxSlices), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, "volume grid");
            D3D12_UNORDERED_ACCESS_VIEW_DESC u{};
            u.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; u.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE3D;
            u.Texture3D.WSize = kMaxSlices;
            dev_->CreateUnorderedAccessView(vol_[i].get(), nullptr, &u, cpu(first_ + i));
        }
        coldepth_ = committed(tex2d_desc(kMaxGridX, kMaxGridY, DXGI_FORMAT_R32_FLOAT), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, "column depth");
        {
            D3D12_UNORDERED_ACCESS_VIEW_DESC u{};
            u.Format = DXGI_FORMAT_R32_FLOAT; u.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
            dev_->CreateUnorderedAccessView(coldepth_.get(), nullptr, &u, cpu(first_ + 3));
        }
        for (int i = 0; i < 3; ++i) {      // contact: raw, history A, history B
            contact_[i] = committed(tex2d_desc(width, height, DXGI_FORMAT_R16G16B16A16_FLOAT), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, "contact target");
            D3D12_UNORDERED_ACCESS_VIEW_DESC u{};
            u.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; u.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
            dev_->CreateUnorderedAccessView(contact_[i].get(), nullptr, &u, cpu(first_ + 4 + i));
        }
        for (int i = 0; i < kRing; ++i) {
            cb_p_[i] = map(cb_[i], sizeof(Cb));
            qbuf_[i] = committed(buffer_desc(8 * kQueries), D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST, "volume query buffer");
        }
        D3D12_QUERY_HEAP_DESC qh{};
        qh.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP; qh.Count = kQueries;
        check(dev_->CreateQueryHeap(&qh, __uuidof(ID3D12QueryHeap), reinterpret_cast<void**>(qheap_.put())), "volume query heap");
    }

    // Ray-traced frame: volume (when p.volume > 0) and contact (when p.contact > 0), applied into the bound colour
    // target (render target 0, viewport and scissor set by the caller; descriptor heap set; depth, G-buffer, albedo,
    // motion and material in a shader-resource state). Leaves the graphics root signature as ours.
    void execute(ID3D12GraphicsCommandList* list, const VolumeParams& p, const VolumeScene& scene, ID3D12CommandQueue* queue) {
        if (p.volume <= 0 && p.contact <= 0) return;
        read_timings(queue);
        const uint32_t ring = static_cast<uint32_t>(frame_ % kRing);
        Cb cb{};
        const Grid g = fill_constants(cb, p, ring);
        std::memcpy(cb_p_[ring], &cb, sizeof cb);
        list->EndQuery(qheap_.get(), D3D12_QUERY_TYPE_TIMESTAMP, 0);
        list->SetComputeRootSignature(rs_.get());
        list->SetComputeRootConstantBufferView(0, cb_[ring]->GetGPUVirtualAddress());
        list->SetComputeRootShaderResourceView(1, scene.tlas);
        list->SetComputeRootShaderResourceView(2, scene.geos);
        list->SetComputeRootShaderResourceView(3, scene.vb);
        list->SetComputeRootShaderResourceView(4, scene.ib);
        if (p.volume > 0) {
            list->SetPipelineState(inject_.get());
            list->Dispatch((g.x + 3) / 4, (g.y + 3) / 4, (g.z + 3) / 4);
            uav_barrier(list);
            list->SetPipelineState(integrate_.get());
            list->Dispatch((g.x + 7) / 8, (g.y + 7) / 8, 1);
            uav_barrier(list);
        }
        list->EndQuery(qheap_.get(), D3D12_QUERY_TYPE_TIMESTAMP, 1);
        const uint32_t gx = (p.window[2] - p.window[0] + 7) / 8, gy = (p.window[3] - p.window[1] + 7) / 8;
        if (p.contact > 0 && gx && gy) {
            list->SetPipelineState(contact_raw_.get());
            list->Dispatch(gx, gy, 1);
            uav_barrier(list);
            list->SetPipelineState(contact_temporal_.get());
            list->Dispatch(gx, gy, 1);
            uav_barrier(list);
        }
        list->EndQuery(qheap_.get(), D3D12_QUERY_TYPE_TIMESTAMP, 2);
        list->SetGraphicsRootSignature(rs_.get());
        list->SetGraphicsRootConstantBufferView(0, cb_[ring]->GetGPUVirtualAddress());
        list->SetGraphicsRootShaderResourceView(1, scene.tlas);
        list->SetGraphicsRootShaderResourceView(2, scene.geos);
        list->SetGraphicsRootShaderResourceView(3, scene.vb);
        list->SetGraphicsRootShaderResourceView(4, scene.ib);
        list->SetPipelineState(apply_.get());
        list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        list->DrawInstanced(3, 1, 0, 0);
        list->EndQuery(qheap_.get(), D3D12_QUERY_TYPE_TIMESTAMP, 3);
        list->ResolveQueryData(qheap_.get(), D3D12_QUERY_TYPE_TIMESTAMP, 0, 4, qbuf_[ring].get(), 0);
        recorded_[ring] = true;
        vol_ok_ = p.volume > 0;
        contact_ok_ = p.contact > 0;
        last_grid_ = g;
        last_window_[0] = p.window[0]; last_window_[1] = p.window[1]; last_window_[2] = p.window[2]; last_window_[3] = p.window[3];
        ++frame_;
    }

    // Frame without ray tracing: the screen-space contact term from the depth buffer (single sample, shader-resource
    // state; render target 0 = colour with viewport and scissor; heap set). Leaves the graphics root signature as ours.
    void execute_screen_space(ID3D12GraphicsCommandList* list, const VolumeParams& p, ID3D12CommandQueue* queue) {
        if (p.contact <= 0) return;
        read_timings(queue);
        const uint32_t ring = static_cast<uint32_t>(frame_ % kRing);
        Cb cb{};
        VolumeParams q = p;
        q.volume = 0;
        fill_constants(cb, q, ring);
        std::memcpy(cb_p_[ring], &cb, sizeof cb);
        list->EndQuery(qheap_.get(), D3D12_QUERY_TYPE_TIMESTAMP, 0);
        list->EndQuery(qheap_.get(), D3D12_QUERY_TYPE_TIMESTAMP, 1);
        list->EndQuery(qheap_.get(), D3D12_QUERY_TYPE_TIMESTAMP, 2);
        list->SetGraphicsRootSignature(rs_ss_.get());
        list->SetGraphicsRootConstantBufferView(0, cb_[ring]->GetGPUVirtualAddress());
        list->SetPipelineState(contact_ss_.get());
        list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        list->DrawInstanced(3, 1, 0, 0);
        list->EndQuery(qheap_.get(), D3D12_QUERY_TYPE_TIMESTAMP, 3);
        list->ResolveQueryData(qheap_.get(), D3D12_QUERY_TYPE_TIMESTAMP, 0, 4, qbuf_[ring].get(), 0);
        recorded_[ring] = true;
        ++frame_;
    }

    // Living fog (rt_fog.hlsl, docs/NEXTGEN_OPTIONS_fog.md): takes the place of the volume part of execute(). p.volume is the
    // grid tier (1..3); p.contact is ignored (run execute() or execute_screen_space() for the contact term first, with volume 0).
    // scene: the ray-traced scene of the frame, or null without one (the depth buffer then occludes the lights). On entry as
    // execute(): render target 0 = the picture with viewport and scissor, descriptor heap set, depth readable (pixel and
    // non-pixel shader resource); fp.colour in the render-target state. Leaves the graphics root signature as ours. Throws
    // when its objects cannot be created (the caller switches the option off).
    void execute_fog(ID3D12GraphicsCommandList* list, const VolumeParams& p, const FogParams& fp, const VolumeScene* scene, ID3D12CommandQueue* queue) {
        if (p.volume <= 0 || fp.level <= 0 || !fp.colour) return;
        ensure_fog(fp, scene != nullptr);
        read_fog_timings(queue);
        const uint32_t ring = static_cast<uint32_t>(fog_frame_ % kRing);
        const bool ms = fp.samples > 1;
        // ---- the volume's frame constants (b0), with this path's own frame parity and history
        Cb cb{};
        VolumeParams q = p;
        q.contact = 0;
        const uint64_t keep = frame_;
        frame_ = fog_frame_;                              // fill_constants takes the frame index and the history parity from frame_
        const Grid g = fill_constants(cb, q, ring);
        frame_ = keep;
        const bool dims_same = fog_grid_.x == g.x && fog_grid_.y == g.y && fog_grid_.z == g.z && std::memcmp(fog_window_, p.window, sizeof fog_window_) == 0;
        const bool hist = p.history_valid && fog_ok_ && dims_same;
        cb.misc[1] = hist ? 1.0f : 0.0f;
        cb.misc[3] = 0.0f;
        // art pass: one light ray per froxel sample on every grid (the volume's tiers trace 2..3): the fog keeps ~28 frames of
        // history, so more rays only cost (RT High on the High preset grid was 4 M rays a frame, mostly to lava and braziers)
        cb.misc[2] = std::min(cb.misc[2], 1.0f);
        std::memcpy(cbf0_p_[ring], &cb, sizeof cb);
        // ---- top-down maps: a window of N x N cells round the point the camera looks at, world anchored (toroidal)
        const float ref = cb.ext[0], far_z = cb.vol[3];
        int k = fog_cell_level_;
        while (k < 2 && ref > 90.0f * static_cast<float>(1 << k)) ++k;
        while (k > 0 && ref < 70.0f * static_cast<float>(1 << (k - 1))) --k;
        const float cell = (fog_n_ >= 192 ? 1.0f : 1.5f) * static_cast<float>(1 << k);
        const float focus[3] = {p.view_to_world[2] * ref + p.view_to_world[3], p.view_to_world[6] * ref + p.view_to_world[7],
                                p.view_to_world[10] * ref + p.view_to_world[11]};
        const int half = static_cast<int>(fog_n_ / 2);
        const int org[2] = {static_cast<int>(std::floor(focus[0] / cell)) - half, static_cast<int>(std::floor(focus[2] / cell)) - half};
        const bool maps_hist = p.history_valid && fog_ok_ && k == fog_cell_level_ && std::abs(org[0] - fog_org_[0]) < half && std::abs(org[1] - fog_org_[1]) < half;
        if (!maps_hist) {
            fog_org_[0] = org[0]; fog_org_[1] = org[1];
            fog_base_y_ = std::floor(p.has_floor ? p.floor_y : focus[1]);
        }
        fog_cell_level_ = k;
        // ---- living fog constants (b1)
        CbFog& c = fog_cb_;                                       // filled here, copied once: the upload memory is never read
        std::memset(&c, 0, sizeof c);
        const FogLook& look = fp.look;
        const float n = static_cast<float>(fog_n_);
        c.lf[0] = static_cast<float>(fp.level); c.lf[1] = hist ? 1.0f : 8.0f; c.lf[2] = std::clamp(fp.dt, 0.0f, 0.05f); c.lf[3] = maps_hist ? 0.0f : 1.0f;
        c.map[0] = cell; c.map[1] = n; c.map[2] = 1.0f / n; c.map[3] = fog_base_y_;
        c.org[0] = static_cast<float>(org[0]); c.org[1] = static_cast<float>(org[1]);
        c.org[2] = static_cast<float>(fog_org_[0]); c.org[3] = static_cast<float>(fog_org_[1]);
        c.floor[0] = p.has_floor ? p.floor_y : focus[1]; c.floor[1] = p.has_floor ? 1.0f : 0.0f; c.floor[2] = far_z * 0.62f; c.floor[3] = far_z * 0.96f;
        const float gh = std::max(look.ground_height, 0.2f);
        c.ground[0] = look.ground * 1.6f / gh; c.ground[1] = gh; c.ground[2] = look.ground_cap; c.ground[3] = look.wisp;   // art pass: 0.6 -> 1.6, the banks reach their cap seen from above (the gameplay camera looks down through 2-3 units of it)
        c.air[0] = look.air; c.air[1] = look.air_height; c.air[2] = look.air_contrast; c.air[3] = look.source * 0.4f;
        for (int i = 0; i < 3; ++i) {
            c.amb[i] = look.mist[i] * look.air_pale;            // the air: its banks a little paler than what lies behind them (1.25; smoke less)
        }
        c.amb[3] = 0.90f;
        c.tint[0] = 2.0f * look.air_glow_k;   // lights show more in this fog than in the thin haze of the plain volume (x the realm's share)
        c.tint[1] = 2.0f;                  // the ground layer catches the lights more than the air (it is denser where they reach the floor; art pass 1.0 -> 2.0: in the dark the mist shows where the lights reach it)
        c.tint[2] = look.key_bound;                  // the key light in the fog never brighter than 0.6 x the picture round it
        for (int i = 0; i < 3; ++i) c.mist[i] = look.mist[i];
        c.mist[3] = look.ambient;          // the mist's ambient light against the picture's brightness in lit places ...
        c.wind[3] = look.pale_dark;        // ... and in dark ones (the lights make it show there)
        c.wind[2] = std::clamp(fp.mood_light, 0.0f, 1.0f);    // the key light in the fog follows the lighting mood
        c.tint[3] = 1.0f - std::clamp(look.air_max, 0.0f, 0.3f);   // the air never takes more than 14 percent (art pass 2: per realm, sky 22)
        c.cap[0] = 0.07f; c.cap[1] = 0.55f;      // art pass: air ambient 0.10 -> 0.07 (no flat lift), mist ambient 0.30 -> 0.55 (lit banks read)
        c.cap[2] = fp.level >= 2 ? 5.0f : 3.0f; c.cap[3] = fp.level >= 2 ? 3.0f : 2.0f;
        c.noise[2] = look.glow_air; c.noise[3] = look.glow_ground;
        if (!scene) { c.noise[2] *= look.glow_nort; c.noise[3] *= look.glow_nort; }   // art pass 3: without ray tracing the world does not show the lights the fog glows with
        const double s_air = 1.0 / 64.0, s_top = 1.0 / 44.0, s_wisp = 1.0 / 18.0;
        c.scale[0] = static_cast<float>(s_air); c.scale[1] = static_cast<float>(s_top); c.scale[2] = static_cast<float>(s_wisp);
        c.scale[3] = std::clamp(look.graze, 0.0f, 1.0f);
        const auto wrap = [](double x) { return static_cast<float>(x - std::floor(x)); };
        const double wx = fp.wind[0], wz = fp.wind[1], tr = fp.wind_travel;
        c.off_air[0] = wrap(wx * tr * 1.6 * s_air); c.off_air[1] = 0.0f; c.off_air[2] = wrap(wz * tr * 1.6 * s_air);      // the air above moves faster than the ground layer
        c.off_gnd[0] = wrap(wx * tr * s_top); c.off_gnd[1] = wrap(wz * tr * s_top);
        c.off_gnd[2] = wrap(tr * 1.3 * 0.62 * s_wisp); c.off_gnd[3] = wrap(tr * 0.12 * s_wisp);          // wisps: in their own frame (along, across the wind), a little faster than the banks
        c.noise[0] = 0.62f - 0.24f * std::clamp(look.cover, 0.0f, 1.0f); c.noise[1] = 0.22f;
        c.wind[0] = fp.wind[0]; c.wind[1] = fp.wind[1];
        c.off_ev[0] = wrap(fp.time * 0.012); c.off_ev[1] = wrap(fp.time * 0.020); c.off_ev[2] = wrap(fp.time * 0.045);
        c.dbg[0] = static_cast<float>(fp.debug);
        c.dbg[1] = static_cast<float>(fp.ablate);
        const uint32_t na = std::min<uint32_t>(fp.actor_count, 16), nb = std::min<uint32_t>(fp.blast_count, 8), ns = std::min<uint32_t>(fp.source_count, 16);
        c.counts[0] = static_cast<float>(na); c.counts[1] = static_cast<float>(nb); c.counts[2] = static_cast<float>(ns);
        c.counts[3] = std::max(look.pool_raise, 0.0f);                       // art pass 2
        const float ww = static_cast<float>(std::max(1u, p.window[2] - p.window[0])), wh = static_cast<float>(std::max(1u, p.window[3] - p.window[1]));
        const uint32_t sgx = 32, sgy = static_cast<uint32_t>(std::clamp(std::lround(32.0f * wh / ww), 8l, 32l));
        c.scene[0] = static_cast<float>(sgx); c.scene[1] = static_cast<float>(sgy); c.scene[2] = 1.0f / sgx; c.scene[3] = 1.0f / sgy;
        const uint32_t fcur = fog_flow_cur_, fprev = fcur ^ 1u;
        c.u0[0] = first_ + kFogAcc; c.u0[1] = first_ + kFogCand; c.u0[2] = first_ + kFogScratchA; c.u0[3] = first_ + kFogScratchB;
        c.u1[0] = first_ + kFogLevelUav; c.u1[1] = first_ + kFogLevelSrv; c.u1[2] = first_ + kFogFlowUav + fcur * 2; c.u1[3] = first_ + kFogFlowSrv + fcur * 2;
        c.u2[0] = first_ + kFogFlowSrv + fprev * 2; c.u2[1] = first_ + kFogNoiseSrv; c.u2[2] = first_ + kFogNoiseUav; c.u2[3] = first_ + kFogColourSrv;
        c.u3[0] = first_ + kFogSceneUav; c.u3[1] = first_ + kFogSceneSrv; c.u3[2] = first_ + kFogBrightUav;
        {   // second hue of the ground mist, normalised to luminance 1 so it shifts the hue, not the brightness
            const float l = 0.2126f * look.mist2[0] + 0.7152f * look.mist2[1] + 0.0722f * look.mist2[2];
            for (int i = 0; i < 3; ++i) c.mist2[i] = look.mist2[i] / std::max(l, 1e-3f);
            c.mist2[3] = std::clamp(look.mist2_mix, 0.0f, 1.0f);
        }
        c.art[0] = look.art_clear; c.art[1] = 0.42f; c.art[2] = 0.80f; c.art[3] = 1.6f;   // glowing art: bright, and 1.6 x brighter than round it
        c.glow[0] = std::max(look.glow_core, 0.01f); c.glow[1] = look.glow_gain; c.glow[2] = std::clamp(look.glow_hole, 0.0f, 0.9f);   // art pass 2
        c.glow[3] = std::max(look.glow_rel, 0.0f);
        c.day[0] = std::max(look.day_pale, 0.0f); c.day[1] = std::clamp(look.day_near, 0.0f, 1.0f);    // art pass 3
        c.day[2] = std::clamp(look.haze, 0.0f, 0.9f); c.day[3] = std::clamp(look.air_floor, 0.0f, 1.0f);
        c.cap[0] = std::max(look.air_cap, 0.0f);
        c.cloud[0] = std::clamp(look.cloud, 0.0f, 0.8f); c.cloud[1] = std::max(look.cloud_level, 0.0f);
        c.cloud[2] = std::max(fp.focus > 0.0f ? fp.focus : ref, 1.0f); c.cloud[3] = std::clamp(look.cloud_cover, 0.0f, 0.95f);
        c.cloud2[0] = std::max(look.cloud_below, 0.0f); c.cloud2[1] = std::max(look.cloud_above, 0.0f);
        c.cloud2[2] = 1.0f / std::max(look.cloud_size, 1.0f); c.cloud2[3] = look.cloud_above > 0.0f ? std::clamp(look.cloud_upper, 0.0f, 1.0f) : 0.0f;
        {   // the sheets drift along the wind in their own frame (stretched 0.55 along it): the lower at 1.6 x the wind, the upper 2.2 x
            const double cs = 0.55 / std::max(static_cast<double>(look.cloud_size), 1.0);
            c.off_air[3] = wrap(fp.wind_travel * 1.6 * cs); c.off_ev[3] = wrap(fp.wind_travel * 2.2 * cs);
        }
        c.cloud3[0] = std::max(look.cloud_far, 0.0f);
        c.cloud3[1] = wrap(fp.time * 1.3 * 0.6 / 7.0); c.cloud3[2] = std::max(look.plume, 0.0f);   // smoke pass: the plumes' noise rises 1.3 units / s (tiles of 7 units, height squashed 0.6)
        for (uint32_t i = 0; i < na; ++i) {
            const FogActor& a = fp.actors[i];
            const float v[8] = {a.pos[0], a.pos[1], a.pos[2], a.radius, a.vel[0], a.vel[1], a.vel[2], a.strength};
            std::memcpy(c.actor[i * 2], v, sizeof v);
        }
        for (uint32_t i = 0; i < nb; ++i) {
            const FogBlast& b = fp.blasts[i];
            const float v[8] = {b.pos[0], b.pos[1], b.pos[2], b.radius, b.strength, std::clamp(b.age, 0.0f, 1.0f), 0, 0};
            std::memcpy(c.blast[i * 2], v, sizeof v);
        }
        for (uint32_t i = 0; i < ns; ++i) {
            const FogSource& s = fp.sources[i];
            const float v[8] = {s.pos[0], s.pos[1], s.pos[2], s.radius, s.ground, s.air, s.plume, s.plume_height};
            std::memcpy(c.src[i * 2], v, sizeof v);
        }
        {   // smoke pass: the sphere that holds all of a source's smoke (fog_smoke of rt_fog.hlsl: its axis and the profile's reach,
            // x2 <= 6 at the widest), so the apply pass skips a source on every pixel whose view line passes outside it, and the
            // number of sources its loop has to visit. Conservative (a little wider than the smoke): the picture is the same.
            uint32_t visit = 0;
            for (uint32_t i = 0; i < 16; ++i) {
                float* o = c.smoke[i];
                o[0] = o[1] = o[2] = 0.0f; o[3] = -1e30f;
                if (i >= ns || fp.sources[i].plume == 0.0f) continue;
                const FogSource& s = fp.sources[i];
                const bool puff = s.plume < 0.0f;
                const float h = puff ? s.radius * 0.5f : std::max(s.plume_height, 1.0f);
                const float ax[3] = {puff ? 0.0f : c.wind[0] * h * 0.8f, h, puff ? 0.0f : c.wind[1] * h * 0.8f};
                const float y0 = puff ? s.pos[1] + s.radius * 0.45f : s.pos[1];
                const float wide = std::max(puff ? s.radius : s.radius * 0.77f, 0.032f);          // the shader holds w * w at 1e-3 at least
                const float r = 0.5f * std::sqrt(ax[0] * ax[0] + ax[1] * ax[1] + ax[2] * ax[2]) + 2.4495f * wide;
                o[0] = s.pos[0] + 0.5f * ax[0]; o[1] = y0 + 0.5f * ax[1]; o[2] = s.pos[2] + 0.5f * ax[2];
                o[3] = r * r * 1.04f + 0.05f;
                visit = i + 1;
            }
            c.cloud3[3] = static_cast<float>(visit);
        }
        std::memcpy(c.bn, kFogBlueNoise, sizeof c.bn);
        std::memcpy(cbf1_p_[ring], &c, sizeof c);
        static const bool fog_debug = std::getenv("GDL_SCENE_VOL_DEBUG") != nullptr;
        if (fog_debug)
            std::fprintf(stderr, "living fog: level %d grid %ux%ux%u rays %s history %d maps %d cell %.2f org %d %d base %.1f floor %.1f (%d) actors %u blasts %u sources %u dt %.4f\n",
                         fp.level, g.x, g.y, g.z, scene ? "traced" : "depth", hist ? 1 : 0, maps_hist ? 1 : 0, cell, org[0], org[1], fog_base_y_, c.floor[0],
                         p.has_floor ? 1 : 0, na, nb, ns, fp.dt);
        if (fog_debug && std::atoi(std::getenv("GDL_SCENE_VOL_DEBUG")) >= 2)        // art pass 2: the lights the fog scatters (view space)
            for (uint32_t i = 0; i < std::min<uint32_t>(p.light_count, 24); ++i) {
                const DynamicLight& l = p.lights[i];
                std::fprintf(stderr, "  fog light %2u: pos %7.1f %7.1f %7.1f range %6.1f rgb %.2f %.2f %.2f intensity %.2f kind %.0f card %.2f\n", i,
                             l.position_range[0], l.position_range[1], l.position_range[2], l.position_range[3], l.color_intensity[0],
                             l.color_intensity[1], l.color_intensity[2], l.color_intensity[3], l.direction_kind[3], l.direction_kind[0]);
            }

        const D3D12_GPU_VIRTUAL_ADDRESS b0 = cbf0_[ring]->GetGPUVirtualAddress(), b1 = cbf1_[ring]->GetGPUVirtualAddress();
        const D3D12_RESOURCE_STATES kUav = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        const D3D12_RESOURCE_STATES kSr = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        uint32_t pc[4] = {0, 0, 0, 0};
        const auto bind = [&] {
            list->SetComputeRootSignature(rs_fog_.get());
            list->SetComputeRootConstantBufferView(0, b0);
            list->SetComputeRootConstantBufferView(1, b1);
            list->SetComputeRoot32BitConstants(2, 4, pc, 0);
        };
        const auto map_pass = [&](uint32_t op, uint32_t radius, uint32_t src, uint32_t dst) {
            pc[0] = op; pc[1] = radius; pc[2] = first_ + src; pc[3] = first_ + dst;
            list->SetComputeRoot32BitConstants(2, 4, pc, 0);
            list->Dispatch(fog_n_ / 8, fog_n_ / 8, 1);
            uav_barrier(list);
        };
        list->EndQuery(fog_qheap_.get(), D3D12_QUERY_TYPE_TIMESTAMP, 0);
        bind();
        if (!fog_noise_ready_) {
            list->SetPipelineState(fog_noise_init_.get());
            list->Dispatch(16, 16, 16);
            transition(list, fog_noise_.get(), kUav, kSr);
            fog_noise_ready_ = true;
        }
        // the lit picture, averaged: the ambient light of the fog
        transition(list, fp.colour, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        list->SetPipelineState(fog_scene_pso_[ms].get());
        list->Dispatch((sgx + 7) / 8, (sgy + 7) / 8, 1);
        list->SetPipelineState(fog_bright_pso_[ms].get());                // art pass: the glowing art, half resolution
        list->Dispatch(((w_ + 1) / 2 + 7) / 8, ((h_ + 1) / 2 + 7) / 8, 1);
        transition(list, fp.colour, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
        transition(list, fog_scene_.get(), kUav, kSr);
        list->EndQuery(fog_qheap_.get(), D3D12_QUERY_TYPE_TIMESTAMP, 3);
        // ground level: splat, merge, opening (3 cells), closing (5 cells), eased result
        list->SetPipelineState(fog_map_.get());
        if (!maps_hist) map_pass(0, 0, kFogScratchA, kFogScratchA);
        list->SetPipelineState(fog_splat_[ms].get());
        {
            const uint32_t stride = maps_hist ? 32u : 8u;         // 8 x 8 threads; every fourth pixel, or every pixel on the first frame
            list->Dispatch((p.window[2] - p.window[0] + stride - 1) / stride, (p.window[3] - p.window[1] + stride - 1) / stride, 1);
        }
        uav_barrier(list);
        list->EndQuery(fog_qheap_.get(), D3D12_QUERY_TYPE_TIMESTAMP, 6);
        list->SetPipelineState(fog_map_.get());
        map_pass(1, 0, kFogScratchA, kFogScratchA);
        map_pass(2, 3, kFogScratchA, kFogScratchB); map_pass(3, 3, kFogScratchB, kFogScratchA);
        map_pass(4, 3, kFogScratchA, kFogScratchB); map_pass(5, 3, kFogScratchB, kFogScratchA);
        map_pass(4, 5, kFogScratchA, kFogScratchB); map_pass(5, 5, kFogScratchB, kFogScratchA);
        map_pass(2, 5, kFogScratchA, kFogScratchB); map_pass(3, 5, kFogScratchB, kFogScratchA);
        map_pass(6, 0, kFogScratchA, kFogScratchA);
        transition(list, fog_level_.get(), kUav, kSr);
        // wake and sources
        list->EndQuery(fog_qheap_.get(), D3D12_QUERY_TYPE_TIMESTAMP, 7);
        list->SetPipelineState(fog_flow_pso_.get());
        list->Dispatch(fog_n_ / 8, fog_n_ / 8, 1);
        transition(list, fog_flow_[fcur].get(), kUav, kSr);
        // froxels
        list->EndQuery(fog_qheap_.get(), D3D12_QUERY_TYPE_TIMESTAMP, 4);
        if (scene) {
            list->SetComputeRootSignature(rs_fog_rt_.get());
            list->SetComputeRootConstantBufferView(0, b0);
            list->SetComputeRootShaderResourceView(1, scene->tlas);
            list->SetComputeRootShaderResourceView(2, scene->geos);
            list->SetComputeRootShaderResourceView(3, scene->vb);
            list->SetComputeRootShaderResourceView(4, scene->ib);
            list->SetComputeRootConstantBufferView(5, b1);
            list->SetPipelineState(fog_inject_rt_.get());
        } else {
            list->SetPipelineState(fog_inject_ss_[ms].get());
        }
        list->Dispatch((g.x + 3) / 4, (g.y + 3) / 4, (g.z + 3) / 4);
        uav_barrier(list);
        list->EndQuery(fog_qheap_.get(), D3D12_QUERY_TYPE_TIMESTAMP, 5);
        if (scene) bind();
        list->SetPipelineState(fog_integrate_[ms].get());
        list->Dispatch((g.x + 7) / 8, (g.y + 7) / 8, 1);
        uav_barrier(list);
        list->EndQuery(fog_qheap_.get(), D3D12_QUERY_TYPE_TIMESTAMP, 1);
        // apply
        list->SetGraphicsRootSignature(rs_fog_.get());
        list->SetGraphicsRootConstantBufferView(0, b0);
        list->SetGraphicsRootConstantBufferView(1, b1);
        list->SetGraphicsRoot32BitConstants(2, 4, pc, 0);
        list->SetPipelineState(fog_apply_[ms].get());
        list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        list->DrawInstanced(3, 1, 0, 0);
        list->EndQuery(fog_qheap_.get(), D3D12_QUERY_TYPE_TIMESTAMP, 2);
        list->ResolveQueryData(fog_qheap_.get(), D3D12_QUERY_TYPE_TIMESTAMP, 0, kFogQueries, fog_qbuf_[ring].get(), 0);
        fog_recorded_[ring] = true;
        // back to the states the next frame starts from; the flow textures change roles
        transition(list, fog_level_.get(), kSr, kUav);
        transition(list, fog_scene_.get(), kSr, kUav);
        transition(list, fog_flow_[fprev].get(), kSr, kUav);
        fog_flow_cur_ = fprev;
        fog_org_[0] = org[0]; fog_org_[1] = org[1];
        fog_ok_ = true;
        fog_grid_ = g;
        std::memcpy(fog_window_, p.window, sizeof fog_window_);
        ++fog_frame_;
    }

    // No history for the next frame (cut, level change, size change)
    void reset_history() { vol_ok_ = contact_ok_ = false; fog_ok_ = false; }
    const VolumeTimings& timings() const { return timings_; }
    const VolumeTimings& fog_timings() const { return fog_timings_; }     // living fog: volume_ms = every compute pass, apply_ms = the apply pass

private:
    static constexpr int kRing = 4;
    static constexpr uint32_t kQueries = 4;
    struct Grid { uint32_t x = 0, y = 0, z = 0; };
    struct Cb {
        float viewp[4], viewp_prev[4], screen[4], rtsize[4], window[4], jit[4], light_dir[4], up_dir[4], key[4], fogc[4], vol[4], grid[4],
            tune[4], look[4], bank[4], misc[4], contact[4], cstr[4], ext[4];
        float c2p[3][4], v2w[3][4];
        uint32_t srv0[4], u0[4], u1[4];
        float fogt[16][4];
        float light_data[72][4];
    };

    static void check(HRESULT hr, const char* what) {
        if (FAILED(hr)) { char b[96]; std::snprintf(b, sizeof b, "%s failed (0x%08lX)", what, static_cast<unsigned long>(hr)); throw std::runtime_error(b); }
    }
    static D3D12_RESOURCE_DESC buffer_desc(uint64_t size) {
        D3D12_RESOURCE_DESC d{};
        d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; d.Width = size; d.Height = 1; d.DepthOrArraySize = 1; d.MipLevels = 1;
        d.SampleDesc.Count = 1; d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        return d;
    }
    static D3D12_RESOURCE_DESC tex2d_desc(uint32_t w, uint32_t h, DXGI_FORMAT f) {
        D3D12_RESOURCE_DESC d{};
        d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; d.Width = w; d.Height = h; d.DepthOrArraySize = 1; d.MipLevels = 1;
        d.Format = f; d.SampleDesc.Count = 1; d.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        return d;
    }
    static D3D12_RESOURCE_DESC tex3d_desc(uint32_t w, uint32_t h, uint32_t depth) {
        D3D12_RESOURCE_DESC d{};
        d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE3D; d.Width = w; d.Height = h; d.DepthOrArraySize = static_cast<UINT16>(depth); d.MipLevels = 1;
        d.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; d.SampleDesc.Count = 1; d.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        return d;
    }
    Ref<ID3D12Resource> committed(const D3D12_RESOURCE_DESC& d, D3D12_HEAP_TYPE type, D3D12_RESOURCE_STATES state, const char* what) {
        D3D12_HEAP_PROPERTIES hp{}; hp.Type = type;
        Ref<ID3D12Resource> r;
        check(dev_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, state, nullptr, __uuidof(ID3D12Resource), reinterpret_cast<void**>(r.put())), what);
        return r;
    }
    uint8_t* map(Ref<ID3D12Resource>& r, uint64_t size) {
        r = committed(buffer_desc((size + 255) / 256 * 256), D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, "volume upload");
        void* q = nullptr;
        check(r->Map(0, nullptr, &q), "Map");
        return static_cast<uint8_t*>(q);
    }
    Ref<ID3D12PipelineState> compute(const uint8_t* code, size_t n) {
        D3D12_COMPUTE_PIPELINE_STATE_DESC d{};
        d.pRootSignature = rs_.get(); d.CS = {code, n};
        Ref<ID3D12PipelineState> p;
        check(dev_->CreateComputePipelineState(&d, __uuidof(ID3D12PipelineState), reinterpret_cast<void**>(p.put())), "volume compute pipeline");
        return p;
    }
    // full-screen triangle, dual-source blend into one RGBA8 target: dst * mul + add
    Ref<ID3D12PipelineState> graphics(ID3D12RootSignature* rs, const uint8_t* vs, size_t nvs, const uint8_t* ps, size_t nps, uint32_t samples = 1) {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC d{};
        d.pRootSignature = rs;
        d.VS = {vs, nvs};
        d.PS = {ps, nps};
        D3D12_RENDER_TARGET_BLEND_DESC& b = d.BlendState.RenderTarget[0];
        b.BlendEnable = TRUE; b.BlendOp = b.BlendOpAlpha = D3D12_BLEND_OP_ADD;
        b.SrcBlend = D3D12_BLEND_ONE; b.DestBlend = D3D12_BLEND_SRC1_COLOR;
        b.SrcBlendAlpha = D3D12_BLEND_ZERO; b.DestBlendAlpha = D3D12_BLEND_ONE;
        b.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        d.SampleMask = ~0u;
        d.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID; d.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        d.RasterizerState.DepthClipEnable = TRUE;
        d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        d.NumRenderTargets = 1; d.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
        d.SampleDesc.Count = samples;
        Ref<ID3D12PipelineState> p;
        check(dev_->CreateGraphicsPipelineState(&d, __uuidof(ID3D12PipelineState), reinterpret_cast<void**>(p.put())), "volume apply pipeline");
        return p;
    }
    D3D12_CPU_DESCRIPTOR_HANDLE cpu(uint32_t i) const { auto h = heap_->GetCPUDescriptorHandleForHeapStart(); h.ptr += static_cast<SIZE_T>(i) * inc_; return h; }
    static void uav_barrier(ID3D12GraphicsCommandList* cmd) {
        D3D12_RESOURCE_BARRIER b{}; b.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV; b.UAV.pResource = nullptr;
        cmd->ResourceBarrier(1, &b);
    }
    // the results of the frame that used this ring entry four executions ago (finished: the renderer keeps two in flight)
    void read_timings(ID3D12CommandQueue* queue) {
        const uint32_t ring = static_cast<uint32_t>((frame_ + 2) % kRing);     // two executions back
        if (!recorded_[ring] || !queue) return;
        UINT64 freq = 0;
        uint64_t* t = nullptr;
        D3D12_RANGE rr{0, 8 * kQueries};
        if (FAILED(queue->GetTimestampFrequency(&freq)) || !freq || FAILED(qbuf_[ring]->Map(0, &rr, reinterpret_cast<void**>(&t)))) return;
        const double k = 1000.0 / static_cast<double>(freq);
        if (t[1] >= t[0] && t[2] >= t[1] && t[3] >= t[2] && (t[3] - t[0]) * k < 1000.0) {
            timings_.volume_ms = (t[1] - t[0]) * k; timings_.contact_ms = (t[2] - t[1]) * k; timings_.apply_ms = (t[3] - t[2]) * k;
        }
        // GDL_SCENE_FOG_TIMING (tools only): the timings of every frame on stderr
        static const bool vol_timing = std::getenv("GDL_SCENE_FOG_TIMING") != nullptr;
        if (vol_timing) std::fprintf(stderr, "vol timing: volume %.4f contact %.4f apply %.4f\n", timings_.volume_ms, timings_.contact_ms, timings_.apply_ms);
        D3D12_RANGE wr{0, 0};
        qbuf_[ring]->Unmap(0, &wr);
    }

    static void norm3(float v[3]) { const float l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); if (l > 1e-9f) { v[0] /= l; v[1] /= l; v[2] /= l; } }

    Grid fill_constants(Cb& cb, const VolumeParams& p, uint32_t ring) {
        (void)ring;
        static const bool vol_debug = std::getenv("GDL_SCENE_VOL_DEBUG") != nullptr;   // diagnostic launch switch: read once, not per frame
        std::memcpy(cb.viewp, p.viewp, 16);
        std::memcpy(cb.viewp_prev, p.viewp_prev, 16);
        std::memcpy(cb.screen, p.screen, 16);
        cb.screen[3] = static_cast<float>(frame_ & 0xFFFF);
        cb.rtsize[0] = static_cast<float>(w_); cb.rtsize[1] = static_cast<float>(h_); cb.rtsize[2] = 1.0f / w_; cb.rtsize[3] = 1.0f / h_;
        for (int k = 0; k < 4; ++k) cb.window[k] = static_cast<float>(p.window[k]);
        cb.jit[0] = p.jitter[0]; cb.jit[1] = p.jitter[1]; cb.jit[2] = p.prev_jitter[0]; cb.jit[3] = p.prev_jitter[1];
        // key light and world up in view space: the convention of RtLighting (C-path shading, turned to come from above,
        // at least 35 degrees above the horizon)
        int ax = 0;
        for (int k = 1; k < 3; ++k) if (std::fabs(p.cam_y_world[k]) > std::fabs(p.cam_y_world[ax])) ax = k;
        const float sgn = p.cam_y_world[ax] >= 0 ? 1.0f : -1.0f;
        float up[3] = {p.view_rot[0 * 3 + ax] * sgn, p.view_rot[1 * 3 + ax] * sgn, p.view_rot[2 * 3 + ax] * sgn};
        norm3(up);
        float ld[3];   // world direction of the game's directional light, rotated into the view (as RtLighting)
        for (int r = 0; r < 3; ++r) ld[r] = p.view_rot[r * 3 + 0] * p.light_vec[0] + p.view_rot[r * 3 + 1] * p.light_vec[1] + p.view_rot[r * 3 + 2] * p.light_vec[2];
        norm3(ld);
        if (!(std::fabs(ld[0]) + std::fabs(ld[1]) + std::fabs(ld[2]) > 0.5f)) { ld[0] = up[0]; ld[1] = up[1]; ld[2] = up[2]; }
        float e = ld[0] * up[0] + ld[1] * up[1] + ld[2] * up[2];
        if (e < 0) { for (float& x : ld) x = -x; e = -e; }
        const float min_e = 0.574f;
        if (e < min_e) {
            float hz[3] = {ld[0] - up[0] * e, ld[1] - up[1] * e, ld[2] - up[2] * e};
            norm3(hz);
            const float ce = std::sqrt(1.0f - min_e * min_e);
            for (int k = 0; k < 3; ++k) ld[k] = hz[k] * ce + up[k] * min_e;
        }
        const float s = std::max(p.scene_scale, 0.5f);
        cb.light_dir[0] = ld[0]; cb.light_dir[1] = ld[1]; cb.light_dir[2] = ld[2]; cb.light_dir[3] = 0.035f;
        cb.up_dir[0] = up[0]; cb.up_dir[1] = up[1]; cb.up_dir[2] = up[2]; cb.up_dir[3] = s;

        const VolumeLook look = volume_look(p.realm);
        const int lv = std::clamp(p.volume, 0, 3);
        // key light: the game's own direct term (lit scale x intensity), as a white scatter source
        const float kd = std::clamp(p.shade[0] * p.light_intensity / 255.0f, 0.0f, 1.0f);
        // 2026-11-26: 0.10 -> 0.035. The key light reaches every froxel, so its scatter is a uniform veil; the frame goes through the
        // game's DAC gamma (about 1.7) afterwards, which turns a small add in the dark into a large lift of every black
        const float key_gain = 0.035f * look.key;
        cb.key[0] = cb.key[1] = cb.key[2] = kd * key_gain; cb.key[3] = s * 30.0f;
        cb.fogc[0] = p.fog_rgb[0]; cb.fogc[1] = p.fog_rgb[1]; cb.fogc[2] = p.fog_rgb[2]; cb.fogc[3] = p.fog_on ? 1.0f : 0.0f;
        // grid: tier sets the resolution; the aspect follows the 3D window
        static const uint32_t gx_of[4] = {0, 80, 128, 192}, gz_of[4] = {0, 24, 40, 64}, rays_of[4] = {0, 1, 2, 3};
        Grid g;
        if (lv > 0) {
            const float ww = static_cast<float>(std::max(1u, p.window[2] - p.window[0])), wh = static_cast<float>(std::max(1u, p.window[3] - p.window[1]));
            g.x = gx_of[lv];
            g.y = static_cast<uint32_t>(std::clamp(std::lround(g.x * wh / ww), 8l, static_cast<long>(kMaxGridY)));
            g.z = gz_of[lv];
        }
        const float near_z = std::max(p.screen[2], 1.0f);
        const float ref = std::clamp(p.ref_depth > 0.0f ? p.ref_depth : s * 20.0f, 30.0f, 800.0f);
        const float far_z = std::clamp(ref * 3.0f, near_z * 8.0f, 1500.0f);
        cb.ext[0] = ref;
        cb.ext[1] = s * 1.2f;      // PSContactSS: reach of the horizon ambient occlusion (as the ray-traced AO, rt_world_policy.h)
        cb.vol[0] = static_cast<float>(lv); cb.vol[1] = static_cast<float>(g.z); cb.vol[2] = near_z; cb.vol[3] = far_z;
        if (vol_debug)
            std::fprintf(stderr, "volume: tier %d grid %ux%ux%u range %.1f..%.1f scale %.2f key %.3f lights %u realm %d fog %d floor %d y %.1f ref %.1f raw %.1f\n", lv, g.x, g.y, g.z, near_z, far_z, s, kd,
                         p.light_count, p.realm, p.fog_on ? 1 : 0, p.has_floor ? 1 : 0, p.floor_y, ref, p.ref_depth);
        if (vol_debug)
            for (uint32_t i = 0; i < std::min<uint32_t>(p.light_count, 24); ++i)
                std::fprintf(stderr, "  light %u pos %.1f %.1f %.1f range %.1f rgb %.2f %.2f %.2f energy %.2f\n", i, p.lights[i].position_range[0], p.lights[i].position_range[1],
                             p.lights[i].position_range[2], p.lights[i].position_range[3], p.lights[i].color_intensity[0], p.lights[i].color_intensity[1],
                             p.lights[i].color_intensity[2], p.lights[i].color_intensity[3]);
        cb.grid[0] = static_cast<float>(g.x); cb.grid[1] = static_cast<float>(g.y);
        cb.grid[2] = g.x ? 1.0f / g.x : 0.0f; cb.grid[3] = g.y ? 1.0f / g.y : 0.0f;
        static const float tier_gain[4] = {0, 1.6f, 1.6f, 1.6f};   // 5.0 until 2026-11-26: the haze sat at its cap everywhere (a uniform milky lift)   // tuned in the art pass (docs/raytracing.md)
        cb.tune[0] = look.density; cb.tune[1] = look.gain * tier_gain[lv]; cb.tune[2] = look.anisotropy; cb.tune[3] = look.air_tau * 0.55f;
        cb.look[0] = look.tint[0]; cb.look[1] = look.tint[1]; cb.look[2] = look.tint[2]; cb.look[3] = 0.35f;   // extinction share of the density
        // 2026-11-26: the ground banks at half their authored strength; at full strength they veiled every character standing in them
        cb.bank[0] = p.has_floor ? look.bank * 0.5f : 0.0f; cb.bank[1] = look.bank_height * std::max(s, ref * 0.04f); cb.bank[2] = p.floor_y; cb.bank[3] = p.time;
        const bool dims_same = last_grid_.x == g.x && last_grid_.y == g.y && last_grid_.z == g.z &&
                               std::memcmp(last_window_, p.window, sizeof last_window_) == 0;
        const unsigned hist = p.history_valid ? ((lv > 0 && vol_ok_ && dims_same ? 1u : 0u) | (p.contact > 0 && contact_ok_ ? 2u : 0u)) : 0u;
        cb.misc[0] = static_cast<float>(std::min<uint32_t>(p.light_count, 24)); cb.misc[1] = static_cast<float>(hist);
        cb.misc[2] = static_cast<float>(rays_of[lv]); cb.misc[3] = static_cast<float>(p.debug);
        // contact: shadow length, occlusion length (scene radii), overall strength; per-receiver strengths
        const int cl = std::clamp(p.contact, 0, 2);
        cb.contact[0] = static_cast<float>(cl); cb.contact[1] = s * 0.9f; cb.contact[2] = s * 0.55f; cb.contact[3] = cl >= 2 ? 1.0f : 0.8f;
        cb.cstr[0] = 0.55f; cb.cstr[1] = 0.40f; cb.cstr[2] = 0.60f; cb.cstr[3] = 0.50f;
        // current view -> previous view, view -> world
        std::memcpy(cb.c2p, p.cur_to_prev, sizeof cb.c2p);
        std::memcpy(cb.v2w, p.view_to_world, sizeof cb.v2w);
        const uint32_t cur = static_cast<uint32_t>(frame_ & 1), prv = cur ^ 1;
        cb.srv0[0] = p.srv_depth; cb.srv0[1] = p.srv_gbuf; cb.srv0[2] = p.srv_albedo; cb.srv0[3] = p.srv_motion;
        cb.u0[0] = first_ + prv; cb.u0[1] = first_ + cur; cb.u0[2] = first_ + 2; cb.u0[3] = first_ + 3;
        cb.u1[0] = first_ + 4; cb.u1[1] = first_ + 5 + prv; cb.u1[2] = first_ + 5 + cur; cb.u1[3] = p.srv_material;
        for (int k = 0; k < 64; ++k) cb.fogt[k >> 2][k & 3] = static_cast<float>(p.fog_table[k]);
        std::memset(cb.light_data, 0, sizeof cb.light_data);
        for (uint32_t i = 0; i < std::min<uint32_t>(p.light_count, 24); ++i) {
            std::memcpy(cb.light_data[i * 3 + 0], p.lights[i].position_range, 16);
            std::memcpy(cb.light_data[i * 3 + 1], p.lights[i].direction_kind, 16);
            std::memcpy(cb.light_data[i * 3 + 2], p.lights[i].color_intensity, 16);
            if (cb.light_data[i * 3 + 0][3] > 0.0f) cb.light_data[i * 3 + 0][3] *= 2.5f;     // the effect's light reaches twice as far (RtLighting)
            float* rgb = cb.light_data[i * 3 + 2];
            const float peak = std::max({rgb[0], rgb[1], rgb[2]});
            if (peak > 1e-4f) for (int k = 0; k < 3; ++k) rgb[k] /= peak;
            // [lightfix] the game's fade (pre-lit scale of the shade globals, 255 = full): a faded or dimmed world dims the glow of
            // the lights in the haze as well (the key light above already follows the lit scale)
            if (const float fade = std::clamp(p.shade[2] / 255.0f, 0.0f, 1.0f); fade < 1.0f) rgb[3] *= fade;
        }
        return g;
    }

    uint32_t w_, h_;
    ID3D12Device* dev_ = nullptr;
    ID3D12DescriptorHeap* heap_;
    uint32_t first_, inc_ = 0;
    Ref<ID3D12RootSignature> rs_, rs_ss_;
    Ref<ID3D12PipelineState> inject_, integrate_, contact_raw_, contact_temporal_, apply_, contact_ss_;
    Ref<ID3D12Resource> vol_[3], coldepth_, contact_[3];
    Ref<ID3D12Resource> cb_[kRing], qbuf_[kRing];
    uint8_t* cb_p_[kRing] = {};
    bool recorded_[kRing] = {};
    Ref<ID3D12QueryHeap> qheap_;
    uint64_t frame_ = 0;
    bool vol_ok_ = false, contact_ok_ = false;
    Grid last_grid_;
    uint32_t last_window_[4] = {};
    VolumeTimings timings_;

    // ---------------------------------------------------------------- living fog (execute_fog)
    // descriptor slots after first_ (UAV / SRV pairs where a pass samples the texture)
    enum : uint32_t { kFogAcc = 8, kFogCand, kFogScratchA, kFogScratchB, kFogLevelUav, kFogLevelSrv, kFogFlowUav, kFogFlowSrv, kFogFlow1Uav, kFogFlow1Srv,
                      kFogNoiseUav, kFogNoiseSrv, kFogSceneUav, kFogSceneSrv, kFogColourSrv, kFogBrightUav };   // 8..23
    static constexpr uint32_t kFogQueries = 8;       // start, end of the compute passes, end of the apply pass; GDL_SCENE_FOG_TIMING: picture grids, maps and flow, inject
    struct CbFog {                  // FogFrame of rt_fog.hlsl
        float lf[4], map[4], org[4], floor[4], ground[4], air[4], amb[4], tint[4], cap[4], scale[4], off_air[4], off_gnd[4], off_ev[4], noise[4], mist[4], wind[4], dbg[4], counts[4], scene[4], art[4], mist2[4], glow[4];
        float day[4], cloud[4], cloud2[4], cloud3[4];     // art pass 3
        float smoke[16][4];                               // smoke pass: bounding sphere of each source's smoke (lf_smoke)
        uint32_t u0[4], u1[4], u2[4], u3[4];
        float actor[32][4], blast[16][4], src[32][4];
        uint32_t bn[1024];
    };
    static void transition(ID3D12GraphicsCommandList* cmd, ID3D12Resource* r, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
        D3D12_RESOURCE_BARRIER b{};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource = r; b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        b.Transition.StateBefore = from; b.Transition.StateAfter = to;
        cmd->ResourceBarrier(1, &b);
    }
    Ref<ID3D12PipelineState> fog_compute(ID3D12RootSignature* rs, const uint8_t* code, size_t n) {
        D3D12_COMPUTE_PIPELINE_STATE_DESC d{};
        d.pRootSignature = rs; d.CS = {code, n};
        Ref<ID3D12PipelineState> p;
        check(dev_->CreateComputePipelineState(&d, __uuidof(ID3D12PipelineState), reinterpret_cast<void**>(p.put())), "living fog compute pipeline");
        return p;
    }
    Ref<ID3D12Resource> fog_tex2d(uint32_t w, uint32_t h, DXGI_FORMAT f, uint32_t uav_slot, D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_UNORDERED_ACCESS) {
        Ref<ID3D12Resource> r = committed(tex2d_desc(w, h, f), D3D12_HEAP_TYPE_DEFAULT, state, "living fog map");
        D3D12_UNORDERED_ACCESS_VIEW_DESC u{};
        u.Format = f; u.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
        dev_->CreateUnorderedAccessView(r.get(), nullptr, &u, cpu(first_ + uav_slot));
        return r;
    }
    // objects of the living fog, on first use (nothing of it exists while the option is off)
    void ensure_fog(const FogParams& fp, bool rt) {
        const uint32_t ms = fp.samples > 1 ? 1u : 0u;
        if (!fog_made_) {
            fog_n_ = fp.level >= 2 ? 192u : 128u;
            check(dev_->CreateRootSignature(0, kFogCSFogMap, sizeof kFogCSFogMap, __uuidof(ID3D12RootSignature), reinterpret_cast<void**>(rs_fog_.put())), "living fog root signature");
            fog_noise_init_ = fog_compute(rs_fog_.get(), kFogCSFogNoiseInit, sizeof kFogCSFogNoiseInit);
            fog_map_ = fog_compute(rs_fog_.get(), kFogCSFogMap, sizeof kFogCSFogMap);
            fog_flow_pso_ = fog_compute(rs_fog_.get(), kFogCSFogFlow, sizeof kFogCSFogFlow);
            const D3D12_RESOURCE_STATES sr = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
            fog_acc_ = fog_tex2d(fog_n_, fog_n_, DXGI_FORMAT_R32_UINT, kFogAcc);
            fog_cand_ = fog_tex2d(fog_n_, fog_n_, DXGI_FORMAT_R32G32B32A32_FLOAT, kFogCand);
            fog_scratch_[0] = fog_tex2d(fog_n_, fog_n_, DXGI_FORMAT_R32G32B32A32_FLOAT, kFogScratchA);
            fog_scratch_[1] = fog_tex2d(fog_n_, fog_n_, DXGI_FORMAT_R32G32B32A32_FLOAT, kFogScratchB);
            fog_level_ = fog_tex2d(fog_n_, fog_n_, DXGI_FORMAT_R32G32B32A32_FLOAT, kFogLevelUav);
            dev_->CreateShaderResourceView(fog_level_.get(), nullptr, cpu(first_ + kFogLevelSrv));
            fog_flow_[0] = fog_tex2d(fog_n_, fog_n_, DXGI_FORMAT_R16G16B16A16_FLOAT, kFogFlowUav);
            fog_flow_[1] = fog_tex2d(fog_n_, fog_n_, DXGI_FORMAT_R16G16B16A16_FLOAT, kFogFlow1Uav, sr);       // "previous" of the first frame (not read: no history)
            dev_->CreateShaderResourceView(fog_flow_[0].get(), nullptr, cpu(first_ + kFogFlowSrv));
            dev_->CreateShaderResourceView(fog_flow_[1].get(), nullptr, cpu(first_ + kFogFlow1Srv));
            fog_flow_cur_ = 0;
            fog_scene_ = fog_tex2d(32, 32, DXGI_FORMAT_R16G16B16A16_FLOAT, kFogSceneUav);
            fog_bright_ = fog_tex2d((w_ + 1) / 2, (h_ + 1) / 2, DXGI_FORMAT_R32_FLOAT, kFogBrightUav);      // art pass: glowing art (R32: a typed UAV load of R16 through RWTexture2D<float> read garbage)
            dev_->CreateShaderResourceView(fog_scene_.get(), nullptr, cpu(first_ + kFogSceneSrv));
            {
                D3D12_RESOURCE_DESC d = tex3d_desc(64, 64, 64);
                d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
                fog_noise_ = committed(d, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, "living fog noise");
                D3D12_UNORDERED_ACCESS_VIEW_DESC u{};
                u.Format = d.Format; u.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE3D; u.Texture3D.WSize = 64;
                dev_->CreateUnorderedAccessView(fog_noise_.get(), nullptr, &u, cpu(first_ + kFogNoiseUav));
                dev_->CreateShaderResourceView(fog_noise_.get(), nullptr, cpu(first_ + kFogNoiseSrv));
                fog_noise_ready_ = false;
            }
            for (int i = 0; i < kRing; ++i) {
                cbf0_p_[i] = map(cbf0_[i], sizeof(Cb));
                cbf1_p_[i] = map(cbf1_[i], sizeof(CbFog));
                fog_qbuf_[i] = committed(buffer_desc(8 * kFogQueries), D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST, "living fog query buffer");
            }
            D3D12_QUERY_HEAP_DESC qh{};
            qh.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP; qh.Count = kFogQueries;
            check(dev_->CreateQueryHeap(&qh, __uuidof(ID3D12QueryHeap), reinterpret_cast<void**>(fog_qheap_.put())), "living fog query heap");
            fog_made_ = true;
        }
        if (!fog_apply_[ms].get()) {
            fog_scene_pso_[ms] = ms ? fog_compute(rs_fog_.get(), kFogCSFogSceneMS, sizeof kFogCSFogSceneMS) : fog_compute(rs_fog_.get(), kFogCSFogScene, sizeof kFogCSFogScene);
            fog_bright_pso_[ms] = ms ? fog_compute(rs_fog_.get(), kFogCSFogBrightMS, sizeof kFogCSFogBrightMS) : fog_compute(rs_fog_.get(), kFogCSFogBright, sizeof kFogCSFogBright);
            fog_splat_[ms] = ms ? fog_compute(rs_fog_.get(), kFogCSFogSplatMS, sizeof kFogCSFogSplatMS) : fog_compute(rs_fog_.get(), kFogCSFogSplat, sizeof kFogCSFogSplat);
            fog_integrate_[ms] = ms ? fog_compute(rs_fog_.get(), kFogCSFogIntegrateMS, sizeof kFogCSFogIntegrateMS)
                                    : fog_compute(rs_fog_.get(), kFogCSFogIntegrate, sizeof kFogCSFogIntegrate);
            fog_apply_[ms] = ms ? graphics(rs_fog_.get(), kFogVSFogApply, sizeof kFogVSFogApply, kFogPSFogApplyMS, sizeof kFogPSFogApplyMS, fp.samples)
                                : graphics(rs_fog_.get(), kFogVSFogApply, sizeof kFogVSFogApply, kFogPSFogApply, sizeof kFogPSFogApply);
        }
        if (rt && !fog_inject_rt_.get()) {
            check(dev_->CreateRootSignature(0, kFogCSFogInject, sizeof kFogCSFogInject, __uuidof(ID3D12RootSignature), reinterpret_cast<void**>(rs_fog_rt_.put())), "living fog root signature (rays)");
            fog_inject_rt_ = fog_compute(rs_fog_rt_.get(), kFogCSFogInject, sizeof kFogCSFogInject);
        }
        if (!rt && !fog_inject_ss_[ms].get())
            fog_inject_ss_[ms] = ms ? fog_compute(rs_fog_.get(), kFogCSFogInjectSSMS, sizeof kFogCSFogInjectSSMS)
                                    : fog_compute(rs_fog_.get(), kFogCSFogInjectSS, sizeof kFogCSFogInjectSS);
        if (fog_colour_ != fp.colour) {               // once: the picture belongs to the renderer for its whole life
            D3D12_SHADER_RESOURCE_VIEW_DESC sd{};
            sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM; sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            sd.ViewDimension = ms ? D3D12_SRV_DIMENSION_TEXTURE2DMS : D3D12_SRV_DIMENSION_TEXTURE2D;
            if (!ms) sd.Texture2D.MipLevels = 1;
            dev_->CreateShaderResourceView(fp.colour, &sd, cpu(first_ + kFogColourSrv));
            fog_colour_ = fp.colour;
        }
    }
    void read_fog_timings(ID3D12CommandQueue* queue) {
        const uint32_t ring = static_cast<uint32_t>((fog_frame_ + 2) % kRing);     // two executions back
        if (!fog_recorded_[ring] || !queue) return;
        UINT64 freq = 0;
        uint64_t* t = nullptr;
        D3D12_RANGE rr{0, 8 * kFogQueries};
        if (FAILED(queue->GetTimestampFrequency(&freq)) || !freq || FAILED(fog_qbuf_[ring]->Map(0, &rr, reinterpret_cast<void**>(&t)))) return;
        const double k = 1000.0 / static_cast<double>(freq);
        if (t[1] >= t[0] && t[2] >= t[1] && (t[2] - t[0]) * k < 1000.0) { fog_timings_.volume_ms = (t[1] - t[0]) * k; fog_timings_.apply_ms = (t[2] - t[1]) * k; }
        // GDL_SCENE_FOG_TIMING (tools only): the two timings of every frame on stderr (compute passes, apply pass)
        static const bool fog_timing = std::getenv("GDL_SCENE_FOG_TIMING") != nullptr;
        if (fog_timing)
            std::fprintf(stderr, "fog timing: froxel %.4f apply %.4f (grids %.4f maps %.4f inject %.4f integrate %.4f; splat %.4f level %.4f flow %.4f)\n", fog_timings_.volume_ms, fog_timings_.apply_ms,
                         (t[3] - t[0]) * k, (t[4] - t[3]) * k, (t[5] - t[4]) * k, (t[1] - t[5]) * k, (t[6] - t[3]) * k, (t[7] - t[6]) * k, (t[4] - t[7]) * k);
        D3D12_RANGE wr{0, 0};
        fog_qbuf_[ring]->Unmap(0, &wr);
    }

    bool fog_made_ = false, fog_ok_ = false, fog_noise_ready_ = false;
    uint32_t fog_n_ = 128, fog_flow_cur_ = 0;
    int fog_cell_level_ = 0, fog_org_[2] = {0, 0};
    float fog_base_y_ = 0.0f;
    uint64_t fog_frame_ = 0;
    Grid fog_grid_;
    uint32_t fog_window_[4] = {};
    ID3D12Resource* fog_colour_ = nullptr;
    Ref<ID3D12RootSignature> rs_fog_, rs_fog_rt_;
    Ref<ID3D12PipelineState> fog_noise_init_, fog_map_, fog_flow_pso_, fog_inject_rt_, fog_scene_pso_[2], fog_bright_pso_[2], fog_splat_[2], fog_inject_ss_[2], fog_integrate_[2], fog_apply_[2];
    Ref<ID3D12Resource> fog_acc_, fog_cand_, fog_scratch_[2], fog_level_, fog_flow_[2], fog_scene_, fog_noise_, fog_bright_;
    Ref<ID3D12Resource> cbf0_[kRing], cbf1_[kRing], fog_qbuf_[kRing];
    uint8_t* cbf0_p_[kRing] = {};
    uint8_t* cbf1_p_[kRing] = {};
    bool fog_recorded_[kRing] = {};
    CbFog fog_cb_;
    Ref<ID3D12QueryHeap> fog_qheap_;
    VolumeTimings fog_timings_;
};

} // namespace gdl::rt
