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
#include <cstddef>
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
    case 1:  l.density = 1.00f; l.gain = 1.00f; l.anisotropy = 0.55f; l.tint[0] = 1.00f; l.tint[1] = 0.93f; l.tint[2] = 0.82f; l.air_tau = 0.10f; break;                      // castle: torchlit dust
    case 2:  l.density = 1.00f; l.gain = 0.60f; l.anisotropy = 0.42f; l.tint[0] = 1.00f; l.tint[1] = 0.80f; l.tint[2] = 0.62f; l.air_tau = 0.12f; l.bank = 0.35f; break;     // mountain: haze lit by lava
    case 3:  l.density = 0.80f; l.gain = 1.10f; l.anisotropy = 0.62f; l.tint[0] = 1.00f; l.tint[1] = 0.92f; l.tint[2] = 0.74f; l.air_tau = 0.12f; l.key = 1.3f; break;       // desert: sun shafts in dust
    case 4:  l.density = 1.00f; l.gain = 0.75f; l.anisotropy = 0.62f; l.tint[0] = 0.90f; l.tint[1] = 1.00f; l.tint[2] = 0.82f; l.air_tau = 0.10f; l.bank = 0.55f; l.key = 1.2f; break;   // forest: ground mist, canopy shafts
    case 5:  l.density = 1.00f; l.gain = 1.00f; l.anisotropy = 0.58f; l.tint[0] = 1.00f; l.tint[1] = 0.90f; l.tint[2] = 0.78f; l.air_tau = 0.12f; break;                      // temple: golden incense shafts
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
    int god_rays = 0;               // 0 off, 1 standard, 2 high (crepuscular sun/moon volumetric shafts)
    float god_ray_dir[3] = {0, 1, 0}; // view-space unit direction towards sun/moon
    float god_ray_rgb[3] = {1, 1, 1}; // shaft tint
    float god_ray_strength = 0.0f;
};

// The ray-traced scene of the frame (RtLighting accessors); tlas 0 = none
struct VolumeScene {
    D3D12_GPU_VIRTUAL_ADDRESS tlas = 0, geos = 0, vb = 0, ib = 0;
};

struct VolumeTimings { double volume_ms = 0, contact_ms = 0, apply_ms = 0; };

