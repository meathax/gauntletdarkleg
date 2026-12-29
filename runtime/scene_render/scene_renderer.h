#pragma once
// Direct3D 12 renderer for SceneFrames (runtime/scene): object-space geometry through a vertex
// shader with the game's model-view and projection, the Voodoo colour path per draw, float
// reverse-Z depth, optional MSAA, anisotropic filtering, a wider horizontal view, projection
// jitter and a motion-vector target. It renders into targets supplied by the caller on a device
// and queue supplied by the caller (or creates its own device); it never reads back.
// See docs/scene_render.md.

#include "scene_capture.h"
#include "scene_geometry.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

struct ID3D12Device;
struct ID3D12CommandQueue;
struct ID3D12Resource;

namespace gdl::scene_render {

// How stacked multiply-blended particle systems (smoke: blend factors 2 / 0) are drawn when the
// picture as a whole is not rendered through the exact 5-6-5 path (docs/scene_render.md 11.1).
enum class SmokeMode : uint8_t {
    kFloat,        // plain float multiply blend (goes black: forty layers of dst * src)
    kReplay,       // order-independent accumulation + per-pixel replay of the 5-6-5 recurrence
    kArcadeRatio,  // exact ordered 5-6-5 path on the arcade pixel grid against a downsampled copy of the
                   // scene; the result is applied to the picture as a per-channel darkening ratio
};
// kArcadeRatio only: how the arcade-grid ratio is brought to the target resolution.
enum class SmokeUpsample : uint8_t {
    kNearest,        // one ratio per arcade pixel (blocky at high resolution, grain as authored)
    kBilinear,       // bilinear ratio (smooth, the dither grain is blurred)
    kBilinearGrain,  // bilinear envelope (4x4 dither period averaged out) times the per-arcade-pixel grain
    kSmooth,         // the envelope alone: no screen-locked dither pattern (input of a temporal upscaler)
};

struct RenderOptions {
    uint32_t width = 512, height = 384;   // size of the targets in pixels
    float aspect = 4.0f / 3.0f;           // displayed aspect; the game width is 512 * aspect / (4/3)
    unsigned msaa = 1;                    // 1, 2, 4 or 8 samples (internal; the delivered targets are single-sample)
    unsigned aniso = 1;                   // 1 = trilinear / bilinear, up to 16
    bool mips = false;                    // build mip chains (off reproduces the preview: largest level only)
    bool exact565 = false;                // integer 5-6-5 blend with dither for every draw (no MSAA, no smoke replay, no 2D layer)
    bool snap = false;                    // snap projected vertices to 1/8 game pixel
    bool hud = true;
    // Size of OutputTargets::layer2d when it is not width x height: the 2D draws (HUD, text, movie blits) are
    // then rasterised on that grid, e.g. the arcade grid 512 x 384. 0 = the size of the other targets.
    uint32_t layer_width = 0, layer_height = 0;
    // The 2D layer is on the arcade grid (hud_style original_pixels): the HUD keeps the arcade texels. Otherwise it
    // is at output resolution and the HD HUD pack applies, whatever the 3D render size (upscalers, render scale) and
    // whether the layer is 4:3 inside a wide picture.
    bool layer_arcade_grid = false;
    // Wide views with the HUD in its 4:3 layout: the 3D window reaches the bottom of the screen in the side areas
    // (left and right of the 4:3 picture), so the band the 4:3 HUD occupies is not left empty beside it; inside
    // the 4:3 columns the band stays the clear colour, as at 4:3.
    bool fill_hud_band = false;
    bool particles = true;
    unsigned enhancements = 0;        // SceneEnhancement mask
    unsigned gore_level = 0;           // 0 off, 1 low, 2 medium, 3 high, 4 extreme; never changes game state
    bool fog = true;
    bool fog_signed = false;              // fog may darken (the port and MAME only brighten)
    bool gamma = true;                    // DAC gamma table applied at delivery
    bool layer_gamma = true;              // with gamma: the draws into OutputTargets::layer2d through the table too
    bool blend_bias = true;               // float path: add the mean of the 5-6-5 blend (dither subtraction, >> 8) to blended draws
    bool three_d = true;                  // draw objects / polygon list / particles
    bool lightmaps = true;
    SmokeMode smoke = SmokeMode::kArcadeRatio;
    SmokeUpsample smoke_upsample = SmokeUpsample::kBilinearGrain;
    bool depth_bias = true;               // apply the node depth bias (+0xC) as the game does (W-buffer bias)
    bool uv_anim = true;                  // apply UV animation entries (node flag 0x10000000)
    bool depth_of_field = false;          // non-gameplay-only cinematic finish; never applied in game state 0x400F
    unsigned particle_quality = 0;        // 0 original, 1 enhanced, 2 ultra; renderer-only visual treatment
    unsigned material_model = 0;          // 0 original/conservative, 1 reconstructed PBR defaults
    unsigned pbr_texture_detail = 0;      // 0 original texels, 1 local derivative normal/roughness maps
    // Authored material maps (runtime/scene_render/material_pack.h): 0 off, 1 standard (maps kept up to 128 px, 96 MB),
    // 2 high (full size, 256 MB); -1 = from GDL_SCENE_MATERIAL_MAPS (off|standard|high; unset: standard). Only with
    // material_model != 0, decided at construction; a texture without a pack entry keeps the derived PBR path.
    int material_maps = -1;
    std::string material_pack_path;       // folder or .gdlmat file; empty: GDL_SCENE_MATERIAL_PACK, then <exe folder>/materials
    // Surface relief (docs/scene_render.md "Surface relief and water"): parallax occlusion mapping with contact refinement and
    // self-shadowing on flat stone, brick, tile, timber and ground textures, plus a bounded true displacement of close large
    // surfaces (high only). 0 off, 1 low, 2 high; -1 = from GDL_SCENE_PARALLAX_RELIEF (off|low|high|0|1|2; unset = off).
    // Decided at construction (it selects a shader variant); the exact 5-6-5 mode never uses it.
    int parallax_relief = -1;
    // Water (material class 8 only): animated multi-octave wave normals, fresnel reflection (screen space, sky fallback, ray
    // traced with ultra when ray-traced lighting is on), refraction with depth absorption, shore softness and foam,
    // caustics on the bed. 0 off, 1 standard, 2 enhanced, 3 ultra; -1 = from GDL_SCENE_WATER_QUALITY
    // (off|standard|enhanced|ultra|0..3; unset = off). Needs one sample per pixel (no MSAA); decided at construction.
    int water_quality = -1;
    // Surface weathering (scene_weathering.h, docs/NEXTGEN_OPTIONS_weathering.md): macro variation, crevice dirt, damp, puddles, moss,
    // dust / frost per realm on the static light-mapped world. 0 off, 1 low, 2 high; -1 = from GDL_SCENE_WEATHERING
    // (off|low|high|0..2; unset = off). Decided at construction (shader variant); never with exact565. With material_model != 0
    // the damp and the puddles also change roughness and highlights; without it the layer is the albedo part alone.
    int surface_weathering = -1;
    // Dynamic realm weather (scene_weather.h): rainstorms with animated puddle raindrop ripples, exterior wall rain rivulets,
    // distant lightning flashes in Living Fog, alpine blizzards, sand sheets, and volcanic ash/ember squalls (auto-suppressed
    // indoors). 0 off, 1 standard, 2 high; -1 = GDL_SCENE_WEATHER (off|standard|high|0..2; unset = off).
    int dynamic_weather = -1;
    // Interactive 2D surface simulation (scene_ripples.h): 256x256 world-anchored sliding-grid 2D wave-equation water/puddle
    // ripples & wakes plus persistent recessed snow/sand/mud footprints & drag trails. 0 off, 1 on;
    // -1 = GDL_SCENE_INTERACTIVE_SURFACES (off|on|0|1; unset = off).
    int interactive_surfaces = -1;
    // Character shading (docs/NEXTGEN_OPTIONS_characters.md): per-texel skin / metal / cloth / hair / leather / gem shading,
    // light-relative rim and specular occlusion on heroes, enemies and bosses. 0 off, 1 enhanced, 2 ultra; -1 = from
    // GDL_SCENE_CHARACTER_SHADING (off|enhanced|ultra|0..2; unset = off). Decided at construction (shader variant).
    int character_shading = -1;
    // Fitted hero lighting, independent of DXR. -1 reads GDL_SCENE_CHARACTER_LIGHTING.
    int character_lighting = -1; // 0 off, 1 on (default)
    int character_models = -1;   // 0 arcade, 1 enhanced (default); -1 = GDL_HD_HEROES
    // Living slime enemies (scene_slime.inl): the sky realm's floor slimes as lit, translucent, animated goo domes that glow on
    // their surroundings. 0 off, 1 on; -1 = from GDL_SCENE_SLIME (off|on|0|1; unset = on). Decided at construction (shader variant).
    int slime_enemies = -1;
    unsigned transparent_surfaces = 0;    // 0 arcade composition, 1 enhanced refraction/absorption
    unsigned environment_lighting = 0;    // 0 authored only, 1 balanced hemisphere, 2 high environment fill
    unsigned geometry_detail = 0;         // 0 original, 1 smoothed, 2 enhanced, 3 ultra (GPU PN-triangle tessellation + high-budget displacement)
    unsigned adaptive_quality = 0;        // 0 fixed, 1 balanced, 2 performance-preserving high
    unsigned gpu_fx = 0;                  // GPU smoke / fire simulation: 0 off, 1 standard, 2 high (GDL_SCENE_GPU_FX)
    bool chimney_smoke = true;            // Sky deck chimney / engine smoke columns as soft simulated plumes, even with gpu_fx 0 (GDL_SCENE_CHIMNEY_SMOKE=0 off)
    unsigned decals = 0;                  // projected persistent decals: 0 off, 1 low, 2 high (GDL_SCENE_DECALS)
    // Special-attack effects (special_fx/, docs/EFFECTS_OVERHAUL_PLAN.md): 0 off, 1 standard, 2 high; -1 = GDL_SCENE_SPECIAL_FX
    // (off|standard|high|0..2; unset = off). Renderer only (game state never changes); decided at construction; never with exact565.
    // special_fx_flash / special_fx_distortion: 0 off, 1 on, -1 = GDL_SCENE_SPFX_FLASH / GDL_SCENE_SPFX_DISTORTION (unset = on).
    // reduced_motion: 1 forces flash, kick, stop-time tint and distortion off; -1 = GDL_SCENE_REDUCED_MOTION (unset = off).
    int special_fx = -1;
    int special_fx_flash = -1;
    int special_fx_distortion = -1;
    int reduced_motion = -1;
    bool jitter = false;                  // Halton (2, 3) sub-pixel projection jitter
    uint32_t jitter_phases = 0;           // length of the jitter cycle; 0 = 8 * upscale_ratio^2 (rounded up)
    float upscale_ratio = 1.0f;           // output width / render width of the upscaler that consumes the frame
    uint32_t jitter_start = 0;            // index of the first frame in the cycle (the offline tool continues a sequence)
    bool sync = false;                    // wait for the GPU at the end of render() (the offline tool; gives gpu_ms of this frame)
    bool precreate_states = true;         // create every pipeline state at construction
    std::string shader_cache_dir;         // compiled shader bytecode is cached here when not empty
    std::atomic<unsigned>* shaders_remaining = nullptr; // optional progress during construction
    bool debug_particles_write_depth = false;   // test only: every particle system writes depth (it must still write no motion vector)
    int debug_only_type = -2;             // debug: draw only objects of this mesh type (-1 = C path)
    // Ray-traced lighting (runtime/gpu/rt, docs/raytracing.md): 0 off, 1 low, 2 medium, 3 high, 4 ultra; -1 = from the
    // environment variable GDL_SCENE_RT (off|low|medium|high|ultra|on; unset = off). Needs DXR 1.1 + shader model 6.6; without
    // it the renderer runs as if 0 (SceneRenderer::rt_status() says why). On forces MSAA 1 (use DLAA / an upscaler).
    // Decided at construction; set_rt_level() switches between off and the levels afterwards.
    int rt_level = -1;
    int rt_gi_level = -1;                // -1 GDL_SCENE_RT_GI (off|low|medium|high), independent indirect GI
    int rt_debug = 0;                     // 0 picture; 1 shadow, 2 ambient occlusion, 3 bounce light, 4 composite factor
    // Ray-traced volumetric fog (froxel grid lit by the ray-traced lights, rt_volume.h): 0 off, 1 low, 2 medium, 3 high;
    // -1 = environment GDL_SCENE_RT_VOLUMETRICS (off|low|medium|high|0..3; legacy GDL_SCENE_VOLUMETRICS 0|1|2 = off|low|high).
    // Needs ray-traced lighting (or RTGI) so that there is a ray-traced scene.
    int rt_volumetrics = -1;
    // Contact shadows and contact occlusion on characters, props and the ground around them: 0 off, 1 low, 2 high; -1 =
    // environment GDL_SCENE_CONTACT_SHADOWS (off|low|high|0..2). Ray traced with ray-traced lighting, else screen space
    // (single-sample frames only).
    int contact_shadows = -1;
    // Living fog (docs/NEXTGEN_OPTIONS_fog.md): the froxel volume with a drifting, lit, moving density and a real ground layer
    // that actors part; with and without ray tracing. 0 off, 1 standard, 2 high; -1 = environment GDL_SCENE_LIVING_FOG
    // (off|standard|high|0..2; unset = off). rt_volumetrics stays the grid quality. Replaces the analytic ground mist while on.
    int living_fog = -1;
    // Ray-traced volumetric sun & moon god rays: shadowed crepuscular light shafts through arches, canopies and towers in
    // the volumetric fog grid (rt_fog.hlsl / rt_volume.hlsl). 0 off, 1 standard, 2 high; -1 = GDL_SCENE_GOD_RAYS (unset = off).
    int god_rays = -1;
    // Shadowed lights of the ray-traced lighting: the brightest dynamic lights of each pixel that cast their own shadow every
    // frame (1..16, gdl::rt::Params::shadow_lights); -1 = environment GDL_SCENE_RT_SHADOW_LIGHTS, unset = 4.
    int rt_shadow_lights = -1;
    // DLSS Ray Reconstruction denoises the lighting: the renderer's own denoiser is skipped and the picture carries the
    // noisy one-sample lighting; the guide buffers are SceneRenderer::rt_guides()
    bool rt_external_denoiser = false;
    // World geometry of the ray-traced scene (docs/raytracing.md section 11): 0 off (what the game drew plus a few remembered
    // casters), 1 nearby (the level geometry within rt_world_radius of the camera joins the acceleration structure), 2 full
    // (the whole node tree, bounded by the instance cap); -1 = GDL_SCENE_RT_WORLD (off|nearby|full), unset = nearby.
    // rt_world_radius: world units around the camera for "nearby", 0 = GDL_SCENE_RT_WORLD_RADIUS, unset = 140.
    int rt_world = -1;
    float rt_world_radius = 0.0f;
    // Path tracing (docs/raytracing.md section 12): 0 off, 1 low, 2 medium, 3 high, 4 ultra (Unleashed); -1 = GDL_SCENE_PT (off|low|medium|high|ultra|on).
    // When on it supersedes the RTGI tier (rt_gi_level): the bounce rays end in a world-space radiance cache and the lights
    // (every torch, lava pool, rune, gem, spell and emissive surface) are sampled as area lights from a light grid. The direct
    // tier rt_level still selects shadows / ambient occlusion. Needs DXR 1.1 like the other tiers.
    int path_tracing = -1;
    // Per-realm SDR cinematic color grading (scene_grade.h, pure SDR split-toning + filmic contrast, zero HUD impact):
    // 0 off, 1 subtle, 2 gothic; -1 = GDL_SCENE_COLOR_GRADING (off|subtle|gothic|0..2; unset = off).
    int color_grading = -1;
    // Ray-traced glossy reflections (runtime/gpu/rt): dedicated GGX VNDF specular RT pass decoupled from diffuse GI,
    // with virtual-hit-point temporal reprojection and roughness-adaptive bilateral denoising. 0 off, 1 standard, 2 high;
    // -1 = GDL_SCENE_RT_REFLECTIONS (off|standard|high|0..2; unset = off). Inert without ray-traced lighting.
    int rt_reflections = -1;
    // Bounce lighting of the ray-traced GI and path tracing (docs/raytracing.md): bounce_quality 0 off, 4 conservative, 1 low, 2 medium,
    // 3 high scales the bounce ray budget and cache update rate; bounce_depth 1..4 is the path-tracing indirect bounce
    // count. -1 = GDL_SCENE_BOUNCE_QUALITY / GDL_SCENE_BOUNCE_DEPTH (unset = high / 2). Inert without a ray-traced scene.
    int bounce_quality = -1;
    int bounce_depth = -1;
    // Translucent objects as partial shadow occluders: 0 off, 1 low (more light passes), 2 high (deeper shadow); -1 =
    // GDL_SCENE_TRANSLUCENT_SHADOWS (unset = off). Inert without ray-traced lighting.
    int translucent_shadows = -1;
    // [lights] Light sources of the dark world (scene_light_sources.h, docs/NEXTGEN_OPTIONS_lights.md); all need a ray-traced
    // scene and are decided at construction. baked_light_sources: static lights found in the level's light maps, 0 off, 1 on;
    // -1 = GDL_SCENE_BAKED_LIGHTS. hero_light: a soft class-tinted light on every live hero, 0 off, 1 soft, 2 strong; -1 =
    // GDL_SCENE_HERO_LIGHT. living_flames: torch-class lights breathe and wander, 0 off, 1 on; -1 = GDL_SCENE_LIVING_FLAMES.
    int baked_light_sources = -1;
    int hero_light = -1;
    int living_flames = -1;
    // De-lit albedo (scene_delit.h, docs/NEXTGEN_OPTIONS_delit.md): while ray-traced lighting, RT GI or path tracing is on,
    // opaque surfaces use a copy of their texture with the painted light, occlusion and highlights taken out, and light-mapped
    // surfaces take the ray-traced light only where their baked light leaves room. 0 off, 1 auto, 2 strong; -1 =
    // GDL_SCENE_DELIT (off|auto|strong), unset = auto. Decided at construction; nothing changes while ray tracing is off.
    int delit_albedo = -1;
    // Lighting mood (scene_relight.h, docs/NEXTGEN_OPTIONS_relight.md): the baked light (light maps, vertex shade, ambient) is
    // compressed per realm so dark places are dark and the light sources carry the picture; ray-traced shadows and occlusion
    // are no longer capped. 0 arcade, 1 enhanced; -1 = GDL_SCENE_LIGHTING_MOOD (arcade|enhanced), unset = arcade.
    // Works without ray tracing. Decided at construction; never with exact565.
    int lighting_mood = -1;
    // Specular highlights of the ray-traced lights (a GGX lobe per light in the composite): 0 off, 1 on; -1 =
    // GDL_SCENE_RT_SPECULAR (off|on), unset = off. Inert without a ray-traced scene.
    int rt_specular = -1;
    // Scale the path-tracing sample budget (light candidates, cache updates, bounce rays) with the measured GPU time
    // (6 / 4 / 2.5 ms at 1440p on High / Medium / Low); GDL_SCENE_PT_ADAPT=0 disables it (the offline tool does by default).
    bool pt_adaptive = true;
    // Draw distance (scene_draw_distance.h, docs/NEXTGEN_OPTIONS_drawdistance.md): 0 arcade, 1 extended, 2 max; -1 =
    // GDL_SCENE_DRAW_DISTANCE (arcade|extended|max), unset = arcade. The renderer applies the fog part (table pushed out /
    // exponential atmosphere); the object part is select_draw_distance() on the capture (SceneDriver / live source).
    int draw_distance = -1;
    // Sky and atmosphere (scene_sky.h, docs/NEXTGEN_OPTIONS_sky.md): sky measured from the level's own backdrop art, aerial
    // perspective / height haze, sun glare, edge-aware de-banded backdrop smoothing, a cloud layer over the Sky realm's void
    // (ultra), and that sky as the light of rays leaving the scene. 0 off (arcade), 1 enhanced, 2 ultra; -1 = GDL_SCENE_SKY
    // (off|enhanced|ultra|0..2; unset = off). Decided at construction; never with exact565.
    int sky_quality = -1;
    // Auto exposure (scene_exposure.h, docs/NEXTGEN_OPTIONS_exposure.md): histogram metering of the 3D picture (never the HUD or
    // menus), 1 to 2 s adaptation, a filmic tone curve and a bloom of what exceeds display white. 0 off, 1 on; -1 =
    // GDL_SCENE_AUTO_EXPOSURE (off|on|0|1; unset = off). Decided at construction; never with exact565.
    int auto_exposure = -1;
};

// Ray-traced world geometry settings (shared by the renderer, SceneDriver and the live source).
int rt_world_parse(const char* text);                  // "off|nearby|full|0|1|2" -> 0..2, unset/unknown -> -1
float rt_world_default_radius();                       // 140 or GDL_SCENE_RT_WORLD_RADIUS
// Moves the objects the game culled (node byte +1 bit 0x10 clear, a capture made with include_culled) that lie within
// `radius` world units of the camera into frame.rt_world, nearest first, at most `max_objects`, with the LOD the game
// would pick; opaque candidates only. ram may be null (LOD 0). Returns the number kept; frame.rt_world is replaced only
// when there are some. Call before select_wide() removes the culled objects.
// strip_culled: also remove the culled objects from frame.objects (what SceneDriver::submit does when there is no wide cull), so
// that the frame copies made on the way to the renderer stay small.
// The region kept is the sphere of `radius` around the camera united with the displayed view volume of `aspect` (the widescreen
// side strips) grown by a margin (rt_world_policy.h). Callers pass rt_world_collect_radius(radius): the renderer judges
// resident objects against a relaxed region (hysteresis) and needs those candidates too.
uint32_t collect_rt_world(const gdl::scene::GuestRam* ram, gdl::scene::SceneFrame& frame, float radius, uint32_t max_objects,
                          bool strip_culled = false, float aspect = 4.0f / 3.0f);
inline float rt_world_collect_radius(float radius) { return radius * 1.25f; }

// Device and queue of the presenter. Null members: the renderer creates its own.
struct DeviceBinding {
    ID3D12Device* device = nullptr;
    ID3D12CommandQueue* queue = nullptr;
    bool warp = false;                    // own device only: software adapter
};

// Targets of the caller, as CPU descriptor handle values (D3D12_CPU_DESCRIPTOR_HANDLE::ptr).
// All are RenderOptions::width x height, one sample:
//   colour   R8G8B8A8_UNORM render target view
//   motion   R16G16_FLOAT render target view
//   depth    D32_FLOAT depth stencil view
//   layer2d  R8G8B8A8_UNORM render target view, optional (0 = draw the 2D layer into colour)
//   particle_mask  R8_UNORM render target view, optional: coverage of the particles (smoke, sparks) for the
//            reactive mask of an upscaler; 0 where there is none. Particles never write motion vectors.
// The resources must be in RENDER_TARGET / DEPTH_WRITE state and are left in it.
struct OutputTargets {
    size_t colour = 0, motion = 0, depth = 0, layer2d = 0, particle_mask = 0;
};

struct FrameInfo {
    float logo_rect[4] = {};             // left, top, right, bottom in 2D layer texels
    float jitter_x = 0, jitter_y = 0;     // pixels, see docs/scene_render.md section 6
    uint32_t jitter_index = 0;
    float near_z = 1.0f;                  // depth = near_z / view z
    float game_width = 512.0f;            // game pixels across the target
    float gamma[3] = {1, 1, 1};           // DAC gamma of the frame (applied to colour when RenderOptions::gamma)
    uint32_t jitter_phases = 0;           // length of the jitter cycle in use
    // 3D window in target pixels (left, top, right, bottom): the rest of the frame is the HUD strip,
    // which holds no 3D content (depth 0, motion 0). An upscaler only needs to process the window.
    uint32_t window[4] = {0, 0, 0, 0};
    // Camera of this frame and of the previous displayed frame (for frame generation).
    //   view / prev_view: world -> view, 3 rows x 4 columns, row-major (view = M * (world, 1)); the view
    //     space is the game's: x right, y up, z forward (positive depth), left-handed.
    //   projection: 4 x 4 row-major for column vectors, unjittered: clip = P * (view, 1), clip.w = view z,
    //     ndc = clip.xyz / clip.w with x right, y up, depth = near_z / view z (reverse-Z, infinite far plane).
    //   prev_projection: the same for the previous displayed frame.
    //   camera_position / prev_camera_position: world space.
    //   tan_half_fov_x / y: half extents of the view at depth 1 about the projection centre line.
    float view[12] = {}, prev_view[12] = {};
    float projection[16] = {}, prev_projection[16] = {};
    float camera_position[3] = {}, prev_camera_position[3] = {};
    float tan_half_fov_x = 0, tan_half_fov_y = 0;
};

struct RenderStats {
    uint32_t objects = 0, objects_not_drawn = 0, draws = 0, triangles = 0, particles = 0, polys = 0, blits = 0;
    // The game's own 2D art (opaque blits) covered (nearly) the whole 4:3 frame: the screen is a 2D one (character
    // select, level tally / shop / join, map, credits, movies) even when the 3D world is still drawn behind it. Nothing
    // beside the 4:3 area belongs to it (runtime/gpu/scene_source.cpp: GpuImage::layer_backdrop).
    bool full_frame_2d = false;
    uint32_t textures = 0, lightmaps = 0, textures_missing = 0, meshes = 0, copies = 0, smoke_passes = 0, pipeline_states = 0;
    uint32_t late_pso = 0;                // pipelines created after the renderer was built (cumulative, all renderers of the process; scene_pso.h)
    uint32_t sprites = 0, waits = 0;
    uint32_t gore_pools = 0, gore_fragments = 0, gore_drops = 0;
    // GPU effects (gpu_fx / decals): spawn groups and new particles of the frame, decals drawn, GPU ms of the newest synced frame
    uint32_t fx_groups = 0, fx_spawned = 0, fx_decals = 0;
    double fx_ms = 0, fx_decal_ms = 0;
    // special_fx: emitters and lights of the frame, core CPU ms, GPU ms of its passes (newest synced frame)
    uint32_t spfx_emitters = 0, spfx_lights = 0;
    double spfx_cpu_ms = 0, spfx_gpu_ms = 0;
    // 2D blits not drawn this frame: texture not describable / texture not available (diagnostics); the ids of
    // the first ones (bit 31 set: not available)
    uint32_t blits_no_desc = 0, blits_no_tex = 0, blit_skip_tex[8] = {};      // waits: times render() had to wait for the GPU before it could record
    double gpu_ms = 0, cpu_ms = 0;        // gpu_ms: this frame with RenderOptions::sync, else the newest finished frame
    float quality_scale = 1.0f;          // adaptive RT/effect sample scale selected for the reported frame
    // Cache builds inside this render() call (first use of a texture, light map or mesh): counts and host time.
    uint32_t built_textures = 0, built_meshes = 0;
    double tex_load_ms = 0, tex_upload_ms = 0, mesh_decode_ms = 0, mesh_build_ms = 0;
    // Ray-traced lighting: level used by this frame (0 = off) and GPU time per pass of the newest finished frame
    int rt_level = 0;
    uint32_t rt_instances = 0, rt_blas = 0, rt_offscreen = 0;   // rt_offscreen: of the instances, casters kept from earlier frames
    // World residency (RenderOptions::rt_world): instances added from the node tree this frame (rt_world_instances, of
    // them rt_world_built had to rebuild their records), entries and bytes resident, bottom-level structure bytes
    uint32_t rt_world_instances = 0, rt_world_built = 0, rt_world_resident = 0;
    uint32_t rt_world_hyst = 0, rt_world_capdrop = 0, rt_world_deferred = 0;   // kept by hysteresis / cut by the instance cap / records deferred by the build budget (this frame)
    uint64_t rt_world_bytes = 0, rt_blas_bytes = 0;
    uint32_t rt_churn = 0;     // GDL_SCENE_RT_CHURN=1: objects that entered or left the acceleration structure since the previous frame
    uint64_t static_vertex_bytes = 0, static_index_bytes = 0;     // used of the static geometry buffers (128 MiB / 32 MiB)
    double rt_as_ms = 0, rt_trace_ms = 0, rt_denoise_ms = 0, rt_composite_ms = 0;
    double rt_volume_ms = 0, rt_contact_ms = 0, rt_volume_apply_ms = 0;   // froxel fog, contact rays + filter, apply pass
    // Path tracing: tier in use (0 = off), GPU ms of the light grid + radiance cache update, sample budget (0.35..1), lights of the frame
    int pt_level = 0;
    double rt_pt_ms = 0;
    float pt_budget = 1.0f;
    uint32_t pt_lights = 0;
    // Material maps: entries in the pack, textures of this level that have maps resident, their video memory, draws that used them
    uint32_t material_pack_entries = 0, material_textures = 0, material_draws = 0;
    uint64_t material_vram_bytes = 0;
    uint32_t delit_draws = 0;             // de-lit albedo: opaque batches drawn with the de-lit copy (ray-traced frames)
    // Surface relief and water: batches drawn with relief constants / with true displacement, water batches resolved this
    // frame (and runs of them), runs that used the ray-traced reflection / refraction pass
    uint32_t relief_draws = 0, displaced_draws = 0, water_batches = 0, water_runs = 0, water_rt_runs = 0;
    uint32_t water_hidden_models = 0;   // offscreen model submissions across all mirrored planes
    uint32_t lava_batches = 0, ice_batches = 0, ocean_batches = 0;   // fluids (scene_fluids.inl): lava / ice batches
    uint32_t fluid_profile[24] = {};      // batches drawn per authoring profile id of the material pack (16 water, 18 lava, 9 ice, 8 snow, 19 fire, 17 glass)
    uint32_t blob_shadows_hidden = 0;    // the game's blob shadows left out under the ray-traced key-light shadows
    uint32_t soft_draws = 0, soft_depth_copies = 0;   // soft light shafts: draws that fade against the scene depth, depth copies made for them
    double sky_ms = 0;                    // sky and atmosphere passes (background + measure + aerial), GPU ms of a finished frame
    // Silent per-frame limits (tools/audit/effects_matrix.py reports them): texture descriptors in use / available, draws and
    // dynamic-vertex requests refused because kMaxDraws / the dynamic buffer was full
    uint32_t srv_used = 0, srv_capacity = 0, draws_dropped = 0, dyn_dropped = 0;
    uint32_t morphs = 0, morph_mismatch = 0;   // keyframe morph draws / pairs left stepped (topology differs)
};

// A texture created and filled off the render thread (SceneRenderer::prepare_texture).
struct PreparedTexture;
// Video memory the texture holds while alive (all mips at the device's allocation size, plus its de-lit copy and material
// maps): what a cache that keeps prepared textures counts against its budget.
uint64_t prepared_texture_bytes(const PreparedTexture& texture);

class SceneRenderer {
public:
    // ---- cache builds off the render thread (docs/gpu_live.md round 3)
    // Any thread: creates the GPU texture and its filled upload buffer. Nothing is submitted.
    std::shared_ptr<PreparedTexture> prepare_texture(const uint8_t* rgba, uint32_t width, uint32_t height, uint32_t texture_mode,
                                                     bool world_texture=true, const std::string& character_model={}) const;
    // Render thread: hand over what a worker prepared; installed at the start of the next render()
    // (one copy command and one descriptor per texture). A null texture / mesh records "not available",
    // so that render() does not try to build it itself. uv_slot = -1: no scroll slot.
    // One prepared texture may be adopted under several ids and again after flush_caches() (it is copied to
    // the GPU once); texture_mode is that of the id (clamp bits).
    void adopt_texture(uint32_t tid, std::shared_ptr<PreparedTexture> texture, uint32_t texture_mode, int16_t uv_slot, uint8_t aspect);
    void adopt_lightmap(uint32_t model, uint32_t offset_word_address, std::shared_ptr<PreparedTexture> texture);
    void adopt_mesh(uint32_t lodrec, std::unique_ptr<gdl::scene::Mesh> mesh);
    // Another model was loaded in place into this model slot (a hero at continue / join): forget what was learnt from
    // its texture names. Its textures and meshes are replaced as the new ones are adopted; nothing else is flushed.
    void forget_model(uint32_t model);
    // GPU objects the renderer has finished with (upload buffers of installed textures, the textures of a
    // flushed cache) are handed to this function instead of being released inside render() / flush_caches():
    // releasing a few hundred of them costs the calling thread tens of milliseconds. The receiver drops the
    // pointer on another thread. Null (default): released in place.
    void set_retire_sink(std::function<void(std::shared_ptr<void>)> sink);