// ---------------------------------------------------------------- living fog (GDL_SCENE_LIVING_FOG, docs/NEXTGEN_OPTIONS_fog.md)
// Per-realm look of the living fog, on top of VolumeLook (which keeps the scatter gain, anisotropy, tint and key shafts).
struct FogLook {
    float ground = 0.62f;         // ground layer: optical depth of a full bank seen straight down
    float ground_height = 1.85f;  // its height in world units (the rolling top reaches ~1.65 of it in the banks)
    float ground_cap = 0.40f;     // opacity the ground layer never exceeds (enemies, traps and pickups stay readable)
    float cover = 0.58f;          // share of level floor the banks cover, 0..1 (pits below the ground level stay filled)
    float wisp = 0.94f;           // contrast of the filigree tendrils inside it, 0..1
    float air = 1.75f;            // air density scale
    float air_height = 15.0f;     // scale height of the air haze above the ground level (world units)
    float air_contrast = 3.0f;    // contrast of the drifting curtains of the air
    float ambient = 1.50f;        // lit-surround paleness multiplier (balanced so mist glows organically, never chalky milk)
    float mist[3] = {0.84f, 0.91f, 1.04f};   // colour of the mist under white light
    float wind_speed = 1.0f;      // world units per second
    float wind_angle = 0.6f;      // direction in the ground plane, radians
    float source = 1.0f;          // strength of the local sources
    float pale_dark = 1.35f;      // how much paler than a dark surround the ground mist lies
    float graze = 0.35f;          // share of the ground layer left at a grazing view (17 degrees; full from 67 degrees up)
    float glow_air = 0.28f;       // soft limit of the lights' glow in the air (brightness added; less where the picture is lit)
    float glow_ground = 0.42f;    // ... and in the ground layer
    float art_clear = 0.85f;      // share of the ground layer cleared over glowing art (fire rings, runes, gems; 0 = none)
    float mist2[3] = {1, 1, 1};   // second hue of the ground mist (multiplier, normalised to luminance 1 when set) ...
    float mist2_mix = 0.0f;       // ... and how far the slow banks swing to it (0 = one colour)
    float shadow_mist[3] = {0.68f, 0.82f, 1.26f}; // cool gothic nocturnal hue in unlit shadows (normalised to luminance 1)
    float dark_floor = 0.010f;    // subtle spectral moonlight floor in deep unlit rooms so tendrils read over dark stone
    float air_glow_k = 1.25f;     // scale of the lights' scatter in the air (Underworld embers, dungeon torches)
    float air_pale = 1.08f;       // how much paler than what lies behind them the air's banks are (smoky realms less)
    float key_bound = 0.55f;      // the key light in the fog never brighter than this x the picture round it
    float glow_core = 0.16f;      // core of the lights' inverse-square glow fall-off (share of the glow's reach) ...
    float glow_gain = 1.75f;      // ... its gain ...
    float glow_hole = 0.12f;      // ... and the share of the reach where it is held back (the emitter's own art glows there)
    float glow_rel = 1.35f;       // glow limit relative to surround brightness (with dark-room floor in shader)
    float glow_card = 0.58f;      // scale of the glow of lights that sit on a flame card (torches, braziers, lanterns)
    float glow_art = 0.72f;       // ... and on other small glowing art (a pixie, hand glows, spell cards)
    float pool_raise = 1.24f;     // how far the mist in a pool of light is raised towards the floor under it
    float air_max = 0.16f;        // most the air may take of the picture
    // Daylight & open lit places get airy depth, never a milky lift:
    float day_pale = 1.12f;       // paleness of the mist over a daylit floor (0 = off)
    float day_near = 1.0f;        // share of the ground layer left before the scene's focus (1 = all)
    float haze = 0.25f;           // aerial haze: the air's light thins before the focus and grows beyond it (0 = even)
    float air_floor = 0.10f;      // density of the air between its banks (of the mean)
    float air_cap = 0.065f;       // soft limit of the air's ambient light
    // cloud wisps (sky decks): two sheets anchored to the heroes' floor, drifting with the wind
    float cloud = 0.0f;           // opacity of the lower sheet, under the decks (0 = no clouds)
    float cloud_level = 1.4f;     // their light against the brightest of the picture (sunlit white, at most 0.92)
    float cloud_below = 6.0f;     // depth of the lower sheet under the floor (units)
    float cloud_above = 3.5f;     // height of the upper sheet over the floor (units; over the heroes' heads)
    float cloud_upper = 0.3f;     // the upper sheet's share of the opacity (thin: the wisps cross the decks without hiding anyone)
    float cloud_cover = 0.50f;    // noise threshold of the wisps (lower = more of the sky covered)
    float cloud_size = 40.0f;     // units per noise tile (size of the banks)
    float cloud_far = 1.4f;       // the lower sheet shows where the surface lies beyond this x the focus depth (the island, a lower deck stay clear)
    bool sky_lake = false;        // K1/K2 can frame a distant island while the hero is airborne
    bool sky_decks = false;       // K3/K4 have a painted cloud sea far below the playable decks
    float glow_nort = 0.85f;      // the lights' glow limits without a ray-traced scene
    float plume = 1.0f;           // thin wisps rising from fires, crypts and lava, leaning with the shared wind (0 = none)
    float swamp = 1.0f;           // stagnant water (FogSourceKind::Swamp) tints the ground mist round it
    float swamp_col[3] = {0.54f, 1.18f, 0.44f};
    float tint = 1.15f;           // scale of every source's tint (FogTint) in this realm
    int realm = -1;
    float flash = 1.0f;
    uint32_t footstep = 0;
    // mist pass (2026-12-07): the ground mist is a body of mist with a height fall-off instead of a slab with a top
    float rise = 0.62f;           // its scale height, x ground_height (it thins by e every rise x ground_height units up)
    float even = 0.26f;           // share of the mist left in the lanes between its banks (0 = bare floor there, 1 = one even sheet)
    float shelter = 0.35f;        // extra mist against walls, in corners and under ledges, where the air is still
    float stir = 1.0f;            // how far mist that was stirred (a hero running through it, a blast) is kicked up
};
// Curated Dark Gothic Fantasy Living Fog profiles per realm and stage (level = 0x8021CBE8 & 255, -1 = unknown).
// Direct, calibrated optical depths and caps (no stacked post-multipliers) so every bank preserves its curling tendrils,
// shadow-to-torch chiaroscuro, sunken pit pooling, and crisp enemy/pickup readability.
inline FogLook fog_look(int realm, int level = -1) {
    FogLook l;
    const auto set = [&](float ground, float height, float cap, float cover, float r, float g, float b, float wind, float angle) {
        l.ground = ground; l.ground_height = height; l.ground_cap = cap; l.cover = cover;
        l.mist[0] = r; l.mist[1] = g; l.mist[2] = b; l.wind_speed = wind; l.wind_angle = angle;
    };
    const auto hue2 = [&](float r, float g, float b, float mix) { l.mist2[0] = r; l.mist2[1] = g; l.mist2[2] = b; l.mist2_mix = mix; };
    const auto shd = [&](float r, float g, float b, float dfloor) {
        l.shadow_mist[0] = r; l.shadow_mist[1] = g; l.shadow_mist[2] = b; l.dark_floor = dfloor;
    };
    const auto open_air = [&](float near_share = 0.50f, float haze = 0.50f) {
        l.day_near = near_share; l.haze = haze; l.air_cap = 0.058f;
    };
    switch (realm) {
    case 1: // Castle Stronghold: gothic moonlit slate-indigo tendrils & warm torch-hearth glow
        set(0.60f, 1.80f, 0.38f, 0.55f, 0.80f, 0.89f, 1.05f, 0.72f, 0.5f);
        shd(0.64f, 0.80f, 1.30f, 0.012f);
        hue2(1.18f, 0.95f, 0.76f, 0.34f);
        l.ambient = 1.40f; l.pale_dark = 1.36f; l.air = 1.75f; l.air_glow_k = 1.40f; l.glow_ground = 0.46f;
        if (level == 0) { // A1 Courtyard: overcast fortress mist hugging cobbles, never chalky
            l.ground = 0.52f; l.ground_height = 1.75f; l.ground_cap = 0.34f; l.cover = 0.52f;
            l.ambient = 1.35f; l.day_pale = 1.10f; l.dark_floor = 0.007f; open_air(0.54f, 0.45f);
        } else if (level == 1 || level == 2) { // A6 Dungeon & A2 Barracks: haunting cold crypt mist curling down dark stairs + rich torch pools
            l.ground = 0.76f; l.ground_height = 2.05f; l.ground_cap = 0.43f; l.cover = 0.62f;
            l.ambient = 1.36f; l.pale_dark = 1.44f; l.dark_floor = 0.016f; l.air = 1.95f; l.air_glow_k = 1.50f; l.glow_ground = 0.50f;
            hue2(0.76f, 0.92f, 1.28f, 0.45f);
        } else if (level == 3) { // A3 Armory: ankle-to-knee gothic slate mist around weapon tables & pillars
            l.ground = 0.54f; l.ground_height = 1.65f; l.ground_cap = 0.35f; l.cover = 0.54f;
            l.ambient = 1.32f; l.day_pale = 1.06f; l.dark_floor = 0.011f;
        } else if (level == 4) { // A4 Treasury: dark stone framing crackling blue arcane lightning
            l.ground = 0.58f; l.ground_height = 1.75f; l.ground_cap = 0.36f; l.cover = 0.54f;
            l.glow_air = 0.34f; l.glow_ground = 0.50f; l.dark_floor = 0.012f; open_air(0.58f, 0.42f);
        } else if (level == 5) { // A5 Chimera Rooftop Boss: stormy battlement mist blazing gold round twin braziers
            l.ground = 0.58f; l.ground_height = 1.80f; l.ground_cap = 0.36f; l.cover = 0.54f;
            l.graze = 0.34f; l.dark_floor = 0.010f; l.air_glow_k = 1.45f; l.glow_ground = 0.48f;
        }
        break;
    case 2: // Mountain Kingdom: Nordic highland valley mist (B1/B2) & Mount Doom lava caverns (B3..B6)
        if (level <= 1) {
            set(0.62f, 2.0f, 0.38f, 0.56f, 0.85f, 0.94f, 1.05f, 1.05f, 2.1f);
            shd(0.66f, 0.85f, 1.26f, 0.008f);
            hue2(0.80f, 0.96f, 1.22f, 0.42f);
            l.ambient = 1.40f; l.day_pale = 1.10f; l.air = 1.75f; open_air(0.50f, 0.52f);
        } else {
            set(0.82f, 2.1f, 0.43f, 0.58f, 0.94f, 0.78f, 0.70f, 1.35f, 2.1f);
            shd(1.28f, 0.68f, 0.62f, 0.014f);
            hue2(1.62f, 0.72f, 0.38f, 0.64f);
            l.ambient = 1.42f; l.pale_dark = 1.38f; l.air = 1.95f; l.air_pale = 0.85f; l.key_bound = 0.38f;
            l.air_glow_k = 1.32f; l.glow_air = 0.28f; l.glow_ground = 0.44f; l.tint = 1.30f;
            if (level == 5) { l.graze = 0.32f; l.ground_cap = 0.39f; } // B6 Dragon boss
        }
        break;
    case 3: // Desert Ruins & Pharaonic Tombs: warm golden-ochre dust & bronze-umber tomb shadows
        set(0.42f, 1.45f, 0.29f, 0.46f, 1.14f, 0.88f, 0.58f, 2.3f, 0.2f);
        shd(1.06f, 0.78f, 0.62f, 0.005f);
        hue2(1.30f, 0.90f, 0.54f, 0.56f);
        l.wisp = 0.96f; l.ambient = 1.36f; l.day_pale = 1.08f; l.air = 1.65f; open_air(0.46f, 0.55f);
        if (level == 3) { // C4 Sunken Tomb: shaded arcane burial chamber
            l.ground = 0.68f; l.ground_height = 1.85f; l.ground_cap = 0.40f; l.cover = 0.56f;
            l.wind_speed = 0.75f; l.day_near = 0.82f; l.dark_floor = 0.013f; shd(0.72f, 0.84f, 1.24f, 0.013f); hue2(0.76f, 0.96f, 1.32f, 0.48f);
        } else if (level == 4) { // C5 Genie boss arena
            l.wind_speed = 0.95f; l.graze = 0.32f; l.ground_cap = 0.28f;
        }
        break;
    case 4: // Dark Forest & Dead Marshes: eldritch bog-jade mist & Mirkwood canopy tendrils
        set(0.78f, 2.05f, 0.43f, 0.60f, 0.72f, 1.00f, 0.78f, 0.62f, 1.3f);
        shd(0.56f, 0.94f, 0.92f, 0.012f);
        hue2(0.80f, 1.12f, 0.58f, 0.52f);
        l.ambient = 1.46f; l.day_pale = 1.14f; l.air = 1.90f; l.air_glow_k = 1.35f; l.glow_ground = 0.46f;
        if (level == 0) { // D1 Dead Marshes: lush haunted emerald bog mist over stagnant water, translucent on boardwalks
            l.ground = 0.96f; l.ground_height = 2.35f; l.ground_cap = 0.46f; l.cover = 0.65f;
            l.mist[0] = 0.64f; l.mist[1] = 1.02f; l.mist[2] = 0.54f;
            shd(0.52f, 0.98f, 0.76f, 0.013f); hue2(0.72f, 1.18f, 0.44f, 0.64f);
            l.ambient = 1.54f; l.day_pale = 1.18f; l.day_near = 0.78f; l.haze = 0.50f;
        } else if (level == 1) { // D2 Woodland Clearing: delicate dappled fern wisps, grass & spiders stay crisp
            l.ground = 0.48f; l.ground_height = 1.60f; l.ground_cap = 0.32f; l.cover = 0.48f;
            l.mist[0] = 0.76f; l.mist[1] = 1.00f; l.mist[2] = 0.72f;
            l.ambient = 1.32f; l.day_pale = 1.06f; l.dark_floor = 0.006f; open_air(0.42f, 0.48f);
        } else { // D3..D5 Mirkwood night bridges, hollow trunk & Spider Queen boss
            shd(0.56f, 0.88f, 1.10f, 0.013f); hue2(1.18f, 0.98f, 0.66f, 0.42f);
            if (level == 4) { l.graze = 0.32f; l.ground_cap = 0.38f; }
        }
        break;
    case 5: // Temple / Gothic Cathedral & Crypts: golden lantern incense shafts & cold sepulchral slate mist
        set(0.82f, 2.0f, 0.43f, 0.60f, 1.04f, 0.88f, 0.68f, 0.52f, 2.8f);
        shd(0.64f, 0.78f, 1.30f, 0.014f);
        hue2(1.32f, 0.92f, 0.56f, 0.55f);
        l.ambient = 1.52f; l.pale_dark = 1.42f; l.day_pale = 1.16f; l.air = 1.95f;
        l.air_glow_k = 1.45f; l.glow_core = 0.26f; l.glow_ground = 0.48f; l.day_near = 0.88f; l.haze = 0.35f;
        break;
    case 6: // Underworld / Hell: roaring obsidian-ash smoke & glowing crimson hellfire magma mist
        set(0.96f, 2.35f, 0.46f, 0.62f, 1.22f, 0.60f, 0.40f, 1.05f, 4.0f);
        shd(1.18f, 0.48f, 0.56f, 0.016f);
        hue2(1.72f, 0.62f, 0.30f, 0.70f);
        l.ambient = 1.62f; l.pale_dark = 1.48f; l.day_pale = 1.22f; l.air = 2.0f; l.air_height = 12.0f; l.air_pale = 0.82f; l.key_bound = 0.38f;
        l.air_glow_k = 1.22f; l.glow_air = 0.28f; l.glow_ground = 0.46f; l.tint = 1.38f;
        break;
    case 7: // Forsaken Province / Cursed Town: Bloodborne-style nocturnal indigo-slate fog & warm pyre glow
        set(0.78f, 2.05f, 0.42f, 0.60f, 0.82f, 0.90f, 1.06f, 0.85f, 5.1f);
        shd(0.60f, 0.76f, 1.34f, 0.014f);
        hue2(1.26f, 0.92f, 0.62f, 0.48f);
        l.ambient = 1.42f; l.pale_dark = 1.40f; l.day_pale = 1.08f; l.air = 1.85f; l.air_glow_k = 1.38f; l.glow_ground = 0.46f;
        if (level == 3) { // G4 Plague Catacombs: eerie creeping necro-emerald crypt vapour
            l.ground = 0.86f; l.ground_height = 2.15f; l.ground_cap = 0.45f; l.cover = 0.63f;
            l.mist[0] = 0.68f; l.mist[1] = 0.98f; l.mist[2] = 0.92f;
            shd(0.54f, 0.92f, 1.12f, 0.016f); hue2(0.66f, 1.16f, 0.76f, 0.56f);
        } else if (level == 4) { // G5 Lich Graveyard Boss: Barrow-downs corpse-candle teal coiling round tombstones
            l.ground = 0.88f; l.ground_height = 2.15f; l.ground_cap = 0.45f; l.cover = 0.63f; l.graze = 0.34f;
            l.mist[0] = 0.70f; l.mist[1] = 0.96f; l.mist[2] = 1.06f;
            shd(0.56f, 0.88f, 1.24f, 0.015f); hue2(0.66f, 1.12f, 1.18f, 0.58f);
        }
        break;
    case 8: // Siege Battlefield: tall charred war-smoke, cold iron-slate trench mist & burning siege embers
        set(0.80f, 2.25f, 0.43f, 0.58f, 0.92f, 0.84f, 0.80f, 1.30f, 3.3f);
        shd(0.66f, 0.78f, 1.20f, 0.014f);
        hue2(1.38f, 0.82f, 0.52f, 0.56f);
        l.ambient = 1.42f; l.pale_dark = 1.38f; l.air = 1.90f; l.air_pale = 0.86f; l.key_bound = 0.38f;
        l.air_contrast = 3.2f; l.air_glow_k = 1.40f; l.glow_air = 0.30f; l.glow_ground = 0.48f;
        if (level == 1) { // H2 Dark Siege Trenches: haunting cold iron-slate mist pooling in trenches
            l.ground = 0.86f; l.ground_cap = 0.44f; l.dark_floor = 0.016f;
            l.mist[0] = 0.78f; l.mist[1] = 0.86f; l.mist[2] = 1.06f; hue2(0.78f, 0.92f, 1.28f, 0.48f);
        } else if (level == 2 || level == 3) { // H3 Dark Citadel & H4 Wraith Storm-Tower: crimson abyss & blazing torch halos
            l.ground = 0.72f; l.ground_height = 1.95f; l.ground_cap = 0.40f; l.pool_raise = 1.20f; l.glow_air = 0.32f; l.glow_ground = 0.50f;
            l.mist[0] = 1.02f; l.mist[1] = 0.82f; l.mist[2] = 0.74f;
            shd(0.92f, 0.62f, 0.88f, 0.012f); hue2(1.48f, 0.76f, 0.48f, 0.60f);
        }
        break;
    case 9: // Ice Kingdom: crisp arctic spindrift ribbons & deep twilight glacial cyan mist
        set(0.72f, 1.75f, 0.40f, 0.62f, 0.80f, 0.94f, 1.08f, 2.1f, 0.9f);
        shd(0.58f, 0.82f, 1.36f, 0.010f);
        hue2(0.70f, 0.95f, 1.36f, 0.52f);
        l.wisp = 0.96f; l.ambient = 1.42f; l.day_pale = 1.12f; l.air = 1.80f; open_air(0.56f, 0.50f);
        break;
    case 10: // Dream / Nightmare Realm: eldritch amethyst-indigo tendrils swinging to spectral rose
        set(0.70f, 2.05f, 0.40f, 0.58f, 0.88f, 0.76f, 1.12f, 0.55f, 1.9f);
        shd(0.74f, 0.64f, 1.36f, 0.012f);
        hue2(1.32f, 0.74f, 1.12f, 0.64f);
        l.ambient = 1.40f; l.day_pale = 1.10f; l.glow_core = (level == 0 ? 0.16f : 0.28f);
        l.air = 1.80f; open_air(0.54f, 0.48f);
        break;
    case 11: // Sky Citadels: sunlit cloud seas below & silver-gold wind wisps across the decks
        l.sky_lake = level == 0 || level == 1;
        l.sky_decks = level == 2 || level == 3;
        set(0.46f, 1.75f, 0.32f, 0.48f, 0.98f, 0.98f, 1.02f, 2.8f, 0.4f);
        shd(0.74f, 0.86f, 1.20f, 0.005f);
        hue2(1.10f, 0.98f, 0.86f, 0.38f);
        l.wisp = 0.96f; l.ambient = 1.48f; l.day_pale = 1.15f; l.air = 1.85f; l.air_contrast = 3.2f; l.air_max = 0.22f;
        open_air(0.42f, 0.55f);
        l.cloud = 0.68f; l.cloud_level = 1.5f; l.cloud_below = 4.0f; l.cloud_above = 3.5f;
        l.cloud_upper = 0.24f; l.cloud_cover = 0.40f; l.cloud_size = 36.0f; l.cloud_far = 1.75f;
        break;
    case 12: // Secret Stages: tailored per bonus world
        set(0.68f, 2.4f, 0.40f, 0.56f, 0.88f, 0.92f, 1.02f, 0.8f, 1.2f);
        switch (level) {
        case 0: l.ground = 0.0f; l.air = 0.45f; l.air_height = 6.0f; l.dark_floor = 0.0f; l.mist[0] = 0.96f; l.mist[1] = 0.98f; l.mist[2] = 1.0f; break; // S1 office
        case 1: set(0.62f, 2.4f, 0.38f, 0.55f, 1.00f, 0.86f, 1.02f, 0.6f, 1.2f); hue2(0.84f, 0.98f, 1.22f, 0.55f); open_air(0.50f, 0.45f); break;      // S2 mushroom land
        case 2: l.ground = 0.0f; l.air = 0.35f; l.dark_floor = 0.0f; l.mist[0] = 0.80f; l.mist[1] = 0.70f; l.mist[2] = 1.00f; break;                   // S3 space
        case 3: set(0.84f, 2.3f, 0.44f, 0.64f, 0.78f, 0.92f, 1.12f, 0.45f, 0.8f); hue2(0.82f, 0.98f, 1.26f, 0.48f); break;                             // S4 dry-ice maze
        case 4: set(0.64f, 2.1f, 0.38f, 0.54f, 1.02f, 0.86f, 0.74f, 1.9f, 2.4f); hue2(1.20f, 0.92f, 0.72f, 0.45f); break;                              // S5 red canyon
        case 5: set(0.82f, 2.3f, 0.43f, 0.62f, 0.84f, 0.96f, 1.04f, 1.1f, 0.3f); hue2(0.80f, 0.98f, 1.24f, 0.48f); break;                              // S6 canals
        case 6: set(0.64f, 2.4f, 0.38f, 0.54f, 1.00f, 0.92f, 0.80f, 0.8f, 1.6f); hue2(1.22f, 0.96f, 0.70f, 0.48f); open_air(0.52f, 0.45f); break;      // S7 golden arena
        case 7: set(0.70f, 2.6f, 0.40f, 0.56f, 0.84f, 0.90f, 1.08f, 1.0f, 2.2f); hue2(0.82f, 0.92f, 1.28f, 0.52f); break;                              // S8 violet arena
        case 8: set(0.80f, 2.7f, 0.42f, 0.54f, 0.92f, 0.76f, 0.68f, 1.0f, 3.0f); shd(1.24f, 0.66f, 0.70f, 0.014f); hue2(1.52f, 0.78f, 0.46f, 0.58f); break; // S9 fire nebula
        default: break;
        }
        break;
    default: break;
    }
        // Low, ankle-to-knee height so ground mist settles naturally on floors without swallowing props or walls
        l.realm = realm;
    l.flash = (realm == 10 || realm == 11) ? 1.5f : 1.0f;
    l.footstep = (realm == 3 || realm == 8 || realm == 6 || (realm == 2 && level >= 1) || (realm == 12 && level == 4)) ? 7u
               : realm == 9 ? 12u : 0u;   // kSmokeDust, kSmokeSnow
    return l;
}
struct FogActor { float pos[3] = {}; float radius = 1.0f; float vel[3] = {}; float strength = 1.0f; };     // world space; velocity in units per second
struct FogBlast { float pos[3] = {}; float radius = 1.0f; float strength = 1.0f; float age = 0.0f; };      // age 0..1 over its life
struct FogSource { float pos[3] = {}; float radius = 1.0f; float ground = 0.0f; float air = 0.0f;         // extra fog the ground layer rests at; haze dome
                  float plume = 0.0f; float plume_height = 0.0f;                                             // smoke pass: a rising wisp of smoke (amount, height in units)
                  uint32_t style = 0;                                                                         // fog sources pass: how its smoke looks (FogSmokeStyle)
                  uint32_t tint = 0;                                                                          // fog colour pass: the hue the ground mist takes round it (FogTint)
                  float custom_rgb[3] = {0.0f, 0.0f, 0.0f};                                                   // per-source custom smoke colour (e.g. enemy blood colour)
                  bool has_custom_rgb = false; };
// fog colour pass (2026-12-05, user: fog coloured to match the place and the situation): the ground mist round a source turns
// the source's colour, strongest over it and fading a few units past it (generalises the fog layer pass's swamp green)
enum FogTint : uint32_t { kTintNone = 0, kTintSwamp, kTintLava, kTintGrave, kTintWater, kTintFire, kTintVent, kTintWarp, kTintCold };
// hue (multiplier rgb, normalised to luminance 1 by the caller) and strength 0..1 of a tint under a realm's look
inline void fog_tint_colour(uint32_t tint, const FogLook& look, float out[4]) {
    float r = 1, g = 1, b = 1, k = 0;
    switch (tint) {
    case kTintSwamp: r = look.swamp_col[0]; g = look.swamp_col[1]; b = look.swamp_col[2]; k = look.swamp; break;   // murky bog emerald
    case kTintLava:  r = 1.68f; g = 0.70f; b = 0.34f; k = 0.85f; break;    // molten ember-crimson haze over lava
    case kTintGrave: r = 0.64f; g = 1.08f; b = 1.14f; k = 0.78f; break;    // spectral corpse-candle teal seeping from crypts & bone piles
    case kTintWater: r = 0.76f; g = 0.96f; b = 1.28f; k = 0.55f; break;    // moonlit slate-blue mist on open water
    case kTintFire:  r = 1.62f; g = 0.88f; b = 0.40f; k = 0.78f; break;    // rich warm hearth-amber haze round torches, pyres & braziers
    case kTintVent:  r = 0.94f; g = 0.98f; b = 1.10f; k = 0.32f; break;    // cool dungeon grate & cauldron vapour
    case kTintWarp:  r = 0.74f; g = 0.82f; b = 1.48f; k = 0.68f; break;    // arcane eldritch indigo round warp pads
    case kTintCold:  r = 0.74f; g = 0.94f; b = 1.36f; k = 0.60f; break;    // glacial frost-cyan over ice and snow
    default: break;
    }
    const float l = std::max(0.2126f * r + 0.7152f * g + 0.0722f * b, 1e-3f);
    out[0] = r / l; out[1] = g / l; out[2] = b / l; out[3] = std::clamp(k * look.tint, 0.0f, 1.0f);
}
// fog sources pass (agent fog-sources, 2026-12-04): the look of a source's smoke in fog_smoke() of rt_fog.hlsl. Soot is the smoke
// pass's look (greyed picture light x 0.85, plume 0.28 / puff 0.15 at most), unchanged
enum FogSmokeStyle : uint32_t { kSmokeSoot = 0, kSmokeCard, kSmokeBlack, kSmokeGreen, kSmokeAcid, kSmokeCold, kSmokeMist, kSmokeDust,
                                kSmokeThin, kSmokeTrap, kSmokeBoss, kSmokeHeat,
                                kSmokeSnow, kSmokeSwirl, kSmokeRing,
                                kSmokeFireBlast, kSmokeAcidBlast, kSmokeColdBlast, kSmokeBlastRing, kSmokeAcidRing,
                                kSmokeDeath, kSmokeDeathTrail, kSmokeBloodMist,
                                kSmokeMagicFire, kSmokeMagicFireRing, kSmokeMagicElec, kSmokeMagicElecRing,
                                kSmokeMagicLight, kSmokeMagicLightRing, kSmokeMagicAcid, kSmokeMagicAcidRing,
                                kSmokeMagicShield,
                                kSmokeTurboFlame, kSmokeTurboFrost, kSmokeTurboArcane, kSmokeTurboVenom,
                                kSmokeTurboComic, kSmokeTurboRing, kSmokeTurboAura,
                                kSmokeStyles };   // fog events pass + enhanced explosions + Death black smoke + blood mist + magic potion & turbo clouds