    SceneRenderer(const RenderOptions& options, gdl::scene::TextureSource* textures, const DeviceBinding& binding = DeviceBinding());
    ~SceneRenderer();
    SceneRenderer(const SceneRenderer&) = delete;
    SceneRenderer& operator=(const SceneRenderer&) = delete;

    // Records and submits one frame into `out`. prev (may be null) is the previously displayed
    // frame; prev_index gives, per object of cur, the index of the same object in prev or -1 (then
    // the motion vector of that object is camera-only). Returns when the commands are submitted
    // (RenderOptions::sync: when the GPU has finished).
    void render(const gdl::scene::GuestRam& ram, const gdl::scene::SceneFrame& cur, const gdl::scene::SceneFrame* prev,
                const std::vector<int>* prev_index, const OutputTargets& out, FrameInfo* info = nullptr);
    // Drops every texture, light map and mesh (level change). Waits for the GPU.
    void flush_caches();
    // Re-reads the per-texture state that the game changes after a texture is loaded (scroll flag and slot of
    // the texture record) for every cached texture. Call with each new RAM snapshot. Returns how many changed.
    uint32_t refresh_texture_state(const gdl::scene::GuestRam& ram);
    void wait_for_gpu();
    // The DAC output tables the Voodoo applies at scan-out (red[32], green[64], blue[32] by 5-6-5 pixel, as
    // runtime/gpu/gpu_context.h dac_tables): used instead of the gamma read from the capture
    // (FrameState::gamma) from the next render() on, when RenderOptions::gamma. Null: back to FrameState::gamma.
    void set_dac_tables(const uint8_t* tables);
    // [title camera] Weight 0..1 of the cinematic title finish (warm grade, soft background focus; title_camera.h) from the
    // next render() on. 0 (default) leaves the picture as it was.
    void set_title_finish(float weight);
    // The captures the displayed frame is moving towards, nearest first (null: none, or a cut lies between), and the
    // game time of the displayed frame between them. The fitted heroes' cloth is solved for them in the background
    // (scene_hero.inl hero_advance). Holds for every render() until the next call; the frames must outlive those.
    struct LookAhead { const gdl::scene::SceneFrame* next[2] = {}; float clock = 0.0f; };
    void set_look_ahead(const LookAhead& ahead);
    // The character select stage (runtime/select3d): the new models it shows or may be asked for next, most wanted first,
    // and how many loaded ones to keep (0: no stage). They are loaded by the coming render() calls in the background.
    struct HeroChoice { unsigned cls = 0, colour = 0; };
    void set_hero_stage(std::vector<HeroChoice> wanted, unsigned keep);
    // After render(): the hero of this player slot was left out, his new model is still on its way.
    bool hero_waiting(unsigned slot, unsigned cls, unsigned colour) const;
    const RenderStats& stats() const;
    unsigned sample_count() const;
    // Ray-traced lighting: whether it can run on this renderer (constructed with a level > 0 on a capable device), the
    // reason when not, and the level in use. set_rt_level(0) switches it off (the frame is the plain renderer's);
    // a level > 0 only works when rt_available().
    bool rt_available() const;
    const std::string& rt_status() const;
    // What prepare_texture() attaches to a texture besides its texels (material-map level, de-lit level): a caller that keeps
    // prepared textures across renderers must drop them when this differs from the renderer they were made by.
    uint32_t texture_variant() const;
    int rt_level() const;
    int rt_gi_level() const;              // the RTGI tier, or the path-tracing tier when that is on (it includes the indirect lighting)
    int pt_level() const;                 // path-tracing tier in use (0 = off)
    int lighting_mood() const;            // lighting mood in use: 0 arcade, 1 enhanced (scene_relight.h)
    void set_pt_level(int level);         // switches between off and a tier (the cache restarts)
    // The captures are no longer consecutive (frames were presented without a capture: loading, a restored state, netplay
    // rollback): the casters remembered from drawn frames are dropped. The world residency validates itself against every
    // capture that carries the node tree and needs nothing; level changes go through flush_caches().
    void rt_world_gap();
    int rt_world_mode() const;            // 0 off, 1 nearby, 2 full (0 while ray tracing is off or unavailable)
    float rt_world_radius() const;
    // Special-attack effects in use: 0 off (also when not created: exact565, no 3D), 1 standard, 2 high.
    int special_fx_level() const;
    void set_rt_level(int level);
    void set_rt_debug(int view);
    // Guide buffers of the ray-traced lighting for DLSS Ray Reconstruction (null when it is not available), width x height,
    // valid after render() for the 3D window, left in RENDER_TARGET state:
    //   gbuffer R16G16B16A16_FLOAT: rg = octahedral VIEW-space normal (x right, y up, z forward; decode as in
    //            runtime/gpu/rt/rt_shaders.hlsl oct_decode), b = class * 4 + direct shade, a = ambient shade
    //   albedo   R8G8B8A8_UNORM: rgb = diffuse albedo (base texel before the light map), a = 1 - fog share
    // Specular albedo and roughness come from the conservative renderer material classification.
    void rt_guides(ID3D12Resource** gbuffer, ID3D12Resource** albedo) const;
    float game_width() const;             // 512 for 4:3
    // Split screen: the part of the next renders that is shown (x0, y0, x1, y1 as fractions of the target); rasterisation
    // is scissored to it. nullptr: the whole target. pane: the split-screen pane (0..3; -1 none): it keeps its own
    // auto-exposure adaptation.
    void set_pane_window(const float* window, int pane = -1, int player = -1);
    ID3D12Device* device() const;
    ID3D12CommandQueue* queue() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Port-side cull and LOD choice for a frame captured with include_culled = true: objects the game
// culled (node byte +1 bit 0x10 clear) are tested with MBObjectCull 0x800A4794 / MBFrustumCullSphere
// 0x800A47F0 against a frustum widened to `aspect`, get the LOD the game would pick
// (MBDrawObjectNode 0x800A18DC) and are kept; the rest are removed. `margin` scales both frustum
// tangents (1.0 = the displayed view; 1.15 keeps objects up to 15% outside it, so that an object
// about to enter the picture already exists in the previous frame). Returns the number kept.
// `full_height` (widescreen with the HUD in its 4:3 layout, RenderOptions::fill_hud_band): the vertical
// frustum also covers the rows below the game's 3D window down to the bottom of the screen, which the side
// areas show.
uint32_t select_wide(const gdl::scene::GuestRam& ram, gdl::scene::SceneFrame& frame, float aspect, uint32_t* removed = nullptr,
                     float margin = 1.0f, bool full_height = false);
// Number of candidates the last select_wide() rejected because they are beyond the draw distance of
// their object record (+0), whatever the frustum.
extern uint32_t g_wide_distance_rejects;

} // namespace gdl::scene_render