static_assert(kSmokeSnow == 12u && kSmokeDust == 7u, "FogLook::footstep holds these values");
static_assert(kSmokeTurboFlame == 32u && kSmokeTurboAura == 38u, "rt_fog.hlsl matches these FogSmokeStyle ids");
// fog events pass: styles drawn as a hollow ring round their axis (the shader reads a negative squash): the swirl turns slowly
inline bool fog_smoke_ring(uint32_t style) {
    return style == kSmokeSwirl || style == kSmokeRing || style == kSmokeBlastRing || style == kSmokeAcidRing || style == kSmokeDeath ||
           style == kSmokeMagicFireRing || style == kSmokeMagicElecRing || style == kSmokeMagicLightRing || style == kSmokeMagicAcidRing ||
           style == kSmokeMagicShield || style == kSmokeTurboRing || style == kSmokeTurboAura;
}
// tint rgb x the light, brightness floor (in the picture's units: a poison cloud still shows in the dark); cap (most of the picture
// it may take), vertical squash (2 = half as tall: a low cloud), how far it loses the light's colour, brightness
inline void fog_smoke_style(uint32_t style, bool puff, const FogLook& look, float sty[4], float stk[4]) {
    const float cap = puff ? 0.15f : 0.28f;
    float t[4] = {1, 1, 1, 0}, k[4] = {cap, 1.0f, 0.5f, 0.85f};
    const auto set = [&](float r, float g, float b, float floor, float c, float squash, float grey, float bright) {
        const float l = 0.2126f * r + 0.7152f * g + 0.0722f * b;         // the hue only: luminance 1
        t[0] = r / l; t[1] = g / l; t[2] = b / l; t[3] = floor; k[0] = c; k[1] = squash; k[2] = grey; k[3] = bright;
    };
    switch (style) {
    case kSmokeCard:  set(1.00f, 1.00f, 1.00f, 0.0f, 0.38f, 1.0f, 0.55f, 0.80f); break;    // the game's smoke cards: a fuller grey plume
    case kSmokeBlack: set(1.00f, 0.98f, 0.95f, 0.0f, 0.40f, 1.0f, 0.70f, 0.40f); break;    // black smoke: dark over a lit floor, never pale
    case kSmokeGreen: set(0.80f, 1.12f, 0.62f, 0.0f, 0.38f, 1.0f, 0.35f, 0.70f); break;    // green smoke cards (sky deck engines)
    case kSmokeAcid:  set(look.swamp_col[0], look.swamp_col[1], look.swamp_col[2], 0.020f, 0.34f, 2.2f, 0.15f, 1.10f); break;   // the swamp's green: low poison cloud
    case kSmokeCold:  set(0.78f, 0.95f, 1.35f, 0.015f, 0.26f, 1.0f, 0.65f, 1.25f); break;  // blue fire: cold blue-white puff
    case kSmokeMist:  set(0.96f, 1.00f, 1.06f, 0.010f, 0.22f, 2.4f, 0.70f, 1.30f); break;  // water spray: pale mist on the ground
    case kSmokeDust:  set(1.10f, 1.00f, 0.82f, 0.0f, 0.18f, 1.5f, 0.50f, 0.90f); break;    // dust
    case kSmokeThin:  set(1.00f, 0.98f, 0.96f, 0.0f, 0.22f, 1.0f, 0.65f, 0.55f); break;    // a generator's thin dark smoke
    case kSmokeTrap:  set(1.00f, 0.97f, 0.92f, 0.0f, 0.26f, 1.0f, 0.60f, 0.45f); break;    // a flame trap's burst of soot
    case kSmokeBoss:  set(1.05f, 0.98f, 0.90f, 0.0f, 0.18f, 1.0f, 0.50f, 0.70f); break;    // a boss's breath: short haze
    case kSmokeHeat:  set(1.15f, 1.00f, 0.82f, 0.0f, 0.07f, 1.0f, 0.00f, 1.25f); break;    // heat haze over a fire wall: a faint warm shimmer
    // fog events pass
    case kSmokeSnow:  set(0.95f, 0.98f, 1.06f, 0.030f, 0.22f, 1.3f, 0.80f, 1.40f); break;  // snow kicked up by running feet: white powder
    case kSmokeSwirl: set(0.70f, 0.86f, 1.45f, 0.100f, 0.32f, -1.4f, 0.40f, 2.00f); break; // a warp pad's slow glowing swirl (hollow, turning)
    case kSmokeRing:  set(1.06f, 1.00f, 0.90f, 0.012f, 0.20f, -2.6f, 0.55f, 1.05f); break; // dust ring of a hero landing (hollow, flat)
    // enhanced volumetric explosion plumes & shockwave rings (living fog)
    case kSmokeFireBlast: set(1.32f, 0.70f, 0.32f, 0.064f, 0.36f, 0.95f, 0.42f, 0.65f); break; // fiery pyroclastic explosion plume: hot ember belly inside rolling soot
    case kSmokeAcidBlast: set(0.48f, 1.20f, 0.26f, 0.070f, 0.40f, 1.45f, 0.12f, 1.05f); break; // green barrel & acid explosion: dense luminous toxic cloud
    case kSmokeColdBlast: set(0.58f, 0.86f, 1.35f, 0.060f, 0.34f, 1.00f, 0.40f, 1.10f); break; // arcane/blue-fire explosion: electric icy vapour plume
    case kSmokeBlastRing: set(1.22f, 0.75f, 0.36f, 0.056f, 0.27f, -2.2f, 0.38f, 1.05f); break; // fiery ground shockwave torus sweeping outward
    case kSmokeAcidRing:  set(0.50f, 1.18f, 0.28f, 0.062f, 0.31f, -2.2f, 0.15f, 1.12f); break; // toxic emerald shockwave torus for green barrel blasts
    // Enemy Death character pitch-black volumetric shroud & lingering smoke trail
    case kSmokeDeath:      set(0.74f, 0.80f, 1.24f, 0.0f, 0.26f, -1.15f, 0.76f, 0.045f); break; // swirling pitch-black vortex shroud around enemy Death
    case kSmokeDeathTrail: set(0.72f, 0.78f, 1.20f, 0.0f, 0.28f,  1.25f, 0.76f, 0.050f); break; // lingering pitch-black smoke clouds trailing behind enemy Death
    // Enemy death volumetric blood mist (default crimson; overridden per enemy via FogSource::custom_rgb)
    case kSmokeBloodMist:  set(1.65f, 0.07f, 0.06f, 0.032f, 0.18f, 1.25f, 0.16f, 0.24f); break;
    // Magic potion volumetric clouds, expanding shockwave tori, and Turbo+Magic swirling shield collars (st.w >= 0.080 triggers magic shader accents)
    case kSmokeMagicFire:      set(1.48f, 0.62f, 0.20f, 0.092f, 0.46f,  0.88f, 0.30f, 0.78f); break; // towering pyroclastic firestorm cloud
    case kSmokeMagicFireRing:  set(1.42f, 0.68f, 0.22f, 0.088f, 0.38f, -2.05f, 0.26f, 1.18f); break; // sweeping incandescent inferno shockwave torus
    case kSmokeMagicElec:      set(0.36f, 0.82f, 1.52f, 0.095f, 0.44f,  0.92f, 0.24f, 1.15f); break; // roiling thundercloud with crackling lightning veins
    case kSmokeMagicElecRing:  set(0.34f, 0.86f, 1.56f, 0.092f, 0.38f, -2.15f, 0.22f, 1.32f); break; // high-voltage ionized plasma shockwave torus
    case kSmokeMagicLight:     set(1.24f, 1.06f, 0.44f, 0.096f, 0.44f,  0.86f, 0.18f, 1.48f); break; // luminous celestial golden-ivory nebula cloud
    case kSmokeMagicLightRing: set(1.26f, 1.08f, 0.42f, 0.094f, 0.38f, -2.25f, 0.16f, 1.55f); break; // divine cathedral sunburst halo shockwave torus
    case kSmokeMagicAcid:      set(0.42f, 1.32f, 0.20f, 0.090f, 0.48f,  1.50f, 0.10f, 1.12f); break; // virulent low-hugging toxic emerald plague cloud
    case kSmokeMagicAcidRing:  set(0.44f, 1.30f, 0.22f, 0.088f, 0.40f, -2.20f, 0.12f, 1.22f); break; // sweeping corrosive chartreuse miasma torus
    case kSmokeMagicShield:    set(1.00f, 1.00f, 1.00f, 0.108f, 0.34f, -1.25f, 0.20f, 1.75f); break; // swirling hollow elemental vortex collar (hue via custom_rgb)
    // Turbo / Team Combo / Breath / Power-Up volumetric froxel clouds, ground shockwave tori, and hero aura collars (hue tuned via custom_rgb)
    case kSmokeTurboFlame:     set(1.48f, 0.58f, 0.18f, 0.088f, 0.34f,  0.94f, 0.28f, 0.84f); break; // forged volcanic pyroclastic billows with incandescent magma veins (Warrior/Minotaur/Dwarf/Ogre/Fire Breath)
    case kSmokeTurboFrost:     set(0.62f, 0.96f, 1.48f, 0.086f, 0.30f,  1.08f, 0.24f, 1.28f); break; // crisp cathedral frost & steel blizzard mist ribbons (Valkyrie/Falconess/Knight/Unicorn)
    case kSmokeTurboArcane:    set(1.12f, 0.86f, 1.32f, 0.088f, 0.32f,  0.88f, 0.20f, 1.30f); break; // luminous gilded-violet & sylvan twilight ether mist (Wizard/Jackal/Archer/Tigress/Combos)
    case kSmokeTurboVenom:     set(0.46f, 1.34f, 0.26f, 0.086f, 0.36f,  1.50f, 0.12f, 1.10f); break; // deep alchemical cauldron-emerald bubbling toxic miasma (Sorceress/Medusa/Acid Breath)
    case kSmokeTurboComic:     set(1.28f, 0.56f, 1.38f, 0.094f, 0.28f,  1.04f, 0.10f, 1.48f); break; // crisp stylized dark-carnival cel-puffed cloud billows (Jester/Hyena — playful jewel-toned, never murky soot)
    case kSmokeTurboRing:      set(1.16f, 0.94f, 0.72f, 0.086f, 0.34f, -2.25f, 0.22f, 1.24f); break; // wide ground-hugging expanding volumetric shockwave torus (Turbo B/C, Hammer Chop, Finishers)
    case kSmokeTurboAura:      set(1.00f, 1.00f, 1.00f, 0.090f, 0.26f, -1.28f, 0.20f, 1.50f); break; // compact fast-orbiting hollow collar around hero (Rage 100, Fire/Lightning Shields, Combo Setup)
    default: break;
    }
    for (int i = 0; i < 4; ++i) { sty[i] = t[i]; stk[i] = k[i]; }
}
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
    float smoke_along = 2.5f;           // fog sources pass: most a plume seen along its axis thickens (1 = as the smoke pass)
    // fog events pass: a lightning flash (or a magic potion's blast) scattered by the air: world position and reach, colour and
    // strength (0 = none; FogSmoke::update)
    float flash[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    float flash_rgb[4] = {1.0f, 1.0f, 1.0f, 0.0f};
    ID3D12Resource* colour = nullptr;   // the lit picture so far (render-target state, DXGI_FORMAT_R8G8B8A8_UNORM)
    uint32_t samples = 1;               // its sample count, which is the depth buffer's too
    uint32_t srv_spilt = 0;             // material picture when liquid lies about (gore_gpu.inl): the ground mist thins over it; 0 = none
    float water_box[8][4] = {};         // lo.x, lo.z, hi.x, hi.z (world) of level water surfaces (for ground-mist continuity)
    float water_top[2][4] = {};         // water surface world y, four per row
    uint32_t water_count = 0;
};

class RtVolume {
public:
    static constexpr uint32_t kSlots = 34;                  // descriptors used in the renderer's heap (0..6 volume/contact UAVs, 7..23 living fog, 24..30 volume/contact SRVs, 31..33 living fog)
    static constexpr uint32_t kMaxGridX = 200, kMaxGridY = 120, kMaxSlices = 64;
    static constexpr uint32_t kVolSrvOff = 24;              // SRV slot = UAV slot + kVolSrvOff for vol_[0..2], coldepth_, contact_[0..2]

    // rt_pipelines false (living fog on a device without ray tracing): only execute_screen_space() and execute_fog() without a
    // scene may be called
    RtVolume(ID3D12Device* device, ID3D12DescriptorHeap* heap, uint32_t first_slot, uint32_t width, uint32_t height, bool rt_pipelines = true)
        : w_(width), h_(height), heap_(heap), first_(first_slot) {
        dev_ = device;
        inc_ = dev_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        check(dev_->CreateRootSignature(0, kVolCSVolInject, sizeof kVolCSVolInject, __uuidof(ID3D12RootSignature), reinterpret_cast<void**>(rs_.put())), "volume root signature");
        check(dev_->CreateRootSignature(0, kVolPSContactSS, sizeof kVolPSContactSS, __uuidof(ID3D12RootSignature), reinterpret_cast<void**>(rs_ss_.put())), "contact root signature");
        gdl::pso::Batch batch;         // made side by side, each through the on-disk pipeline library (scene_pso.h)
        if (rt_pipelines) {            // these hold ray queries
            batch.add([this] { inject_ = compute(kVolCSVolInject, sizeof kVolCSVolInject); });
            batch.add([this] { integrate_ = compute(kVolCSVolIntegrate, sizeof kVolCSVolIntegrate); });
            batch.add([this] { contact_raw_ = compute(kVolCSContactRaw, sizeof kVolCSContactRaw); });
            batch.add([this] { contact_temporal_ = compute(kVolCSContactTemporal, sizeof kVolCSContactTemporal); });
        }
        batch.add([this] { apply_ = graphics(rs_.get(), kVolVSApply, sizeof kVolVSApply, kVolPSApply, sizeof kVolPSApply); });
        batch.add([this] { contact_ss_ = graphics(rs_ss_.get(), kVolVSApplySS, sizeof kVolVSApplySS, kVolPSContactSS, sizeof kVolPSContactSS); });
        batch.run();
        // volume: two history grids and the integrated grid (RGBA16F), the footprint depth of each column (R32F)
        for (int i = 0; i < 3; ++i) {
            vol_[i] = committed(tex3d_desc(kMaxGridX, kMaxGridY, kMaxSlices), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, "volume grid");
            D3D12_UNORDERED_ACCESS_VIEW_DESC u{};
            u.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; u.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE3D;
            u.Texture3D.WSize = kMaxSlices;
            dev_->CreateUnorderedAccessView(vol_[i].get(), nullptr, &u, cpu(first_ + i));
            dev_->CreateShaderResourceView(vol_[i].get(), nullptr, cpu(first_ + kVolSrvOff + i));
            vol_st_[i] = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        }
        coldepth_ = committed(tex2d_desc(kMaxGridX, kMaxGridY, DXGI_FORMAT_R32_FLOAT), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, "column depth");
        {
            D3D12_UNORDERED_ACCESS_VIEW_DESC u{};
            u.Format = DXGI_FORMAT_R32_FLOAT; u.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
            dev_->CreateUnorderedAccessView(coldepth_.get(), nullptr, &u, cpu(first_ + 3));
            dev_->CreateShaderResourceView(coldepth_.get(), nullptr, cpu(first_ + kVolSrvOff + 3));
            coldepth_st_ = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        }
        for (int i = 0; i < 3; ++i) {      // contact: raw (R16G16_UNORM: encoded valid/vis + ao), history A/B (R32_UINT: packed vis/ao/len/logz)
            const DXGI_FORMAT fmt = i == 0 ? DXGI_FORMAT_R16G16_UNORM : DXGI_FORMAT_R32_UINT;
            contact_[i] = committed(tex2d_desc(width, height, fmt), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, "contact target");
            D3D12_UNORDERED_ACCESS_VIEW_DESC u{};
            u.Format = fmt; u.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
            dev_->CreateUnorderedAccessView(contact_[i].get(), nullptr, &u, cpu(first_ + 4 + i));
            dev_->CreateShaderResourceView(contact_[i].get(), nullptr, cpu(first_ + kVolSrvOff + 4 + i));
            contact_st_[i] = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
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
    // At creation: the living fog's pipelines and maps, which its first frame (a level's intro) would otherwise create
    // (0.03-0.23 s of that frame, measured 2026-12-09).
    void warm_fog(int level, bool rt, uint32_t samples = 1) { FogParams fp; fp.level = level; fp.samples = samples > 1 ? samples : 1u; ensure_fog(fp, rt); }
    void execute(ID3D12GraphicsCommandList* list, const VolumeParams& p, const VolumeScene& scene, ID3D12CommandQueue* queue) {
        if (p.volume <= 0 && p.contact <= 0) return;
        if (win_empty(p.window)) return;               // no pixel to shade (the shaders divide by the window's size)
        read_timings(queue);
        const uint32_t ring = static_cast<uint32_t>(frame_ % kRing);
        Cb cb{};
        contact_begin(p.contact > 0);
        const Grid g = fill_constants(cb, p, ring);
        if (pane_ != 0) cb.screen[3] = static_cast<float>(contact_pic_ & 0xFFFF);   // one step of the sample sequence per picture, not per pane
        {
            // Contact occlusion rays (High: 2 per pixel) were tuned at 2560x1440. Above that one ray per pixel keeps that ray density
            // per screen area (4K: 2.25 rays per 1440p pixel) for a signal its temporal pass and 3x3 apply filter blur over the same
            // screen area. The shader reads contact.x > 1.5 as "2 rays". GDL_SCENE_CONTACT_DENSITY=0 keeps the full count.
            static const bool density = [] { const char* e = std::getenv("GDL_SCENE_CONTACT_DENSITY"); return !(e && *e == '0'); }();
            const float px = static_cast<float>(std::max(1u, win_span(p.window[0], p.window[2]))) * static_cast<float>(std::max(1u, win_span(p.window[1], p.window[3])));
            if (density && cb.contact[0] > 1.5f && px > 2560.0f * 1440.0f * 1.1f) cb.contact[0] = 1.25f;
        }
        std::memcpy(cb_p_[ring], &cb, sizeof cb);
        const uint32_t cur = static_cast<uint32_t>(frame_ & 1), prv = cur ^ 1, ccur = contact_cur_, cprv = ccur ^ 1;
        const D3D12_RESOURCE_STATES kUav = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        const D3D12_RESOURCE_STATES kSr = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        BarrierBatch bb;
        list->EndQuery(qheap_.get(), D3D12_QUERY_TYPE_TIMESTAMP, 0);
        list->SetComputeRootSignature(rs_.get());
        list->SetComputeRootConstantBufferView(0, cb_[ring]->GetGPUVirtualAddress());
        list->SetComputeRootShaderResourceView(1, scene.tlas);
        list->SetComputeRootShaderResourceView(2, scene.geos);
        list->SetComputeRootShaderResourceView(3, scene.vb);
        list->SetComputeRootShaderResourceView(4, scene.ib);
        if (p.volume > 0) {
            bb.move(vol_[prv].get(), vol_st_[prv], kSr);
            bb.move(vol_[cur].get(), vol_st_[cur], kUav);
            bb.flush(list);
            list->SetPipelineState(inject_.get());
            list->Dispatch((g.x + 3) / 4, (g.y + 3) / 4, (g.z + 3) / 4);
            bb.move(vol_[cur].get(), vol_st_[cur], kSr);
            bb.move(vol_[2].get(), vol_st_[2], kUav);
            bb.move(coldepth_.get(), coldepth_st_, kUav);
            bb.flush(list);
            list->SetPipelineState(integrate_.get());
            list->Dispatch((g.x + 7) / 8, (g.y + 7) / 8, 1);
        }
        list->EndQuery(qheap_.get(), D3D12_QUERY_TYPE_TIMESTAMP, 1);
        const uint32_t gx = (win_span(p.window[0], p.window[2]) + 7) / 8, gy = (win_span(p.window[1], p.window[3]) + 7) / 8;
        if (p.contact > 0 && gx && gy) {
            bb.move(contact_[0].get(), contact_st_[0], kUav);
            bb.flush(list);
            list->SetPipelineState(contact_raw_.get());
            list->Dispatch(gx, gy, 1);
            bb.move(contact_[0].get(), contact_st_[0], kSr);
            bb.move(contact_[1 + cprv].get(), contact_st_[1 + cprv], kSr);
            bb.move(contact_[1 + ccur].get(), contact_st_[1 + ccur], kUav);
            bb.flush(list);
            list->SetPipelineState(contact_temporal_.get());
            list->Dispatch(gx, gy, 1);
        }
        list->EndQuery(qheap_.get(), D3D12_QUERY_TYPE_TIMESTAMP, 2);
        if (p.volume > 0) {
            bb.move(vol_[2].get(), vol_st_[2], kSr);
            bb.move(coldepth_.get(), coldepth_st_, kSr);
        }
        if (p.contact > 0) bb.move(contact_[1 + ccur].get(), contact_st_[1 + ccur], kSr);
        bb.flush(list);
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
        if (p.contact > 0) {
            contact_mask_[ccur] |= 1u << pane_;
            std::memcpy(contact_win_[ccur][pane_], p.window, sizeof contact_win_[ccur][pane_]);
        } else contact_mask_[0] = contact_mask_[1] = 0;
        last_grid_ = g;
        last_window_[0] = p.window[0]; last_window_[1] = p.window[1]; last_window_[2] = p.window[2]; last_window_[3] = p.window[3];
        ++frame_;
    }

    // Frame without ray tracing: the screen-space contact term from the depth buffer (single sample, shader-resource
    // state; render target 0 = colour with viewport and scissor; heap set). Leaves the graphics root signature as ours.
    void execute_screen_space(ID3D12GraphicsCommandList* list, const VolumeParams& p, ID3D12CommandQueue* queue) {
        if (p.contact <= 0) return;
        contact_mask_[0] = contact_mask_[1] = 0;       // no ray-traced term this frame: its history ends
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
        if (win_empty(p.window)) return;               // no pixel to fog (the shaders divide by the window's size)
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
        while (k < 2 && ref > 115.0f * static_cast<float>(1 << k)) ++k;
        while (k > 0 && ref < 65.0f * static_cast<float>(1 << (k - 1))) --k;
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
        // ---- living fog constants (b1); fog_cb_.bn (4 KB blue noise) is initialized once in ensure_fog()
        CbFog& c = fog_cb_;                                       // filled here, copied once: the upload memory is never read
        std::memset(&c, 0, offsetof(CbFog, bn));
        std::memset(c.water_box, 0, sizeof(CbFog) - offsetof(CbFog, water_box));
        const FogLook& look = fp.look;
        const float n = static_cast<float>(fog_n_);
        c.lf[0] = static_cast<float>(fp.level); c.lf[1] = hist ? 1.0f : 3.0f; c.lf[2] = std::clamp(fp.dt, 0.0f, 0.05f); c.lf[3] = maps_hist ? 0.0f : 1.0f;
        c.map[0] = cell; c.map[1] = n; c.map[2] = 1.0f / n; c.map[3] = fog_base_y_;
        c.org[0] = static_cast<float>(org[0]); c.org[1] = static_cast<float>(org[1]);
        c.org[2] = static_cast<float>(fog_org_[0]); c.org[3] = static_cast<float>(fog_org_[1]);
        c.floor[0] = p.has_floor ? p.floor_y : focus[1]; c.floor[1] = p.has_floor ? 1.0f : 0.0f; c.floor[2] = far_z * 0.72f; c.floor[3] = far_z * 0.98f;
        const float gh = std::max(look.ground_height, 0.2f);
        c.ground[0] = look.ground * 1.6f / gh; c.ground[1] = gh; c.ground[2] = look.ground_cap; c.ground[3] = std::clamp(look.wisp, 0.0f, 0.96f);
        c.air[0] = look.air; c.air[1] = look.air_height; c.air[2] = look.air_contrast; c.air[3] = look.source * 0.45f;
        for (int i = 0; i < 3; ++i) {
            c.amb[i] = look.mist[i] * look.air_pale;            // the air: its banks a little paler than what lies behind them
        }
        c.amb[3] = 0.68f;                                       // preserve rich warm/magical colour in lit fog (no grey milk)
        c.tint[0] = 2.2f * look.air_glow_k;                     // volumetric light scatter gain in the air
        c.tint[1] = 2.6f;                                       // and in the ground mist where torches, lava & spells illuminate it
        c.tint[2] = look.key_bound;                             // the key light in the fog never brighter than this x the picture round it
        for (int i = 0; i < 3; ++i) c.mist[i] = look.mist[i];
        c.mist[3] = look.ambient;          // the mist's ambient light against the picture's brightness in lit places ...
        c.wind[3] = look.pale_dark;        // ... and in dark ones (the lights make it show there)
        c.wind[2] = std::clamp(fp.mood_light, 0.0f, 1.0f);    // the key light in the fog follows the lighting mood
        c.tint[3] = 1.0f - std::clamp(look.air_max, 0.0f, 0.3f);   // the air never takes more than 14 percent (art pass 2: per realm, sky 22)
        c.cap[0] = 0.07f; c.cap[1] = 0.55f;      // art pass: air ambient 0.10 -> 0.07 (no flat lift), mist ambient 0.30 -> 0.55 (lit banks read)
        c.cap[2] = fp.level >= 2 ? 4.0f : 3.0f; c.cap[3] = fp.level >= 2 ? 3.0f : 2.0f;
        c.noise[2] = look.glow_air; c.noise[3] = look.glow_ground;
        if (!scene) { c.noise[2] *= look.glow_nort; c.noise[3] *= look.glow_nort; }   // art pass 3: without ray tracing the world does not show the lights the fog glows with
        const double s_air = 1.0 / 64.0, s_top = 1.0 / 84.0, s_wisp = 1.0 / 23.0;       // (tiles per unit; the mist's tile is four of its cells wide)
        c.scale[0] = static_cast<float>(s_air); c.scale[1] = static_cast<float>(s_top); c.scale[2] = static_cast<float>(s_wisp);
        c.scale[3] = std::clamp(look.graze, 0.0f, 1.0f);
        // Only wrap after every octave has travelled a whole number of tiles. Fractional
        // frequencies otherwise jump when the base phase crosses zero, even with a wrap sampler.
        const auto wrap = [](double x, double period = 1.0) { return static_cast<float>(x - period * std::floor(x / period)); };
        const double wx = fp.wind[0], wz = fp.wind[1];
        const double gnd_scale = 0.14 / std::max(1.0, static_cast<double>(look.wind_speed) * 0.55);
        const double tr = fp.wind_travel * gnd_scale, tr_air = fp.wind_travel * 0.18;
        c.off_air[0] = wrap(wx * tr_air * 1.3 * s_air); c.off_air[1] = 0.0f; c.off_air[2] = wrap(wz * tr_air * 1.3 * s_air);  // slow upper-air drift
        // the mist's frame lies along the wind; its finer octaves use whole-number matrices, so one tile of drift is a whole turn for all
        c.off_gnd[0] = wrap(tr * 0.55 * s_top); c.off_gnd[1] = wrap(tr * 0.10 * s_top);
        c.off_gnd[2] = wrap(tr * 1.9 * 0.40 * s_wisp); c.off_gnd[3] = wrap(tr * 0.15 * s_wisp);          // wisps slide over their banks
        c.noise[0] = 0.55f - 0.24f * std::clamp(look.cover, 0.0f, 1.0f); c.noise[1] = 0.18f;
        c.wind[0] = fp.wind[0]; c.wind[1] = fp.wind[1];
        c.off_ev[0] = wrap(fp.time * 0.0045); c.off_ev[1] = wrap(fp.time * 0.0035); c.off_ev[2] = wrap(fp.time * 0.0060, 50); // 1.94x wisps
        c.dbg[0] = static_cast<float>(fp.debug);
        c.dbg[1] = static_cast<float>(fp.ablate);
        c.dbg[2] = std::max(fp.smoke_along, 1.0f);   // fog sources pass: most a plume seen along its axis thickens
        c.dbg[3] = std::clamp(look.wind_speed * 0.15f, 0.12f, 0.65f);  // gentle realm wind speed for flow-field drift
        const uint32_t na = std::min<uint32_t>(fp.actor_count, 16), nb = std::min<uint32_t>(fp.blast_count, 8), ns = std::min<uint32_t>(fp.source_count, 16);
        c.counts[0] = static_cast<float>(na); c.counts[1] = static_cast<float>(nb); c.counts[2] = static_cast<float>(ns);
        c.counts[3] = std::max(look.pool_raise, 0.0f);                       // art pass 2
        const float ww = static_cast<float>(std::max(1u, win_span(p.window[0], p.window[2]))), wh = static_cast<float>(std::max(1u, win_span(p.window[1], p.window[3])));
        const uint32_t sgx = 32, sgy = static_cast<uint32_t>(std::clamp(std::lround(32.0f * wh / ww), 8l, 32l));
        c.scene[0] = static_cast<float>(sgx); c.scene[1] = static_cast<float>(sgy); c.scene[2] = 1.0f / sgx; c.scene[3] = 1.0f / sgy;
        const uint32_t fcur = fog_flow_cur_, fprev = fcur ^ 1u;
        c.u0[0] = first_ + kFogAcc; c.u0[1] = first_ + kFogCand; c.u0[2] = first_ + kFogScratchA; c.u0[3] = first_ + kFogScratchB;
        c.u1[0] = first_ + kFogLevelUav; c.u1[1] = first_ + kFogLevelSrv; c.u1[2] = first_ + kFogFlowUav + fcur * 2; c.u1[3] = first_ + kFogFlowSrv + fcur * 2;
        c.u2[0] = first_ + kFogFlowSrv + fprev * 2; c.u2[1] = first_ + kFogNoiseSrv; c.u2[2] = first_ + kFogNoiseUav; c.u2[3] = first_ + kFogColourSrv;
        c.u3[0] = first_ + kFogSceneUav; c.u3[1] = first_ + kFogSceneSrv; c.u3[2] = first_ + kFogBrightUav; c.u3[3] = first_ + kFogBrightSrv;
        {   // second hue of the ground mist, normalised to luminance 1 so it shifts the hue, not the brightness
            const float l = 0.2126f * look.mist2[0] + 0.7152f * look.mist2[1] + 0.0722f * look.mist2[2];
            for (int i = 0; i < 3; ++i) c.mist2[i] = look.mist2[i] / std::max(l, 1e-3f);
            c.mist2[3] = std::clamp(look.mist2_mix, 0.0f, 1.0f);
        }
        c.art[0] = look.art_clear; c.art[1] = 0.54f; c.art[2] = 0.92f; c.art[3] = 2.05f;  // glowing art: genuinely emissive, >2x brighter than surround
        c.glow[0] = std::max(look.glow_core, 0.01f); c.glow[1] = look.glow_gain; c.glow[2] = std::clamp(look.glow_hole, 0.0f, 0.9f);   // art pass 2
        c.glow[3] = std::max(look.glow_rel, 0.0f);
        c.body[0] = std::clamp(look.rise, 0.2f, 1.5f); c.body[1] = std::clamp(look.even, 0.0f, 1.0f);    // mist pass
        c.body[2] = std::clamp(look.shelter, 0.0f, 1.5f); c.body[3] = std::clamp(look.stir, 0.0f, 3.0f);
        c.range[0] = std::max(cb.screen[0] * cb.rtsize[2] / std::max(std::abs(cb.viewp[0]), 1.0f),
                              cb.screen[1] * cb.rtsize[3] / std::max(std::abs(cb.viewp[1]), 1.0f));
        c.range[1] = hist ? fog_near_ : cb.vol[2];
        c.range[2] = cb.vol[1] / std::log2((hist ? fog_far_ : far_z) / c.range[1]);
        c.range[3] = look.sky_decks && p.has_floor ? 1.0f : 0.0f;
        c.day[0] = std::max(look.day_pale, 0.0f); c.day[1] = std::clamp(look.day_near, 0.0f, 1.0f);    // art pass 3
        c.day[2] = std::clamp(look.haze, 0.0f, 0.9f); c.day[3] = std::clamp(look.air_floor, 0.0f, 1.0f);
        c.cap[0] = std::max(look.air_cap, 0.0f);
        c.cloud[0] = std::clamp(look.cloud, 0.0f, 0.8f); c.cloud[1] = std::max(look.cloud_level, 0.0f);
        c.cloud[2] = std::max(fp.focus > 0.0f ? fp.focus : ref, 1.0f); c.cloud[3] = std::clamp(look.cloud_cover, 0.0f, 0.95f);
        c.cloud2[0] = std::max(look.cloud_below, 0.0f); c.cloud2[1] = std::max(look.cloud_above, 0.0f);
        c.cloud2[2] = 1.0f / std::max(look.cloud_size, 1.0f); c.cloud2[3] = look.cloud_above > 0.0f ? std::clamp(look.cloud_upper, 0.0f, 1.0f) : 0.0f;
        {   // the sheets drift along the wind in their own frame (stretched 0.55 along it): the lower at 1.6 x the wind, the upper 2.2 x
            const double cs = 0.55 / std::max(static_cast<double>(look.cloud_size), 1.0);
            c.off_air[3] = wrap(tr * 1.6 * cs, 10); c.off_ev[3] = wrap(tr * 2.2 * cs, 10); // 2.7x cloud detail
        }
        c.cloud3[0] = std::max(look.cloud_far, 0.0f);
        {   // fog layer pass: the swamp mist's hue
            const float sl = 0.2126f * look.swamp_col[0] + 0.7152f * look.swamp_col[1] + 0.0722f * look.swamp_col[2];
            for (int i = 0; i < 3; ++i) c.swamp[i] = look.swamp_col[i] / std::max(sl, 1e-3f);
            // the tint loop visits the sources up to the last tinted one (0: no tint this frame, the loop is skipped)
            uint32_t visit = 0;
            for (uint32_t i = 0; i < 16; ++i) {
                float* t = c.tsrc[i];
                t[0] = t[1] = t[2] = 1.0f; t[3] = 0.0f;
                if (i < std::min<uint32_t>(fp.source_count, 16u) && fp.sources[i].tint) fog_tint_colour(fp.sources[i].tint, look, t);
                if (t[3] > 0.0f) visit = i + 1;
            }
            c.swamp[3] = static_cast<float>(visit);
        }
        {   // gothic pass: cool nocturnal shadow tint (normalised to luminance 1) + dark-room spectral floor
            const float gl = 0.2126f * look.shadow_mist[0] + 0.7152f * look.shadow_mist[1] + 0.0722f * look.shadow_mist[2];
            for (int i = 0; i < 3; ++i) c.gothic[i] = look.shadow_mist[i] / std::max(gl, 1e-3f);
            c.gothic[3] = std::max(look.dark_floor, 0.0f);
        }
        {   // fog events pass: the flash (strength 0: the apply pass skips it)
            for (int i = 0; i < 3; ++i) { c.flash[0][i] = fp.flash[i]; c.flash[1][i] = fp.flash_rgb[i]; }
            c.flash[0][3] = std::max(fp.flash[3], 1.0f); c.flash[1][3] = std::clamp(fp.flash_rgb[3], 0.0f, 2.0f);
        }
        c.cloud3[1] = wrap(fp.time * 0.55 * 0.6 / 7.0, 100); c.cloud3[2] = std::max(look.plume, 0.0f);   // smoke rises at 0.55 units / s, 2.11x detail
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
                const bool puff = s.plume < 0.0f, upright = fog_smoke_ring(s.style);   // (fog events pass: rings stand upright, as wide as the source)
                const float h = puff ? s.radius * 0.5f : std::max(s.plume_height, 1.0f);
                const float ax[3] = {(puff || upright) ? 0.0f : c.wind[0] * h * 0.8f, h, (puff || upright) ? 0.0f : c.wind[1] * h * 0.8f};
                const float y0 = puff ? s.pos[1] + s.radius * 0.45f : s.pos[1];
                const float wide = std::max(puff || upright ? s.radius : s.radius * 0.77f, 0.032f);          // the shader holds w * w at 1e-3 at least
                fog_smoke_style(s.style, puff, look, c.smoke_sty[i], c.smoke_stk[i]);
                c.smoke_id[i >> 2][i & 3] = s.style;
                // Account for vertical stretch (|squash| < 1) so the bounding sphere strictly encloses x2 <= 6 with zero dome clipping
                const float inv_sq = std::fabs(c.smoke_stk[i][1]) > 0.01f ? std::max(1.0f, 1.0f / std::fabs(c.smoke_stk[i][1])) : 1.0f;
                const float r = 0.5f * std::sqrt(ax[0] * ax[0] + ax[1] * ax[1] + ax[2] * ax[2]) + 2.4495f * wide * inv_sq;
                o[0] = s.pos[0] + 0.5f * ax[0]; o[1] = y0 + 0.5f * ax[1]; o[2] = s.pos[2] + 0.5f * ax[2];
                o[3] = r * r * 1.04f + 0.05f;
                if (s.has_custom_rgb) {
                    const float cr = std::max(s.custom_rgb[0], 0.005f);
                    const float cg = std::max(s.custom_rgb[1], 0.005f);
                    const float cbl = std::max(s.custom_rgb[2], 0.005f);
                    const float l = std::max(0.2126f * cr + 0.7152f * cg + 0.0722f * cbl, 1e-3f);
                    c.smoke_sty[i][0] = std::min(cr / l, 4.5f);
                    c.smoke_sty[i][1] = std::min(cg / l, 4.5f);
                    c.smoke_sty[i][2] = std::min(cbl / l, 4.5f);
                    // Preserve authored glow brightness & floor for Magic and Turbo styles; only blood/legacy custom clouds re-derive brightness
                    if (s.style < kSmokeMagicFire) {
                        const float bright = std::clamp(1.45f * l, 0.18f, 0.75f);
                        c.smoke_stk[i][3] = bright;
                        c.smoke_sty[i][3] = 0.13f * bright;
                    }
                }
                visit = i + 1;
            }
            c.cloud3[3] = static_cast<float>(visit);
        }
        const uint32_t nw = std::min<uint32_t>(fp.water_count, 8u);
        c.water_n[0] = static_cast<float>(nw);
        c.water_n[1] = static_cast<float>(fp.srv_spilt);
        c.water_n[2] = static_cast<float>(first_ + kFogMistSrv); c.water_n[3] = static_cast<float>(first_ + kFogWispSrv);
        for (uint32_t i = 0; i < nw; ++i) std::memcpy(c.water_box[i], fp.water_box[i], 16);
        std::memcpy(c.water_top, fp.water_top, sizeof c.water_top);
        std::memcpy(cbf1_p_[ring], &c, sizeof c);
        static const bool fog_debug = std::getenv("GDL_SCENE_VOL_DEBUG") != nullptr;
        if (fog_debug)
            std::fprintf(stderr, "living fog: level %d grid %ux%ux%u rays %s history %d maps %d cell %.2f org %d %d base %.1f floor %.1f (%d) actors %u blasts %u sources %u dt %.4f\n",
                         fp.level, g.x, g.y, g.z, scene ? "traced" : "depth", hist ? 1 : 0, maps_hist ? 1 : 0, cell, org[0], org[1], fog_base_y_, c.floor[0],
                         p.has_floor ? 1 : 0, na, nb, ns, fp.dt);
        if (fog_debug && std::atoi(std::getenv("GDL_SCENE_VOL_DEBUG")) >= 3)        // fog sources pass: the sources (world space)
            for (uint32_t i = 0; i < ns; ++i) {
                const FogSource& s = fp.sources[i];
                std::fprintf(stderr, "  fog source %2u: pos %7.1f %7.1f %7.1f r %5.2f ground %5.2f air %4.2f plume %5.2f h %5.2f style %u\n", i,
                             s.pos[0], s.pos[1], s.pos[2], s.radius, s.ground, s.air, s.plume, s.plume_height, s.style);
            }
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
            if (op == 0) {
                ID3D12Resource* rs[2] = {fog_acc_.get(), fog_scratch_[1].get()};
                uav_barriers(list, rs, 2);
            } else if (op == 1) {
                ID3D12Resource* rs[3] = {fog_scratch_[0].get(), fog_scratch_[1].get(), fog_cand_.get()};
                uav_barriers(list, rs, 3);
            } else if (op != 6) {
                ID3D12Resource* rs[2] = {fog_scratch_[0].get(), fog_scratch_[1].get()};
                uav_barriers(list, rs, 2);
            }
        };
        list->EndQuery(fog_qheap_.get(), D3D12_QUERY_TYPE_TIMESTAMP, 0);
        bind();
        if (!fog_noise_ready_) {
            list->SetPipelineState(fog_noise_init_.get());
            list->Dispatch(16, 16, 16);
            pc[0] = 1; pc[3] = first_ + kFogWispUav;
            list->SetComputeRoot32BitConstants(2, 4, pc, 0);
            list->Dispatch(32, 8, 32);
            transition(list, fog_noise_.get(), kUav, kSr);
            transition(list, fog_wisp_.get(), kUav, kSr);
            fog_noise_ready_ = true;
        }
        // the lit picture, averaged: the ambient light of the fog (overlapped with CSFogSplat when history is valid)
        const uint32_t vcur = static_cast<uint32_t>(fog_frame_ & 1), vprv = vcur ^ 1;
        BarrierBatch bb;
        transition(list, fp.colour, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        list->SetPipelineState(fog_scene_pso_[ms].get());
        list->Dispatch((sgx + 7) / 8, (sgy + 7) / 8, 1);
        list->SetPipelineState(fog_bright_pso_[ms].get());                // art pass: the glowing art, half resolution
        list->Dispatch(((w_ + 1) / 2 + 7) / 8, ((h_ + 1) / 2 + 7) / 8, 1);
        if (maps_hist) {
            list->SetPipelineState(fog_splat_[ms].get());
            list->Dispatch((win_span(p.window[0], p.window[2]) + 31u) / 32u, (win_span(p.window[1], p.window[3]) + 31u) / 32u, 1);
        }
        {
            D3D12_RESOURCE_BARRIER b[5]{};
            b[0].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; b[0].Transition = {fp.colour, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET};
            b[1].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; b[1].Transition = {fog_scene_.get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, kUav, kSr};
            b[2].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; b[2].Transition = {fog_bright_.get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, kUav, kSr};
            if (maps_hist) {
                b[3].Type = D3D12_RESOURCE_BARRIER_TYPE_UAV; b[3].UAV.pResource = fog_acc_.get();
                b[4].Type = D3D12_RESOURCE_BARRIER_TYPE_UAV; b[4].UAV.pResource = fog_scratch_[1].get();
                list->ResourceBarrier(5, b);
            } else {
                list->ResourceBarrier(3, b);
            }
        }
        list->EndQuery(fog_qheap_.get(), D3D12_QUERY_TYPE_TIMESTAMP, 3);
        // ground level: splat, merge, opening (3 cells), closing (5 cells), eased result
        if (!maps_hist) {
            list->SetPipelineState(fog_map_.get());
            map_pass(0, 0, kFogScratchA, kFogScratchA);
            list->SetPipelineState(fog_splat_[ms].get());
            list->Dispatch((win_span(p.window[0], p.window[2]) + 15u) / 16u, (win_span(p.window[1], p.window[3]) + 15u) / 16u, 1);
            ID3D12Resource* rs[2] = {fog_acc_.get(), fog_scratch_[1].get()};
            uav_barriers(list, rs, 2);
        }
        list->EndQuery(fog_qheap_.get(), D3D12_QUERY_TYPE_TIMESTAMP, 6);
        list->SetPipelineState(fog_map_.get());
        map_pass(1, 0, kFogScratchA, kFogScratchA);
        map_pass(2, 2, kFogScratchA, kFogScratchB); map_pass(3, 2, kFogScratchB, kFogScratchA);
        map_pass(4, 2, kFogScratchA, kFogScratchB); map_pass(5, 2, kFogScratchB, kFogScratchA);
        map_pass(4, 3, kFogScratchA, kFogScratchB); map_pass(5, 3, kFogScratchB, kFogScratchA);
        map_pass(2, 3, kFogScratchA, kFogScratchB); map_pass(3, 3, kFogScratchB, kFogScratchA);
        map_pass(6, 0, kFogScratchA, kFogScratchA);
        {
            D3D12_RESOURCE_BARRIER b[2]{};
            b[0].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; b[0].Transition = {fog_level_.get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, kUav, kSr};
            b[1].Type = D3D12_RESOURCE_BARRIER_TYPE_UAV; b[1].UAV.pResource = fog_scratch_[1].get();
            list->ResourceBarrier(2, b);
        }
        // the floor the ground mist lies on: the lowest ground within two cells, then the share of the mist it holds
        map_pass(7, 2, kFogScratchA, kFogScratchA); map_pass(8, 2, kFogScratchA, kFogScratchB);
        map_pass(9, 5, kFogScratchB, kFogScratchA);
        transition(list, fog_scratch_[0].get(), kUav, kSr);
        bb.move(vol_[vprv].get(), vol_st_[vprv], kSr);
        bb.move(vol_[vcur].get(), vol_st_[vcur], kUav);
        bb.flush(list);
        // wake and sources (overlapped with froxel injection — CSFogInject only reads fog_level_, never fog_flow_)
        list->EndQuery(fog_qheap_.get(), D3D12_QUERY_TYPE_TIMESTAMP, 7);
        list->SetPipelineState(fog_flow_pso_.get());
        list->Dispatch(fog_n_ / 8, fog_n_ / 8, 1);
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
        {
            D3D12_RESOURCE_STATES flow_st = kUav;
            bb.move(fog_flow_[fcur].get(), flow_st, kSr);
        }
        bb.move(vol_[vcur].get(), vol_st_[vcur], kSr);
        bb.move(vol_[2].get(), vol_st_[2], kUav);
        bb.move(coldepth_.get(), coldepth_st_, kUav);
        bb.flush(list);
        list->EndQuery(fog_qheap_.get(), D3D12_QUERY_TYPE_TIMESTAMP, 5);
        if (scene) bind();
        list->SetPipelineState(fog_integrate_[ms].get());
        list->Dispatch((g.x + 7) / 8, (g.y + 7) / 8, 1);
        bb.move(vol_[2].get(), vol_st_[2], kSr);
        bb.move(coldepth_.get(), coldepth_st_, kSr);
        bb.flush(list);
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
        {
            D3D12_RESOURCE_BARRIER b[6]{};
            b[0].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; b[0].Transition = {fog_level_.get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, kSr, kUav};
            b[1].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; b[1].Transition = {fog_scene_.get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, kSr, kUav};
            b[2].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; b[2].Transition = {fog_bright_.get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, kSr, kUav};
            b[3].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; b[3].Transition = {fog_flow_[fprev].get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, kSr, kUav};
            b[4].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; b[4].Transition = {fog_scratch_[0].get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, kSr, kUav};
            b[5].Type = D3D12_RESOURCE_BARRIER_TYPE_UAV; b[5].UAV.pResource = fog_scratch_[1].get();
            list->ResourceBarrier(6, b);
        }
        fog_flow_cur_ = fprev;
        fog_org_[0] = org[0]; fog_org_[1] = org[1];
        fog_ok_ = true;
        fog_grid_ = g;
        fog_near_ = cb.vol[2]; fog_far_ = far_z;
        std::memcpy(fog_window_, p.window, sizeof fog_window_);
        ++fog_frame_;
    }

    // No history for the next frame (cut, level change, size change)
    void reset_history() { vol_ok_ = false; contact_mask_[0] = contact_mask_[1] = 0; fog_ok_ = false; }
    // The view the next calls draw: 0 the whole picture, 1..4 a split-screen pane. The froxel volume and the fog keep one history
    // for the target, so it restarts when the view changes. The contact term is per pixel and each pane has its own rectangle:
    // it keeps one history per view (contact_mask_ / contact_win_), as RtLighting does for its targets.
    void set_view(unsigned pane) {
        pane = std::min(pane, kViews - 1u);
        if (pane != pane_) { vol_ok_ = false; fog_ok_ = false; }
        pane_ = pane;
    }
    const VolumeTimings& timings() const { return timings_; }
    const VolumeTimings& fog_timings() const { return fog_timings_; }     // living fog: volume_ms = every compute pass, apply_ms = the apply pass

private:
    static constexpr int kRing = 4;
    static constexpr uint32_t kQueries = 4;
    static constexpr unsigned kViews = 5;
    // The contact history textures change roles once per picture: when this view is already in the current one (or the whole target
    // is taken, by either side), a new picture begins.
    void contact_begin(bool on) {
        if (!on) return;
        if (pane_ == 0 || (contact_mask_[contact_cur_] & (1u | 1u << pane_)) != 0) {
            contact_cur_ ^= 1; contact_mask_[contact_cur_] = 0; ++contact_pic_;
        }
    }
    bool contact_history(const uint32_t window[4]) const {
        const uint32_t prv = contact_cur_ ^ 1;
        return (contact_mask_[prv] >> pane_ & 1u) != 0 && std::memcmp(contact_win_[prv][pane_], window, sizeof contact_win_[prv][pane_]) == 0;
    }
    struct Grid { uint32_t x = 0, y = 0, z = 0; };
    struct Cb {
        float viewp[4], viewp_prev[4], screen[4], rtsize[4], window[4], jit[4], light_dir[4], up_dir[4], key[4], fogc[4], vol[4], grid[4],
            tune[4], look[4], bank[4], misc[4], contact[4], cstr[4], ext[4];
        float c2p[3][4], v2w[3][4];
        uint32_t srv0[4], u0[4], u1[4];
        float fogt[16][4];
        float light_data[72][4];
        float gr_dir[4], gr_col[4];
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
        check(gdl::pso::create_compute(dev_, &d, GDL_PSO_SITE, reinterpret_cast<void**>(p.put())), "volume compute pipeline");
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
        check(gdl::pso::create_graphics(dev_, &d, GDL_PSO_SITE, reinterpret_cast<void**>(p.put())), "volume apply pipeline");
        return p;
    }
    D3D12_CPU_DESCRIPTOR_HANDLE cpu(uint32_t i) const { auto h = heap_->GetCPUDescriptorHandleForHeapStart(); h.ptr += static_cast<SIZE_T>(i) * inc_; return h; }
    static void uav_barrier(ID3D12GraphicsCommandList* cmd) {
        D3D12_RESOURCE_BARRIER b{}; b.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV; b.UAV.pResource = nullptr;
        cmd->ResourceBarrier(1, &b);
    }
    static void uav_barriers(ID3D12GraphicsCommandList* cmd, ID3D12Resource* const* res, UINT count) {
        D3D12_RESOURCE_BARRIER b[4]{};
        for (UINT i = 0; i < count; ++i) {
            b[i].Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
            b[i].UAV.pResource = res[i];
        }
        cmd->ResourceBarrier(count, b);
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

    // extent of a window axis; 0 (not an unsigned wrap) for an empty or inverted window
    static uint32_t win_span(uint32_t lo, uint32_t hi) { return hi > lo ? hi - lo : 0u; }
    static bool win_empty(const uint32_t w[4]) { return w[2] <= w[0] || w[3] <= w[1]; }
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
            const float ww = static_cast<float>(std::max(1u, win_span(p.window[0], p.window[2]))), wh = static_cast<float>(std::max(1u, win_span(p.window[1], p.window[3])));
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
        const unsigned hist = p.history_valid ? ((lv > 0 && vol_ok_ && dims_same ? 1u : 0u) | (p.contact > 0 && contact_history(p.window) ? 2u : 0u)) : 0u;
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
        cb.u1[0] = first_ + 4; cb.u1[1] = first_ + 5 + (contact_cur_ ^ 1); cb.u1[2] = first_ + 5 + contact_cur_; cb.u1[3] = p.srv_material;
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
        if (p.god_rays > 0 && p.god_ray_strength > 1e-4f) {
            const float gdl = std::sqrt(p.god_ray_dir[0] * p.god_ray_dir[0] + p.god_ray_dir[1] * p.god_ray_dir[1] + p.god_ray_dir[2] * p.god_ray_dir[2]);
            const float inv = gdl > 1e-4f ? 1.0f / gdl : 1.0f;
            cb.gr_dir[0] = p.god_ray_dir[0] * inv; cb.gr_dir[1] = p.god_ray_dir[1] * inv; cb.gr_dir[2] = p.god_ray_dir[2] * inv;
            cb.gr_dir[3] = static_cast<float>(std::clamp(p.god_rays, 0, 2));
            const float fade = std::clamp(p.shade[2] / 255.0f, 0.0f, 1.0f);
            const float gain = p.god_ray_strength * (p.god_rays >= 2 ? 1.35f : 0.92f) * fade;
            cb.gr_col[0] = p.god_ray_rgb[0] * gain; cb.gr_col[1] = p.god_ray_rgb[1] * gain; cb.gr_col[2] = p.god_ray_rgb[2] * gain;
            cb.gr_col[3] = p.god_rays >= 2 ? 0.76f : 0.68f;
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
    D3D12_RESOURCE_STATES vol_st_[3] = {}, coldepth_st_ = D3D12_RESOURCE_STATE_UNORDERED_ACCESS, contact_st_[3] = {};
    struct BarrierBatch {
        D3D12_RESOURCE_BARRIER b[8]{};
        UINT n = 0;
        void move(ID3D12Resource* r, D3D12_RESOURCE_STATES& st, D3D12_RESOURCE_STATES to) {
            if (st == to) return;
            b[n] = {};
            b[n].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            b[n].Transition = {r, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, st, to};
            st = to;
            ++n;
        }
        void flush(ID3D12GraphicsCommandList* cmd) { if (n) { cmd->ResourceBarrier(n, b); n = 0; } }
    };
    Ref<ID3D12Resource> cb_[kRing], qbuf_[kRing];
    uint8_t* cb_p_[kRing] = {};
    bool recorded_[kRing] = {};
    Ref<ID3D12QueryHeap> qheap_;
    uint64_t frame_ = 0;
    bool vol_ok_ = false;
    unsigned pane_ = 0;                                  // set_view
    uint32_t contact_cur_ = 0, contact_mask_[2] = {}, contact_win_[2][kViews][4] = {};   // contact_[1 + i]: the views it holds and their windows
    uint64_t contact_pic_ = 0;
    Grid last_grid_;
    uint32_t last_window_[4] = {};
    VolumeTimings timings_;

    // ---------------------------------------------------------------- living fog (execute_fog)
    // descriptor slots after first_ (UAV / SRV pairs where a pass samples the texture)
    enum : uint32_t { kFogAcc = 8, kFogCand, kFogScratchA, kFogScratchB, kFogLevelUav, kFogLevelSrv, kFogFlowUav, kFogFlowSrv, kFogFlow1Uav, kFogFlow1Srv,
                      kFogNoiseUav, kFogNoiseSrv, kFogSceneUav, kFogSceneSrv, kFogColourSrv, kFogBrightUav, kFogBrightSrv = 31,      // 8..23, 31 (24..30: vol/contact SRVs)
                      kFogMistSrv = 7, kFogWispUav = 32, kFogWispSrv = 33 };   // the floor the ground mist lies on (scratch A once the maps are done), the mist's wisps
    static constexpr uint32_t kFogQueries = 8;       // start, end of the compute passes, end of the apply pass; GDL_SCENE_FOG_TIMING: picture grids, maps and flow, inject
    struct CbFog {                  // FogFrame of rt_fog.hlsl
        float lf[4], map[4], org[4], floor[4], ground[4], air[4], amb[4], tint[4], cap[4], scale[4], off_air[4], off_gnd[4], off_ev[4], noise[4], mist[4], wind[4], dbg[4], counts[4], scene[4], art[4], mist2[4], glow[4];
        float day[4], cloud[4], cloud2[4], cloud3[4];     // art pass 3
        float swamp[4];                                   // fog layer pass: swamp mist hue (rgb, luminance 1), strength
        float gothic[4];                                  // gothic pass: nocturnal shadow hue (rgb, luminance 1), dark-room floor (w)
        float flash[2][4];                                // fog events pass: lightning flash: world position / reach, colour / strength (lf_flash)
        float smoke[16][4];                               // smoke pass: bounding sphere of each source's smoke (lf_smoke)
        float smoke_sty[16][4], smoke_stk[16][4];         // fog sources pass: look of each source's smoke (lf_sty, lf_stk; fog_smoke_style)
        float tsrc[16][4];                                // fog colour pass: each source's ground-mist hue and strength (lf_tsrc; fog_tint_colour)
        uint32_t u0[4], u1[4], u2[4], u3[4];
        float actor[32][4], blast[16][4], src[32][4];
        uint32_t bn[1024];
        float water_box[8][4];
        float water_top[2][4];
        float water_n[4];
        float body[4];                                    // mist pass: lf_body
        float range[4];                                   // lf_range: pixel size, previous slice mapping, sky decks
        uint32_t smoke_id[4][4];                          // lf_sid: FogSmokeStyle id per source (0..15)
    };
    static_assert(offsetof(CbFog, smoke_id) == offsetof(CbFog, range) + 16, "CbFog layout must match FogFrame");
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
        check(gdl::pso::create_compute(dev_, &d, GDL_PSO_SITE, reinterpret_cast<void**>(p.put())), "living fog compute pipeline");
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
        // the pipelines this call is missing are one batch, made side by side through the pipeline library (scene_pso.h) and run
        // below; when one fails the markers of the sets in the batch are cleared, so the next call repeats them (as before)
        gdl::pso::Batch batch;
        if (!fog_made_) {
            fog_n_ = fp.level >= 2 ? 192u : 128u;
            check(dev_->CreateRootSignature(0, kFogCSFogMap, sizeof kFogCSFogMap, __uuidof(ID3D12RootSignature), reinterpret_cast<void**>(rs_fog_.put())), "living fog root signature");
            batch.add([this] { fog_noise_init_ = fog_compute(rs_fog_.get(), kFogCSFogNoiseInit, sizeof kFogCSFogNoiseInit); });
            batch.add([this] { fog_map_ = fog_compute(rs_fog_.get(), kFogCSFogMap, sizeof kFogCSFogMap); });
            batch.add([this] { fog_flow_pso_ = fog_compute(rs_fog_.get(), kFogCSFogFlow, sizeof kFogCSFogFlow); });
            batch.on_fail([this] { fog_made_ = false; });
            const D3D12_RESOURCE_STATES sr = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
            fog_acc_ = fog_tex2d(fog_n_, fog_n_, DXGI_FORMAT_R32_UINT, kFogAcc);
            fog_cand_ = fog_tex2d(fog_n_, fog_n_, DXGI_FORMAT_R32G32B32A32_FLOAT, kFogCand);
            fog_scratch_[0] = fog_tex2d(fog_n_, fog_n_, DXGI_FORMAT_R32G32B32A32_FLOAT, kFogScratchA);
            fog_scratch_[1] = fog_tex2d(fog_n_, fog_n_, DXGI_FORMAT_R32G32B32A32_FLOAT, kFogScratchB);
            fog_level_ = fog_tex2d(fog_n_, fog_n_, DXGI_FORMAT_R32G32B32A32_FLOAT, kFogLevelUav);
            dev_->CreateShaderResourceView(fog_level_.get(), nullptr, cpu(first_ + kFogLevelSrv));
            dev_->CreateShaderResourceView(fog_scratch_[0].get(), nullptr, cpu(first_ + kFogMistSrv));
            fog_flow_[0] = fog_tex2d(fog_n_, fog_n_, DXGI_FORMAT_R16G16B16A16_FLOAT, kFogFlowUav);
            fog_flow_[1] = fog_tex2d(fog_n_, fog_n_, DXGI_FORMAT_R16G16B16A16_FLOAT, kFogFlow1Uav, sr);       // "previous" of the first frame (not read: no history)
            dev_->CreateShaderResourceView(fog_flow_[0].get(), nullptr, cpu(first_ + kFogFlowSrv));
            dev_->CreateShaderResourceView(fog_flow_[1].get(), nullptr, cpu(first_ + kFogFlow1Srv));
            fog_flow_cur_ = 0;
            fog_scene_ = fog_tex2d(32, 32, DXGI_FORMAT_R16G16B16A16_FLOAT, kFogSceneUav);
            fog_bright_ = fog_tex2d((w_ + 1) / 2, (h_ + 1) / 2, DXGI_FORMAT_R16_UNORM, kFogBrightUav);       // art pass: glowing art (half-res UNORM, read as L1-cached SRV)
            dev_->CreateShaderResourceView(fog_scene_.get(), nullptr, cpu(first_ + kFogSceneSrv));
            dev_->CreateShaderResourceView(fog_bright_.get(), nullptr, cpu(first_ + kFogBrightSrv));
            {
                D3D12_RESOURCE_DESC d = tex3d_desc(64, 64, 64);
                d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
                fog_noise_ = committed(d, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, "living fog noise");
                D3D12_UNORDERED_ACCESS_VIEW_DESC u{};
                u.Format = d.Format; u.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE3D; u.Texture3D.WSize = 64;
                dev_->CreateUnorderedAccessView(fog_noise_.get(), nullptr, &u, cpu(first_ + kFogNoiseUav));
                dev_->CreateShaderResourceView(fog_noise_.get(), nullptr, cpu(first_ + kFogNoiseSrv));
                d = tex3d_desc(128, 32, 128);
                d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
                fog_wisp_ = committed(d, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, "living fog wisps");
                u.Texture3D.WSize = 128;
                dev_->CreateUnorderedAccessView(fog_wisp_.get(), nullptr, &u, cpu(first_ + kFogWispUav));
                dev_->CreateShaderResourceView(fog_wisp_.get(), nullptr, cpu(first_ + kFogWispSrv));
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
            std::memcpy(fog_cb_.bn, kFogBlueNoise, sizeof fog_cb_.bn);
            fog_made_ = true;
        }
        if (!fog_apply_[ms].get()) {
            batch.add([this, ms] { fog_scene_pso_[ms] = ms ? fog_compute(rs_fog_.get(), kFogCSFogSceneMS, sizeof kFogCSFogSceneMS) : fog_compute(rs_fog_.get(), kFogCSFogScene, sizeof kFogCSFogScene); });
            batch.add([this, ms] { fog_bright_pso_[ms] = ms ? fog_compute(rs_fog_.get(), kFogCSFogBrightMS, sizeof kFogCSFogBrightMS) : fog_compute(rs_fog_.get(), kFogCSFogBright, sizeof kFogCSFogBright); });
            batch.add([this, ms] { fog_splat_[ms] = ms ? fog_compute(rs_fog_.get(), kFogCSFogSplatMS, sizeof kFogCSFogSplatMS) : fog_compute(rs_fog_.get(), kFogCSFogSplat, sizeof kFogCSFogSplat); });
            batch.add([this, ms] { fog_integrate_[ms] = ms ? fog_compute(rs_fog_.get(), kFogCSFogIntegrateMS, sizeof kFogCSFogIntegrateMS)
                                                           : fog_compute(rs_fog_.get(), kFogCSFogIntegrate, sizeof kFogCSFogIntegrate); });
            const uint32_t samples = fp.samples;
            batch.add([this, ms, samples] { fog_apply_[ms] = ms ? graphics(rs_fog_.get(), kFogVSFogApply, sizeof kFogVSFogApply, kFogPSFogApplyMS, sizeof kFogPSFogApplyMS, samples)
                                                                : graphics(rs_fog_.get(), kFogVSFogApply, sizeof kFogVSFogApply, kFogPSFogApply, sizeof kFogPSFogApply); });
            batch.on_fail([this, ms] { fog_apply_[ms] = {}; });
        }
        if (rt && !fog_inject_rt_.get()) {
            check(dev_->CreateRootSignature(0, kFogCSFogInject, sizeof kFogCSFogInject, __uuidof(ID3D12RootSignature), reinterpret_cast<void**>(rs_fog_rt_.put())), "living fog root signature (rays)");
            batch.add([this] { fog_inject_rt_ = fog_compute(rs_fog_rt_.get(), kFogCSFogInject, sizeof kFogCSFogInject); });
        }
        if (!rt && !fog_inject_ss_[ms].get())
            batch.add([this, ms] { fog_inject_ss_[ms] = ms ? fog_compute(rs_fog_.get(), kFogCSFogInjectSSMS, sizeof kFogCSFogInjectSSMS)
                                                           : fog_compute(rs_fog_.get(), kFogCSFogInjectSS, sizeof kFogCSFogInjectSS); });
        batch.run();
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
    float fog_near_ = 0.0f, fog_far_ = 0.0f;
    uint64_t fog_frame_ = 0;
    Grid fog_grid_;
    uint32_t fog_window_[4] = {};
    ID3D12Resource* fog_colour_ = nullptr;
    Ref<ID3D12RootSignature> rs_fog_, rs_fog_rt_;
    Ref<ID3D12PipelineState> fog_noise_init_, fog_map_, fog_flow_pso_, fog_inject_rt_, fog_scene_pso_[2], fog_bright_pso_[2], fog_splat_[2], fog_inject_ss_[2], fog_integrate_[2], fog_apply_[2];
    Ref<ID3D12Resource> fog_acc_, fog_cand_, fog_scratch_[2], fog_level_, fog_flow_[2], fog_scene_, fog_noise_, fog_bright_, fog_wisp_;
    Ref<ID3D12Resource> cbf0_[kRing], cbf1_[kRing], fog_qbuf_[kRing];
    uint8_t* cbf0_p_[kRing] = {};
    uint8_t* cbf1_p_[kRing] = {};
    bool fog_recorded_[kRing] = {};
    CbFog fog_cb_;
    Ref<ID3D12QueryHeap> fog_qheap_;
    VolumeTimings fog_timings_;
};

} // namespace gdl::rt
