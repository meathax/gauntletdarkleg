#include "shader_disk_cache.h"
#include "scene_pso.h"
#include "import/texture_cache.h"
#include "import/movie_frames.h"
// Direct3D 12 scene renderer. See scene_renderer.h and docs/scene_render.md.
//
// The device / heap / upload boilerplate follows the pattern of runtime/gpu/d3d12_backend.cpp
// (gpu agent); no code is shared at build time. The pixel pipeline is in scene_shaders.h.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <optional>
#include <windows.h>
#include <intrin.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <d3dcompiler.h>

#include "scene_renderer.h"
#include "../scene/scene_interp.h"
#include "../scene/mesh_round.h"
#include "../scene/particle_texture_lookup.h"
#include "split_view.h"
#include "first_person_camera.h"
#include "foot_trail.h"
#include "scene_draw_distance.h"
#include "rt_world_policy.h"
#include "scene_water_view.h"
#include "particle_effects.h"
#include "scene_material.h"
#include "shop_typography.h"
#include "material_pack.h"
#include "scene_props.h"
#include "scene_delit.h"
#include "scene_relight.h"
#include "scene_char_classify.h"
#include "hero_model.h"
#include "hero_ensemble.h"
#include "hero_joints.h"
#include "hero_carry.h"
#include "hero_lanes.h"
#include "hero_store.h"
#include "hero_clearance.h"
#include "hero_physics_signal.h"
#include "../bestiary/enemy_forms.h"
#include "../bestiary/weapon.h"
#include "scene_shaders.h"
#include "scene_state.h"
#include "gore_stains.h"
#include "gore_fx_material.h"   // next-generation gore fluids (gore_fx_draw.inl)
#include "gore_fx_lights.h"
#include "scene/limb_anatomy.h"   // material wound-cap textures (scene_assets.inl)
#include "gpu_fx.h"
#include "scene_death_fx.h"
#include "scene_teleport_fx.h"
#include "scene_trap_fx.h"
#include "scene_magic_fx.h"
#include "scene_turbo_fx.h"
#include "scene_pickup_fx.h"
#include "scene_slime_spawner.h"
#include "scene_slime_spawner_shaders.h"
#include "scene_slime_shaders.h"
#include "hit_reaction.h"
#include "special_fx/spfx_core.h"
#include "special_fx/spfx_lights.h"
#include "special_fx/spfx_layers.h"
#include "scene_sky.h"
#include "scene_exposure.h"
#include "scene_realm_hub_fx.h"
#include "scene_weathering.h"
#include "scene_weather.h"
#include "scene_shelter.h"
#include "scene_wind.h"
#include "gpu/d3d_debug.h"      // D3D12 debug layer (GDL_SCENE_D3D_DEBUG)
#include "scene_ripples.h"      // 2D interactive ripple/footprint sim (option interactive_surfaces)
#include "surface_hints.h"      // water boxes for the sound engine's footsteps (scene_fluids.inl)
#include "world_sound_hints.h"  // world sound sources for the sound engine's emitters (scene_world_sound.inl)
#include "scene_grade.h"        // skin-masked Jimenez SSSSS + per-realm SDR cinematic color grading
#include "scene/gore_motion.h"
#include "viscera_mesh.h"
#include "blood_atlas.h"
#include "gore_gpu.h"            // modelled gore and liquid (gore_gpu.inl)
#include "gore_caps.h"           // modelled stumps of severed pieces
#include "frame_contexts.h"
#include "../perf_hub.h"     // F8 diagnostic overlay: cost of each pass
#include "gpu/rt/rt_lighting.h"
#include "gpu/rt/rt_water.h"
#include "scene_fluid_hashes.h"
#include "gpu/rt/rt_guides.h"
#include "gpu/rt/rt_volume.h"
#include "scene_light_sources.h"   // [lights] baked light sources, hero light, living flames
#include "scene_prop_light.h"      // place light: props take the baked light of the place where they stand (lighting mood)
#include "scene_fog_flow.h"      // living fog (GDL_SCENE_LIVING_FOG): wake, blasts and sources for rt_volume.h

#include <algorithm>
#include <array>
#include <bit>
#include <cctype>
#include <fstream>
#include <iterator>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <deque>
#include <condition_variable>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <exception>
#include <thread>
#include <vector>

namespace gdl::scene_render {

using namespace gdl::scene;

namespace {

template <class T> class Com {
public:
    Com() = default;
    Com(const Com& o) : p_(o.p_) { if (p_) p_->AddRef(); }
    Com(Com&& o) noexcept : p_(o.p_) { o.p_ = nullptr; }
    ~Com() { reset(); }
    Com& operator=(Com o) { std::swap(p_, o.p_); return *this; }
    void reset() { if (p_) { p_->Release(); p_ = nullptr; } }
    T* get() const { return p_; }
    T* operator->() const { return p_; }
    T** put() { reset(); return &p_; }
    explicit operator bool() const { return p_ != nullptr; }
private:
    T* p_ = nullptr;
};

void check(HRESULT hr, const char* what) {
    if (FAILED(hr)) {
        char text[160];
        std::snprintf(text, sizeof text, "D3D12: %s failed (0x%08lx)", what, static_cast<unsigned long>(hr));
        throw std::runtime_error(text);
    }
}

D3D12_HEAP_PROPERTIES heap(D3D12_HEAP_TYPE type) { D3D12_HEAP_PROPERTIES h{}; h.Type = type; return h; }

D3D12_RESOURCE_DESC buffer_desc(uint64_t size) {
    D3D12_RESOURCE_DESC d{};
    d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; d.Width = size; d.Height = 1; d.DepthOrArraySize = 1; d.MipLevels = 1;
    d.SampleDesc.Count = 1; d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    return d;
}

D3D12_RESOURCE_DESC tex_desc(uint32_t w, uint32_t h, DXGI_FORMAT f, unsigned samples, unsigned mips, D3D12_RESOURCE_FLAGS flags) {
    D3D12_RESOURCE_DESC d{};
    d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; d.Width = w; d.Height = h; d.DepthOrArraySize = 1;
    d.MipLevels = static_cast<UINT16>(mips); d.Format = f; d.SampleDesc.Count = samples; d.Flags = flags;
    return d;
}

D3D12_RESOURCE_BARRIER transition(ID3D12Resource* r, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; b.Transition.pResource = r;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES; b.Transition.StateBefore = from; b.Transition.StateAfter = to;
    return b;
}

struct Vertex { float pos[3]; float uv[2]; float uv2[2]; float nrm[3]; float shade; };
static_assert(sizeof(Vertex) == 44);

struct DrawCB {
    float mv[3][4]; float pmv[3][4];
    float c0[4], c1[4], tint[4], uvs[4];
    uint32_t fbz, flags; float atest; uint32_t shademode;
    uint32_t blend_src, blend_dst; float xoff, zbias;
    float uvx[4];
    uint32_t rtclass, rtpad[3];       // ray-traced lighting surface class (runtime/gpu/rt)
    float rtmaterial[4];              // material class, roughness, metallic, emission
    float particle[4];                // element, energy, seed, motion; host-only decorative effects
    float stain_sphere[8][4], stain_pigment[8][4];
    // Authored material maps of the draw's texture (material_pack.h): x = flags (1 maps, 2 albedo map, 4 metal map is
    // authoritative), y = normal strength, z = emissive gain, w = height scale (fraction of a texture tile); 0 = none
    float matmap[4];
    float mattint[4];                 // rgb albedo tint, a = roughness bias
    // Surface relief (parallax occlusion): x strength (0 = none), y depth (fraction of a texture tile), z maximum steps,
    // w packed: bit 0 authored height map, bits 2..3 contact refinement steps, bits 4..7 self-shadow steps
    float relief[4];
    // Summoning (kSummoningEffects, materialising creature): xyz = its floor point in view space, w = 1 / height;
    // summon_up: xyz = world up in view space, w = noise frequency per view unit. rtpad[1] bits 8..15 = form progress.
    float summon_origin[4], summon_up[4];
    // special_fx L1 (special_fx/spfx_core.h): x emissive gain (0 = off), y soft-fade length (view units, 0 = shaft default),
    // z hot-texel threshold, w reserved
    float spfx[4];
    float slime[9][4];                // mutually exclusive per-draw data for slime cards or fitted character lighting
    PropPlace place;                  // place light of a prop (scene_prop_light.h); all zero = none
};
static_assert(sizeof(DrawCB) == 768);
struct FrameCB {
    float fogc[4], viewp[4], viewp_prev[4], screen[4], rt[4], light[4], shadeg[4];
    float fogt[64], gam[100], jit[4], smokep[4], lo[4], finish[4];
    float atmosphere[4], atmosphere_tint[4], world_x[4], world_y[4], world_z[4];
    float visual[4], performance[4];  // visual feature levels; adaptive sample scale and reserved diagnostics
    float bloom[4];                   // emissive bloom: strength, threshold, -, - (material model PBR)
    float lava_n[4];                  // fluids (scene_fluids.inl): lava volume count, glow on the surroundings, -, -
    float lava_box[16][4];            // lava volumes: lo.x, lo.z, hi.x, hi.z (world)
    float lava_top[4][4];             // lava volumes: top y, four to a row
    float ocean_h[4], ocean_z[4];     // ocean water: horizon and zenith colour of the level's sky for the reflection (scene_fluids.inl ocean_sky_colours)
    float ocean_sun[4];               // ocean water: world direction towards the authored sun (scene_sky convention), strength
    float sspawn_n[4];                // slime spawners (scene_slime_spawner.inl): floor glows, clock offset, debug, -
    float sspawn[16][4];              // slime spawners: per floor glow world base + radius, glow rgb x strength + health
    float slime_n[4];                 // living slimes (scene_slime.inl): glow count, strength, reach, -
    float slime_glow[12][4];          // living slimes: view position of the glow, packed 8-bit rgb
    float slime_m[4];                 // living slimes: trail groups, splats, clock, -
    float slime_foot[12][4];          // living slimes: world floor centre + goo radius (same order as slime_glow)
    float slime_trail[48][4];         // living slimes: 6 trails x 8 world points, w = 8 x width code + age (s); w < 0 unused
    float slime_trail_b[6][4];        // living slimes: world bounding sphere of each trail
    float slime_splat[8][4], slime_splat_p[8][4];   // death / generator goo splats: world centre + radius; age, seed, kind, packed rgb
    float relight0[4], relight1[4], relight2[4], relight_lp[8][4], relight_lc[8][4];   // lighting mood (scene_relight.h)
    float water_n[4];                 // projected water caustics: count, strength, realm, -
    float water_box[8][4];            // lo.x, lo.z, hi.x, hi.z (world)
    float water_top[2][4];            // top y, four to a row
    float dyn_wx[4];                  // dynamic weather: rain_ripples, wall_rivulets, wetness_boost, lightning_flash
    float dyn_wx2[4];                 // dynamic weather: kind, snow_drift, sand_veil, intensity
    float storm_wind[4];              // horizontal velocity, gust, weather quality
    float ripple_grid[4];             // 2D interactive ripple/trail grid: origin_x, origin_z, 1 / span, active (0/1)
    float sight[4][4];                // chest in this pane's view, body height (zero when absent)
    float weather[6][4];              // surface weathering (scene_weathering.h fill_frame)
};
static_assert(sizeof(FrameCB) + 15 * 16 == weather::Shelter::offset, "Match shelter_pad in scene_shaders.h");
static_assert(offsetof(FrameCB, relight0) == 197 * 16, "Match cbuffer Frame in gore_gpu_shaders.h");
constexpr uint32_t kDrawStride = 768, kMaxDraws = 32768;
constexpr uint32_t F_TEX0 = 1, F_TEX1 = 2, F_FOG = 4, F_AFFINE = 8, F_CLAMP_S0 = 16, F_CLAMP_T0 = 32, F_CLAMP_S1 = 64,
                   F_CLAMP_T1 = 128, F_A2C = 256, F_SCREEN = 512, F_FOG_ON = 1024, F_EXACT = 2048, F_NOJIT = 4096,
                   F_PARTICLE = 8192, F_HOST_GLOW = 16384, F_GLOW_CARD = 32768, F_TEX0_POINT = 65536, F_WORLD_FAN = 131072, F_DEATH_CUTOUT = 262144,
                   F_WATER = 524288, F_SOFT = 1048576,
                   F_ALPHA_MASK1 = 2097152,   // t1 is the second texture of a two-texture item (combine_words), not a light map
                   F_ENV1 = 1u << 22,         // environment coordinates of the vertex normal (env_coords): t1 with F_ALPHA_MASK1, else t0 (tex_sel == -3)
                   F_COMB_SHIFT = 23,         // bits 23..24: combine kind (0 alpha mask, 1 detail, 2 TMU0 over TMU1, 3 TMU1 only)
                   F_COMB_PARAM_SHIFT = 25;   // bits 25..31: the item's parameter / 2 (detail factor)
constexpr uint32_t kBombFuseCutoutBit = 0x10000000u; // rtpad[2] bit 28: lit bomb sprite with GPU fuse fire (clips old 2D sparks & halo)
constexpr uint32_t kBeaconCardBit = 0x20000000u; // rtpad[2] bit 29: procedural gothic post beacon (BEACONBRIGHT)
constexpr uint32_t kRainCardBit = 0x00800000u, kRainRingBit = 0x01000000u; // rtpad[2] bits 23, 24: the rain painted into the level art (RAIN, DRIPA..C)
constexpr uint32_t kSrvWhite = 0, kSrvDst = 1, kSrvPostCol = 2, kSrvPostMv = 3, kSrvDepth = 4, kSrvAccum = 5, kSrvLoColour = 6, kSrvLoCopy = 7,
                   kSrvLoBase = 8, kSrvLoRatio = 9, kSrvLoSmooth = 10, kSrvGbuf = 11, kSrvAlbedo = 12, kSrvMaterial = 13, kSrvBloomA = 14, kSrvBloomB = 15,
                   kSrvMatNone = 16,        // four neutral descriptors (t3..t6): the slot of a draw without material maps
                   kSrvWaterBase = 20, kSrvWaterSurf = 21,    // water pass: surface colour / alpha, wave normal and depth
                   kSrvWaterBlock = 22,                       // t3..t6: depth copy, ray-traced reflection, null refraction, geometric normal
                   kSrvWaterUav = 26,                         // reflection and a null UAV (rt_water.h)
                   kSrvSoftBlock = 28,                        // four consecutive (t3..t6) of the soft light shafts: scene depth copy, neutral maps
                   kSrvFirstTexture = 32, kSrvCount = 16384,
                   kSrvRt = kSrvCount - gdl::rt::RtLighting::kSlots,
                   kSrvVol = kSrvRt - gdl::rt::RtVolume::kSlots, kSrvSky = kSrvVol - 24 /* SkyPass::kSlots */,
                   kSrvSpfx = kSrvSky - 72 /* special_fx layers: 9 blocks of gdl::spfx::kSrvPerLayer */,
                   kSrvRipples = kSrvSpfx - 4 /* 2D interactive ripple/footprint ping-pong SRV/UAVs */,
                   kSrvHeroMeter = kSrvRipples - 3,  // two history atlases and the unresolved scene colour
                   kSrvWaterMirror = kSrvHeroMeter - 1,
                   kSrvGore = kSrvWaterMirror - GoreGpu::kSlots,
                   kSrvBlast = kSrvGore - 4 /* explosion films: ExplosionFx::kSlots */,
                   kSrvHeroEnd = kSrvBlast,
                   kSrvTextureEnd = kSrvHeroEnd - 64;         // the last ones are for the fitted heroes (scene_hero.inl)
static_assert(SkyPass::kSlots == 24, "kSrvSky reserves 24 descriptors: keep it equal to SkyPass::kSlots");
// special pipeline states (make_special)
enum { kSpMask = 1000, kSpDeliver = 0, kSpSmoke, kSpAccum, kSpLayer, kSpDown, kSpDownDepth, kSpLoExact, kSpLoExactNoZ, kSpRatio, kSpSmooth, kSpApply,
       kSpBloomDown, kSpBloomH, kSpBloomV, kSpBloomAdd, kSpWaterSurface = 1010, kSpWaterSurfaceNoCull, kSpWaterResolve, kSpSoftDepth,
       kSpLoRefresh = 1020, kSpNodeMask = 1021, kSpWaterSurfaceZ = 1022, kSpWaterSurfaceZNoCull = 1023,
       kSpMirror = 1025, kSpMirrorNoCull };
constexpr unsigned kRtvLoCopy = 15;      // render target view of the arcade-grid destination copy (lo_copy)
constexpr unsigned kRtvHeroMeter = kRtvLoCopy + 1;
constexpr unsigned kRtvWaterMirror = kRtvHeroMeter + 2;
constexpr uint64_t kStaticVb = 128u << 20, kStaticIb = 32u << 20, kDynVb = 32u << 20;   // dynamic: 32 MiB holds Extreme gore at its raised caps
constexpr size_t kMorphMaxVertices = 16384;   // keyframe morph: character meshes only (a CPU copy of their vertices is kept)
constexpr DXGI_FORMAT kColour = DXGI_FORMAT_R8G8B8A8_UNORM, kMotion = DXGI_FORMAT_R16G16_FLOAT, kDepth = DXGI_FORMAT_D32_FLOAT,
                      kAccum = DXGI_FORMAT_R16G16B16A16_FLOAT;
constexpr uint32_t kGoreTextureId = 0xFFFFFFFDu;
constexpr unsigned kGoreTile = 32, kGoreAtlasWidth = blood::width, kGoreAtlasHeight = blood::height;
constexpr unsigned kGoreDustTile = 10;   // soft-edged smooth dust patch for dry floor remains (bone, wood, stone, ice)
constexpr unsigned kGoreLiquidTile = 11; // organic-edged wet liquid splat/pool tile (blood, ichor, acid, ectoplasm, charred)

unsigned gore_material_index(GoreMaterial material) {
    return std::min(static_cast<unsigned>(material), static_cast<unsigned>(GoreMaterial::kGlow));
}

// Floor patches of dry bodies sample the dust tile; liquid pools & landed drops sample the organic-edged liquid tile
// so they soak naturally into the floor instead of showing hard polygonal edges.
unsigned gore_pool_tile(GoreMaterial material) {
    switch (material) {
        case GoreMaterial::kBone: case GoreMaterial::kWood: case GoreMaterial::kStone: case GoreMaterial::kIce: return kGoreDustTile;
        case GoreMaterial::kGlow: return gore_material_index(material);
        default: return kGoreLiquidTile;
    }
}

const std::vector<uint8_t>& gore_texture_atlas() {
    static const auto pixels = [] {
        std::vector<uint8_t> out(kGoreAtlasWidth * kGoreAtlasHeight * 4);
        for (unsigned material = 0; material <= gore_material_index(GoreMaterial::kGlow); ++material) {
            const unsigned ox = (material & 3u) * kGoreTile;
            const unsigned oy = (material >> 2) * kGoreTile;
            for (unsigned y = 0; y < kGoreTile; ++y) for (unsigned x = 0; x < kGoreTile; ++x) {
                const uint32_t h = (x + 3u) * 0x9E3779B1u ^ (y + 11u) * 0x85EBCA77u ^
                                   material * 0xC2B2AE3Du;
                const float noise = static_cast<float>((h ^ (h >> 15) ^ (h >> 7)) & 255u) / 255.0f;
                const float grain = static_cast<float>((h >> 19) & 15u) / 15.0f;
                const float mottle = std::sin(x * 0.33f + std::sin(y * 0.29f)) *
                                     std::cos(y * 0.39f - x * 0.13f);
                float value = 0.62f + noise * 0.30f;
                switch (static_cast<GoreMaterial>(material)) {
                    case GoreMaterial::kFlesh:
                        value = 0.76f + mottle * 0.15f + noise * 0.07f;
                        break;
                    case GoreMaterial::kIchor:
                        value = 0.69f + mottle * 0.18f + grain * 0.08f;
                        break;
                    case GoreMaterial::kBone:
                        value = 0.78f + noise * 0.18f;
                        if (((x * 7 + y * 11) % 29) < 2) value *= 0.34f;
                        break;
                    case GoreMaterial::kWood:
                        value = 0.40f + grain * 0.30f + ((x % 7) == 0 ? -0.18f : 0.0f);
                        break;
                    case GoreMaterial::kStone:
                        value = 0.52f + noise * 0.34f - (grain > 0.78f ? 0.18f : 0.0f);
                        break;
                    case GoreMaterial::kIce:
                        value = 0.62f + noise * 0.28f + (((x * 3 + y) % 13) < 2 ? 0.20f : 0.0f);
                        break;
                    case GoreMaterial::kEctoplasm:
                        value = 0.45f + grain * 0.42f + std::sin((x + y) * 0.6f) * 0.08f;
                        break;
                    case GoreMaterial::kAcid:
                        value = 0.38f + noise * 0.30f + (((x - y * 2 + 64) % 11) == 0 ? 0.28f : 0.0f);
                        break;
                    case GoreMaterial::kGlow: break;
                    case GoreMaterial::kCharred:
                        value = 0.18f + noise * 0.36f + (grain > 0.72f ? 0.22f : 0.0f);
                        break;
                }
                const unsigned px = ox + x, py = oy + y;
                const uint8_t colour = static_cast<uint8_t>(std::clamp(value, 0.08f, 1.0f) * 255.0f);
                const size_t offset = (static_cast<size_t>(py) * kGoreAtlasWidth + px) * 4u;
                out[offset] = out[offset + 1] = out[offset + 2] = colour;
                if (material == gore_material_index(GoreMaterial::kGlow)) {
                    const float u = (x + 0.5f) * (2.0f / kGoreTile) - 1.0f;
                    const float v = (y + 0.5f) * (2.0f / kGoreTile) - 1.0f;
                    const float opacity = std::max(0.0f, 1.0f - u * u - v * v);
                    out[offset] = out[offset + 1] = out[offset + 2] = 255;
                    out[offset + 3] = static_cast<uint8_t>(opacity * opacity * 255.0f);
                } else {
                    out[offset + 3] = 255;
                }
            }
        }
        // dust tile: lattice value noise (4 x 4 cells, smooth), full-strength centre fading to nothing at the rim
        auto lattice = [](unsigned cx, unsigned cy) {
            uint32_t h = (cx + 5u) * 0x9E3779B1u ^ (cy + 9u) * 0x85EBCA77u;
            h ^= h >> 13; h *= 0xC2B2AE3Du; h ^= h >> 16;
            return static_cast<float>(h & 255u) / 255.0f;
        };
        auto smooth_noise = [&](float u, float v) {
            const float x = u * 4.0f, y = v * 4.0f;
            const unsigned ix = static_cast<unsigned>(x), iy = static_cast<unsigned>(y);
            float fx = x - static_cast<float>(ix), fy = y - static_cast<float>(iy);
            fx = fx * fx * (3.0f - 2.0f * fx); fy = fy * fy * (3.0f - 2.0f * fy);
            const float a = lattice(ix, iy), b = lattice(ix + 1u, iy), c = lattice(ix, iy + 1u), d = lattice(ix + 1u, iy + 1u);
            return (a + (b - a) * fx) * (1.0f - fy) + (c + (d - c) * fx) * fy;
        };
        const unsigned dust_x = (kGoreDustTile & 3u) * kGoreTile, dust_y = (kGoreDustTile >> 2) * kGoreTile;
        for (unsigned y = 0; y < kGoreTile; ++y) for (unsigned x = 0; x < kGoreTile; ++x) {
            const float u = (x + 0.5f) / kGoreTile, v = (y + 0.5f) / kGoreTile;
            const float du = u * 2.0f - 1.0f, dv = v * 2.0f - 1.0f;
            const float r = std::sqrt(du * du + dv * dv);
            const float t = std::clamp((r - 0.30f) / 0.60f, 0.0f, 1.0f);
            const float edge = 1.0f - t * t * (3.0f - 2.0f * t);
            const float cloud = 0.55f + 0.45f * smooth_noise(u * 0.75f, v * 0.75f);
            const float shade = 0.84f + 0.16f * smooth_noise(0.2f + u * 0.7f, 0.3f + v * 0.7f);
            const size_t offset = (static_cast<size_t>(dust_y + y) * kGoreAtlasWidth + dust_x + x) * 4u;
            out[offset] = out[offset + 1] = out[offset + 2] = static_cast<uint8_t>(shade * 255.0f);
            out[offset + 3] = static_cast<uint8_t>(std::clamp(edge * cloud, 0.0f, 1.0f) * 255.0f);
        }
        // liquid splat tile (tile 11): rich mottled liquid interior with an organic feathered liquid rim
        const unsigned liq_x = (kGoreLiquidTile & 3u) * kGoreTile, liq_y = (kGoreLiquidTile >> 2) * kGoreTile;
        for (unsigned y = 0; y < kGoreTile; ++y) for (unsigned x = 0; x < kGoreTile; ++x) {
            const float u = (x + 0.5f) / kGoreTile, v = (y + 0.5f) / kGoreTile;
            const float du = u * 2.0f - 1.0f, dv = v * 2.0f - 1.0f;
            const float r = std::sqrt(du * du + dv * dv);
            const float n1 = smooth_noise(u * 0.9f + 0.1f, v * 0.9f + 0.2f);
            const float n2 = smooth_noise(u * 1.8f + 0.4f, v * 1.8f + 0.7f);
            const float rim_r = 0.76f + 0.18f * (n1 - 0.5f);
            const float t = std::clamp((r - rim_r) / 0.20f, 0.0f, 1.0f);
            const float alpha = 1.0f - t * t * (3.0f - 2.0f * t);
            // Deeper richer core, subtle organic mottling across the pool
            const float shade = 0.76f + 0.16f * n2 + 0.08f * (1.0f - std::min(1.0f, r));
            const size_t offset = (static_cast<size_t>(liq_y + y) * kGoreAtlasWidth + liq_x + x) * 4u;
            out[offset] = out[offset + 1] = out[offset + 2] = static_cast<uint8_t>(std::clamp(shade, 0.4f, 1.0f) * 255.0f);
            out[offset + 3] = static_cast<uint8_t>(std::clamp(alpha, 0.0f, 1.0f) * 255.0f);
        }
        for (size_t i = 0; i < std::size(viscera::tissue_map); ++i) {
            const size_t offset = ((96u + i / 128u) * kGoreAtlasWidth + i % 128u) * 4;
            out[offset] = out[offset+1] = out[offset+2] = viscera::tissue_map[i];
            out[offset+3] = 255;
        }
        blood::paint(out.data());
        return out;
    }();
    return pixels;
}

bool is_enemy_death_flash(const GuestRam& ram, const SceneObject& object) {
    if ((object.tex_sel != -3 && object.tex_sel != -4) || !object.tex_override) return false;
    // Enemy death selects one of five elemental sequences or the golem/alternate sequence.
    // FlashApplyToNode publishes base + integer phase recursively to attached meshes.
    auto in_sequence = [&](uint32_t address, unsigned frames) {
        const uint32_t base = ram.u32(address);
        return base != 0 && base != UINT32_MAX && object.tex_override >= base &&
               object.tex_override - base < frames;
    };
    for (unsigned i = 0; i < 5; ++i)
        if (in_sequence(0x8022FE90u + 4u * i, 10)) return true;
    return in_sequence(0x8021CF78u, 15) || in_sequence(0x8021CF8Cu, 10);
}

void gore_tile_uv(unsigned tile, float u, float v, float out[2]) {
    const float tx = static_cast<float>((tile & 3u) * kGoreTile);
    const float ty = static_cast<float>((tile >> 2) * kGoreTile);
    out[0] = (tx + 1.5f + std::clamp(u, 0.0f, 1.0f) * (kGoreTile - 3.0f)) / kGoreAtlasWidth;
    out[1] = (ty + 1.5f + std::clamp(v, 0.0f, 1.0f) * (kGoreTile - 3.0f)) / kGoreAtlasHeight;
}

void gore_texture_uv(GoreMaterial material, float u, float v, float out[2]) {
    gore_tile_uv(gore_material_index(material), u, v, out);
}

void gore_pool_uv(GoreMaterial material, float u, float v, float out[2]) {
    if (material == GoreMaterial::kFlesh) return blood::uv(blood::stain, u, v, out);
    gore_tile_uv(gore_pool_tile(material), u, v, out);
}

// A level option: the explicit value (>= 0) or, with -1, the environment text (a name of the list or a digit); -1 / unknown = 0.
int choice_level(int explicit_level, const char* text, std::initializer_list<const char*> names) {
    const int count = static_cast<int>(names.size());
    if (explicit_level >= 0) return std::min(explicit_level, count - 1);
    if (!text || !*text) return 0;
    int index = 0;
    for (const char* name : names) {
        if (std::strcmp(text, name) == 0) return index;
        ++index;
    }
    if (text[0] >= '0' && text[0] <= '9' && text[1] == 0) return std::min(text[0] - '0', count - 1);
    return 0;
}

// Authoring profiles (tools/materials/profiles.py) that carry relief: stone, brick, tile, wood, bark, soil, lava, marble.
// Characters, cloth, skin, foliage, metal, gems and runes never do.
bool relief_profile(uint32_t id) { return id == 1 || id == 2 || id == 3 || id == 4 || id == 5 || id == 7 || id == 18 || id == 23; }

// Ground that the light-mapped world paints next to stone and soil: grass and snow. Low relief there, so that a path and the
// grass beside it do not part into a raised and a flat half. Never on cards, plants or characters.
bool relief_ground_profile(uint32_t id) { return id == 6 || id == 8; }
// View distance at which the displacement has faded out: relief_disp_range() in scene_shaders.h, [0] high, [1] ultra geometry.
constexpr float kReliefDispFar[2] = {80.0f, 100.0f};
// parallax_uv() gives no relief while its whole depth is below this many pixels (the lower end of the smoothstep there).
constexpr float kReliefMinPixels = 0.45f;

struct Tex {
    uint32_t srv = kSrvWhite; uint32_t w = 1, h = 1; bool clamp_s = false, clamp_t = false, valid = false;
    bool cutout = false;             // some texels have alpha below one half (ray-traced shadows test them)
    bool opaque = false;            // every texel has alpha 255 (safe for two-sided solid scenery)
    uint8_t max_alpha = 255;        // highest alpha texel in the texture (<180 = purely soft translucent card, never owns RT G-buffer)
    float partial_share = 0.0f;     // share of texels with partial alpha (8..247): soft translucent art (haze, mist), not a cut-out
    bool hd_art = false;            // HD HUD pack art: authored as a finished display image, drawn past the DAC table
    uint64_t pack_key = 0;          // GDL_SCENE_AUDIT only: HD pack identity of the arcade texels (B lines print it as key)
    float emitter_rgb[3] = {};
    float avg[3] = {0.5f, 0.5f, 0.5f};   // mean colour (ray-traced bounce of surfaces without a texture lookup)
    gdl::spfx::SpfxPalette spfx_pal;     // special_fx: palette of the art (core / rim / smoke), only while special_fx is on
    int16_t uv_slot = -1;            // texture scroll slot (record flag 0x20), -1 = none
    uint8_t aspect = 0;              // tLOD bits 20..22
    uint64_t content_hash = 0;       // material_content_hash of the decoded texels (world textures)
    uint64_t hud_key = 0;            // HUD pack identity of the arcade texels (2D layer at output resolution), 0 = none
    uint32_t mat_srv = 0;           // first of four consecutive descriptors of the authored material maps, 0 = none
    MaterialInfo mat;                // constants of those maps (valid when mat_srv != 0)
    uint32_t delit_srv = 0;          // de-lit copy (scene_delit.h, ray-traced frames only), 0 = none
    std::shared_ptr<const std::vector<uint8_t>> chr_texels;   // character shading only: decoded/HD texels for its class map
    uint32_t chr_w = 0, chr_h = 0;   // dimensions of chr_texels
    uint64_t chr_hash = 0;           // hash of those texels

    // Copies all GPU/metadata fields without touching chr_texels' atomic shared_ptr refcount.
    Tex shallow_copy() const {
        Tex out;
        out.srv = srv; out.w = w; out.h = h; out.clamp_s = clamp_s; out.clamp_t = clamp_t; out.valid = valid;
        out.cutout = cutout; out.opaque = opaque; out.max_alpha = max_alpha; out.partial_share = partial_share;
        out.hd_art = hd_art; out.pack_key = pack_key;
        out.emitter_rgb[0] = emitter_rgb[0]; out.emitter_rgb[1] = emitter_rgb[1]; out.emitter_rgb[2] = emitter_rgb[2];
        out.avg[0] = avg[0]; out.avg[1] = avg[1]; out.avg[2] = avg[2];
        out.spfx_pal = spfx_pal; out.uv_slot = uv_slot; out.aspect = aspect;
        out.content_hash = content_hash; out.hud_key = hud_key;
        out.mat_srv = mat_srv; out.mat = mat; out.delit_srv = delit_srv;
        out.chr_w = chr_w; out.chr_h = chr_h; out.chr_hash = chr_hash;
        return out;
    }
};
// combine_words (MBMeshTexChange2 0x800B9EE0): modes whose TMU0 textureMode reads TMU1 (all but the default 0x8C241009)
inline bool combine_mode_uses_tex1(uint8_t m) { return m <= 7 || m == 9 || m == 10; }
struct Batch { uint32_t tex; int32_t lightmap; uint32_t first, count; float center[3] = {}; unsigned triangles = 0;
                uint32_t tex2 = kNoTexture; uint8_t tex2_mode = 0xFF, tex2_param = 0, tex2_env = 0;
                mutable float effect_extent = -1.0f;   // local radius for this batch, independent of instance scale
                float mirror_extent[3] = {};          // local half widths about center for static world batches
                bool bent = false;                    // holds curved patches (scene_round.inl): fine enough, not displaced any more
                float pom_radius = 0.0f;              // local bounding sphere radius around center (CPU POM distance cull)
                float pom_max_frob = 0.0f;            // max triangle Frobenius norm of dP_obj/d(glide_uv) (conservative footprint bound)
                mutable const Tex* lm_ptr = nullptr; };   // two-texture item (MeshTri), else none; lm_ptr caches valid lm_cache entry
struct GpuMesh {
    uint32_t vbase = 0, vertex_count = 0;
    float bmin[3] = {0, 0, 0}, bmax[3] = {0, 0, 0};      // local bounding box (screen bounds of the water runs)
    bool bounds_of_source = false;                       // bmin / bmax cover exactly the source Mesh's vertices (uploaded as is, not completed)
    std::vector<Batch> batches;
    unsigned shade = 0;
    // keyframe morph (SceneObject::morph_lodrec): the uploaded vertices of character meshes and a hash of the index
    // buffer, so two keys of one flipbook with the same topology can be blended into the dynamic buffer
    std::vector<Vertex> cpu;
    uint64_t topology = 0;
    bool round = false;                                  // drawn round (scene_round.inl): normals and curves are in the vertices
    std::shared_ptr<const std::vector<MeshTri>> tris;    // creatures drawn round: the triangles of cpu; null: those of the source Mesh
};

void rows_from(const Mat34& m, float out[3][4]) {
    for (int k = 0; k < 3; ++k) { out[k][0] = m[k]; out[k][1] = m[3 + k]; out[k][2] = m[6 + k]; out[k][3] = m[9 + k]; }
}

} // namespace

// The authored material maps of one texture, resident on the GPU after install (one resource per map kind).
struct PreparedMaterial {
    MaterialInfo info;
    Com<ID3D12Resource> tex[kMapCount], up[kMapCount];
    std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> fp[kMapCount];
    bool installed = false;
    uint64_t bytes = 0;
    std::shared_ptr<std::atomic<uint64_t>> resident;     // renderer's VRAM counter; released with the maps
    std::shared_ptr<std::atomic<uint32_t>> live_count;   // textures with maps alive
    ~PreparedMaterial() { if (resident) resident->fetch_sub(bytes); if (live_count) live_count->fetch_sub(1); }
};

struct PreparedTexture {
    Com<ID3D12Resource> tex, up;
    std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> fp;
    uint32_t w = 0, h = 0, texture_mode = 0;
    uint64_t gpu_bytes = 0;               // allocation size of tex (all mips, GetResourceAllocationInfo); prepared_texture_bytes() adds the extras
    uint64_t content_hash = 0;            // material_content_hash of the decoded texels (world textures), 0 = not computed
    uint64_t hud_key = 0;                 // HUD pack identity of the arcade texels (Tex::hud_key), 0 = none / aliased copy
    std::shared_ptr<PreparedMaterial> material;  // authored maps of this texture, if the pack has an entry
    std::shared_ptr<PreparedTexture> delit;       // de-lit copy for the ray-traced frames (scene_delit.h), if any
    std::shared_ptr<const std::vector<uint8_t>> chr_texels;   // character shading: texels for class map (up to 256x256 HD on Ultra)
    uint32_t chr_w = 0, chr_h = 0;
    uint64_t chr_hash = 0;
    bool installed = false;               // render thread: copied to the GPU and readable
    bool hd_art = false;                  // the HUD pack replaced the arcade texels (Tex::hd_art)
    uint64_t pack_key = 0;                // GDL_SCENE_AUDIT only (Tex::pack_key)
    bool cutout = false;                  // some texels have alpha below one half
    bool opaque = false;
    uint8_t max_alpha = 255;              // Tex::max_alpha
    float partial_share = 0.0f;           // Tex::partial_share
    float emitter_rgb[3] = {};
    float avg[3] = {0.5f, 0.5f, 0.5f};    // mean colour
    gdl::spfx::SpfxPalette spfx_pal;      // special_fx palette (computed only while special_fx is on)
};

struct SceneRenderer::Impl {
    RenderOptions opt;
    SceneRenderer::LookAhead look_ahead;  // SceneRenderer::set_look_ahead
    float title_finish = 0.0f;            // [title camera] cinematic title grade + background focus weight (title_camera.h)
    // DAC table set with set_dac_tables(): 33 knots per channel (r, g, b) at 8-bit inputs 0, 8, .., 256
    bool dac_set = false;
    float dac_knots[99] = {};
    float gam_cache[99] = {}, gam_cache_g[3] = {};   // render(): gamma curve per channel for the last gamma value
    bool gam_cache_valid[3] = {};
    TextureSource* tsrc;
    std::vector<uint32_t> blit_order_scratch, item_icons_scratch;   // render(): 2D layer draw order, reused every frame
    // Unified O(1) per-model texture-name traits (replaces 8 separate per-batch hash maps: finish, luminous, glass, beacon,
    // hit_puff, fx_kind, fog_kind, water, goo). 4 bytes per texture slot, flat-indexed by model = tid >> 16.
    struct TexNameTraits {
        TextureFinish finish = TextureFinish::Painted;
        uint8_t fx_kind = 0;
        uint8_t fog_kind = 0;
        uint16_t flags = 0;
        static constexpr uint16_t kLuminous  = 1u << 0;
        static constexpr uint16_t kGlass     = 1u << 1;
        static constexpr uint16_t kBeacon    = 1u << 2;
        static constexpr uint16_t kHitPuff   = 1u << 3;
        static constexpr uint16_t kWater     = 1u << 4;
        static constexpr uint16_t kGooSludge = 1u << 5;
        static constexpr uint16_t kSpawnerExplosion = 1u << 6;
        static constexpr uint16_t kProjectile = 1u << 7;
        static constexpr uint16_t kArrow     = 1u << 8;
        static constexpr uint16_t kRainCard  = 1u << 9, kRainRing = 1u << 10;
        bool luminous()   const { return (flags & kLuminous) != 0u; }
        bool glass()      const { return (flags & kGlass) != 0u; }
        bool beacon()     const { return (flags & kBeacon) != 0u; }
        bool hit_puff()   const { return (flags & kHitPuff) != 0u; }
        bool water()      const { return (flags & kWater) != 0u; }
        bool arrow()      const { return (flags & kArrow) != 0u; }
        uint32_t goo()    const { return (flags & kGooSludge) ? 2u : 0u; }
        std::pair<TextureFinish, bool> finish_pair() const { return {finish, luminous()}; }
    };
    struct ModelTraitSlot {
        bool ready = false;
        uint32_t retry_frame = ~0u;
        std::vector<TexNameTraits> entries;
    };
    static constexpr uint32_t kFlatModelCap = 1024u;
    std::vector<ModelTraitSlot> model_traits_flat;
    std::unordered_map<uint32_t, ModelTraitSlot> model_traits_overflow;
    static TexNameTraits build_tex_name_traits(const std::string& name) {
        TexNameTraits t;
        t.finish = texture_finish(name);
        t.fx_kind = fx_texture_kind(name);
        if (name.starts_with("GEN_DEST_FX")) t.flags |= TexNameTraits::kSpawnerExplosion;
        if (combat_projectile_texture(name)) t.flags |= TexNameTraits::kProjectile;
        t.fog_kind = static_cast<uint8_t>(fog_source_kind(name));
        if (luminous_texture(name)) t.flags |= TexNameTraits::kLuminous;
        if (name.find("GLASS") != std::string::npos || name.find("WINDOW") != std::string::npos || name.find("PANE") != std::string::npos)
            t.flags |= TexNameTraits::kGlass;
        if (name.starts_with("BEACONBRIGHT")) t.flags |= TexNameTraits::kBeacon;
        if (name.starts_with("EXPLBIG") || name.starts_with("EXPLDSML")) t.flags |= TexNameTraits::kHitPuff;
        if (name.starts_with("RED_ARROW")) t.flags |= TexNameTraits::kArrow;
        if (name == "RAIN") t.flags |= TexNameTraits::kRainCard;
        if (name == "DRIPA" || name == "DRIPB" || name == "DRIPC") t.flags |= TexNameTraits::kRainRing;
        if (!name.empty()) {
            std::string up = name;
            for (char& ch : up) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
            if (up.find("WATER") != std::string::npos || up.find("RIVER") != std::string::npos || up.find("LAKE") != std::string::npos ||
                up.find("MURKY") != std::string::npos || up.find("_SEA") != std::string::npos || up.find("WHITECAPS") != std::string::npos)
                t.flags |= TexNameTraits::kWater;
            if (up.find("SLUDGE") != std::string::npos || up.find("OOZE") != std::string::npos || up.find("TARPIT") != std::string::npos)
                t.flags |= TexNameTraits::kGooSludge;
        }
        return t;
    }
    TexNameTraits tex_traits(const GuestRam& ram, uint32_t tid) {
        if (!tsrc || tid == kNoTexture) return {};
        const uint32_t model = tid >> 16;
        ModelTraitSlot* slot = nullptr;
        if (model < kFlatModelCap) {
            if (model >= model_traits_flat.size()) model_traits_flat.resize(model + 1u);
            slot = &model_traits_flat[model];
        } else {
            slot = &model_traits_overflow[model];
        }
        if (!slot->ready) {
            if (slot->retry_frame != ~0u && fluid_frame_no - slot->retry_frame < 30u) return {};
            const auto names = tsrc->texture_names(ram, model);
            if (names.empty()) { slot->retry_frame = fluid_frame_no; return {}; }
            slot->entries.resize(names.size());
            static const std::string fog_log_path = [] { const char* e = std::getenv("GDL_SCENE_FOG_NAMES"); return e ? std::string(e) : std::string(); }();
            FILE* fog_log = (!fog_log_path.empty() && fog_logged_models.insert(model).second) ? std::fopen(fog_log_path.c_str(), "ab") : nullptr;
            for (size_t i = 0; i < names.size(); ++i) {
                slot->entries[i] = build_tex_name_traits(names[i]);
                if (fog_log) std::fprintf(fog_log, "%u %s\n", static_cast<unsigned>(slot->entries[i].fog_kind), names[i].c_str());
            }
            if (fog_log) std::fclose(fog_log);
            slot->ready = true;
        }
        const size_t index = tid & 0xffffu;
        return index < slot->entries.size() ? slot->entries[index] : TexNameTraits{};
    }
    std::unordered_set<uint32_t> fog_logged_models;
    std::pair<TextureFinish, bool> finish_for(const GuestRam& ram, uint32_t tid) { return tex_traits(ram, tid).finish_pair(); }
    bool named_glass(const GuestRam& ram, uint32_t tid) { return tex_traits(ram, tid).glass(); }
    bool named_beacon(const GuestRam& ram, uint32_t tid) { return tex_traits(ram, tid).beacon(); }
    bool named_hit_puff(const GuestRam& ram, uint32_t tid) { return tex_traits(ram, tid).hit_puff(); }
    struct BrokenWoodBarrel { float pos[3]; float seen; };
    std::vector<BrokenWoodBarrel> broken_wood_barrels;
    float broken_wood_barrels_time = -1.0f;
    uint64_t broken_wood_barrels_serial = ~0ull;
    void scan_broken_wood_barrels(const GuestRam& ram, float now) {
        if (broken_wood_barrels_time >= 0.0f && (now < broken_wood_barrels_time - 0.05f || now - broken_wood_barrels_time > 5.0f))
            broken_wood_barrels.clear();
        broken_wood_barrels_time = now;
        std::erase_if(broken_wood_barrels, [&](const BrokenWoodBarrel& b) { return now - b.seen > 0.75f; });
        const uint32_t base = ram.u32(0x8021CDA8u);
        const int32_t n = static_cast<int32_t>(ram.u32(0x8021CDA0u));
        if (n <= 0 || n > 4096 || !ram.ok(base, static_cast<uint32_t>(n) * 0xD8u)) return;
        for (int32_t i = 0; i < n; ++i) {
            const uint32_t it = base + static_cast<uint32_t>(i) * 0xD8u;
            const uint16_t item_flags = ram.u16(it + 0xACu);
            if (static_cast<int16_t>(item_flags) == -1) continue;
            const uint32_t info = ram.u32(it);
            if (!info || !ram.ok(info, 0x38u)) continue;
            const uint32_t cls = ram.u32(info);
            if (cls != 2u && cls != 10u) continue;
            const uint32_t sub = ram.u32(info + 4u);
            if (sub == 0x2Cu || sub == 0x2Du) continue; // explosive (BAREXP) and poison (BARPOI) barrels keep their blast
            char name[17] = {};
            for (unsigned k = 0; k < 16; ++k) name[k] = static_cast<char>(ram.u8(info + 0x28u + k));
            const bool is_std_barrel = sub == 0x2Bu || std::strncmp(name, "BAROBJ", 6) == 0;
            if (!is_std_barrel) continue;
            const int8_t state = static_cast<int8_t>(ram.u8(it + 0xB0u));
            const int8_t want = static_cast<int8_t>(ram.u8(it + 0xB2u));
            if ((item_flags & 1u) == 0 && state <= 0 && want <= 0) continue;
            float pos[3];
            ram.floats(it + 0x48u, pos, 3);
            bool merged = false;
            for (auto& b : broken_wood_barrels) {
                const float dx = b.pos[0] - pos[0], dz = b.pos[2] - pos[2];
                if (dx * dx + dz * dz < 1.0f) { b.pos[0] = pos[0]; b.pos[1] = pos[1]; b.pos[2] = pos[2]; b.seen = now; merged = true; break; }
            }
            if (!merged && broken_wood_barrels.size() < 64)
                broken_wood_barrels.push_back({{pos[0], pos[1], pos[2]}, now});
        }
    }
    bool is_broken_wood_barrel_puff(const GuestRam& ram, const SceneObject& o, uint32_t tid) {
        if (opt.exact565 || broken_wood_barrels.empty() || !named_hit_puff(ram, tid)) return false;
        const float wx = o.world[9], wy = o.world[10], wz = o.world[11];
        for (const auto& b : broken_wood_barrels) {
            const float dx = wx - b.pos[0], dy = wy - b.pos[1], dz = wz - b.pos[2];
            if (dx * dx + dz * dz <= 42.25f && std::abs(dy) <= 8.0f) return true;
        }
        return false;
    }
    // ---- authored material maps (material_pack.h): loaded at init, attached per texture content hash in prepare()
    MaterialPack pack;
    bool maps_on = false;                 // pack loaded, material model on and material_maps > 0
    // ---- 3D pickup models (scene_props.h): the item cards they replace, their maps in a second GDLMAT pack
    PropLibrary props;
    MaterialPack props_maps;
    bool props_on = false;
    float props_time = 0.0f;                  // game time of the frame whose item scan PropLibrary holds (flip_turn)
    std::string props_status = "pickup models: off";
    SceneObject prop_obj;                 // the draw-loop object of the current prop (card object with the model's matrix)
    Mat34 prop_prev{};                    // its matrix in the previous frame (motion vectors)
    SceneObject ooze_obj;                 // the draw-loop object of a green-barrel poison cloud flattened onto the floor
    Mat34 ooze_prev{};                    // its matrix in the previous frame (motion vectors)
    std::unordered_map<uint32_t, int> ooze_models;   // model index -> 1 the green-barrel poison pack, 0 not (per model load)
    unsigned delit_level = 0;             // de-lit albedo (scene_delit.h): 0 off, 1 auto, 2 strong; only with a ray-traced scene
    DelitParams delit_p;                  // estimator parameters of delit_level (GDL_SCENE_DELIT_TUNE overrides)
    bool delit_chars = false;             // lit (vertex-shaded) surfaces too: characters, pickups (strong, or GDL_SCENE_DELIT_CHARS=1)
    float delit_lm_blend = 0.0f;          // light-mapped world: share of the ray-traced light the baked light takes back (0 = add all)
    relight::State relight_;              // lighting mood and specular of the ray-traced lights (scene_relight.h)
    relight::Values relight_values;       // the realm's values of this frame
    unsigned map_level = 0;               // 0 off, 1 standard, 2 high
    uint32_t map_max_dim = 0;             // largest map edge kept (the levels above it are dropped on load)
    uint64_t map_budget = 0;              // bytes of map levels that may be resident
    std::shared_ptr<std::atomic<uint64_t>> map_resident = std::make_shared<std::atomic<uint64_t>>(0);
    std::shared_ptr<std::atomic<uint32_t>> map_textures = std::make_shared<std::atomic<uint32_t>>(0);
    std::string pack_status;
    bool neutral_ready = false;
    std::unordered_set<std::shared_ptr<PreparedMaterial>> material_leases;
    const char* dump_textures = std::getenv("GDL_SCENE_DUMP_TEXTURES");   // authoring: write every world texture drawn to this folder
    std::unordered_set<uint64_t> dumped_textures;
    Com<ID3D12Resource> neutral_tex[kMapCount];
    RenderStats stats;
    // 2D screens (stats.full_frame_2d): an 8 x 6 coverage grid of the 4:3 frame, marked by this frame's opaque drawn
    // blits and reset at its start.
    uint64_t blit_cover_ = 0;
    // Per-game kill counter for the HD HUD panel (accumulates across levels of the current game,
    // excluding lifetime kills carried over from a saved hero's previous games).
    struct KillSession {
        bool tracked = false;
        uint32_t last_raw = 0;
        uint32_t total = 0;
    };
    std::array<KillSession, 4> kill_session_{};
    float game_w = 512.0f, wide_dx = 0.0f;
    GeometryCache geo;
    const bool prof_on = std::getenv("GDL_SCENE_LOAD_PROFILE") != nullptr;
    const double prof_ms = [] { const char* v = std::getenv("GDL_SCENE_LOAD_PROFILE"); const double m = v ? std::atof(v) : 0.0; return m > 1.0 ? m : 100.0; }();   // =N: frames over N ms (default 100)
    double prof_install_ms = 0, prof_mesh_ms = 0, prof_rt_ms = 0, prof_wait_ms = 0; size_t prof_installed = 0; uint32_t prof_meshes = 0, prof_rt_meshes = 0;
    std::chrono::steady_clock::time_point prof_end0{}, prof_mark0{}; std::string prof_marks;
    LightSources light_sources;           // [lights] scene_light_sources.h (idle unless one of its three options is on)
    PropLight prop_light;                 // place light of the props (scene_prop_light.h; part of the lighting mood)

    Com<ID3D12Device> device;
    Com<ID3D12CommandQueue> queue;
    // Append-only upload slabs: thousands of tiny lightmaps must not each
    // allocate/map a committed upload resource. Never reuse a live byte range;
    // PreparedTexture and frame fences retain slabs until the GPU is finished.
    std::mutex texture_upload_mutex;
    Com<ID3D12Resource> texture_upload_slab;
    std::mutex texture_heap_mutex;
    std::unordered_map<uint64_t, D3D12_RESOURCE_ALLOCATION_INFO> allocation_cache;   // under texture_heap_mutex
    Com<ID3D12Heap> texture_heap;
    uint64_t texture_heap_used = 0;
    // The next heap / upload slab, made by a preparation worker outside the mutexes (CreateHeap, CreateCommittedResource and Map are
    // kernel calls that zero memory); the worker that fills the current one switches to it under the mutex. At most one waits.
    Com<ID3D12Heap> texture_heap_spare;                    // under texture_heap_mutex
    Com<ID3D12Resource> texture_upload_spare;              // under texture_upload_mutex
    uint8_t* texture_upload_spare_data = nullptr;
    uint8_t* texture_upload_data = nullptr;
    uint64_t texture_upload_used = 0;
    static constexpr uint64_t texture_upload_capacity = 4 * 1024 * 1024;
    // kFrameContexts frame contexts (a ring; split-screen renders once per pane): render() records into the one that
    // is not in flight, so it never has to wait for the frame it submitted last. Everything the GPU reads from CPU-written memory while
    // a frame executes (dynamic vertices, per-draw and per-frame constants, texture upload buffers)
    // belongs to the context.
    struct FrameCtx {
        Com<ID3D12CommandAllocator> alloc;
        Com<ID3D12CommandAllocator> upload_alloc;
        Com<ID3D12Resource> vb_dyn, cb_draw, cb_frame, query_buf;
        D3D12_GPU_VIRTUAL_ADDRESS cb_draw_base = 0;
        uint8_t *vb_dyn_p = nullptr, *cb_draw_p = nullptr, *cb_frame_p = nullptr;
        std::vector<Com<ID3D12Resource>> pending_uploads;
        uint64_t fence = 0;               // fence value signalled after the submission that used this context
        uint64_t timing_fence = 0;        // fence whose timestamp was already consumed by adaptive quality
        bool submitted = false;
    };
    FrameCtx ctx[kFrameContexts];
    unsigned ctx_index = kFrameContexts - 1;
    FrameCtx* fx = nullptr;
    uint32_t waits_total = 0;
    Com<ID3D12GraphicsCommandList> cmd;
    Com<ID3D12Fence> fence;
    std::unique_ptr<void, decltype(&CloseHandle)> fence_event{nullptr, &CloseHandle};
    uint64_t fence_value = 0;
    Com<ID3D12RootSignature> root;
    Com<ID3DBlob> vs, gs_particle, ps, vs_post, ps_accum, ps_smoke, ps_deliver, ps_mask;
    Com<ID3DBlob> ps_down, ps_down_depth, ps_ratio, ps_smooth, ps_apply, ps_lo_refresh;
    Com<ID3D12PipelineState> pso_deliver, pso_accum, pso_smoke, pso_layer, pso_mask;
    Com<ID3D12PipelineState> pso_node_mask;   // special_fx: objects of node subtrees into an R8 mask (SpfxRecordContext::draw_node_mask)
    // particle draws of the frame, replayed into the particle mask of the caller after the delivery
    struct MaskDraw { uint32_t first, n; DrawState ds; DrawCB cb; Tex t0; };
    std::vector<MaskDraw> mask_draws;
    struct PreviousParticleMatch { float age; const Particle* particle; };
    struct PreviousParticleSlot {
        uint64_t serial = 0;
        PreviousParticleMatch first{};
        std::vector<PreviousParticleMatch> later;
    };
    std::vector<std::pair<uint32_t, size_t>> previous_particles;
    // Only one system is queried at a time. Ring indices are uint16_t, so
    // this scratch stays bounded even as emitters appear and disappear.
    std::vector<PreviousParticleSlot> particle_slots;
    uint64_t particle_serial = 0;
    std::vector<uint32_t> popup_order;
    GoreStains gore_stains;
    gdl::spfx::SpfxFrameMap actor_lineage_cache;   // per-frame gore ancestry: 1 = non-body, 2 = body
    FxRuntime fxr;                        // GPU smoke / fire and projected decals (gpu_fx.h, scene_gpu_fx.inl)
    DeathFxTracker death_fx;              // Enemy Death (kind 27) tracking for black smoke, streaks & ghost FX
    TeleportFxTracker teleport_fx;        // Hero transporter & level-exit swirling living-fog vortex FX
    TrapFxTracker trap_fx;                // Floor/wall danger emitters (fire, toxic, frost, electric) timed to real damage
    MagicFxTracker magic_fx;              // Enhanced Magic Potion attacks (4 elements x Blast/Shot/Shield/Cast x 16 heroes)
    TurboFxTracker turbo_fx;              // Enhanced Turbo, Team Combo, Rage Aura & Power-Up attacks (all 16 heroes)
    PickupFxRuntime pfx;                  // effect pickups (scene_pickup_fx.h / .inl; part of pickup_models)
    // special_fx (special_fx/, docs/EFFECTS_OVERHAUL_PLAN.md): core, raster light pass, layers; spfx_core.inl
    struct SpfxRuntime {
        std::unique_ptr<gdl::spfx::SpfxCore> core;
        std::unique_ptr<gdl::spfx::SpfxLightPass> lights;
        std::vector<std::unique_ptr<gdl::spfx::SpfxLayer>> layers;
        uint32_t layer_stages = 0;        // union of the layers' stages
        gdl::spfx::SpfxView view;
        Com<ID3D12Resource> ring[kFrameContexts];
        uint8_t* ring_p[kFrameContexts] = {};
        uint32_t ring_used = 0;
        bool on = false, scanned = false, soft = false;
        uint8_t level = 0;                // 0 off, 1 standard, 2 high
        bool flash = true, distortion = true, reduced_motion = false;
        uint32_t lights_drawn[kFrameContexts] = {};
        uint32_t layer_ran[kFrameContexts] = {};
        double light_ms_sum = 0, layer_ms_sum = 0; uint32_t ms_count = 0;
        std::unordered_map<uint64_t, std::vector<uint32_t>> samples;   // (mesh, texture) -> vertex indices of its triangles (<= 16)
        gdl::spfx::SpfxFlatSet plain;   // (fxcore3) objects without effect art (open addressing)
        // (fxperf) the plain keys of last frame's draw order, by position: an object at the same position with the same key is
        // skipped without the hash probe. pos_plain[k] = 1 only while pos_key[k] is in `plain` (cleared together with it).
        std::vector<uint64_t> pos_key;
        std::vector<uint8_t> pos_plain;
        std::vector<uint8_t> pos_skip;     // this frame: pos_plain[k] && pos_key[k] == key of draw_order[k] (spfx_scan pre-pass)
        const SceneFrame* cur = nullptr;          // the frame being rendered (draw_node_mask), valid inside render()
        const GuestRam* ram = nullptr;   // objects (id, LOD record, texture override) without effect art: skipped by spfx_scan
        ~SpfxRuntime() { for (auto& l : layers) if (l) l->shutdown(); }
    } spfx;
    bool spfx_palettes = false;           // prepare(): extract the special_fx palette of every texture
    bool no_motion = false;               // the draws being submitted own no motion vector (particles)
    std::unordered_map<const Mesh*, std::pair<uint64_t, bool>> mask_card_cache;   // mask_card(): meshes with a two-texture alpha-mask triangle (signature, result)
    std::unordered_map<const Mesh*, std::pair<uint64_t, bool>> glow_obj_cache;   // glow_obj(): meshes whose luminous cards dominate (signature, result)
    std::unordered_map<const Mesh*, std::pair<uint64_t, bool>> solid_obj_cache;  // solid_obj(): solid things below an alpha node, drawn with the lit scene
    std::unordered_map<const Mesh*, std::pair<uint64_t, bool>> soft_obj_cache;   // soft_obj(): meshes whose soft translucent art dominates (signature, result)
    // geo.get of each object of the frame being rendered, resolved on first use (the props gather, the ray-traced draw order rules,
    // the sky test, the draw itself and the mirror extras each asked again: a guest RAM read and a hash lookup per call). Within one
    // render() the guest RAM does not change, so one object's (model, lod record) gives one mesh; GeometryCache keeps the address
    // of a replaced mesh alive (retired_), so a pointer stays valid for the frame.
    std::vector<const Mesh*> frame_mesh;
    std::vector<uint8_t> frame_mesh_known;
    const SceneObject* frame_mesh_objects = nullptr;
    void frame_mesh_begin(const SceneFrame& f) {
        frame_mesh_objects = f.objects.data();
        frame_mesh.assign(f.objects.size(), nullptr);
        frame_mesh_known.assign(f.objects.size(), 0);
    }
    const Mesh* object_mesh(const GuestRam& ram, const SceneObject& o) {
        const uintptr_t at = reinterpret_cast<uintptr_t>(&o), base = reinterpret_cast<uintptr_t>(frame_mesh_objects);
        if (frame_mesh_objects && at >= base && (at - base) % sizeof(SceneObject) == 0) {
            const size_t i = (at - base) / sizeof(SceneObject);
            if (i < frame_mesh.size()) {
                if (!frame_mesh_known[i]) { frame_mesh[i] = geo.get(ram, o); frame_mesh_known[i] = 1; }
                return frame_mesh[i];
            }
        }
        return geo.get(ram, o);          // not an object of this frame's list (water world, ray-traced world extras)
    }
    bool glow_overlay = false;            // a luminous glow card: blends its albedo / material into the G-buffer, keeps the rest (F_GLOW_CARD)
    bool cutout_overlay = false;          // an alpha-blended cut-out card: owns the G-buffer only where opaque (rtpad[2] bit 31)
    Com<ID3D12PipelineState> pso_down, pso_down_depth, pso_lo_exact, pso_lo_exact_noz, pso_ratio, pso_smooth, pso_apply, pso_lo_refresh;
    // emissive bloom (material model PBR): quarter-size bright pass of saturated light, blurred, added before the 2D draws
    Com<ID3DBlob> ps_bloom_down, ps_bloom_h, ps_bloom_v, ps_bloom_add;
    Com<ID3D12PipelineState> pso_bloom_down, pso_bloom_h, pso_bloom_v, pso_bloom_add;
    Com<ID3D12Resource> bloom_a, bloom_b;
    uint32_t bloom_w = 0, bloom_h = 0;
    bool bloom_on = false;
    // arcade-grid smoke targets (SmokeMode::kArcadeRatio): lo_w x 384, one sample
    Com<ID3D12Resource> lo_colour, lo_copy, lo_base, lo_depth, lo_ratio, lo_smooth;
    uint32_t lo_w = 512, lo_h = 384;
    ID3D12PipelineState* override_pso = nullptr;
    DeviceBinding binding;
    uint32_t jitter_index = 0;
    std::unordered_map<uint32_t, Com<ID3D12PipelineState>> psos;
    Com<ID3D12DescriptorHeap> rtv_heap, dsv_heap, srv_heap;
    uint32_t rtv_inc = 0, srv_inc = 0;
    D3D12_GPU_DESCRIPTOR_HANDLE srv_gpu_base{};
    Com<ID3D12Resource> colour, motion, depth, colour_res, motion_res, dst_copy, accum, accum_res;
    Com<ID3D12Resource> layer_depth;                      // depth of the 2D layer (blits test against each other)
    uint32_t layer_depth_w = 0, layer_depth_h = 0;
    Com<ID3D12Resource> vb_static, ib_static;
    uint8_t *vb_static_p = nullptr, *ib_static_p = nullptr;
    uint64_t vb_static_used = 0, ib_static_used = 0, vb_dyn_used = 0;
    bool static_compact_needed_ = false, static_full_logged_ = false;
    uint32_t draw_count = 0;
    uint32_t refraction_copy_at = ~0u;   // draw_count right after the last water / glass draw that read a fresh copy
    unsigned relief_level = 0;           // RenderOptions::parallax_relief resolved: 0 off, 1 low, 2 high
    int weathering_level = 0;            // RenderOptions::surface_weathering resolved (scene_weathering.h): 0 off, 1 low, 2 high
    weathering::State weathering_state;  // surface weathering: where each piece of the level was first seen
    uint8_t tess_mode = 0;               // 0 none, 1 displacement patch list (hs_disp/ds_disp), 2 PN-triangles (hs_pn/ds_pn)
    int displaced_budget = 0;            // displaced batches left this frame
    int pn_budget = 0;                   // PN-triangle tessellated batches left this frame
    Com<ID3DBlob> hs_disp, ds_disp;
    Com<ID3DBlob> hs_pn, ds_pn;
    // ---- water (class 8): the batches are collected and drawn into their own surface targets, then resolved over the picture
    unsigned water_level = 0;            // RenderOptions::water_quality resolved: 0 off, 1 standard, 2 enhanced, 3 ultra
    bool water_on = false;               // water_level > 0 and the frame is single-sample
    // Soft light shafts (transparent_surfaces + GDL_SCENE_SOFT_SHAFTS != 0): translucent bright draws that are not water or glass
    // fade out where they meet the scene. The scene depth is copied (resolved to one sample) into soft_depth once per run of
    // translucent draws that follow a depth-writing draw, and read through the t3 slot of the draw.
    bool soft_on = false, soft_depth_dirty = true;
    bool soft_depth_ro = false;               // 1x MSAA: depth is in DEPTH_READ|PSR with dsv_at(3) bound
    const D3D12_CPU_DESCRIPTOR_HANDLE* soft_ro_targets = nullptr;
    D3D12_CPU_DESCRIPTOR_HANDLE soft_ro_dsv{};
    const bool soft_debug = std::getenv("GDL_SCENE_SOFT_DEBUG") != nullptr;
    const bool prep_split_log = std::getenv("GDL_SCENE_PREP_SPLIT") != nullptr;
    const bool char_sync_env = std::getenv("GDL_SCENE_CHAR_SYNC") != nullptr;
    Com<ID3D12Resource> soft_depth;
    Com<ID3DBlob> ps_soft_depth;
    Com<ID3D12PipelineState> pso_soft_depth;
    Com<ID3D12Resource> water_base, water_surf, water_geo, water_depth;
    // PS / PSRT (and their fluid variants) with the depth test and write before shading, for draws that never discard
    // (solid_ok). The raster PS specializes opaque shading. early_z_blob() adds early depth to the compiled variants.
    Com<ID3DBlob> ps_solid, ps_rt_solid, ps_fluid_solid[4], ps_rt_fluid_solid[4];
    Com<ID3DBlob> ps_rt_solid_world, ps_rt_solid_pom;
    bool solid_draw = false;                // the next submit() is such a draw
    uint8_t solid_variant = 0;              // 0 off, 1 generic solid, 2 world base, 3 world+pom/weather
    bool solid_on = true;                   // GDL_SCENE_EARLY_Z=0 switches the early depth test off (comparison runs)
    // Alpha of the Voodoo combine (scene_shaders.h voodoo_combine) when it is 1 for every pixel of a draw whatever the
    // iterated alpha is: the texture alpha is 1 (no texture, or every texel opaque) and the path takes constants only.
    static bool combine_alpha_one(uint32_t fbz, float c0a, float c1a, bool tex_alpha_one) {
        const float unknown = std::numeric_limits<float>::quiet_NaN();
        const float tex_a = tex_alpha_one ? 1.0f : unknown;
        const uint32_t as = (fbz >> 2) & 3;
        const float a_other = as == 0 ? unknown : (as == 1 ? tex_a : c1a);
        const float a_local = ((fbz >> 5) & 3) == 1 ? c0a : unknown;
        float a = (fbz & 0x20000) ? 0.0f : a_other;
        if (fbz & 0x40000) a -= a_local;
        const uint32_t m = (fbz >> 19) & 7;
        float ab = 0.0f;
        if (m == 1 || m == 3) ab = a_local; else if (m == 2) ab = a_other; else if (m == 4) ab = tex_a;
        if (!(fbz & 0x400000)) ab = 1.0f - ab;
        a *= ab;
        if ((fbz >> 23) & 3) a += a_local;
        if (std::isnan(a)) return false;
        a = std::min(std::max(a, 0.0f), 1.0f);
        if (fbz & 0x2000000) a = 1.0f - a;
        return a == 1.0f;
    }
    // A draw none of whose pixels the pixel shader can discard: no alpha-tested texel (the alpha is 1 everywhere), no death
    // or summoning cut-out, no alpha-to-coverage. Such a draw takes PSSolid / PSRTSolid (depth test and write before
    // shading); the picture is the same, pixels behind what is already drawn are no longer shaded.
    bool solid_ok(const DrawState& st, const DrawCB& cb, const Tex* t0) const {
        if (!solid_on || opt.exact565 || !st.depth_test || st.atest_ref > 128) return false;
        if (cb.flags & (F_SCREEN | F_EXACT | F_PARTICLE | F_HOST_GLOW | F_GLOW_CARD | F_WORLD_FAN | F_DEATH_CUTOUT | F_ALPHA_MASK1 | F_A2C | F_SOFT | F_NOJIT | F_WATER)) return false;
        if ((cb.rtpad[2] & (0x80000000u | kBombFuseCutoutBit)) != 0u) return false; // alpha-owned cutout G-buffer card / bomb cutout
        if (((cb.rtpad[1] >> 8) & 255u) != 0u) return false;                    // summoning: unformed pixels are discarded
        if (opt.msaa > 1 && st.atest_ref >= 0x80) return false;                 // alpha to coverage (submit())
        const bool textured = t0 && t0->valid;
        return combine_alpha_one(st.fbz, st.c0[3], st.c1[3], !textured || (t0->opaque && !t0->cutout));
    }
    Com<ID3DBlob> ps_water, ps_water_resolve, ps_fluid[4], ps_rt_fluid[4];      // ps_fluid / ps_rt_fluid: PS / PSRT with the lava, ice, goo and water shading (GDL_FLUID_PS), for fluid draws only
    uint32_t fluid_draw = 0;                  // 1 lava, 2 ice, 3 the rest (water, goo): which fluid pixel shader the next draw uses
    Com<ID3D12PipelineState> pso_water_surface, pso_water_surface_nocull, pso_water_surface_z, pso_water_surface_z_nocull, pso_water_resolve;
    std::unique_ptr<gdl::rt::RtWater> rt_water;                // ultra with ray-traced lighting: reflection rays
    gdl::rt::WaterParams water_frame;                          // per-frame constants of that pass (set in render())
    struct WaterBatch {
        float plane_y = 0;
        DrawState ds; DrawCB cb; Tex t0, t1; bool has_t0 = false, has_t1 = false, cull = true;
        uint32_t count = 0, first = 0; int32_t vbase = 0;
        int32_t rect[4] = {0, 0, 0, 0};  // screen bounds (target pixels, left top right bottom) of the batch; 0 0 0 0 = unknown, the whole window
        bool zw = false;                 // ocean water: the surface pass writes depth (the arcade draw wrote it; the batch itself is not drawn in the opaque pass)
    };
    std::vector<WaterBatch> water_pending;
#include "scene_water_mirror.inl"
    std::vector<WaterBatch> ocean_pending;   // opaque named water (lakes, the sea): not drawn in the opaque pass, resolved as ocean at the end of the opaque objects
    std::vector<WaterBatch> ice_pending;     // ice and opaque water: drawn normally, then once more into the water targets for the reflection resolve
    Com<ID3D12QueryHeap> query_heap;
    std::vector<Com<ID3D12Resource>> textures;
    uint32_t next_srv = kSrvFirstTexture;
    std::unordered_map<uint32_t, Tex> tex_cache, hud_tex_cache, hud_hd_tex_cache;   // the HUD pack's own cache (hud_hd_on)
    // Flat O(1) direct index into tex_cache (stable node pointers) for standard world textures (model < 512, idx < 4096).
    static constexpr uint32_t kFlatTexModels = 512u, kFlatTexEntries = 4096u;
    std::vector<std::vector<const Tex*>> world_tex_ptrs;
    void set_world_tex_ptr(uint32_t tid, const Tex* ptr) {
        const uint32_t model = tid >> 16, idx = tid & 0xFFFFu;
        if (model >= kFlatTexModels || idx >= kFlatTexEntries) return;
        if (model >= world_tex_ptrs.size()) world_tex_ptrs.resize(model + 1u);
        auto& vec = world_tex_ptrs[model];
        if (idx >= vec.size()) vec.resize(idx + 1u, nullptr);
        vec[idx] = ptr;
    }
    std::unordered_map<std::string, Tex> hud_alias_cache;   // HUD pack images shown through textures::hud_alias, by pack key
    struct LmKeyHash { size_t operator()(const std::pair<uint32_t, uint32_t>& k) const { return std::hash<uint64_t>()((static_cast<uint64_t>(k.first) << 32) | k.second); } };
    std::unordered_map<std::pair<uint32_t, uint32_t>, Tex, LmKeyHash> lm_cache;   // looked up per batch
    std::unordered_map<const Mesh*, GpuMesh> mesh_cache;
    std::unordered_map<uint64_t, uint32_t> shared_indices;     // GpuMesh::topology -> first index: the keys of a flipbook have one index list
    int bound_vb = -1;
    ID3D12PipelineState* bound_pso = nullptr;
    D3D_PRIMITIVE_TOPOLOGY bound_topology = D3D_PRIMITIVE_TOPOLOGY_UNDEFINED;
    uint32_t bound_root_srv[7] = {~0u, ~0u, ~0u, ~0u, ~0u, ~0u, ~0u};
    int weather_level = 0;                  // dynamic realm weather (scene_weather.h): 0 off, 1 standard, 2 high
    int interactive_level = 0;              // 2D interactive ripple & footprint grid (scene_ripples.h): 0 off, 1 on
    int color_grading_level = 0;            // per-realm SDR cinematic color grading (scene_grade.h): 0 off, 1 subtle, 2 gothic
    weather::Profile cur_weather{};
    struct ShelterMap { weather::Shelter map; uint64_t serial = ~0ull; float focus[3] = {}; uint32_t age = 0; };
    std::array<ShelterMap, 5> shelter_maps;      // by pane_slot: every split-screen pane has the map around its own player
    std::vector<std::array<float, 3>> shelter_vertices;
    void gather_shelter(const GuestRam& ram, const SceneFrame& f, const Mat34& camera) {
        ShelterMap& here = shelter_maps[pane_slot];
        weather::Shelter& shelter = here.map;
        uint64_t& shelter_serial = here.serial;
        float (&shelter_focus)[3] = here.focus;
        uint32_t& shelter_age = here.age;
        float focus[3] = {f.camera.target[0], f.camera.target[1], f.camera.target[2]};
        if (focus[0] == 0 && focus[1] == 0 && focus[2] == 0) {
            const float ahead[3] = {0, 0, 28};
            mat_xform(camera, ahead, focus);
        }
        const float dfx = focus[0] - shelter_focus[0], dfy = focus[1] - shelter_focus[1], dfz = focus[2] - shelter_focus[2];
        const bool moved = (dfx * dfx + dfy * dfy + dfz * dfz) > 0.25f;   // > 0.5u camera focus move
        bool rebuild = (shelter_serial == ~0ull) || moved;
        if (!rebuild && f.serial != shelter_serial) {
            shelter_serial = f.serial;
            if (++shelter_age >= 4u) rebuild = true;
        }
        if (rebuild) {
            shelter_serial = f.serial;
            shelter_focus[0] = focus[0]; shelter_focus[1] = focus[1]; shelter_focus[2] = focus[2];
            shelter_age = 0;
            shelter.begin(focus[0], focus[2]);
            const float x_lo = shelter.x0, x_hi = shelter.x0 + static_cast<float>(weather::Shelter::side) / weather::Shelter::scale;
            const float z_lo = shelter.z0, z_hi = shelter.z0 + static_cast<float>(weather::Shelter::side) / weather::Shelter::scale;
            const float y_floor_cull = focus[1] - 24.0f;
            auto raster = [&](const SceneObject& o) {
                if (!o.lodrec || o.billboard || o.billboard_applied || o.limb_piece || o.node >= 0xC0000000u) return;
                if (o.radius > 0.0f && o.radius < 1e5f) {
                    const float wx = o.world[9], wy = o.world[10], wz = o.world[11];
                    const float r = o.radius + 1.0f;
                    if (wx + r < x_lo || wx - r > x_hi || wz + r < z_lo || wz - r > z_hi || wy + r < y_floor_cull) return;
                }
                const Mesh* m = geo.get(ram, o);
                if (!m || m->tris.empty()) return;
                // Include alpha-tested canopies, roofs and decks. Ignore actors,
                // particle cards and the surrounding sky cylinder.
                if (m->lightmaps.empty() && (((o.obj_id >> 16) != kCharWorldModel &&
                    (m->shade.empty() || m->shade.front() < 0 || o.deferred || o.transparency)) ||
                    backdrop_ring(*m, o.model_view, nullptr, nullptr, nullptr))) return;
                shelter_vertices.resize(m->pos.size() / 3);
                for (size_t j = 0; j < shelter_vertices.size(); ++j)
                    mat_xform(o.world, m->pos.data() + 3*j, shelter_vertices[j].data());
                for (const auto& tri : m->tris) {
                    if (std::max({tri.i0,tri.i1,tri.i2}) >= shelter_vertices.size()) continue;
                    shelter.triangle(shelter_vertices[tri.i0].data(), shelter_vertices[tri.i1].data(), shelter_vertices[tri.i2].data());
                }
            };
            for (const auto& o : f.objects) raster(o);
            const auto& hidden = f.water_world ? f.water_world : f.rt_world;
            if (hidden) for (const auto& o : *hidden) raster(o);
        }
        std::memcpy(fx->cb_frame_p + weather::Shelter::offset, &shelter, sizeof shelter);
        if (fxr.debug && fxr.frame % 12 == 0) std::fprintf(stderr, "weather: %u at %.2f %.2f %.2f, sky %d, hidden %zu, covered cells %zu\n",
            static_cast<unsigned>(cur_weather.kind), focus[0], focus[1], focus[2], shelter.exposed(focus[0],focus[1],focus[2]),
            (f.water_world ? f.water_world : f.rt_world) ? (f.water_world ? f.water_world : f.rt_world)->size() : 0, static_cast<size_t>(std::count_if(shelter.top.begin(), shelter.top.end(),
                [&](float y) { return y > focus[1] + 0.5f; })));
    }
    float cur_lightning = 0.0f;
    std::unique_ptr<RippleSim> ripples;
    GradePass grade_pass;
    uint32_t ripple_srv_active = kSrvWhite;
    float ripple_last_time = -1.0f;
    FootTrail foot_trail[4];
    uint32_t ripple_last_level = ~0u;
    bool debug_log = std::getenv("GDL_SCENE_RENDER_DEBUG") != nullptr;
    // ---- GDL_SCENE_AUDIT=FILE (tools/audit/effects_matrix.py): a text file, rewritten every frame, that lists what the frame drew
    // (batches, sprites, particle systems, polygons) with texture names and why a draw was skipped. Off: nothing runs.
    std::string audit_path = [] { const char* e = std::getenv("GDL_SCENE_AUDIT"); return e ? std::string(e) : std::string(); }();
    std::string audit_buf;
    std::unordered_map<uint32_t, std::string> audit_names;
    bool audit_on() const { return !audit_path.empty(); }
    // Model slots without a readable name directory yet (the level's models still loading): the name is not known, so it is
    // not cached; the slot is read again at most every 30 frames until it answers (audit_name_unknown tells the callers)
    std::unordered_map<uint32_t, uint32_t> audit_name_retry;   // model slot -> frame of the last empty answer
    bool audit_name_unknown = false;                         // the last audit_tex_name call could not read the slot's names
    const char* audit_tex_name(const GuestRam& ram, uint32_t tid) {
        audit_name_unknown = false;
        if (!tsrc || tid == kNoTexture) return "-";
        auto it = audit_names.find(tid);
        if (it == audit_names.end()) {
            const uint32_t model = tid >> 16;
            if (auto r = audit_name_retry.find(model); r != audit_name_retry.end() && fluid_frame_no - r->second < 30) { audit_name_unknown = true; return "?"; }
            const auto names = tsrc->texture_names(ram, model);
            if (names.empty()) { audit_name_retry[model] = fluid_frame_no; audit_name_unknown = true; return "?"; }
            audit_name_retry.erase(model);
            std::string n = "?";
            if ((tid & 0xffff) < names.size() && !names[tid & 0xffff].empty()) n = names[tid & 0xffff];
            it = audit_names.emplace(tid, std::move(n)).first;
        }
        return it->second.c_str();
    }
    void audit(const char* fmt, ...) {
        char line[512];
        va_list args; va_start(args, fmt);
        std::vsnprintf(line, sizeof line, fmt, args);
        va_end(args);
        audit_buf += line;
    }
    // ---- ray-traced lighting (runtime/gpu/rt, docs/raytracing.md)
    std::unique_ptr<gdl::rt::RtLighting> rt;
    int rt_level = 0;                     // level in use (0 = off); rt exists when the device supports it and it was asked for
    int rt_gi_level = 0;                  // independent indirect GI quality (0 = off)
    int rt_pt_level = 0, rt_pt_requested = 0;   // path tracing tier in use / asked for (0 = off); supersedes rt_gi_level
    bool pt_adaptive = true;
    int rt_requested = 0, rt_gi_requested = 0;
    std::string rt_why;                   // why it is not available
    bool rt_frame = false;                // this frame draws the G-buffer and runs the lighting
    bool rt_applied = false, rt_prev_frame = false, rt_has_ssr_surface = false;
    bool rt_ext = false, rt_traced = false;   // this frame: DLSS Ray Reconstruction denoises (rt_guides.h); the trace ran
    float rt_prev_jit[2] = {0, 0};
    // Split screen: every pane of a picture follows the picture before it, not the pane drawn just before (rt_picture_begin)
    bool rt_last_frame = false, rt_pane_kept = false;    // the previous picture was ray traced; this pane was in it, in the same rectangle
    float rt_last_jit[2] = {0, 0};
    struct { uint64_t picture = 0; bool on = false; float win[4] = {}; } rt_panes[4];
    uint64_t rt_picture = 1;
    void rt_picture_begin() {
        if (pane_slot <= 1) { ++rt_picture; rt_last_frame = rt_prev_frame; rt_last_jit[0] = rt_prev_jit[0]; rt_last_jit[1] = rt_prev_jit[1]; }
        auto& p = rt_panes[pane_slot ? (pane_slot - 1) & 3u : 0u];
        rt_pane_kept = p.picture + 1 == rt_picture && p.on == pane_on && (!pane_on || std::equal(pane_win, pane_win + 4, p.win));
        p.picture = rt_picture; p.on = pane_on;
        std::copy(pane_win, pane_win + 4, p.win);
    }
    unsigned n_targets = 2;              // render targets of the main pass (5 with RT guides/material)
    Com<ID3D12Resource> gbuf, albedo, material;
    Com<ID3DBlob> ps_rt;
    std::vector<gdl::rt::GeoRecord> rt_recs;
    std::vector<gdl::rt::MeshBatch> rt_batches;
    std::vector<float> rt_radii;
    std::vector<uint16_t> rt_order, rt_rest;
    std::vector<std::pair<float, const SpriteNode*>> sprite_order;   // per-frame sorted sprites (capacity kept)
    // Off-screen casters: opaque objects drawn in recent frames that did not move are kept as instances for a while
    // after they leave the drawn set (the capture only holds what the game drew), at their last world placement.
    struct RtGhost { const Mesh* mesh = nullptr; Mat34 world{}; std::vector<gdl::rt::GeoRecord> recs; uint8_t mask = 2; bool cut = false;
                     uint64_t last_seen = 0; uint32_t still = 0; };
    std::unordered_map<uint64_t, RtGhost> rt_ghosts;
    uint64_t rt_frame_no = 0;
    uint32_t rt_ghosts_added = 0;
    static constexpr uint64_t kGhostFrames = 180;      // about 1.5 s at 120 Hz, 3 s at 60 Hz
    // ---- ray-traced world geometry (RenderOptions::rt_world, docs/raytracing.md section 11)
    // The node tree of the game holds the whole level; the capture carries the part the game culled in SceneFrame::rt_world.
    // Those objects join the acceleration structure as RT-only instances (never drawn). The records of an object (batch
    // textures, light maps, material) are built once through the normal object loop and kept here under a stable identity
    // (node, object id, LOD record), so an object that leaves or enters the view keeps its records and costs no rebuild.
    struct WorldRes {
        const Mesh* mesh = nullptr; std::vector<gdl::rt::GeoRecord> recs; uint8_t mask = 2; bool cut = false;
        bool incomplete = false, animated = false;        // a texture was missing / the records carry texture scroll: rebuilt
        uint64_t built = 0, used = 0; uint32_t tex_gen = 0, sig = 0;
    };
    int draw_mode = 0;                                     // draw distance: 0 arcade, 1 extended, 2 max (scene_draw_distance.h)
    int world_mode = 0;                                    // 0 off, 1 nearby, 2 full
    float world_radius = 140.0f;
    std::unordered_map<uint64_t, WorldRes> world_res;
    std::vector<SceneObject> rt_extra_objs;                // extras to build this frame (model-view under the displayed view)
    gdl::spfx::SpfxFlatSet rt_drawn_keys;                  // drawn identities for the RT world prepass
    uint32_t tex_gen = 1;                                  // bumped when a cached texture is replaced (cached records hold its slot)
    uint32_t world_emitted = 0, world_built = 0, world_cap = 0, world_blas_cap = 0;
    uint32_t world_hyst_kept = 0, world_dropped_cap = 0, world_deferred = 0;      // diagnostics of the admission (rt_world_policy.h)
    struct WorldCandidate { const SceneObject* object; WorldRes* entry; uint64_t key; };
    std::vector<WorldCandidate> rt_world_pending;          // borrowed only during rt_world_prepass
    bool rt_incomplete = false, rt_animated = false;
    uint64_t world_bytes = 0;
    // measurement of popping: the objects in the acceleration structure change from frame to frame by this many (GDL_SCENE_RT_CHURN=1)
    const bool rt_churn_on = std::getenv("GDL_SCENE_RT_CHURN") != nullptr;
    std::vector<uint32_t> rt_keys, rt_prev_keys, rt_churn_tmp;
    uint32_t rt_churn = 0;
    static constexpr uint32_t kWorldBuildBudget = 32;      // objects whose records are rebuilt per frame
    static constexpr uint32_t kWorldColdBudget = 64;       // ... while a backlog of more than kWorldColdBacklog objects waits (level start, flush)
    static constexpr uint32_t kWorldColdBacklog = 64;
    static uint64_t world_key(const SceneObject& o) {
        uint64_t k = (static_cast<uint64_t>(o.node) << 32) ^ o.obj_id ^ (static_cast<uint64_t>(o.lodrec) * 0x9E3779B97F4A7C15ull);
        k ^= k >> 29; k *= 0xBF58476D1CE4E5B9ull; k ^= k >> 32;
        return k;
    }
    static uint64_t world_node_key(const SceneObject& o) { return (static_cast<uint64_t>(o.node) << 32) | o.obj_id; }
    // what else the records of an object depend on: texture override, selector, brightness, node UV animation
    static uint32_t world_sig(const SceneObject& o) {
        uint32_t h = o.tex_override * 2654435761u;
        h ^= (static_cast<uint32_t>(static_cast<uint16_t>(o.tex_sel)) << 16) ^ static_cast<uint16_t>(o.bright) ^ (o.flags & 0x10000000u);
        return h * 2246822519u;
    }
    bool rt_debug_log = std::getenv("GDL_SCENE_RT_DEBUG") != nullptr;
    const void* guide_owner = nullptr;

    Impl(const void* owner_ptr, const RenderOptions& o, TextureSource* t, const DeviceBinding& b)
        : opt(o), tsrc(t), binding(b), guide_owner(owner_ptr) {
        if (opt.exact565) opt.msaa = 1;
        const char* portrait = std::getenv("GDL_SCENE_CHARACTER_LIGHTING");
        opt.character_lighting = opt.exact565 || !opt.three_d ? 0 :
            choice_level(opt.character_lighting, portrait && *portrait ? portrait : "on", {"off","on"});
        const char* hd_heroes = std::getenv("GDL_HD_HEROES");
        if (const char* physics = std::getenv("GDL_SCENE_HERO_PHYSICS"); physics && *physics)   // cloth & hair physics (live)
            herophys::g_on.store(herophys::on_of(physics), std::memory_order_relaxed);
        opt.character_models = opt.exact565 || !opt.three_d ? 0 :
            choice_level(opt.character_models, hd_heroes && *hd_heroes ? hd_heroes : "enhanced", {"arcade","enhanced"});
        relight_.configure(opt.lighting_mood, opt.rt_specular, opt.exact565);   // lighting mood (scene_relight.h)
        if (const char* km = std::getenv("GDL_SCENE_KEYMORPH"); km && *km && std::atoi(km) == 0) smooth_keys = false;
        if (const char* rs = std::getenv("GDL_SCENE_ROUND"); rs && *rs && std::atoi(rs) == 0) round_enabled = false;
        if (const char* arrows = std::getenv("GDL_SCENE_ARROWS"); opt.exact565 || (arrows && *arrows && std::atoi(arrows) == 0)) smooth_arrows = false;
        relief_level = opt.exact565 ? 0u : static_cast<unsigned>(choice_level(opt.parallax_relief, std::getenv("GDL_SCENE_PARALLAX_RELIEF"),
                                                                             {"off", "low", "high"}));
        water_level = opt.exact565 ? 0u : static_cast<unsigned>(choice_level(opt.water_quality, std::getenv("GDL_SCENE_WATER_QUALITY"),
                                                                            {"off", "standard", "enhanced", "ultra"}));
        // the water is composed one sample per pixel: with MSAA it would silently keep the arcade look, so water above off wins
        // over MSAA (as ray tracing does); the upscaler / AA of the chosen mode still applies
        if (water_level > 0) opt.msaa = 1;
        // surface weathering (scene_weathering.h): with the PBR material model its damp and puddles also change the highlights
        weathering_level = opt.exact565 ? 0 : weathering::level_from(opt.surface_weathering, std::getenv("GDL_SCENE_WEATHERING"));
        weather_level = opt.exact565 ? 0 : weather::parse_level(opt.dynamic_weather, std::getenv("GDL_SCENE_WEATHER"));
        interactive_level = opt.exact565 ? 0 : choice_level(opt.interactive_surfaces, std::getenv("GDL_SCENE_INTERACTIVE_SURFACES"), {"off", "on"});
        rt_requested = opt.rt_level >= 0 ? opt.rt_level : gdl::rt::parse_level(std::getenv("GDL_SCENE_RT"));
        rt_gi_requested = opt.rt_gi_level >= 0 ? opt.rt_gi_level :
                          gdl::rt::parse_level(std::getenv("GDL_SCENE_RT_GI"));
        rt_gi_requested = std::min(rt_gi_requested, static_cast<int>(gdl::rt::kHigh));
        rt_pt_requested = opt.path_tracing >= 0 ? std::min(opt.path_tracing, static_cast<int>(gdl::rt::kPtUltra))
                                                : gdl::rt::parse_pt_level(std::getenv("GDL_SCENE_PT"));
        if (opt.rt_reflections < 0) {
            opt.rt_reflections = 0;
            if (const char* value = std::getenv("GDL_SCENE_RT_REFLECTIONS")) {
                const std::string t(value);
                opt.rt_reflections = (t == "standard" || t == "1" || t == "on") ? 1 : (t == "high" || t == "2") ? 2 : 0;
            }
        }
        if (opt.exact565) opt.rt_reflections = 0;
        pt_adaptive = opt.pt_adaptive;
        if (const char* value = std::getenv("GDL_SCENE_PT_ADAPT")) pt_adaptive = std::atoi(value) != 0;
        if (opt.rt_volumetrics < 0) {
            opt.rt_volumetrics = 0;
            if (const char* value = std::getenv("GDL_SCENE_RT_VOLUMETRICS")) {
                const std::string t(value);
                opt.rt_volumetrics = t == "low" || t == "1" ? 1 : t == "medium" || t == "2" ? 2 : t == "high" || t == "3" ? 3 : 0;
            } else if (const char* legacy = std::getenv("GDL_SCENE_VOLUMETRICS")) {      // saved volumetric_lighting: off|low|high = 0|1|2
                const int level = std::atoi(legacy);
                opt.rt_volumetrics = level >= 2 ? 3 : level == 1 ? 1 : 0;
            }
        }
        if (opt.contact_shadows < 0) {
            opt.contact_shadows = 0;
            if (const char* value = std::getenv("GDL_SCENE_CONTACT_SHADOWS")) {
                const std::string t(value);
                opt.contact_shadows = t == "low" || t == "1" ? 1 : t == "high" || t == "2" ? 2 : 0;
            }
        }
        if (opt.living_fog < 0) {       // living fog (scene_volume.inl, docs/NEXTGEN_OPTIONS_fog.md)
            opt.living_fog = 0;
            if (const char* value = std::getenv("GDL_SCENE_LIVING_FOG")) {
                const std::string t(value);
                opt.living_fog = t == "standard" || t == "1" ? 1 : t == "high" || t == "2" ? 2 : 0;
            }
        }
        if (opt.god_rays < 0) {         // volumetric sun/moon god rays
            opt.god_rays = 0;
            if (const char* value = std::getenv("GDL_SCENE_GOD_RAYS")) {
                const std::string t(value);
                opt.god_rays = (t == "standard" || t == "1" || t == "on") ? 1 : (t == "high" || t == "2") ? 2 : 0;
            }
        }
        if (opt.exact565) opt.god_rays = 0;
        if (opt.rt_shadow_lights < 0) {
            opt.rt_shadow_lights = gdl::rt::kDefaultShadowLights;
            if (const char* value = std::getenv("GDL_SCENE_RT_SHADOW_LIGHTS"); value && *value) opt.rt_shadow_lights = std::atoi(value);
        }
        opt.rt_shadow_lights = std::clamp(opt.rt_shadow_lights, 1, gdl::rt::kMaxShadowLights);
        if (opt.exact565) rt_requested = rt_gi_requested = rt_pt_requested = 0;
        draw_mode = opt.draw_distance >= 0 ? std::min(opt.draw_distance, 2) : draw_distance_from_env();
        if (opt.exact565) draw_mode = 0;
        world_mode = opt.rt_world >= 0 ? std::min(opt.rt_world, 2) : rt_world_parse(std::getenv("GDL_SCENE_RT_WORLD"));
        if (world_mode < 0) world_mode = 1;                 // default: nearby
        world_radius = opt.rt_world_radius > 0.0f ? opt.rt_world_radius : rt_world_default_radius();
        world_cap = world_mode == 2 ? 4096u : 1536u;        // RT-only instances per frame
        world_blas_cap = world_mode == 2 ? 6000u : 1600u;   // bottom-level structures in all (drawn meshes included)
        light_sources.configure(opt.exact565 ? 0 : opt.baked_light_sources, opt.exact565 ? 0 : opt.hero_light, opt.exact565 ? 0 : opt.living_flames);   // [lights]
        light_sources_set_mood(relight_.mood);   // [lights] hero-light strength follows the lighting mood
        prop_light.configure(relight_.on());     // off with the arcade mood and in the exact mode
        relight_.props = prop_light.on();
        game_w = 512.0f * opt.aspect / (4.0f / 3.0f);
        wide_dx = (game_w - 512.0f) * 0.5f;
        {
            gdl::pso::BuildScope building;      // pipelines made past this scope are "late" (scene_pso.h)
            init();
        }
        hero_warm();
        gdl::pso::library().save();             // the library file, when this start stored anything new
        pass_profiler_open();                  // open only after successful renderer initialization
    }
    ~Impl() {
        gdl::rt::clear(guide_owner);
        try { gdl::pso::library().save(); } catch (...) {}
        character_close(); prop_close(); hero_close();
        try { wait(); read_gpu_time(); } catch (...) {}
        pass_profiler_close();
    }

    D3D12_CPU_DESCRIPTOR_HANDLE rtv(unsigned i) { auto h = rtv_heap->GetCPUDescriptorHandleForHeapStart(); h.ptr += i * rtv_inc; return h; }
    D3D12_CPU_DESCRIPTOR_HANDLE dsv_at(unsigned i) {
        auto h = dsv_heap->GetCPUDescriptorHandleForHeapStart();
        h.ptr += static_cast<SIZE_T>(i) * device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
        return h;
    }
    D3D12_CPU_DESCRIPTOR_HANDLE srv_cpu(unsigned i) { auto h = srv_heap->GetCPUDescriptorHandleForHeapStart(); h.ptr += static_cast<SIZE_T>(i) * srv_inc; return h; }
    D3D12_GPU_DESCRIPTOR_HANDLE srv_gpu(unsigned i) { auto h = srv_gpu_base; h.ptr += static_cast<UINT64>(i) * srv_inc; return h; }

    Com<ID3D12Resource> committed(const D3D12_RESOURCE_DESC& d, D3D12_HEAP_TYPE type, D3D12_RESOURCE_STATES state, const D3D12_CLEAR_VALUE* clear, const char* what) {
        Com<ID3D12Resource> r;
        const D3D12_HEAP_PROPERTIES hp = heap(type);
        check(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, state, clear, __uuidof(ID3D12Resource), reinterpret_cast<void**>(r.put())), what);
        return r;
    }
    uint8_t* map_buffer(Com<ID3D12Resource>& r, uint64_t size, const char* what) {
        r = committed(buffer_desc(size), D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, what);
        void* p = nullptr;
        check(r->Map(0, nullptr, &p), "Map");
        return static_cast<uint8_t*>(p);
    }
    std::atomic<uint64_t> prep_ns_mips{0}, prep_ns_storage{0}, prep_ns_copy{0}, prep_count{0};   // preparation cost split (GDL_SCENE_TRACE report)
    Com<ID3D12Resource> texture_storage(const D3D12_RESOURCE_DESC& desc, uint64_t* allocated_bytes = nullptr) {
        constexpr uint64_t capacity = 16 * 1024 * 1024;
        constexpr GUID owner_id{0xfd75b3bd, 0x1250, 0x4ec3, {0x83,0x40,0x36,0xcf,0x01,0x33,0x5a,0x62}};
        // The allocation size of a texture depends only on its shape (width, height, mip count): asked once per shape, not per
        // texture (GetResourceAllocationInfo was a measurable part of building thousands of light maps).
        D3D12_RESOURCE_ALLOCATION_INFO allocation{};
        {
            const uint64_t shape = (static_cast<uint64_t>(desc.Width) << 24) ^ (static_cast<uint64_t>(desc.Height) << 8) ^ desc.MipLevels ^ (static_cast<uint64_t>(desc.Format) << 48);   // the format too: BC5 and RGBA8 maps of one shape differ in size
            std::lock_guard lock(texture_heap_mutex);
            const auto found = allocation_cache.find(shape);
            if (found != allocation_cache.end()) allocation = found->second;
            else { allocation = device->GetResourceAllocationInfo(0, 1, &desc); allocation_cache.emplace(shape, allocation); }
        }
        if (allocated_bytes) *allocated_bytes = allocation.SizeInBytes != UINT64_MAX ? allocation.SizeInBytes : 0;
        if (allocation.Alignment && allocation.SizeInBytes && allocation.SizeInBytes <= capacity / 4) {
            Com<ID3D12Heap> owner;
            uint64_t offset = 0;
            for (int attempt = 0; attempt < 3 && !owner; ++attempt) {
                {
                    std::lock_guard lock(texture_heap_mutex);
                    auto aligned = (texture_heap_used + allocation.Alignment - 1) & ~(allocation.Alignment - 1);
                    if ((!texture_heap || aligned + allocation.SizeInBytes > capacity) && texture_heap_spare) {
                        texture_heap = std::move(texture_heap_spare);      // the full heap stays alive through its resources
                        texture_heap_used = 0;
                        aligned = 0;
                    }
                    if (texture_heap && aligned + allocation.SizeInBytes <= capacity) {
                        owner = texture_heap;
                        offset = aligned;
                        texture_heap_used = aligned + allocation.SizeInBytes;
                        break;
                    }
                }
                D3D12_HEAP_DESC heap_desc{};
                heap_desc.SizeInBytes = capacity;
                heap_desc.Properties = heap(D3D12_HEAP_TYPE_DEFAULT);
                heap_desc.Properties.CreationNodeMask = 1;
                heap_desc.Properties.VisibleNodeMask = 1;
                heap_desc.Flags = D3D12_HEAP_FLAG_ALLOW_ONLY_NON_RT_DS_TEXTURES;
                Com<ID3D12Heap> next;
                if (FAILED(device->CreateHeap(&heap_desc, __uuidof(ID3D12Heap), reinterpret_cast<void**>(next.put())))) break;
                std::lock_guard lock(texture_heap_mutex);
                if (!texture_heap_spare) texture_heap_spare = std::move(next);  // else another worker left one first: this one is released
            }
            Com<ID3D12Resource> result;
            if (owner && SUCCEEDED(device->CreatePlacedResource(owner.get(), offset, &desc,
                          D3D12_RESOURCE_STATE_COPY_DEST, nullptr, __uuidof(ID3D12Resource),
                          reinterpret_cast<void**>(result.put()))) &&
                SUCCEEDED(result->SetPrivateDataInterface(owner_id, owner.get()))) {
                // Every resource keeps its heap alive through cache eviction and
                // fence retirement. Offsets are never recycled within a heap.
                return result;
            }
        }
        return committed(desc, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, "texture");
    }
    uint8_t* texture_upload(Com<ID3D12Resource>& resource, uint64_t size, uint64_t& offset) {
        offset = 0;
        if (size > texture_upload_capacity)
            return map_buffer(resource, size, "large texture upload");
        constexpr uint64_t alignment = D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT;
        for (;;) {
            {
                std::lock_guard lock(texture_upload_mutex);
                uint64_t aligned = (texture_upload_used + alignment - 1) & ~(alignment - 1);
                if ((!texture_upload_slab || aligned + size > texture_upload_capacity) && texture_upload_spare) {
                    // a full slab is released when the last texture and frame holding it let go (append-only: no range is reused)
                    texture_upload_slab = std::move(texture_upload_spare);
                    texture_upload_data = texture_upload_spare_data;
                    texture_upload_spare_data = nullptr;
                    aligned = 0;
                }
                if (texture_upload_slab && aligned + size <= texture_upload_capacity) {
                    offset = aligned;
                    texture_upload_used = aligned + size;
                    resource = texture_upload_slab;
                    return texture_upload_data + offset;
                }
            }
            // the slab is full and no spare waits: map a new one without holding the mutex, then offer it
            Com<ID3D12Resource> next;
            uint8_t* next_data = map_buffer(next, texture_upload_capacity, "texture upload slab");
            std::lock_guard lock(texture_upload_mutex);
            if (!texture_upload_spare) { texture_upload_spare = std::move(next); texture_upload_spare_data = next_data; }
        }
    }

    std::string scene_shader_text() {
        return weathering::shader_source(relight_.shader_source(slime_shader_source(ssp_source(sky_backdrop_source(character_shader_source())))), weathering_level);   // + lighting mood (scene_relight.h), surface weathering (scene_weathering.h), living slimes (scene_slime.inl)
    }
    std::string scene_text_;   // set only while compile_parallel() runs: the text built once, read by its threads
    // Checksum of a DXBC container (the MD5 rounds over everything after the checksum, with the container's own final block).
    static void dxbc_checksum(const uint8_t* data, size_t size, uint32_t out[4]) {
        static const uint8_t shift[16] = {7, 12, 17, 22, 5, 9, 14, 20, 4, 11, 16, 23, 6, 10, 15, 21};
        uint32_t st[4] = {0x67452301u, 0xefcdab89u, 0x98badcfeu, 0x10325476u};
        auto block = [&](const uint8_t* b) {
            uint32_t m[16];
            std::memcpy(m, b, 64);
            uint32_t a = st[0], bb = st[1], c = st[2], d = st[3];
            for (uint32_t i = 0; i < 64; ++i) {
                uint32_t f, g;
                if (i < 16) { f = (bb & c) | (~bb & d); g = i; }
                else if (i < 32) { f = (d & bb) | (~d & c); g = (5 * i + 1) & 15; }
                else if (i < 48) { f = bb ^ c ^ d; g = (3 * i + 5) & 15; }
                else { f = c ^ (bb | ~d); g = (7 * i) & 15; }
                f += a + static_cast<uint32_t>(std::fabs(std::sin(static_cast<double>(i + 1))) * 4294967296.0) + m[g];
                const uint32_t r = shift[(i >> 4) * 4 + (i & 3)];
                a = d; d = c; c = bb; bb += (f << r) | (f >> (32 - r));
            }
            st[0] += a; st[1] += bb; st[2] += c; st[3] += d;
        };
        const uint8_t* p = data + 20;
        const size_t n = size - 20, full = n - n % 64, rest = n - full;
        const uint32_t bits = static_cast<uint32_t>(n * 8), bits2 = static_cast<uint32_t>((n * 8) >> 2) | 1u;
        for (size_t o = 0; o < full; o += 64) block(p + o);
        uint8_t last[64] = {};
        if (rest >= 56) {
            std::memcpy(last, p + full, rest); last[rest] = 0x80; block(last);
            std::memset(last, 0, 64); std::memcpy(last, &bits, 4); std::memcpy(last + 60, &bits2, 4); block(last);
        } else {
            std::memcpy(last, &bits, 4); std::memcpy(last + 4, p + full, rest); last[4 + rest] = 0x80; std::memcpy(last + 60, &bits2, 4); block(last);
        }
        std::memcpy(out, st, 16);
    }
    // The same pixel shader with the depth test and write before shading ([earlydepthstencil]): a copy of the compiled
    // code with that one global flag set (bit 13 of the dcl_globalFlags token, the first instruction) and the container
    // checksum renewed. FXC gives these very bytes for the attribute; taking them from the compiled shader costs no
    // second compile. Null (the draw keeps the normal shader) when the container is not what is expected.
    static Com<ID3DBlob> early_z_blob(ID3DBlob* src) {
        Com<ID3DBlob> out;
        if (!src || src->GetBufferSize() < 64) return out;
        const size_t size = src->GetBufferSize();
        const uint8_t* in = static_cast<const uint8_t*>(src->GetBufferPointer());
        uint32_t sum[4], count = 0;
        dxbc_checksum(in, size, sum);
        if (std::memcmp(in, "DXBC", 4) != 0 || std::memcmp(in + 4, sum, 16) != 0) return out;      // not a container this code understands
        std::memcpy(&count, in + 28, 4);
        for (uint32_t k = 0; k < count && 32 + 4 * static_cast<size_t>(k) + 4 <= size; ++k) {
            uint32_t off = 0, token = 0;
            std::memcpy(&off, in + 32 + 4 * k, 4);
            if (static_cast<size_t>(off) + 20 > size || (std::memcmp(in + off, "SHEX", 4) != 0 && std::memcmp(in + off, "SHDR", 4) != 0)) continue;
            std::memcpy(&token, in + off + 16, 4);                       // after the chunk header, the version and the length
            if ((token & 0x7FFu) != 106u || ((token >> 24) & 0x7Fu) != 1u) return out;                 // not dcl_globalFlags
            if (FAILED(D3DCreateBlob(size, out.put()))) { out = Com<ID3DBlob>(); return out; }
            uint8_t* d = static_cast<uint8_t*>(out->GetBufferPointer());
            std::memcpy(d, in, size);
            token |= 1u << 13;                                           // forceEarlyDepthStencil
            std::memcpy(d + off + 16, &token, 4);
            dxbc_checksum(d, size, sum);
            std::memcpy(d + 4, sum, 16);
            return out;
        }
        return out;
    }
#include "scene_pipeline_init.inl"

    void wait_value(uint64_t value) {
        if (fence->GetCompletedValue() < value) {
            check(fence->SetEventOnCompletion(value, fence_event.get()), "SetEventOnCompletion");
            if (WaitForSingleObject(fence_event.get(), INFINITE) != WAIT_OBJECT_0)
                throw std::runtime_error("D3D12: failed to wait for scene frame completion");
        }
    }
    // waits for everything submitted so far
    void wait() {
        if (!queue || !fence) return;
        ++fence_value;
        check(queue->Signal(fence.get(), fence_value), "Signal");
        wait_value(fence_value);
    }

#include "scene_round.inl"
#include "scene_assets.inl"

    // ---- frame
    void bind_vb(int which) {
        if (bound_vb == which) return;
        bound_vb = which;
        D3D12_VERTEX_BUFFER_VIEW v{};
        v.BufferLocation = (which == 0 ? vb_static : fx->vb_dyn)->GetGPUVirtualAddress();
        v.SizeInBytes = static_cast<UINT>(which == 0 ? kStaticVb : kDynVb);
        v.StrideInBytes = sizeof(Vertex);
        cmd->IASetVertexBuffers(0, 1, &v);
    }
    // VsIn::was is read for the fitted heroes only (hero_draw binds theirs): every other draw gets one constant vertex.
    void bind_still_vertices() {
        const D3D12_VERTEX_BUFFER_VIEW v{vb_static->GetGPUVirtualAddress(), sizeof(Vertex), 0};
        cmd->IASetVertexBuffers(1, 1, &v);
    }

    void reset_graphics_bindings() {
        bound_pso = nullptr;
        bound_topology = D3D_PRIMITIVE_TOPOLOGY_UNDEFINED;
        for (uint32_t& srv : bound_root_srv) srv = ~0u;
    }

    void set_primitive_topology(D3D_PRIMITIVE_TOPOLOGY topo) {
        if (bound_topology == topo) return;
        bound_topology = topo;
        cmd->IASetPrimitiveTopology(topo);
    }

    void set_graphics_root_signature(ID3D12RootSignature* signature) {
        cmd->SetGraphicsRootSignature(signature);
        reset_graphics_bindings();
        set_graphics_root_descriptor_table(5, kSrvMatNone);       // the material-map table must hold valid descriptors
        set_graphics_root_descriptor_table(6, ripple_srv_active); // 2D interactive ripple/footprint map (t7)
    }

    void set_pipeline_state(ID3D12PipelineState* state) {
        cmd->SetPipelineState(state);
        bound_pso = state;
    }

    void set_graphics_root_descriptor_table(uint32_t parameter, uint32_t srv) {
        cmd->SetGraphicsRootDescriptorTable(parameter, srv_gpu(srv));
        if (parameter < 7) bound_root_srv[parameter] = srv;
    }

    void copy_destination() {
        // exact path: the pixel shader reads the destination from a copy taken before the draw
        D3D12_RESOURCE_BARRIER b[2] = {transition(colour.get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE),
                                       transition(dst_copy.get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST)};
        cmd->ResourceBarrier(2, b);
        cmd->CopyResource(dst_copy.get(), colour.get());
        std::swap(b[0].Transition.StateBefore, b[0].Transition.StateAfter);
        std::swap(b[1].Transition.StateBefore, b[1].Transition.StateAfter);
        cmd->ResourceBarrier(2, b);
        ++stats.copies;
    }
    void copy_destination(const uint32_t window[4]) {
        if (window[0] >= window[2] || window[1] >= window[3]) return;
        D3D12_RESOURCE_BARRIER b[2] = {transition(colour.get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE),
                                       transition(dst_copy.get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST)};
        cmd->ResourceBarrier(2, b);
        D3D12_TEXTURE_COPY_LOCATION dst{}, src{};
        dst.pResource = dst_copy.get();
        dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        src.pResource = colour.get();
        src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        D3D12_BOX box{window[0], window[1], 0, window[2], window[3], 1};
        cmd->CopyTextureRegion(&dst, window[0], window[1], 0, &src, &box);
        std::swap(b[0].Transition.StateBefore, b[0].Transition.StateAfter);
        std::swap(b[1].Transition.StateBefore, b[1].Transition.StateAfter);
        cmd->ResourceBarrier(2, b);
        ++stats.copies;
    }
    // margin >= 0: the caller draws only inside the shown window and reads the copy at most this many pixels from the pixel drawn.
    // A split-screen pane then copies its own rectangle, not the whole target once per pane.
    void copy_destination_for_read(int margin = -1) {
        if (opt.msaa == 1) {
            if (pane_on && margin >= 0) {
                uint32_t w[4] = {0, 0, opt.width, opt.height};
                pane_window(w);
                const uint32_t m = static_cast<uint32_t>(margin);
                if (w[0] < w[2] && w[1] < w[3]) {
                    const uint32_t r[4] = {w[0] > m ? w[0] - m : 0u, w[1] > m ? w[1] - m : 0u, std::min(opt.width, w[2] + m), std::min(opt.height, w[3] + m)};
                    copy_destination(r);
                    return;
                }
            }
            copy_destination();
            return;
        }
        D3D12_RESOURCE_BARRIER b[2] = {
            transition(colour.get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_RESOLVE_SOURCE),
            transition(dst_copy.get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RESOLVE_DEST)};
        cmd->ResourceBarrier(2, b);
        cmd->ResolveSubresource(dst_copy.get(), 0, colour.get(), 0, kColour);
        for (auto& x : b) std::swap(x.Transition.StateBefore, x.Transition.StateAfter);
        cmd->ResourceBarrier(2, b);
        ++stats.copies;
    }

    // The scene depth so far, one sample per pixel, into soft_depth (read by the soft light shafts in the t3 slot).
    // At 1x MSAA, soft draws never write depth, so we transition depth to DEPTH_READ|PSR and bind read-only DSV dsv_at(3)
    // (with kSrvSoftBlock pointing directly to depth), skipping the full-screen pso_soft_depth pass completely.
    void exit_soft_depth_ro() {
        if (!soft_depth_ro) return;
        const D3D12_RESOURCE_BARRIER b = transition(depth.get(),
            D3D12_RESOURCE_STATE_DEPTH_READ | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
            D3D12_RESOURCE_STATE_DEPTH_WRITE);
        cmd->ResourceBarrier(1, &b);
        cmd->OMSetRenderTargets(n_targets, soft_ro_targets, FALSE, &soft_ro_dsv);
        soft_depth_ro = false;
        // depth is writable again, so the t3 SRV (depth itself at 1x) may not be sampled until resolve_soft_depth puts it back
        // into DEPTH_READ|PSR: the callers gate that on soft_depth_dirty
        soft_depth_dirty = true;
    }
    void resolve_soft_depth(const D3D12_CPU_DESCRIPTOR_HANDLE* targets, const D3D12_CPU_DESCRIPTOR_HANDLE& dsv) {
        if (opt.msaa == 1) {
            if (!soft_depth_ro) {
                const D3D12_RESOURCE_BARRIER b = transition(depth.get(),
                    D3D12_RESOURCE_STATE_DEPTH_WRITE,
                    D3D12_RESOURCE_STATE_DEPTH_READ | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
                cmd->ResourceBarrier(1, &b);
                const D3D12_CPU_DESCRIPTOR_HANDLE dsv_ro = dsv_at(3);
                cmd->OMSetRenderTargets(n_targets, targets, FALSE, &dsv_ro);
                soft_depth_ro = true;
                soft_ro_targets = targets;
                soft_ro_dsv = dsv;
            }
            soft_depth_dirty = false;
            return;
        }
        const D3D12_RESOURCE_STATES sr = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        D3D12_RESOURCE_BARRIER to[2] = {transition(depth.get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, sr),
                                        transition(soft_depth.get(), sr, D3D12_RESOURCE_STATE_RENDER_TARGET)};
        const D3D12_CPU_DESCRIPTOR_HANDLE target = rtv(14);
        cmd->OMSetRenderTargets(1, &target, FALSE, nullptr);
        cmd->ResourceBarrier(2, to);
        set_graphics_root_descriptor_table(4, kSrvDepth);
        set_pipeline_state(pso_soft_depth.get());
        set_primitive_topology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        cmd->DrawInstanced(3, 1, 0, 0);
        for (auto& x : to) std::swap(x.Transition.StateBefore, x.Transition.StateAfter);
        cmd->ResourceBarrier(2, to);
        fx_restore_main(targets, dsv);
        soft_depth_dirty = false;
        ++stats.soft_depth_copies;
    }

    // Resolves the water batches collected since the last non-water draw (one run: consecutive water batches share one copy of
    // the picture behind them and one copy of the depth): surface pass into the water targets, then a full-screen resolve that
    // replaces the colour of the water pixels (docs/scene_render.md "Surface relief and water").
    void flush_water(const MirrorView& view, const D3D12_CPU_DESCRIPTOR_HANDLE* targets, const D3D12_CPU_DESCRIPTOR_HANDLE& dsv, bool fog_on, bool solid = false, bool ocean = false) {
        std::vector<WaterBatch>& pending = ocean ? ocean_pending : solid ? ice_pending : water_pending;
        if (pending.empty()) return;
        if (rt_frame && !rt_applied) return;       // ray-traced lighting not applied yet: the water waits for the lit picture and the acceleration structure
        exit_soft_depth_ro();
        set_primitive_topology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        // Keep the sort order, but don't project one pool's image onto a second
        // pool at a different elevation. Ice still resolves in a single pass.
        std::span<WaterBatch> rest(pending);
        bool have_prev_rect = false;
        D3D12_RECT prev_rect{};
        bool prev_zw = false;
        while (!rest.empty()) {
            size_t n = 1;
            while (n < rest.size() && (solid || std::fabs(rest[n].plane_y - rest.front().plane_y) <= kMirrorPlaneTolerance)) ++n;
            D3D12_RECT ran_rect{};
            bool ran_zw = false;
            if (resolve_water_run(view, targets, dsv, fog_on, solid, rest.first(n),
                                  have_prev_rect ? &prev_rect : nullptr, prev_zw, ran_rect, ran_zw)) {
                have_prev_rect = true;
                prev_rect = ran_rect;
                prev_zw = ran_zw;
            }
            rest = rest.subspan(n);
        }
        pending.clear();
    }
    bool resolve_water_run(const MirrorView& view, const D3D12_CPU_DESCRIPTOR_HANDLE* targets, const D3D12_CPU_DESCRIPTOR_HANDLE& dsv,
                           bool fog_on, bool solid, std::span<WaterBatch> pending,
                           const D3D12_RECT* prev_run_rect, bool prev_zw, D3D12_RECT& out_rect, bool& out_zw) {
        // Compute run_rect first so off-screen runs skip all copies and work completely.
        if (scissor_cur.right <= scissor_cur.left) scissor_cur = D3D12_RECT{0, 0, static_cast<LONG>(opt.width), static_cast<LONG>(opt.height)};
        D3D12_RECT run_rect = scissor_cur;
        {
            bool all_known = !pending.empty();
            int32_t u[4] = {INT32_MAX, INT32_MAX, INT32_MIN, INT32_MIN};
            for (const WaterBatch& w : pending) {
                if (w.rect[2] <= w.rect[0]) { all_known = false; break; }
                u[0] = std::min(u[0], w.rect[0]); u[1] = std::min(u[1], w.rect[1]); u[2] = std::max(u[2], w.rect[2]); u[3] = std::max(u[3], w.rect[3]);
            }
            if (all_known) {
                run_rect.left = std::max<LONG>(run_rect.left, u[0]); run_rect.top = std::max<LONG>(run_rect.top, u[1]);
                run_rect.right = std::min<LONG>(run_rect.right, u[2]); run_rect.bottom = std::min<LONG>(run_rect.bottom, u[3]);
            }
        }
        run_rect.left = std::clamp<LONG>(run_rect.left, 0, static_cast<LONG>(opt.width));
        run_rect.top = std::clamp<LONG>(run_rect.top, 0, static_cast<LONG>(opt.height));
        run_rect.right = std::clamp<LONG>(run_rect.right, 0, static_cast<LONG>(opt.width));
        run_rect.bottom = std::clamp<LONG>(run_rect.bottom, 0, static_cast<LONG>(opt.height));
        if (run_rect.right <= run_rect.left || run_rect.bottom <= run_rect.top) return false;      // nothing of it is on screen
        ++stats.water_runs;
        if (pass_on) gpu_mark("pre_water");
        bool zw_run = false;
        for (const WaterBatch& w : pending) zw_run = zw_run || w.zw;
        out_rect = run_rect;
        out_zw = zw_run;
        // Tier-1 ocean_resolve does not run water_ssr (only reads dst_copy/water_depth inside run_rect + 2px neighborhood).
        // Subsequent runs inside the same flush_water only modified colour inside prev_run_rect (and depth only if prev_zw).
        // All other runs run water_ssr which raymarches across the full screen, so their first copy must cover the full target.
        const bool tier1_ocean_local = (water_level == 1u && zw_run && !solid);
        if (tier1_ocean_local) {
            const uint32_t win[4] = {
                static_cast<uint32_t>(std::max<LONG>(0, run_rect.left - 4)),
                static_cast<uint32_t>(std::max<LONG>(0, run_rect.top - 4)),
                static_cast<uint32_t>(std::min<LONG>(static_cast<LONG>(opt.width), run_rect.right + 4)),
                static_cast<uint32_t>(std::min<LONG>(static_cast<LONG>(opt.height), run_rect.bottom + 4))
            };
            copy_destination(win);
        } else if (prev_run_rect) {
            const uint32_t win[4] = {
                static_cast<uint32_t>(prev_run_rect->left), static_cast<uint32_t>(prev_run_rect->top),
                static_cast<uint32_t>(prev_run_rect->right), static_cast<uint32_t>(prev_run_rect->bottom)
            };
            copy_destination(win);
        } else {
            copy_destination();                                    // the picture behind the water (single sample)
        }
        // The depth copy holds what lies under the surfaces. Ocean water writes its surface depth, so a later run of the same frame must not take a new
        // copy where an earlier run drew: it would see the planes of the earlier runs as a bed at the surface (contact / shore foam along every join of two
        // lake planes). The copies of the frame's ocean runs stay (ocean_bed_rects); a later ocean run copies only the part of its window that no earlier
        // ocean run copied (outside those windows no ocean surface wrote depth yet, so the live depth there is still the bed). Tier-1 ocean copies its
        // run window only, the other tiers the whole target. Non-ocean water takes a live copy as before.
        const D3D12_RECT full_rect{0, 0, static_cast<LONG>(opt.width), static_cast<LONG>(opt.height)};
        bool need_depth_copy = false;
        if (zw_run) {
            const D3D12_RECT depth_win = tier1_ocean_local
                ? D3D12_RECT{std::max<LONG>(0, run_rect.left - 4), std::max<LONG>(0, run_rect.top - 4),
                             std::min<LONG>(full_rect.right, run_rect.right + 4), std::min<LONG>(full_rect.bottom, run_rect.bottom + 4)}
                : full_rect;
            if (!ocean_bed_ready) ocean_bed_rects.clear();
            bed_copy_pieces.assign(1, depth_win);
            for (const D3D12_RECT& done : ocean_bed_rects) {
                bed_copy_scratch.clear();
                for (const D3D12_RECT& r : bed_copy_pieces) subtract_rect(r, done, bed_copy_scratch);
                bed_copy_pieces.swap(bed_copy_scratch);
            }
            need_depth_copy = !bed_copy_pieces.empty();
        } else {
            need_depth_copy = !prev_run_rect || prev_zw;
        }
        if (need_depth_copy) {
            D3D12_RESOURCE_BARRIER b[2] = {transition(depth.get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_RESOURCE_STATE_COPY_SOURCE),
                                           transition(water_depth.get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST)};
            cmd->ResourceBarrier(2, b);
            if (zw_run) {
                for (const D3D12_RECT& r : bed_copy_pieces) {
                    if (r.left == 0 && r.top == 0 && r.right == full_rect.right && r.bottom == full_rect.bottom) {
                        cmd->CopyResource(water_depth.get(), depth.get());
                    } else {
                        D3D12_TEXTURE_COPY_LOCATION dst_loc{}, src_loc{};
                        dst_loc.pResource = water_depth.get(); dst_loc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                        src_loc.pResource = depth.get(); src_loc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                        const D3D12_BOX box{static_cast<UINT>(r.left), static_cast<UINT>(r.top), 0, static_cast<UINT>(r.right), static_cast<UINT>(r.bottom), 1};
                        cmd->CopyTextureRegion(&dst_loc, box.left, box.top, 0, &src_loc, &box);
                    }
                    ocean_bed_rects.push_back(r);
                }
                ocean_bed_ready = true;
            } else {
                cmd->CopyResource(water_depth.get(), depth.get());
            }
            std::swap(b[0].Transition.StateBefore, b[0].Transition.StateAfter);
            std::swap(b[1].Transition.StateBefore, b[1].Transition.StateAfter);
            cmd->ResourceBarrier(2, b);
        }
        const D3D12_RECT saved_scissor = scissor_cur;
        if (pass_on) gpu_mark("water_copy");
        const bool mirrored = !solid && render_water_mirror(view, pending.front().plane_y, fog_on);
        if (pass_on && mirrored) gpu_mark("water_mirror");
        const D3D12_CPU_DESCRIPTOR_HANDLE wt[3] = {rtv(11), rtv(12), rtv(13)};
        const float zero[4] = {0, 0, 0, 0};
        // only the surface target needs to start empty: the colour and geometry targets are read where the surface target says there is water (ice and opaque water read neither)
        for (int k = 0; k < 3; ++k) if (k == 1 || !solid) cmd->ClearRenderTargetView(wt[k], zero, 1, &run_rect);
        cmd->RSSetScissorRects(1, &run_rect);
        cmd->OMSetRenderTargets(3, wt, FALSE, &dsv);
        bind_vb(0);
        ID3D12PipelineState* const saved_override = override_pso;
        for (WaterBatch& w : pending) {
            override_pso = w.zw ? (w.cull ? pso_water_surface_z.get() : pso_water_surface_z_nocull.get()) : (w.cull ? pso_water_surface.get() : pso_water_surface_nocull.get());
            if (!submit(w.ds, w.cb, w.has_t0 ? &w.t0 : nullptr, w.has_t1 ? &w.t1 : nullptr, w.cull, fog_on)) break;
            cmd->DrawIndexedInstanced(w.count, 1, w.first, w.vbase, 0);
        }
        // resolve: colour = f(copy, depth copy, surface targets); only the pixels of the surface targets change
        const D3D12_RESOURCE_STATES readable = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        D3D12_RESOURCE_BARRIER b[3] = {transition(water_base.get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
                                       transition(water_surf.get(), D3D12_RESOURCE_STATE_RENDER_TARGET, readable),
                                       transition(water_geo.get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE)};
        cmd->ResourceBarrier(3, b);
        water_rt_ready = false;
        if (pass_on) gpu_mark("water_surface");
        if (rt_water && rt && rt_traced && rt->instances() > 0 && rt->tlas_address()) {
            // ray-traced reflection against the frame's acceleration structure (clamped to this run's bounds)
            gdl::rt::WaterParams wp = water_frame;
            wp.surface_srv = kSrvWaterSurf;
            wp.window[0] = std::max(wp.window[0], static_cast<float>(run_rect.left));
            wp.window[1] = std::max(wp.window[1], static_cast<float>(run_rect.top));
            wp.window[2] = std::min(wp.window[2], static_cast<float>(run_rect.right));
            wp.window[3] = std::min(wp.window[3], static_cast<float>(run_rect.bottom));
            if (wp.window[2] > wp.window[0] && wp.window[3] > wp.window[1]) {
                rt_water->execute(cmd.get(), ctx_index, wp, rt->tlas_address(), rt->geo_address(), vb_static->GetGPUVirtualAddress(),
                                  ib_static->GetGPUVirtualAddress(), kSrvWaterBlock + 1);
                bound_pso = nullptr;
                water_rt_ready = true;
                ++stats.water_rt_runs;
                if (pass_on) gpu_mark("water_rt");
            }
        }
        const D3D12_CPU_DESCRIPTOR_HANDLE c = rtv(0);
        cmd->OMSetRenderTargets(1, &c, FALSE, nullptr);
        override_pso = pso_water_resolve.get();
        {
            DrawCB cb{};
            cb.flags = 0;
            cb.relief[0] = static_cast<float>(water_level);
            cb.relief[1] = water_rt_ready ? 1.0f : 0.0f;
            cb.relief[2] = mirrored ? mirror_y : 0.0f;
            { static const float dbg = [] { const char* e = std::getenv("GDL_SCENE_FLUID_DEBUG"); return e ? static_cast<float>(std::atoi(e)) : 0.0f; }(); cb.relief[3] = dbg; }   // test output of the resolve
            Tex base_tex, surf_tex;
            base_tex.valid = true; base_tex.srv = kSrvWaterBase; base_tex.mat_srv = kSrvWaterBlock;
            surf_tex.valid = true; surf_tex.srv = kSrvWaterSurf;
            DrawState state;
            state.fog = true;
            if (mirrored) {
                cb.flags |= F_WATER;
                set_graphics_root_descriptor_table(6, kSrvWaterMirror);
            }
            if (submit(state, cb, &base_tex, &surf_tex, false, fog_on)) {
                bound_vb = -1;
                set_primitive_topology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
                cmd->DrawInstanced(3, 1, 0, 0);
            }
            if (mirrored) set_graphics_root_descriptor_table(6, ripple_srv_active);
        }
        override_pso = saved_override;
        for (auto& x : b) std::swap(x.Transition.StateBefore, x.Transition.StateAfter);
        cmd->ResourceBarrier(3, b);
        cmd->OMSetRenderTargets(n_targets, targets, FALSE, &dsv);
        cmd->RSSetScissorRects(1, &saved_scissor);
        refraction_copy_at = ~0u;                              // glass after the water must copy the new picture
        if (pass_on) gpu_mark("water_resolve");
        return true;
    }
    bool ocean_bed_ready = false;                              // the depth copy of the frame's first ocean run (the bed under the lake planes) is valid
    std::vector<D3D12_RECT> ocean_bed_rects;                   // windows of water_depth that hold this frame's ocean bed (valid while ocean_bed_ready)
    std::vector<D3D12_RECT> bed_copy_pieces, bed_copy_scratch; // flush_water scratch: the part of a run's window still to copy
    // a minus b as up to four disjoint rectangles appended to out (top band, bottom band, then the left and right parts of the middle band)
    static void subtract_rect(const D3D12_RECT& a, const D3D12_RECT& b, std::vector<D3D12_RECT>& out) {
        const LONG il = std::max(a.left, b.left), it = std::max(a.top, b.top), ir = std::min(a.right, b.right), ib = std::min(a.bottom, b.bottom);
        if (il >= ir || it >= ib) { out.push_back(a); return; }
        if (a.top < it) out.push_back({a.left, a.top, a.right, it});
        if (ib < a.bottom) out.push_back({a.left, ib, a.right, a.bottom});
        if (a.left < il) out.push_back({a.left, it, il, ib});
        if (ir < a.right) out.push_back({ir, it, a.right, ib});
    }
    bool water_rt_ready = false;                               // the ray-traced water pass provided reflections this frame

    // Both cameras use the same UV animation, light maps, alpha masks and overrides.
    // Texture pointers can refer to the holding objects, so fill these in place.
    struct BatchTextures {
        Tex frame_hold, mask_hold, authored_hold;
        const Tex *t0 = nullptr, *t1 = nullptr, *mask_t1 = nullptr;
        uint32_t tid;
        bool authored_lightmap;
    };
    void batch_textures(const GuestRam& ram, const FrameState& st, const SceneObject& o, const Mesh* g,
                        const GpuMesh& gm, const Batch& b, bool death_flash, DrawCB& cb, BatchTextures& textures) {
        auto& [frame_hold, mask_hold, authored_hold, t0, t1, mask_t1, tid, authored_lightmap] = textures;
        // Reuse the three Tex holders across draws. texture_ref writes a holder
        // before returning it. Only these two optional bindings can go unset.
        t1 = mask_t1 = nullptr;
        // node texture override (+0x28 / +0x2C): replaces the texture whose index equals the
        // selector, or every texture when the selector is below -1
        tid = b.tex;
        if (o.tex_override && tid != kNoTexture && (o.tex_sel < -1 || (o.tex_sel >= 0 && (tid & 0xFFFF) == static_cast<uint16_t>(o.tex_sel))))
            tid = o.tex_override;
        t0 = tid != kNoTexture ? &texture_ref(ram, tid, frame_hold) : nullptr;
        bool preserve_outline = false;
        if (tid != b.tex) {
            const Tex& authored = texture_ref(ram, b.tex, authored_hold);
            if (death_flash && authored.valid && authored.cutout) {
                // The weapon/attachment silhouette lives in this texture's alpha.
                tid = b.tex;
                t0 = &authored;
                preserve_outline = true;
            } else if (!death_flash && authored.valid && authored.cutout && !(t0 && t0->valid && t0->cutout)) {
                // Hit flash (FlashApplyToNode, every texture of the body and its attachments): a solid flash
                // texture over a card whose shape is its alpha (spark/glow cards, cut-out attachments) drew
                // the whole quad as a pale square at every arrow hit. Such a card keeps its own texture; the
                // body still flashes, and the impact tint (rtpad) still reaches the card.
                tid = b.tex;
                t0 = &authored;
            }
        }
        authored_lightmap = b.lightmap >= 0 && static_cast<size_t>(b.lightmap) < g->lightmaps.size();
        if (opt.lightmaps && authored_lightmap) {
            if (b.lm_ptr) t1 = b.lm_ptr;
            else {
                const Tex& lm_tex = lightmap(ram, g->lightmaps[b.lightmap]);
                if (lm_tex.valid) b.lm_ptr = &lm_tex;
                t1 = &lm_tex;
            }
        }
        if (t0 && t0->valid) {
            const float big = static_cast<float>(std::max(t0->w, t0->h));
            cb.uvs[0] = big / (256.0f * t0->w); cb.uvs[1] = big / (256.0f * t0->h);
        }
        if (t1 && t1->valid) {
            const float big = static_cast<float>(std::max(t1->w, t1->h));
            cb.uvs[2] = big / (256.0f * t1->w); cb.uvs[3] = big / (256.0f * t1->h);
        }
        // Two-texture items (MBMeshTexChange2 0x800B9EE0 / ...Indexed 0x800BA04C, combine_words): TMU0 textureMode
        //   modes 9/10  0x85841009  colour TMU0, alpha = TMU0 alpha x TMU1 alpha (smoke, fire, cloud and rainbow cards)
        //   0/1/3/4     0x8C272009  colour = TMU0 + (TMU1 - TMU0) x detail (tDetail: max = parameter), alpha TMU0 (chrome)
        //   2/5         0xA426E009  colour = TMU1 + (TMU0 - TMU1) x TMU0 alpha, alpha 1
        //   6/7         0x80000009  TMU1 passed through (TMU1 0xA4241009: alpha 1)
        // TMU1 reads the raw coordinates, or (type E, tex2_env) the environment coordinates of the normal. Without this
        // the cards drew as hard-edged rectangles and chrome as its base texture. The second texture only reaches the
        // draw (submit); the light-map logic, lighting class and ray-tracing records keep seeing t1 as it was.
        if (b.tex2 != kNoTexture && !(t1 && t1->valid) && t0 && t0->valid) {
            const Tex& mask_texture = texture_ref(ram, b.tex2, mask_hold);
            if (mask_texture.valid) {
                mask_t1 = &mask_texture;
                const float big = static_cast<float>(std::max(mask_texture.w, mask_texture.h));
                cb.uvs[2] = big / (256.0f * mask_texture.w); cb.uvs[3] = big / (256.0f * mask_texture.h);
                const uint8_t m2 = b.tex2_mode;
                const uint32_t kind = (m2 == 9 || m2 == 10) ? 0u : (m2 == 2 || m2 == 5) ? 2u : (m2 == 6 || m2 == 7) ? 3u : 1u;
                cb.flags |= F_ALPHA_MASK1 | (kind << F_COMB_SHIFT) | (static_cast<uint32_t>(b.tex2_param >> 1) << F_COMB_PARAM_SHIFT) |
                            (b.tex2_env ? F_ENV1 : 0u);
            }
        }
        if (preserve_outline) cb.flags |= F_DEATH_CUTOUT;
        // Single-texture environment mapping (o.tex_sel == -3: CHROMESILVER / CHROMEGOLD invulnerability, silver/gold keys):
        // C path calls MBXformVertsLitEnv (core_draw_obj.c:119); mesh path remaps types 2/3 -> 0xF and 0xA -> 0xE (mb_draw_obj.c:201).
        const bool env_tex0 = o.tex_sel == -3 && o.tex_override && tid == o.tex_override && t0 && t0->valid &&
                              !(cb.flags & F_ALPHA_MASK1) &&
                              ((g->path == kPathC && (o.lod_flags & 2u) && !(o.lod_flags & 0x14u)) ||
                               (g->path == kPathMesh && (g->mesh_type == 2 || g->mesh_type == 3 || g->mesh_type == 0xA || g->mesh_type == 0xE || g->mesh_type == 0xF)));
        if (env_tex0) cb.flags |= F_ENV1;
        cb.shademode = (g->path == kPathMesh && o.tex_sel == -3 && (g->mesh_type == 2 || g->mesh_type == 3)) ? 0u : gm.shade;
        cb.uvx[0] = cb.uvx[1] = 1.0f;
        if (opt.uv_anim && (o.flags & 0x10000000)) {
            // node UV animation (MBDrawMeshObject 0x800B55C4): entry = scale u, offset u, scale v, offset v
            cb.uvx[0] = o.uv_anim[0]; cb.uvx[2] = o.uv_anim[1]; cb.uvx[1] = o.uv_anim[2]; cb.uvx[3] = o.uv_anim[3];
        } else if (opt.uv_anim && g->path == kPathMesh && t0 && t0->valid && t0->uv_slot >= 0) {
            // texture scroll (MBWriteTextureState 0x800B97A8): offsets in fractions of 256 Glide units,
            // reduced on the short side of non-square textures
            const float* e = st.tex_uv_anim[t0->uv_slot];
            float ou = e[1] * 256.0f, ov = e[3] * 256.0f;
            static const float red[8] = {1, 1, 0.5f, 0.5f, 0.25f, 0.25f, 0.125f, 0.125f};
            if (t0->aspect >= 2) { if (t0->aspect & 1) ov *= red[t0->aspect]; else ou *= red[t0->aspect]; }
            cb.uvx[0] = e[0]; cb.uvx[1] = e[2]; cb.uvx[2] = ou; cb.uvx[3] = ov;
        }
    }

    bool submit(const DrawState& st, DrawCB& cb, const Tex* t0, const Tex* t1, bool cull, bool fog_on) {
        if (draw_count >= kMaxDraws) { ++stats.draws_dropped; solid_draw = false; solid_variant = 0; return false; }
        if (st.zwrite) { exit_soft_depth_ro(); soft_depth_dirty = true; }          // the scene depth changed: the soft-shaft copy is stale
        cb.fbz = st.fbz; cb.atest = st.atest_ref; cb.blend_src = st.blend_src; cb.blend_dst = st.blend_dst;
        std::memcpy(cb.c0, st.c0, 16); std::memcpy(cb.c1, st.c1, 16);
        const bool a2c = !override_pso && opt.msaa > 1 && st.atest_ref >= 0x80 && st.blend_src == 4 && st.blend_dst == 0;
        if (t0 && t0->valid) { cb.flags |= F_TEX0 | (t0->clamp_s ? F_CLAMP_S0 : 0) | (t0->clamp_t ? F_CLAMP_T0 : 0); }
        if (t0 && t0->valid && t1 && t1->valid) { cb.flags |= F_TEX1 | (t1->clamp_s ? F_CLAMP_S1 : 0) | (t1->clamp_t ? F_CLAMP_T1 : 0); }
        if (st.fog) cb.flags |= F_FOG;
        if (fog_on) cb.flags |= F_FOG_ON;
        if (a2c) cb.flags |= F_A2C;
        // 2D layer: HD HUD pack art is a finished display image; the DAC table (an arcade CRT lift, ~x^(1/1.7))
        // would raise its shadows and flatten it. Arcade texels keep the table (scene_shaders.h spfx.w).
        if ((cb.flags & F_NOJIT) && t0 && t0->valid && t0->hd_art) cb.spfx[3] = 1.0f;
        std::memcpy(fx->cb_draw_p + static_cast<size_t>(draw_count) * kDrawStride, &cb, sizeof cb);
        fluid_draw = 0;
        if (water_on) { const uint32_t fkind = (cb.rtpad[2] >> 12) & 3u; fluid_draw = fkind != 0u ? fkind : (((cb.rtpad[2] >> 18) & 7u) != 0u ? 3u : 0u); }
        slime_draw = slime_level && (cb.rtpad[2] & kSlimeDrawBit) != 0u;     // living slime card (scene_slime.inl)
        if (slime_draw) fluid_draw = 0;
        if (slime_draw) solid_draw = false;      // the slime shader writes its own depth
        solid_variant = 0;
        if (solid_draw) {
            solid_variant = 1;
            if (rt_frame && !fluid_draw && !slime_draw && !cutout_overlay && !glow_overlay) {
                const bool is_char = (cb.rtpad[0] & kCharFlag) != 0u;
                const bool has_pom = relief_level > 0 && cb.relief[0] > 0.0f;
                const bool has_wx = weathering_level > 0 && (((cb.rtpad[2] >> 9) & 3u) != 0u);
                if (is_char) solid_variant = 1;
                else if (has_pom || has_wx) solid_variant = ps_rt_solid_pom ? 3 : 1;
                else solid_variant = ps_rt_solid_world ? 2 : 1;
            }
        }
        ID3D12PipelineState* const state = override_pso ? override_pso : pso(st, a2c, cull, (cb.flags & F_PARTICLE) != 0);
        fluid_draw = 0; slime_draw = false; solid_draw = false; solid_variant = 0;
        if (bound_pso != state) set_pipeline_state(state);
        cmd->SetGraphicsRootConstantBufferView(0, fx->cb_draw_base + static_cast<UINT64>(draw_count) * kDrawStride);
        const uint32_t srv0 = t0 && t0->valid ? t0->srv : kSrvWhite;
        const uint32_t srv1 = t1 && t1->valid ? t1->srv : (char_map_srv ? char_map_srv : kSrvWhite);   // character class map (scene_character.inl)
        if (bound_root_srv[2] != srv0) set_graphics_root_descriptor_table(2, srv0);
        if (bound_root_srv[3] != srv1) set_graphics_root_descriptor_table(3, srv1);
        const uint32_t srv_mat = (t0 && t0->valid && t0->mat_srv) ? t0->mat_srv : kSrvMatNone;
        if (bound_root_srv[5] != srv_mat) set_graphics_root_descriptor_table(5, srv_mat);
        ++draw_count;
        ++stats.draws;
        return true;
    }

    // Keyframe morph (SceneObject::morph_lodrec / morph_w): blends the object's uploaded vertices with those of the other
    // key into the dynamic buffer. Returns the vertex base to draw the object's own batches with: the dynamic copy, or
    // gm.vbase (as it is) when there is nothing to blend, the keys differ in topology or the dynamic buffer is full.
    int32_t morph_vertices(const GuestRam& ram, const SceneObject& o, const GpuMesh& gm) {
        const int32_t own = static_cast<int32_t>(gm.vbase);
        if (!o.morph_lodrec || o.morph_w <= 0.0f || opt.exact565 || !smooth_keys || gm.cpu.empty()) return own;
        const Mesh* other = geo.get(ram, o.obj_id >> 16, o.morph_lodrec);
        if (!other) return own;
        const GpuMesh& om = gpu_mesh(ram, *other);
        return blend_keys(gm,om,o.morph_w);
    }
    int32_t blend_keys(const GpuMesh& gm,const GpuMesh& om,float weight) {
        const int32_t own=static_cast<int32_t>(gm.vbase);
        if (om.topology != gm.topology || om.cpu.size() != gm.cpu.size()) { ++stats.morph_mismatch; return own; }
        uint32_t first = 0;
        Vertex* d = dyn(static_cast<uint32_t>(gm.cpu.size()), first);
        if (!d) return own;
        // All eleven floats of a vertex at once (texture coordinates are equal in both keys, so they stay as they are): a plain
        // loop the compiler turns into vector code. Round creatures have several times the vertices of the arcade's.
        static_assert(sizeof(Vertex) == 11 * sizeof(float));
        const float w = std::min(weight, 1.0f);
        const float* __restrict a = reinterpret_cast<const float*>(gm.cpu.data());
        const float* __restrict b = reinterpret_cast<const float*>(om.cpu.data());
        float* __restrict out = reinterpret_cast<float*>(d);
        for (size_t i = 0, n = gm.cpu.size() * 11; i < n; ++i) out[i] = a[i] + (b[i] - a[i]) * w;
        ++stats.morphs;
        return static_cast<int32_t>(first);
    }

    bool dyn_full_logged = false;      // the one-time log of a dropped dynamic layer (dyn)
    Vertex* dyn(uint32_t count, uint32_t& first) {
        if (vb_dyn_used + static_cast<uint64_t>(count) * sizeof(Vertex) > kDynVb) {
            if (++stats.dyn_dropped == 1 && !dyn_full_logged) {       // the layer is dropped silently otherwise
                dyn_full_logged = true;
                std::fprintf(stderr, "SCENE: dynamic vertex buffer full: a layer of %u vertices (%llu bytes) was dropped, %llu of %llu bytes in use\n",
                             count, static_cast<unsigned long long>(count) * sizeof(Vertex), static_cast<unsigned long long>(vb_dyn_used), static_cast<unsigned long long>(kDynVb));
            }
            return nullptr;
        }
        first = static_cast<uint32_t>(vb_dyn_used / sizeof(Vertex));
        Vertex* v = reinterpret_cast<Vertex*>(fx->vb_dyn_p + vb_dyn_used);
        vb_dyn_used += static_cast<uint64_t>(count) * sizeof(Vertex);
        return v;
    }

    static void screen_vertex(Vertex& v, float sx, float sy, float oow, float u, float vv, float psx, float psy, const float rgb[3], float a) {
        v.pos[0] = sx; v.pos[1] = sy; v.pos[2] = oow; v.uv[0] = u; v.uv[1] = vv; v.uv2[0] = psx; v.uv2[1] = psy;
        v.nrm[0] = rgb[0]; v.nrm[1] = rgb[1]; v.nrm[2] = rgb[2]; v.shade = a;
    }

    // Euler X, then Y, then Z, matching the gib spin convention. Built once per chunk.
    static void gore_rotation_matrix(const std::array<float, 3>& rotation, float m[9]) {
        const float sx = std::sin(rotation[0]), cx = std::cos(rotation[0]);
        const float sy = std::sin(rotation[1]), cy = std::cos(rotation[1]);
        const float sz = std::sin(rotation[2]), cz = std::cos(rotation[2]);
        // Column j is the rotated unit axis j.
        const float axes[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
        for (unsigned j = 0; j < 3; ++j) {
            const float x = axes[j][0], y = axes[j][1], z = axes[j][2];
            const float y1 = y * cx - z * sx, z1 = y * sx + z * cx;
            const float x1 = x * cy + z1 * sy, z2 = -x * sy + z1 * cy;
            m[0 * 3 + j] = x1 * cz - y1 * sz;
            m[1 * 3 + j] = x1 * sz + y1 * cz;
            m[2 * 3 + j] = z2;
        }
    }

    static std::array<float, 3> atmosphere_colour(const SceneFrame& f, bool themed) {
        if (!themed) return {0.66f, 0.75f, 0.82f};
        float fog[4], sky[4];
        argb_to_rgba(f.state.fog_colour, fog);
        argb_to_rgba(f.state.clear_colour, sky);
        // Derive mood from authored level lighting, with restrained variation for black clear/fog colours.
        const float phase = static_cast<float>(std::max(0, f.gore.realm)) * 2.3999632f;
        std::array<float, 3> colour{};
        for (unsigned k = 0; k < 3; ++k) {
            const float accent = 0.40f + 0.22f * std::cos(phase + k * 2.0943951f);
            colour[k] = std::clamp(accent + fog[k] * 0.53f + sky[k] * 0.18f, 0.12f, 1.0f);
        }
        return colour;
    }

#include "scene_hub_summon.inl"

#include "scene_gore_draw.inl"
#include "gore_fx_draw.inl"
#include "gore_gpu.inl"
#include "gore_wounds.inl"

    static float random_wobble(uint32_t& value) {
        value ^= value << 13; value ^= value >> 17; value ^= value << 5;
        return static_cast<float>(value) / 4294967295.0f;
    }

    // Bottom of the 3D window (game rows, bottom-up). Widescreen with the HUD in its 4:3 layout: the screen bottom,
    // so the side areas beside the HUD band show the scene (the 4:3 columns of the band are cleared again below).
    float win_y0(const ViewState& v) const { return (opt.fill_hud_band && wide_dx > 0.0f) ? 0.0f : std::max(0.0f, v.clip_ymin); }
    void clear_hud_band(const ViewState& v, const float clear[4], D3D12_CPU_DESCRIPTOR_HANDLE dsv) {
        if (!(opt.fill_hud_band && wide_dx > 0.0f) || v.clip_ymin <= 0.0f) return;
        const float kx = opt.width / game_w, ky = opt.height / 384.0f;
        D3D12_RECT r;
        r.left = static_cast<LONG>(std::floor(wide_dx * kx + 0.5f)); r.right = static_cast<LONG>(std::floor((wide_dx + 512.0f) * kx + 0.5f));
        r.top = static_cast<LONG>(std::floor((384.0f - std::min(384.0f, v.clip_ymin)) * ky + 0.5f)); r.bottom = static_cast<LONG>(opt.height);
        if (r.left >= r.right || r.top >= r.bottom) return;
        const float zero[4] = {0, 0, 0, 0};
        cmd->ClearRenderTargetView(rtv(0), clear, 1, &r);
        cmd->ClearRenderTargetView(rtv(1), zero, 1, &r);
        cmd->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 0.0f, 0, 1, &r);
    }
    void set_scissor(bool window, const ViewState& v) {
        D3D12_RECT r{0, 0, static_cast<LONG>(opt.width), static_cast<LONG>(opt.height)};
        if (window) {
            const float kx = opt.width / game_w, ky = opt.height / 384.0f;
            // the 3D window keeps its rows; horizontally it grows with the wider view
            const float x0 = std::max(0.0f, v.clip_xmin), x1 = std::min(512.0f, v.clip_xmax) + 2.0f * wide_dx;
            const float y0 = win_y0(v), y1 = std::min(384.0f, v.clip_ymax);
            r.left = static_cast<LONG>(std::floor(x0 * kx + 0.5f)); r.right = static_cast<LONG>(std::floor(x1 * kx + 0.5f));
            r.top = static_cast<LONG>(std::floor((384.0f - y1) * ky + 0.5f)); r.bottom = static_cast<LONG>(std::floor((384.0f - y0) * ky + 0.5f));
        }
        if (pane_on) {   // split screen: only the pane's window of this render is shown (scene_source.cpp split_pane_rendered)
            r.left = std::max<LONG>(r.left, static_cast<LONG>(std::floor(pane_win[0] * opt.width)));
            r.top = std::max<LONG>(r.top, static_cast<LONG>(std::floor(pane_win[1] * opt.height)));
            r.right = std::min<LONG>(r.right, static_cast<LONG>(std::ceil(pane_win[2] * opt.width)));
            r.bottom = std::min<LONG>(r.bottom, static_cast<LONG>(std::ceil(pane_win[3] * opt.height)));
            if (r.right < r.left) r.right = r.left;
            if (r.bottom < r.top) r.bottom = r.top;
        }
        scissor_cur = r;
        cmd->RSSetScissorRects(1, &r);
    }
    D3D12_RECT scissor_cur{0, 0, 0, 0};
    // split screen: a window (target pixels, x0 y0 x1 y1) cut down to the pane being drawn
    void pane_window(uint32_t w[4]) const {
        if (!pane_on) return;
        w[0] = std::max(w[0], static_cast<uint32_t>(std::floor(pane_win[0] * opt.width)));
        w[1] = std::max(w[1], static_cast<uint32_t>(std::floor(pane_win[1] * opt.height)));
        w[2] = std::min(w[2], static_cast<uint32_t>(std::ceil(pane_win[2] * opt.width)));
        w[3] = std::min(w[3], static_cast<uint32_t>(std::ceil(pane_win[3] * opt.height)));
        if (w[2] < w[0]) w[2] = w[0];
        if (w[3] < w[1]) w[3] = w[1];
    }
    bool pane_on = false;                  // set_pane_window
    float pane_win[4] = {0.0f, 0.0f, 1.0f, 1.0f};
    // screen bounds of a mesh under a model-view matrix (target pixels); false when a corner is behind the near plane (then the whole window counts)
    bool mesh_screen_rect(const GpuMesh& gm, const float mv[12], float xs, float ys, float cx, float cy, float near_z, int32_t out[4]) const {
        const float kx = opt.width / game_w, ky = opt.height / 384.0f;
        float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
        for (int c = 0; c < 8; ++c) {
            const float lx = (c & 1) ? gm.bmax[0] : gm.bmin[0], ly = (c & 2) ? gm.bmax[1] : gm.bmin[1], lz = (c & 4) ? gm.bmax[2] : gm.bmin[2];
            const float X = mv[0] * lx + mv[3] * ly + mv[6] * lz + mv[9], Y = mv[1] * lx + mv[4] * ly + mv[7] * lz + mv[10], Z = mv[2] * lx + mv[5] * ly + mv[8] * lz + mv[11];
            if (!(Z > near_z * 1.5f)) return false;
            const float px = (X / Z * xs + cx) * kx, py = (384.0f - (Y / Z * ys + cy)) * ky;
            x0 = std::min(x0, px); x1 = std::max(x1, px); y0 = std::min(y0, py); y1 = std::max(y1, py);
        }
        out[0] = static_cast<int32_t>(std::floor(x0)) - 6; out[1] = static_cast<int32_t>(std::floor(y0)) - 6;
        out[2] = static_cast<int32_t>(std::ceil(x1)) + 6; out[3] = static_cast<int32_t>(std::ceil(y1)) + 6;
        return true;
    }

    void render(const GuestRam& ram, const SceneFrame& f, const SceneFrame* prev, const std::vector<int>* prev_index,
                const OutputTargets& out, FrameInfo* info) {
        particle_textures.reset();
        const auto cpu0 = std::chrono::steady_clock::now();
        // record into the context that is not in flight; it was last used kFrameContexts renders ago, so its
        // fence has normally passed and nothing waits
        ctx_index = (ctx_index + 1) % kFrameContexts;
        fx = &ctx[ctx_index];
        if (fx->submitted && fence->GetCompletedValue() < fx->fence) { wait_value(fx->fence); ++waits_total; }
        prof_wait_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - cpu0).count();
        if (gdl::perf::on()) gdl::perf::hub().cpu("wait_gpu", prof_wait_ms);
        read_gpu_time(*fx);
        // the other contexts, oldest first (the newest last, so last_gpu_ms ends as the latest finished frame); read_gpu_time skips unfinished ones
        for (unsigned j = 1; j < kFrameContexts; ++j) read_gpu_time(ctx[(ctx_index + j) % kFrameContexts]);
        pass_profiler_begin();
        retire(fx->pending_uploads);
        if (static_compact_needed_ || vb_static_used >= kStaticVb * 3 / 4 || ib_static_used >= kStaticIb * 3 / 4)
            compact_static_geometry();
        round_begin_frame();
        if (round_on()) for (const SceneObject& o : f.objects) if (round_translucent(o)) round_see(o, geo.get(ram, o));
        sky_begin_frame(ram, f);
        character_begin_frame(ram);
        rt_frame = rt && (rt_level > 0 || rt_gi_level > 0 || rt_pt_level > 0);
        n_targets = rt_frame ? 5 : 2;
        rt_applied = false; rt_traced = false; rt_has_ssr_surface = false;
        rt_picture_begin();
        if (rt_frame) {
            ++rt_frame_no;
            world_emitted = world_built = 0;
            rt_keys.clear();
            rt->begin_frame(ctx_index, queue.get());
            rt->set_character_composite(character_level > 0);    // character shading: the composite with skin / armour weights (scene_character.inl)
            const bool ext = opt.rt_external_denoiser || gdl::rt::ray_reconstruction_requested();
            if (ext != rt_ext) rt->reset_history();       // the own denoiser restarts from this frame's samples
            rt_ext = ext;
            // Split screen: the panes are different cameras rendered one after another into the same history, so a
            // pane (and the first whole picture after panes) starts from its own samples instead of another view's.
            // Split screen: each pane traces only its own rectangle (pane_window) and the later panes of a picture keep
            // the history buffers of the first, so every pane carries its own history. So does the contact term; the volumes
            // keep one history for the whole target: it restarts whenever the pane changes (RtVolume::set_view).
            if (pane_slot > 1) rt->same_picture(pane_slot - 1);
            if (rtvol) rtvol->set_view(pane_slot);
        }
        check(fx->alloc->Reset(), "allocator Reset");
        check(cmd->Reset(fx->alloc.get(), nullptr), "list Reset");
        pass_list_begin();
        reset_graphics_bindings();
        draw_count = 0; vb_dyn_used = 0; bound_vb = -1; refraction_copy_at = ~0u; soft_depth_dirty = true;
        displaced_budget = opt.geometry_detail >= 3 ? 384 : 160;   // above what any level needs: running out would show as a jump
        pn_budget = opt.geometry_detail >= 3 ? 160 : 0;
        mask_draws.clear();
        frame_mesh_begin(f);
        const uint32_t textures_before = stats.textures, lm_before = stats.lightmaps, miss_before = stats.textures_missing, meshes_before = stats.meshes;
        stats = RenderStats{};
        blit_cover_ = 0;
        stats.textures = textures_before; stats.lightmaps = lm_before; stats.textures_missing = miss_before; stats.meshes = meshes_before;
        stats.gpu_ms = last_gpu_ms;
        stats.quality_scale = adaptive_scale_;
        stats.waits = waits_total;
        stats.material_pack_entries = static_cast<uint32_t>(pack.size());
        stats.material_textures = map_textures->load();
        stats.material_vram_bytes = map_resident->load();
        if (tex_cache.find(0xFFFFFFFEu) == tex_cache.end()) {
            const uint8_t white[4] = {255, 255, 255, 255};
            Tex t = upload(white, 1, 1, 0);
            // slot 0 must be the white texture: a second view of it there (copying from a shader-visible heap, which is
            // write-only for the CPU, is invalid: D3D12 debug layer error)
            if (t.valid && !textures.empty()) device->CreateShaderResourceView(textures.back().get(), nullptr, srv_cpu(kSrvWhite));
            tex_cache.emplace(0xFFFFFFFEu, t);
        }
        ensure_neutral_materials();
        const auto adopt_t0 = std::chrono::steady_clock::now();
        const size_t adopting = adopt_textures.size();
        prof_mesh_ms = prof_rt_ms = 0.0; prof_meshes = prof_rt_meshes = 0; prof_marks.clear(); prof_mark0 = adopt_t0;
        install_adopted();
        prof_install_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - adopt_t0).count(); prof_installed = adopting;
        if (adopting > 200 && prep_split_log)
            std::fprintf(stderr, "SCENE ADOPT: install_adopted %zu textures took %.2f ms\n", adopting, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - adopt_t0).count());
        auto impact_view = [&](const SceneFrame& frame) {
            ViewState view = frame.view;
            if (opt.exact565 || !opt.three_d || opt.gore_level < 4 || !spfx.level || !spfx.flash ||
                spfx.reduced_motion || frame.state.game_state != 0x400fu) return view;
            std::array<float, 2> kick{};
            for (const DeathContext& death : frame.gore.deaths) {
                const float lateral = view.view_matrix[0] * death.dir[0] + view.view_matrix[6] * death.dir[1];
                const auto k = death_kick(death, frame.state.game_time, lateral);
                if (std::fabs(k[1]) <= std::fabs(kick[1])) continue;
                float p[3];
                mat_xform(view.view_matrix, death.center, p);
                if (p[2] > view.near_z && std::fabs(p[0] * view.xscale) < 0.5f * game_w * p[2] &&
                    std::fabs(p[1] * view.yscale) < 192 * p[2]) kick = k;
            }
            view.xcenter += kick[0];
            view.ycenter += kick[1];
            return view;
        };
        const ViewState v = impact_view(f);
        const ViewState pv = prev ? impact_view(*prev) : v;
        const FrameState& st = f.state;
        fluid_frame_begin(ram, f, v, sky_realm_of(ram, f));
        mirror_draws.clear();
        mirror_drawn = 0;
        mirror_last_frame = mirror_ready;
        mirror_ready = false;
        mirror_submitted.clear();
        mirror_visible.clear();
        if (water_on && f.water_world)
            for (const auto& o : f.objects) mirror_visible.insert(o.node);
        const MirrorView mirror_view{ram, f, v};
        world_sound_scan(ram, f);                               // sound sources of the world (scene_world_sound.inl)
        slime_frame_begin(ram, f, v);                           // living slimes (scene_slime.inl)
        const bool fog_on = opt.fog && st.fog_on;

        // ---- frame constants
        FrameCB fc{};
        float fogc[4];
        argb_to_rgba(st.fog_colour, fogc);
        fc.fogc[0] = fogc[0]; fc.fogc[1] = fogc[1]; fc.fogc[2] = fogc[2]; fc.fogc[3] = opt.fog_signed ? 1.0f : 0.0f;
        fc.viewp[0] = v.xscale; fc.viewp[1] = v.yscale; fc.viewp[2] = v.xcenter + wide_dx; fc.viewp[3] = v.ycenter;
        fc.viewp_prev[0] = pv.xscale; fc.viewp_prev[1] = pv.yscale; fc.viewp_prev[2] = pv.xcenter + wide_dx; fc.viewp_prev[3] = pv.ycenter;
        fc.screen[0] = game_w; fc.screen[1] = 384.0f; fc.screen[2] = v.near_z > 0 ? v.near_z : 1.0f; fc.screen[3] = opt.snap ? 1.0f : 0.0f;
        fc.rt[0] = static_cast<float>(opt.width); fc.rt[1] = static_cast<float>(opt.height); fc.rt[2] = opt.exact565 ? 1.0f : 0.0f;
        fc.rt[3] = (opt.gamma && opt.layer_gamma) ? 1.0f : 0.0f;
        const unsigned effects = (!opt.exact565 && st.game_state == 0x400fu) ? opt.enhancements : 0;
        if ((effects & (kGroundMist | kRealmAtmosphere)) && f.gore.has_floor) {
            fc.atmosphere[0] = (effects & kGroundMist) ? 1.0f : 0.0f;
            if (living_fog_frame(f)) fc.atmosphere[0] = 0.0f;     // living fog replaces the analytic ground mist (scene_volume.inl)
            fc.atmosphere[1] = f.gore.floor_y;
            fc.atmosphere[2] = (effects & kRealmAtmosphere) ? 1.0f : 0.0f;
            const auto colour = atmosphere_colour(f, (effects & kRealmAtmosphere) != 0);
            std::copy(colour.begin(), colour.end(), fc.atmosphere_tint);
            float rows[3][4];
            rows_from(v.cam_matrix, rows);
            std::copy_n(rows[0], 4, fc.world_x);
            std::copy_n(rows[1], 4, fc.world_y);
            std::copy_n(rows[2], 4, fc.world_z);
        } else if ((weather_level || opt.environment_lighting || water_on || water_level || relight_.on() || opt.character_lighting || st.game_state==0x400fu) && !opt.exact565) {
            // The cool actor rim also needs world up when sky, water and environment lighting are disabled.
            float rows[3][4];
            rows_from(v.cam_matrix, rows);
            std::copy_n(rows[0], 4, fc.world_x);
            std::copy_n(rows[1], 4, fc.world_y);
            std::copy_n(rows[2], 4, fc.world_z);
        }
        if(!opt.exact565 && st.game_state==0x400fu && f.heroes_valid){
            for(unsigned p=0;p<4;++p){
                const auto& h=f.heroes[p];
                if(!h.present || h.state!=1 || h.transport_fade || !std::isfinite(h.feet[0]+h.feet[1]+h.feet[2]))continue;
                const float height=h.height>.5f && h.height<8.f?h.height:2.5f;
                const float chest[3]={h.feet[0],h.feet[1]+.5f*height,h.feet[2]};
                mat_xform(v.view_matrix,chest,fc.sight[p]);
                if(fc.sight[p][2]>height)fc.sight[p][3]=height;
            }
        }
        gore_stains.begin(f.gore.epoch, opt.gore_level != 0, f.state.game_time);
        const int wx_realm = sky_realm_of(ram, f);
        const int wx_level_idx = static_cast<int>(ram.u32(0x8021CBE8u) & 255u);
        const bool wx_play = relight::lit_as_play(st.game_state);
        cur_weather = wx_play ? weather::profile_for(wx_realm, wx_level_idx, weather_level) : weather::Profile{};
        if (cur_weather.kind != weather::kDry) {
            scene_wind_ensure_realm(wx_realm, st.game_time, f.camera.target[0], f.camera.target[2]);
            const auto& wind = scene_wind();
            weather::advance_front(cur_weather, wx_realm, wx_level_idx, st.game_time,
                                   scene_wind_gust_live().load(std::memory_order_relaxed));
            fc.storm_wind[0] = wind.dir[0] * wind.speed;
            fc.storm_wind[1] = wind.dir[1] * wind.speed;
            fc.storm_wind[2] = cur_weather.gust;
            fc.storm_wind[3] = static_cast<float>(weather_level);
            gather_shelter(ram, f, v.cam_matrix);
        } else {
            std::memset(fx->cb_frame_p + weather::Shelter::offset, 0, 16);
        }
        character_update_wear(ram, f);
        static const char* const wx_test = std::getenv("GDL_SCENE_WEATHER_LIGHTNING_TEST");
        static const bool wx_lt_test = wx_test && std::atoi(wx_test) > 0;
        cur_lightning = cur_weather.lightning > 0.0f && spfx.flash && !spfx.reduced_motion
            ? (wx_lt_test ? std::max(cur_weather.lightning, 0.85f) : weather::lightning_pulse(st.game_time, cur_weather.lightning))
            : 0.0f;
        weather::publish_live(cur_weather.kind, cur_weather.intensity, cur_lightning);
        death_fx.update(ram, f, f.state.game_time + fxr.test_dt * static_cast<float>(fxr.frame + 1u), !opt.exact565 && opt.three_d);
        teleport_fx.update(ram, f, f.state.game_time + fxr.test_dt * static_cast<float>(fxr.frame + 1u), !opt.exact565 && opt.three_d);
        trap_fx.update(ram, f, f.state.game_time + fxr.test_dt * static_cast<float>(fxr.frame + 1u), !opt.exact565 && opt.three_d);
        magic_fx.update(ram, f, f.state.game_time + fxr.test_dt * static_cast<float>(fxr.frame + 1u), !opt.exact565 && opt.three_d);
        turbo_fx.update(ram, f, f.state.game_time + fxr.test_dt * static_cast<float>(fxr.frame + 1u), !opt.exact565 && opt.three_d);
        bestiary_begin(ram,f);
        hero_begin(ram,f,prev);
        gore_gpu_begin(f);                                      // the effects ask whether the modelled gore draws
        fx_begin_frame(ram, f, v);
        gather_summon_targets(f, v, effects);
        ssp_scan(ram, f, v, fc);                                // living slime spawners (scene_slime_spawner.inl)
        const bool has_hits = (effects & kDamageReactions) && spfx.flash && !spfx.reduced_motion &&
            std::any_of(f.gore.hits.begin(), f.gore.hits.end(), [&](const SceneHit& hit) {
                return hit.node && st.game_time >= hit.born && st.game_time - hit.born < kHitFlashLife;
            });
        fc.finish[0] = opt.depth_of_field && f.state.game_state != 0x400fu ? 1.0f : 0.0f;
        fc.finish[1] = title_finish;      // [title camera] warm grade and soft background while the title is shown
        fc.finish[2] = 0.035f;            // reverse-Z focal plane (about 28.5x the near plane)
        fc.finish[3] = static_cast<float>(std::min(opt.particle_quality, 2u));
        fc.visual[0] = static_cast<float>(std::min(opt.material_model, 1u));
        fc.visual[1] = static_cast<float>(std::min(opt.pbr_texture_detail, 2u));
        fc.visual[2] = static_cast<float>(std::min(opt.transparent_surfaces, 1u));
        fc.visual[3] = static_cast<float>(std::min(opt.environment_lighting, 2u));
        fc.performance[0] = adaptive_scale_;
        fc.bloom[0] = bloom_on ? (opt.particle_quality > 1 ? 0.85f : 0.70f) : 0.0f;
        if (water_level) fluid_fill_frame(fc);
        if (slime_level) slime_fill_frame(fc);
        if (weathering_level && !opt.exact565) {      // surface weathering (scene_weathering.h): realm amounts; the layer needs world "up"
            weathering_state.begin_frame(ram.u32(0x8021CBE8u));
            weathering::fill_frame(fc.weather, weathering_level, weathering::realm_override(sky_realm_of(ram, f)), static_cast<int>(ram.u32(0x8021CBE8u) & 255u));
            float rows[3][4];
            rows_from(v.cam_matrix, rows);
            std::copy_n(rows[0], 4, fc.world_x); std::copy_n(rows[1], 4, fc.world_y); std::copy_n(rows[2], 4, fc.world_z);
        }
        fc.dyn_wx[0] = cur_weather.rain_ripples; fc.dyn_wx[1] = cur_weather.wall_rivulets;
        fc.dyn_wx[2] = cur_weather.wetness_boost; fc.dyn_wx[3] = cur_lightning;
        fc.dyn_wx2[0] = static_cast<float>(cur_weather.kind); fc.dyn_wx2[1] = cur_weather.snow_drift;
        fc.dyn_wx2[2] = cur_weather.sand_veil; fc.dyn_wx2[3] = cur_weather.intensity;
        fc.bloom[3] = rt_frame ? delit_lm_blend : 0.0f;   // de-lit albedo: light-mapped share of the ray-traced light (PSRT)
        {   // lighting mood (scene_relight.h): the realm's baked-light curve, actor guard and fog level; without ray tracing the
            // effect lights of the frame are added unshadowed in the pixel shader
            const bool play = relight::lit_as_play(st.game_state);   // [expofix] the level-start frame too (scene_relight.h)
            relight_values = relight_.values(sky_realm_of(ram, f), ram.u32(0x8021CBE8u), rt_frame);   // [lightfix] ray-traced frames: own pool share
            if (relight_.on()) relight_.exposure(exposure_mood, rt_frame, &relight_values);           // [lightfix] exposure limits per mood and frame kind ([art-light] and level)
            relight_.frame_objects(f.objects);
            relight_.fill_frame(fc.relight0, fc.relight1, fc.relight2, fc.fogc, relight_values, play, fc.relight_lc);   // [art-light2] + world hue / relief shares
            if (prop_light.on()) {       // the props take the light of their place: from the light maps read so far
                if (play && opt.three_d) light_sources.read_level(ram, f, v, geo, tsrc, opt.sync);
                prop_light.begin_frame(ram, f, light_sources, play && opt.three_d, relight_values, ram.u32(0x8021CBE8u), opt.sync && !light_sources.paced());
            }
            if (relight_.on() && play && relight_.forward_lights && !rt_frame) {
                gdl::rt::Params lights;
                lights.level = 2;      // budget 8 = relight::kForwardLights
                gather_dynamic_lights(ram, f, v, lights);
                gore_fx_lights(f, v, lights, relight::kForwardLights);   // destruction lights (gore_fx_lights.h)
                relight_.fill_lights(fc.relight_lp, fc.relight_lc, fc.relight2, lights, relight_values.level_emit);   // [art-light] level emitter factor
            }
        }
        float environment[4];
        argb_to_rgba(st.clear_colour, environment);
        fc.performance[1] = environment[0];
        fc.performance[2] = environment[1];
        fc.performance[3] = environment[2];
        if (sky_level) sky_environment(&fc.performance[1], sky_realm_of(ram, f));   // sky option: the measured sky lights the environment
        for (int k = 0; k < 3; ++k) fc.light[k] = st.light_vec[k];
        fc.light[3] = st.light_intensity;
        if (water_level) fluid_fill_sun(fc);
        for (int k = 0; k < 4; ++k) fc.shadeg[k] = st.shade[k];
        if (draw_mode > 0) remap_fog_table(st.fog_table, fc.fogt, draw_mode, sky_level > 0 && draw_mode >= kDrawMax);   // draw distance: fog pushed out (max + sky: the sky's aerial perspective is the haze)
        else for (int k = 0; k < 64; ++k) fc.fogt[k] = st.fog_table[k];
        for (int ch = 0; ch < 3; ++ch) {
            if (opt.gamma && dac_set) { for (int k = 0; k < 33; ++k) fc.gam[ch * 33 + k] = dac_knots[ch * 33 + k]; continue; }
            const float g = (opt.gamma && st.gamma[ch] > 0) ? st.gamma[ch] : 1.0f;
            if (!gam_cache_valid[ch] || gam_cache_g[ch] != g) {      // the curve only depends on g: not 33 pow() per channel per frame
                for (int k = 0; k < 33; ++k) {
                    const float x = std::min(k * 8, 255) / 255.0f;
                    gam_cache[ch * 33 + k] = std::min(255.0f, std::floor(std::pow(x, 1.0f / g) * 255.0f + 0.5f));
                }
                gam_cache[ch * 33 + 32] = 255.0f;
                gam_cache_g[ch] = g; gam_cache_valid[ch] = true;
            }
            for (int k = 0; k < 33; ++k) fc.gam[ch * 33 + k] = gam_cache[ch * 33 + k];
        }
        // Halton (2, 3) jitter, 16-frame cycle, in pixels within [-0.5, 0.5)
        float jx = 0.0f, jy = 0.0f;
        uint32_t jidx = 0;
        const uint32_t phases = opt.jitter_phases ? opt.jitter_phases
                                                  : std::max(1u, static_cast<uint32_t>(std::ceil(8.0f * opt.upscale_ratio * opt.upscale_ratio - 0.001f)));
        if (opt.jitter) {
            // split screen: every pane of a frame has the jitter of its first pane (one picture for the upscaler)
            if (pane_slot > 1 && jitter_index > 0) --jitter_index;
            jidx = (opt.jitter_start + jitter_index++) % phases + 1;
            auto halton = [](uint32_t i, uint32_t base) { float f = 1.0f, r = 0.0f; while (i) { f /= base; r += f * (i % base); i /= base; } return r; };
            jx = halton(jidx, 2) - 0.5f; jy = halton(jidx, 3) - 0.5f;
        }
        fc.jit[0] = 2.0f * jx / opt.width; fc.jit[1] = -2.0f * jy / opt.height;
        fc.jit[2] = st.game_time;
        if (water_on) {
            gdl::rt::WaterParams& wp = water_frame;
            wp.viewp[0] = v.xscale; wp.viewp[1] = v.yscale; wp.viewp[2] = v.xcenter + wide_dx; wp.viewp[3] = v.ycenter;
            wp.screen[0] = game_w; wp.screen[1] = 384.0f; wp.screen[2] = fc.screen[2]; wp.screen[3] = static_cast<float>(water_level);
            wp.rtsize[0] = static_cast<float>(opt.width); wp.rtsize[1] = static_cast<float>(opt.height);
            wp.rtsize[2] = 1.0f / opt.width; wp.rtsize[3] = 1.0f / opt.height;
            wp.jitter[0] = jx; wp.jitter[1] = jy;
            const float kx = opt.width / game_w, ky = opt.height / 384.0f;
            const float wx0 = std::max(0.0f, v.clip_xmin), wx1 = std::min(512.0f, v.clip_xmax) + 2.0f * wide_dx;
            const float wy0 = win_y0(v), wy1 = std::min(384.0f, v.clip_ymax);
            wp.window[0] = std::floor(wx0 * kx + 0.5f); wp.window[2] = std::min(static_cast<float>(opt.width), std::floor(wx1 * kx + 0.5f));
            wp.window[1] = std::floor((384.0f - wy1) * ky + 0.5f); wp.window[3] = std::min(static_cast<float>(opt.height), std::floor((384.0f - wy0) * ky + 0.5f));
            for (int k = 0; k < 3; ++k) wp.light[k] = st.light_vec[k];
            wp.light[3] = st.light_intensity;
            for (int k = 0; k < 4; ++k) wp.shadeg[k] = st.shade[k];
        }
        fc.smokep[0] = game_w / opt.width; fc.smokep[1] = 384.0f / opt.height; fc.smokep[2] = static_cast<float>(opt.smoke_upsample); fc.smokep[3] = (!opt.exact565 && opt.blend_bias) ? 1.0f : 0.0f;
        fc.lo[0] = static_cast<float>(lo_w); fc.lo[1] = static_cast<float>(lo_h); fc.lo[2] = 1.0f / lo_w; fc.lo[3] = 1.0f / lo_h;
        if (info) {
            std::fill_n(info->logo_rect, 4, 0.0f);
            info->jitter_x = jx; info->jitter_y = jy; info->jitter_index = jidx; info->near_z = fc.screen[2]; info->game_width = game_w;
            for (int k = 0; k < 3; ++k) info->gamma[k] = st.gamma[k] > 0 ? st.gamma[k] : 1.0f;
            info->jitter_phases = opt.jitter ? phases : 0;
            const float kx = opt.width / game_w, ky = opt.height / 384.0f;
            const float wx0 = std::max(0.0f, v.clip_xmin), wx1 = std::min(512.0f, v.clip_xmax) + 2.0f * wide_dx;
            const float wy0 = win_y0(v), wy1 = std::min(384.0f, v.clip_ymax);
            // a guest clip window outside the screen (or not finite) must not reach the float -> unsigned cast (undefined)
            const auto win_px = [](float a, uint32_t limit) { return a >= 0.0f ? static_cast<uint32_t>(std::min(a, static_cast<float>(limit))) : 0u; };
            info->window[0] = win_px(std::floor(wx0 * kx + 0.5f), opt.width); info->window[2] = win_px(std::floor(wx1 * kx + 0.5f), opt.width);
            info->window[1] = win_px(std::floor((384.0f - wy1) * ky + 0.5f), opt.height); info->window[3] = win_px(std::floor((384.0f - wy0) * ky + 0.5f), opt.height);
            auto fill = [&](const ViewState& q, float view[12], float proj[16], float pos[3]) {
                float rows[3][4];
                rows_from(q.view_matrix, rows);
                std::memcpy(view, rows, sizeof rows);
                const float xc = q.xcenter + wide_dx, nz = q.near_z > 0 ? q.near_z : 1.0f;
                const float p[16] = {2.0f * q.xscale / game_w, 0, 2.0f * xc / game_w - 1.0f, 0,
                                     0, 2.0f * q.yscale / 384.0f, 2.0f * q.ycenter / 384.0f - 1.0f, 0,
                                     0, 0, 0, nz,
                                     0, 0, 1, 0};
                std::memcpy(proj, p, sizeof p);
                for (int k = 0; k < 3; ++k) pos[k] = q.cam_matrix[9 + k];
            };
            fill(v, info->view, info->projection, info->camera_position);
            fill(pv, info->prev_view, info->prev_projection, info->prev_camera_position);
            info->tan_half_fov_x = v.xscale > 0 ? 0.5f * game_w / v.xscale : 0.0f;
            info->tan_half_fov_y = v.yscale > 0 ? 0.5f * 384.0f / v.yscale : 0.0f;
        }

        // ---- pass setup
        prof_mark("frame_begin"); pass_cpu("frame_begin");
        ID3D12DescriptorHeap* heaps[] = {srv_heap.get()};
        cmd->SetDescriptorHeaps(1, heaps);
        ripple_srv_active = kSrvWhite;
        if (ripples && wx_play) {
            RippleFrame rf{};
            const uint32_t lvl_id = ram.u32(0x8021CBE8u);
            const float dt = std::clamp(st.game_time-ripple_last_time,0.0f,0.05f);
            rf.reset = (lvl_id != ripple_last_level) || (ripple_last_time >= 0.0f && (st.game_time < ripple_last_time - 0.5f || st.game_time - ripple_last_time > 1.5f));
            ripple_last_level = lvl_id; ripple_last_time = st.game_time;
            // Rain rings are evaluated at the exposed surface. The 2D wake
            // grid cannot distinguish an open deck from the floor beneath it.
            rf.dt = dt; rf.time = st.game_time;
            // Focus on live players' centroid (or camera target)
            float fx_sum = 0.0f, fz_sum = 0.0f; unsigned fn = 0;
            auto add_stamp = [&](float x, float z, float rad, float wave, float trail, float wake) {
                if (rf.stamp_count >= 32u) return;
                rf.stamps[rf.stamp_count++] = RippleStamp{x, z, rad, wave, trail, wake, 0.0f, 0.0f};
            };
            auto add_footstep = [&](float x, float z, float rad, float wave, float trail, float wake) {
                if (rf.stamp_count >= 32u) return;
                add_stamp(x, z, rad, wave, trail, wake);
                rf.stamps[rf.stamp_count - 1u].once = true;      // one impulse, whatever the display rate
            };
            for (unsigned p = 0; p < 4; ++p) {
                const auto& h=f.heroes[p];
                const float px=h.feet[0],pz=h.feet[2];
                if(!f.heroes_valid || !h.present || h.state!=1 || h.transport_fade || !std::isfinite(px+pz)){
                    foot_trail[p].valid=false;continue;
                }
                fx_sum += px; fz_sum += pz; ++fn;
                foot_trail[p].advance(px,pz,rf.reset,add_footstep);
            }
            if (fn > 0) { rf.focus_x = fx_sum / fn; rf.focus_z = fz_sum / fn; }
            else { rf.focus_x = f.camera.target[0]; rf.focus_z = f.camera.target[2]; }
            // Stamp active creatures & bosses too
            if (ram.ok(0x8021CD28u)) {
                const uint32_t cnt = std::min<uint32_t>(ram.u32(0x8021CD28u), 48u);
                for (unsigned i = 0; i < cnt && rf.stamp_count < 28u; ++i) {
                    const uint32_t cr = 0x80220BB0u + i * 0x368u;
                    if (!ram.ok(cr, 0xA0u) || !ram.u32(cr + 0x9Cu)) continue;
                    const float cx = ram.f32(cr + 0x34u), cz = ram.f32(cr + 0x3Cu);
                    if (!std::isfinite(cx) || !std::isfinite(cz)) continue;
                    const float dx = cx - rf.focus_x, dz = cz - rf.focus_z;
                    if (dx * dx + dz * dz > 22.0f * 22.0f) continue;
                    add_stamp(cx, cz, 1.15f, 0.65f, 0.80f, 0.55f);
                }
            }
            // Stamp landing bursts / blasts / gore impacts
            for (const GoreBurst& b : f.gore.bursts) {
                if (st.game_time - b.born >= 0.0f && st.game_time - b.born < 0.25f)
                    add_stamp(b.origin[0], b.origin[2], 2.2f, 1.1f, 0.9f, 0.95f);
            }
            if(rf.reset || dt>0.f)ripples->execute(cmd.get(), ctx_index, rf);
            ripples->fill_frame(fc.ripple_grid, true);
            ripple_srv_active = ripples->current_srv();
        }
        std::memcpy(fx->cb_frame_p, &fc, sizeof fc);
        set_graphics_root_signature(root.get());
        cmd->SetGraphicsRootConstantBufferView(1, fx->cb_frame->GetGPUVirtualAddress());
        set_graphics_root_descriptor_table(4, kSrvDst);
        cmd->EndQuery(query_heap.get(), D3D12_QUERY_TYPE_TIMESTAMP, 0);
        const D3D12_CPU_DESCRIPTOR_HANDLE targets[5] = {rtv(0), rtv(1), rtv(6), rtv(7), rtv(8)};
        const D3D12_CPU_DESCRIPTOR_HANDLE dsv = dsv_heap->GetCPUDescriptorHandleForHeapStart();
        cmd->OMSetRenderTargets(n_targets, targets, FALSE, &dsv);
        float clear[4];
        argb_to_rgba(st.clear_colour, clear);
        if (opt.exact565) {
            const int r5 = static_cast<int>(clear[0] * 31 + 0.5f), g6 = static_cast<int>(clear[1] * 63 + 0.5f), b5 = static_cast<int>(clear[2] * 31 + 0.5f);
            clear[0] = ((r5 << 3) | (r5 >> 2)) / 255.0f; clear[1] = ((g6 << 2) | (g6 >> 4)) / 255.0f; clear[2] = ((b5 << 3) | (b5 >> 2)) / 255.0f;
        }
        clear[3] = 1.0f;
        const float zero[4] = {0, 0, 0, 0};
        cmd->ClearRenderTargetView(rtv(0), clear, 0, nullptr);
        cmd->ClearRenderTargetView(rtv(1), zero, 0, nullptr);
        if (rt_frame) {
            cmd->ClearRenderTargetView(rtv(6), zero, 0, nullptr);
            cmd->ClearRenderTargetView(rtv(7), zero, 0, nullptr);
            cmd->ClearRenderTargetView(rtv(8), zero, 0, nullptr);
        }
        cmd->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 0.0f, 0, 0, nullptr);
        D3D12_VIEWPORT vp{0, 0, static_cast<float>(opt.width), static_cast<float>(opt.height), 0, 1};
        cmd->RSSetViewports(1, &vp);
        soft_depth_ro = false;
        set_primitive_topology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        D3D12_INDEX_BUFFER_VIEW ibv{ib_static->GetGPUVirtualAddress(), static_cast<UINT>(kStaticIb), DXGI_FORMAT_R32_UINT};
        cmd->IASetIndexBuffer(&ibv);
        bind_still_vertices();
        if (sky) {
            // split screen: the cloud history covers the whole target, so a pane does not reuse another camera's
            if ((pane_slot != 0 || sky_pane_slot != 0) && pane_slot != sky_pane_slot) sky->reset_pane_history();
            sky_pane_slot = pane_slot;
            sky_prepare(ram, f, prev, v, jx, jy); sky_background(v, vp, targets, dsv);
        }   // sky option: where the level draws nothing
        gpu_mark("setup_sky");
        const float white[3] = {1, 1, 1};
        const float xs = v.xscale, ys = v.yscale, cx = v.xcenter + wide_dx, cy = v.ycenter;
        const float pxs = pv.xscale, pys = pv.yscale, pcx = pv.xcenter + wide_dx, pcy = pv.ycenter;

        if (opt.three_d) {
            set_scissor(true, v);
            // ---- objects in the draw order of the game
            if (rt_frame) {
                rt_radii.clear();
                for (const SceneObject& o : f.objects) if (o.radius > 0.0f && o.radius < 1e5f) rt_radii.push_back(o.radius);
            }
            // Ray-traced lighting: it is applied before the first translucent object, so that glass, water and effects are
            // blended over the lit picture. Alpha-sorted objects that are not translucent as a whole (cut-out textures:
            // barrels, props; node transparency 0, no additive / multiply flag, not below an alpha node) are drawn before
            // it, in their sorted order, so that they cast and receive light like the rest.
            pfx_scan(ram, f);                                   // effect pickups: items and their arcade effect draws
            if (spfx.on) {                                      // (fxperf) adaptive_quality pressure for special_fx (§7.6)
                const float lowest = opt.adaptive_quality == 1 ? 0.35f : 0.5f;
                spfx.core->set_adaptive(opt.adaptive_quality ? std::clamp((1.0f - adaptive_scale_) / (1.0f - lowest), 0.0f, 1.0f) : 0.0f);
            }
            spfx_scan(ram, f, v, jx, jy);                       // special_fx: emitters of this frame (spfx_core.inl)
            if (!opt.exact565 && broken_wood_barrels_serial != f.serial) {
                broken_wood_barrels_serial = f.serial;
                scan_broken_wood_barrels(ram, st.game_time);
            }
            if (props_on) {
                props.scan_items(ram, st.game_time);
                props_time = st.game_time;
                for (const SceneObject& o : f.objects)              // icon meshes: bounds and carrier per item (scene_props.h)
                    if (props.has_item(o)) if (const Mesh* g = object_mesh(ram, o)) props.gather(o, *g);
                if (water_on && f.water_world) for (const auto& o : *f.water_world)
                    if (!mirror_visible.count(o.node) && props.has_item(o)) if (const Mesh* g = geo.get(ram, o)) props.gather(o, *g);
                if (PropLibrary::log_level() >= 2) for (const SceneObject& o : f.objects) if (const Mesh* g = object_mesh(ram, o)) props.note(o, *g);
                props.finish();
            }
            const std::vector<uint16_t>* order = &f.draw_order;
            size_t rt_split = f.draw_order.size();
            if (rt_frame) {
                rt_order.clear(); rt_rest.clear();
                // Two-texture alpha-mask cards (combine modes 9/10: the Spire's BLACKSMOKENEW / GREENSMOKE columns, fire and cloud
                // cards) carry node transparency 0 and no blend flag, yet are blended effect art: drawn before the composite they
                // owned the G-buffer and were relit (and given material relief) as a solid brown surface. They go after it.
                auto mask_card = [&](const SceneObject& o) {
                    const Mesh* g = object_mesh(ram, o);
                    if (!g) return false;
                    if (g->tris.empty()) return false;
                    const uint64_t sig = (static_cast<uint64_t>(g->tris.size()) << 32) ^ (static_cast<uint64_t>(g->tris.front().tex) * 0x9E3779B1u) ^ g->tris.back().tex;
                    const auto hit = mask_card_cache.find(g);
                    if (hit != mask_card_cache.end() && hit->second.first == sig) return hit->second.second;
                    bool found = false;
                    for (const MeshTri& t : g->tris) if (t.tex2 != kNoTexture && (t.tex2_mode == 9 || t.tex2_mode == 10)) { found = true; break; }
                    if (mask_card_cache.size() > 8192) mask_card_cache.clear();
                    mask_card_cache[g] = {sig, found};
                    return found;
                };
                // Luminous glow cards (lamp / lantern / beacon art, F_GLOW_CARD) are light, not surface: they go after the composite
                // too, drawn without depth write, so the composite cannot paint over them and they cannot z-fail the water.
                // An object moves behind the composite only when its luminous cards dominate (at least half of its textured triangles):
                // a lantern whose solid frame and body dominate keeps its ray-traced lighting, and its glow card is then drawn before the
                // composite as an alpha-tested G-buffer overlay (F_GLOW_CARD, PSRT). The classification is cached per mesh.
                auto glow_obj = [&](const SceneObject& o) {
                    const Mesh* g = object_mesh(ram, o);
                    if (!g || g->tris.empty()) return false;
                    const uint64_t sig = (static_cast<uint64_t>(g->tris.size()) << 32) ^ (static_cast<uint64_t>(g->tris.front().tex) * 0x9E3779B1u) ^ g->tris.back().tex;
                    const auto hit = glow_obj_cache.find(g);
                    if (hit != glow_obj_cache.end() && hit->second.first == sig) return hit->second.second;
                    size_t lum = 0, textured = 0;
                    for (const MeshTri& t : g->tris) {
                        if (t.tex == kNoTexture) continue;
                        ++textured;
                        const auto fin = finish_for(ram, t.tex);
                        if (fin.second && fin.first != TextureFinish::Vapour && fx_kind_of(ram, t.tex) == 0) ++lum;
                    }
                    const bool r = lum > 0 && lum * 2 >= textured;
                    if (glow_obj_cache.size() > 8192) glow_obj_cache.clear();
                    glow_obj_cache[g] = {sig, r};
                    return r;
                };
                // [rtcross] Depth-writing soft translucent alpha models (the battlefield's BATTLEHAZE cloud card: most texels of partial
                // alpha) are haze over the scene, not surfaces. Kept before the composite they were drawn before the sky's aerial pass
                // (the arcade order and the frame without ray tracing draw them after it), and the pass took the haze card's depth for
                // the far surface: dark '+' crosses and a black block in the smoky sky. Such an object goes after the composite when its
                // soft art covers at least half of its textured triangles. Cut-out cards and blended art without depth write (it never
                // reaches the depth the aerial pass reads) keep their place.
                auto soft_obj = [&](const SceneObject& o) {
                    if ((o.flags & 0x80u) || ((o.flags & 0x10000u) && (o.lod_flags & 1u))) return false;   // no depth write (object_state)
                    const Mesh* g = object_mesh(ram, o);
                    if (!g || g->tris.empty()) return false;
                    const uint64_t sig = (static_cast<uint64_t>(g->tris.size()) << 32) ^ (static_cast<uint64_t>(g->tris.front().tex) * 0x9E3779B1u) ^ g->tris.back().tex;
                    const auto hit = soft_obj_cache.find(g);
                    if (hit != soft_obj_cache.end() && hit->second.first == sig) return hit->second.second;
                    size_t soft = 0, textured = 0;
                    bool known = true;
                    for (const MeshTri& t : g->tris) {
                        if (t.tex == kNoTexture) continue;
                        ++textured;
                        Tex tx_hold;
                        const Tex& tx = texture_ref(ram, t.tex, tx_hold);
                        known = known && tx.valid;
                        if (tx.valid && tx.partial_share > 0.5f) ++soft;
                    }
                    const bool r = soft > 0 && soft * 2 >= textured;
                    if (!known) return r;                 // a texture still loading: decided again next frame
                    if (soft_obj_cache.size() > 8192) soft_obj_cache.clear();
                    soft_obj_cache[g] = {sig, r};
                    return r;
                };
                // Place light (scene_prop_light.h): the game sorts everything below an "alpha" node behind the opaque scene, solid things
                // with it (mount-b3: a barrel and four pieces of junk). After the composite they got no traced light, no shadow and no
                // haze: unlit cut-outs in front of a lit room. What writes depth and is not translucent art is a surface.
                auto solid_obj = [&](const SceneObject& o) {
                    if (!relight_.props || (o.flags & 0x80u) || ((o.flags & 0x10000u) && (o.lod_flags & 1u))) return false;
                    const Mesh* g = object_mesh(ram, o);
                    if (!g || g->tris.empty()) return false;
                    const uint64_t sig = (static_cast<uint64_t>(g->tris.size()) << 32) ^ (static_cast<uint64_t>(g->tris.front().tex) * 0x9E3779B1u) ^ g->tris.back().tex;
                    const auto hit = solid_obj_cache.find(g);
                    if (hit != solid_obj_cache.end() && hit->second.first == sig) return hit->second.second;
                    bool solid = false;
                    for (const MeshTri& t : g->tris) {
                        if (t.tex == kNoTexture) continue;
                        Tex tx_hold;
                        const Tex& tx = texture_ref(ram, t.tex, tx_hold);
                        if (!tx.valid) return false;      // a texture still loading: decided again next frame
                        solid = tx.partial_share < 0.35f;       // (the edge of a cut-out is)
                        if (!solid) break;
                    }
                    if (solid_obj_cache.size() > 8192) solid_obj_cache.clear();
                    solid_obj_cache[g] = {sig, solid};
                    return solid;
                };
                for (uint16_t oi : f.draw_order) {
                    const SceneObject& o = f.objects[oi];
                    if (!o.deferred || (o.transparency == 0 && !(o.flags & 0x40800000u) && (!o.in_alpha_subtree || (solid_obj(o) && !prop_light.warns(ram, o))) && !mask_card(o) && !glow_obj(o) && !soft_obj(o)) ||
                        (props_on && props.carries(o.node))) rt_order.push_back(oi);   // the draw a 3D pickup model replaces: opaque (scene_props.h)
                    else rt_rest.push_back(oi);
                    if (props_on && props.keeps(o.node)) rt_rest.push_back(oi);   // kPropKeep: the replaced draw itself, at its own place
                }
                rt_split = rt_order.size();
                {
                    // Front-to-back sort pure solid opaque draws by near view-Z to slash 5-MRT PSRT + POM overdraw,
                    // keeping depth-biased decals, alpha-test cutouts, non-zwrite, blended, and alpha-subtree draws
                    // after them in their original painter's order.
                    auto is_solid_sort = [&](uint16_t oi) {
                        const SceneObject& o = f.objects[oi];
                        return o.bias == 0 && o.transparency == 0 && !o.deferred && !o.in_alpha_subtree &&
                               !(o.flags & 0x608000C0u) && !((o.flags & 0x10000u) && (o.lod_flags & 1u));
                    };
                    auto near_key = [&](uint16_t oi) {
                        const SceneObject& o = f.objects[oi];
                        // Huge sky/backdrop domes surrounding the camera draw behind foreground rooms, not before them.
                        const float k = (o.radius > 200.0f && o.model_view[11] < o.radius && (o.mesh_type == 9 || o.mesh_type == 12))
                                            ? (o.model_view[11] + o.radius)
                                            : (o.model_view[11] - o.radius);
                        return std::isfinite(k) ? k : 1.0e30f;
                    };
                    const auto solid_end = std::stable_partition(rt_order.begin(), rt_order.end(), is_solid_sort);
                    std::stable_sort(rt_order.begin(), solid_end, [&](uint16_t a, uint16_t b) { return near_key(a) < near_key(b); });
                }
                if (world_mode > 0 && f.rt_world) {
                    { gdl::rt::RtLighting::HostTimer ht(rt.get(), "host_world"); rt_world_prepass(f, v); }
                    for (size_t e = 0; e < rt_extra_objs.size() && f.objects.size() + e < 0xFFFFu; ++e)
                        rt_order.push_back(static_cast<uint16_t>(f.objects.size() + e));
                    rt_split = rt_order.size();
                }
                rt_order.insert(rt_order.end(), rt_rest.begin(), rt_rest.end());
                order = &rt_order;
            }
            // Without ray tracing the same holds for the pickup models alone: a model is solid, so it is drawn before the
            // alpha-sorted draws (its item's flame / glow cards among them, which then blend over it as they did over the
            // flat bottle). Nothing else changes place; a kept draw (kPropKeep) stays where it was.
            size_t prop_split = f.draw_order.size();
            bool prop_reordered = false;      // not "prop_split == draw_order.size()": that also holds when every deferred object is a carrier
            if (!rt_frame && props_on && props.any_carrier()) {
                prop_reordered = true;
                rt_order.clear(); rt_rest.clear();
                for (uint16_t oi : f.draw_order) {
                    const SceneObject& o = f.objects[oi];
                    const bool carrier = props.carries(o.node);
                    if (!o.deferred || carrier) rt_order.push_back(oi);
                    if (o.deferred && (!carrier || props.keeps(o.node))) rt_rest.push_back(oi);
                }
                prop_split = rt_order.size();
                rt_order.insert(rt_order.end(), rt_rest.begin(), rt_rest.end());
                order = &rt_order;
            }
            // Arcade world effects can opt out of depth testing (node flag 0x40).
            // In the first-person lens they must respect the foreground depth
            // of both hands and their equipment. Leave UI blits alone.
            const bool hands_in_view = !opt.exact565 && unsigned(f.first_person_slot) < heroes.size() &&
                                       hero_view(heroes[f.first_person_slot]);
            // Type 8 uses the alpha queue with squared view distance (MBNodeBillboard).
            std::vector<std::pair<float, const SpriteNode*>>& sprites = sprite_order;
            sprites.clear();
            for (const SpriteNode& sprite : f.sprites) {
                const float* pos = sprite.view_pos;
                const float key = pos[0]*pos[0] + pos[1]*pos[1] + pos[2]*pos[2];
                if (pos[2] >= 1.0f && std::isfinite(key)) sprites.emplace_back(key, &sprite);
            }
            std::stable_sort(sprites.begin(), sprites.end(),
                             [](const auto& a, const auto& b) { return a.first > b.first; });
            auto next_sprite = sprites.begin();
            auto draw_sprites = [&](float minimum_key) {
                if (!water_pending.empty() && next_sprite != sprites.end() && next_sprite->first >= minimum_key) flush_water(mirror_view, targets, dsv, fog_on);
                while (next_sprite != sprites.end() && next_sprite->first >= minimum_key) {
                    const SpriteNode& sprite = *next_sprite++->second;
                    const BlitRecord& b = sprite.blit;
                    const float* pos = sprite.view_pos;
                    const float inv_z = 1.0f / pos[2];
                    const float left = std::trunc(v.xcenter + (pos[0] - sprite.size[0]*sprite.anchor[0])*xs*inv_z);
                    const float right = std::trunc(v.xcenter + (pos[0] + sprite.size[0]*(1-sprite.anchor[0]))*xs*inv_z);
                    const float top = std::trunc(cy + (pos[1] + sprite.size[1]*sprite.anchor[1])*ys*inv_z);
                    const float bottom = std::trunc(cy + (pos[1] - sprite.size[1]*(1-sprite.anchor[1]))*ys*inv_z);
                    const float w = right-left, h = top-bottom;
                    if (!(w > 0 && w <= 1024 && h > 0 && h <= 1024) || !b.address ||
                        right + wide_dx <= 0 || left + wide_dx >= game_w ||
                        top >= 384 || top + h < 0) continue;
                    Tex sprite_hold;
                    const Tex& tex = texture_ref(ram, b.tex, sprite_hold);
                    if (audit_on()) audit("S %08X %s %s x %.4f y %.4f w %.1f h %.1f\n", sprite.node, audit_tex_name(ram, b.tex), tex.valid ? "drawn" : "no_texture", (left + right) * 0.5f / game_w, (top + bottom) * 0.5f / 384.0f, w, h);
                    if (!tex.valid) continue;
                    const float xl = left + wide_dx, xr = right + wide_dx;
                    const float yt = 383.0f - std::abs(top), yb = yt - h;
                    const float sl = (b.flags & 2) ? b.s1 : b.s0, sr = (b.flags & 2) ? b.s0 : b.s1;
                    const float tt = (b.flags & 8) ? b.t1 : b.t0, tb = (b.flags & 8) ? b.t0 : b.t1;
                    uint32_t first = 0;
                    Vertex* vertices = dyn(6, first);
                    if (!vertices) return;
                    const float oow = inv_z * v.wscale;
                    // previous quad: the same world point and size under the previous camera (billboards carry no
                    // object history), snapped to the arcade grid like the current one. Without it a billboard wrote a
                    // zero vector while the camera moved, and a temporal upscaler or frame generator ghosted it.
                    float pxl = xl, pxr = xr, pyt = yt, pyb = yb;
                    {
                        float pp[3];
                        mat_xform(pv.view_matrix, sprite.world_pos, pp);
                        if (pp[2] >= 1.0f) {
                            const float pinv = 1.0f / pp[2];
                            const float pleft = std::trunc(pv.xcenter + (pp[0] - sprite.size[0]*sprite.anchor[0])*pv.xscale*pinv);
                            const float pright = std::trunc(pv.xcenter + (pp[0] + sprite.size[0]*(1-sprite.anchor[0]))*pv.xscale*pinv);
                            const float ptop = std::trunc(pv.ycenter + (pp[1] + sprite.size[1]*sprite.anchor[1])*pv.yscale*pinv);
                            const float pbottom = std::trunc(pv.ycenter + (pp[1] - sprite.size[1]*(1-sprite.anchor[1]))*pv.yscale*pinv);
                            if (std::isfinite(pleft + pright + ptop + pbottom)) {
                                pxl = pleft + wide_dx; pxr = pright + wide_dx;
                                pyt = 383.0f - std::abs(ptop); pyb = pyt - (ptop - pbottom);
                            }
                        }
                    }
                    screen_vertex(vertices[0], xl, yt, oow, sl, tt, pxl, pyt, white, 1);
                    screen_vertex(vertices[1], xr, yt, oow, sr, tt, pxr, pyt, white, 1);
                    screen_vertex(vertices[2], xl, yb, oow, sl, tb, pxl, pyb, white, 1);
                    vertices[3] = vertices[1]; vertices[4] = vertices[2];
                    screen_vertex(vertices[5], xr, yb, oow, sr, tb, pxr, pyb, white, 1);
                    const float opacity = (255-b.alpha)*(255.0f-sprite.transparency)/255.0f;
                    DrawState state = blit_state(b.flags, b.colour, static_cast<uint8_t>(static_cast<int>(255-opacity)));
                    state.depth_test = hands_in_view || !(sprite.flags & 0x40);
                    state.zwrite = !(sprite.flags & 0x80);
                    DrawCB cb{};
                    cb.flags = F_SCREEN | F_AFFINE;
                    if (opt.exact565) copy_destination();
                    bind_vb(1);
                    if (!submit(state, cb, &tex, nullptr, false, false)) return;
                    cmd->DrawInstanced(6, 1, first, 0);
                    // translucent or depth-less billboards (glows, flames) go into the reactive mask like particles do:
                    // they own no depth, and their pixels mix with what is behind them
                    if (out.particle_mask && (!state.zwrite || opacity < 250.0f)) mask_draws.push_back({first, 6, state, cb, tex.shallow_copy()});
                    ++stats.blits;
                }
            };
            bool fx_decals_done = false;
            // Gore (gibs, blood, drops, summoning glows) goes in before the first translucent object, with the decals,
            // not after everything: spell trails and other see-through game draws write depth and some take a refraction
            // copy of the picture, so gore drawn after them was cut out wherever a trail had passed (only the floor and
            // the decals showed through the trail). Drawn first, the trails blend over it and refract it like the floor.
            bool gore_done = false;
            auto gore_pass = [&] {
                if (gore_done) return;
                gore_done = true;
                if (opt.exact565 || st.game_state != 0x400fu) return;
                const bool motion_was = no_motion;
                no_motion = true;
                gore_step = prev ? std::clamp(st.game_time - prev->state.game_time, 0.0f, 0.1f) : 0.0f;
                draw_gore(ram, f, v, pv, xs, ys, cx, cy, pxs, pys, pcx, pcy, fog_on, out);
                no_motion = motion_was;
            };
            // Modelled gore and liquid (gore_gpu.inl) are part of the opaque scene: before its ray-traced light and before the decals.
            bool gore_solid_done = false;
            auto gore_solid_pass = [&] {
                if (gore_solid_done) return;
                gore_solid_done = true;
                if (!gore_gpu_on) return;
                if (pass_on) gpu_mark("rt_begin");              // the level and the bodies until here
                exit_soft_depth_ro();
                fx_soot(f, v, jx, jy, targets, dsv);            // scorch marks lie under the blood
                gore_gpu_draw(ram, f, prev, v, pv, xs, ys, cx, cy, fog_on, targets, dsv);
                if (pass_on) gpu_mark("gore_solid");
            };
            const bool hub_hide_on = opt.three_d && !opt.exact565 && realm_hub::hub_state(f.state.game_state) &&
                                     (realm_hub::env_gate() > 0 || (realm_hub::env_gate() < 0 && (opt.enhancements & kRealmAtmosphere)));
            hub_built_ = hub_sky_early_ = hub_ring_seen_ = false;
            hub_key_fx_.clear();
            BatchTextures batch_scratch;
            // Seed actor roots in the same reusable table as their descendants. An ancestor
            // lookup now covers both cases without allocating a map node per draw.
            actor_lineage_cache.clear();
            if (opt.gore_level)
                for (uint32_t an : f.gore.actor_nodes) if (an) actor_lineage_cache.emplace(an, 2u);
            for (size_t k = 0; k < order->size(); ++k) {
                const uint16_t oi = (*order)[k];
                const bool rt_only = oi >= f.objects.size();      // a world object of the ray-traced scene: records only, never drawn
                const SceneObject& o_src = rt_only ? rt_extra_objs[oi - f.objects.size()] : f.objects[oi];
                if (rt_frame && !rt_applied && k == rt_split) { gore_solid_pass(); exit_soft_depth_ro(); set_primitive_topology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST); prof_mark("before_rt"); rt_apply(ram, f, prev, vp, v, targets, dsv, jx, jy); prof_mark("rt_apply"); }
                if (!fx_decals_done && (rt_frame ? k >= rt_split : o_src.deferred)) { fx_decals_done = true; gore_solid_pass(); exit_soft_depth_ro(); set_primitive_topology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST); if (pass_on && !rt_frame) gpu_mark("rt_begin"); flush_water(mirror_view, targets, dsv, fog_on); flush_water(mirror_view, targets, dsv, fog_on, false, true); fx_decals(f, v, jx, jy, targets, dsv); spfx_stage(gdl::spfx::kStageAfterOpaque, targets, dsv); if (pass_on) gpu_mark("decals"); }
                if (sky && !sky_done && (rt_frame ? (rt_applied && k >= rt_split) : o_src.deferred)) { exit_soft_depth_ro(); set_primitive_topology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST); sky_aerial_apply(v, vp, targets, dsv); if (pass_on) gpu_mark("sky_aerial"); }
                if (fx_decals_done && !gore_done && (!sky || sky_done)) { exit_soft_depth_ro(); set_primitive_topology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST); gore_pass(); }
                if (o_src.deferred && !rt_only && (rt_frame ? k >= rt_split : k >= prop_split || !prop_reordered)) { set_primitive_topology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST); draw_sprites(o_src.sort_key); }
                if (!rt_only) ++stats.objects;
                if (!rt_only && hub_hide_on && realm_hub::hub_hidden_object(o_src.obj_id)) continue;   // GDL_HUB_HIDE diagnostic (the hub's rune wheel draws by default)
                if (!rt_only && o_src.deferred) if (const Mesh* gs = object_mesh(ram, o_src); gs && sky_skips_object(o_src, *gs)) continue;   // the Sky Dominion's arcade cloud bowl seen from a raised camera (scene_sky.inl, GDL_SCENE_SKY_BOWL)
                const uint64_t misses0 = geo.misses;
                const auto g0 = misses0 ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point();
                const Mesh* g = object_mesh(ram, o_src);
                if (g && o_src.limb_piece) { g = limb_mesh(*g, o_src.lodrec, o_src.limb_piece, o_src.limb_mat); if (!g) continue; }
                if (g && !rt_only && pfx_hides(o_src, *g)) continue;   // an effect pickup's arcade effect: drawn by pfx_draw instead
                if (g && !rt_only && gore_hides_card(ram, o_src, *g)) continue;   // the arcade's blood card: a simulated splash stands for it (gore_gpu.inl)
                // 3D pickup model in place of the item's card (scene_props.h)
                bool prop_hide = false;
                const PropLibrary::Icon* prop_icon = nullptr;
                // kPropKeep (the blue potion: bottle and arcs are one draw): the model first, then the draw itself
                const bool prop_kept = props_on && !rt_only && props.keeps(o_src.node) && k >= (rt_frame ? rt_split : prop_split);
                // stage select (realm hub): a realm's boss-key card on the rune wheel -> its 3D key (scene_realm_hub_fx.h hub_key_world)
                const PropModel* hub_key = nullptr;
                Mat34 hub_key_mat{};
                char hub_key_char = 0;
                if (props_on && g && !rt_only && realm_hub::hub_state(st.game_state) && realm_hub::hub_keys_enabled() && g->mesh_type == 12) {
                    if (const char letter = hub_key_char = realm_hub::hub_key_letter(ram, o_src)) {
                        char name[16];
                        std::snprintf(name, sizeof name, "BOSSKEY@%c", letter);
                        hub_key = props.by_name(name);
                        static const bool key_log = std::getenv("GDL_HUB_LOG") != nullptr;
                        if (key_log) std::fprintf(stderr, "HUBKEY t %.3f obj %04X tex %X letter %c model %s\n", st.game_time, o_src.obj_id & 0xFFFFu,
                                                  g->tris.empty() ? 0u : g->tris[0].tex, letter, hub_key ? "yes" : "no");
                        if (hub_key && !realm_hub::hub_key_world(*g, o_src.world, v.cam_matrix, letter,
                                                                 realm_hub::hub_key_angle(hub_key->spin, st.game_time, letter), hub_key_mat)) hub_key = nullptr;
                        if (hub_key) hub_key_fx_.emplace_back(hub_key_mat, letter);
                    }
                }
                const PropModel* prop = hub_key ? hub_key : (props_on && g && !rt_only && !prop_kept) ? props.match(o_src, *g, prop_hide, prop_icon) : nullptr;
                if (prop_hide) continue;                              // another draw of this item carries its model
                if (prop) {
                    prop_obj = o_src;
                    prop_obj.world = hub_key ? hub_key_mat : prop_world(*prop, o_src, *g, st.game_time, v.cam_matrix, prop_icon);
                    prop_obj.model_view = mat_concat(v.view_matrix, prop_obj.world);
                    prop_obj.mv_raw = prop_obj.model_view;
                    prop_obj.flags = 0; prop_obj.lod_flags = 0; prop_obj.path = kPathC; prop_obj.mesh_type = -1;
                    prop_obj.tex_override = 0; prop_obj.tex_sel = 0; prop_obj.billboard = prop_obj.billboard_applied = 0;
                    prop_obj.has_scale = 0; prop_obj.colour = 0; prop_obj.bias = 0; prop_obj.in_alpha_subtree = 0; prop_obj.transparency = 0;
                    prop_obj.radius = std::max(o_src.radius, prop_obj.world[4]);
                    const SceneObject* card_prev = (prev && prev_index && oi < prev_index->size() && (*prev_index)[oi] >= 0) ? &prev->objects[(*prev_index)[oi]] : nullptr;
                    const float t_prev = prev ? prev->state.game_time : st.game_time;
                    Mat34 key_prev = hub_key_mat;
                    if (hub_key) realm_hub::hub_key_world(*g, (card_prev ? *card_prev : o_src).world, prev ? pv.cam_matrix : v.cam_matrix, hub_key_char,
                                                          realm_hub::hub_key_angle(prop->spin, t_prev, hub_key_char), key_prev);
                    prop_prev = mat_concat(prev ? pv.view_matrix : v.view_matrix, hub_key ? key_prev : prop_world(*prop, card_prev ? *card_prev : o_src, *g, t_prev, prev ? pv.cam_matrix : v.cam_matrix, prop_icon));
                    g = &prop->mesh;
                }
                // An effect card of an item whose bottle is a model now (flame over the red potion, sparkle of the yellow one):
                // moved towards the camera by the model's depth, so it is drawn over the model as it was over the flat bottle.
                const float prop_fx = (props_on && g && !rt_only && !prop) ? props.effect_card(o_src, *g) : 0.0f;
                if (prop_fx > 0.0f) {
                    prop_obj = o_src;
                    // the kept draw (blue potion: flask picture with moving arcs) is added over the model as light, without
                    // depth: the arcs play on the glass, the flat flask picture does not cover the model
                    if (prop_kept) prop_obj.flags |= 0x00800080u;
                    float d[3] = {v.cam_matrix[9] - o_src.world[9], v.cam_matrix[10] - o_src.world[10], v.cam_matrix[11] - o_src.world[11]};
                    const float dl = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                    const float step = dl > 1e-3f ? std::min(0.6f * prop_fx, 0.5f * dl) / dl : 0.0f;
                    for (int c = 0; c < 3; ++c) prop_obj.world[9 + c] += d[c] * step;
                    const Mat34 mv = mat_concat(v.view_matrix, prop_obj.world);
                    const float dv[3] = {mv[9] - o_src.model_view[9], mv[10] - o_src.model_view[10], mv[11] - o_src.model_view[11]};
                    for (int c = 0; c < 3; ++c) { prop_obj.model_view[9 + c] += dv[c]; prop_obj.mv_raw[9 + c] += dv[c]; }
                    const SceneObject* card_prev = (prev && prev_index && oi < prev_index->size() && (*prev_index)[oi] >= 0) ? &prev->objects[(*prev_index)[oi]] : nullptr;
                    prop_prev = card_prev ? card_prev->model_view : mat_concat(prev ? pv.view_matrix : v.view_matrix, o_src.world);
                    for (int c = 0; c < 3; ++c) prop_prev[9 + c] += dv[c];
                }
                // green-barrel poison cloud laid on the floor (ooze_world); arcade-exact keeps the authored cloud
                bool ooze = false;
                if (!prop && !opt.exact565 && g && !rt_only && ooze_world(ram, o_src, *g, ooze_obj.world)) {
                    ooze = true;
                    const Mat34 flat = ooze_obj.world;
                    ooze_obj = o_src;
                    ooze_obj.world = flat;
                    ooze_obj.model_view = mat_concat(v.view_matrix, flat);
                    ooze_obj.mv_raw = ooze_obj.model_view;
                    ooze_prev = mat_concat(prev ? pv.view_matrix : v.view_matrix, flat);
                    if (fxr.gpu && opt.decals && fxr.book.first_sight((uint64_t(0x00AC1Du) << 32) | o_src.node, fxr.frame)) {
                        // the ground under the pool: a glossy acid stain that outlasts the cloud
                        const float at[3] = {flat[9], flat[10], flat[11]};
                        DecalDesc d = fx_decal(DecalKind::kAcid, at, std::clamp(o_src.radius * 0.32f, 1.0f, 2.5f), fxr.now,
                                               fx_hash(o_src.node, 0x00AC1Du, fxr.frame));
                        d.above = 0.6f; d.below = 1.2f;
                        fxr.decals.add(d, fxr.now);
                    }
                }
                const SceneObject& o = (prop || prop_fx > 0.0f) ? prop_obj : ooze ? ooze_obj : o_src;
                if (geo.misses != misses0) {
                    ++stats.built_meshes;
                    if (misses0) stats.mesh_decode_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - g0).count();
                }
                if (!g || g->tris.empty()) {
                    if (!g && !rt_only) ++stats.objects_not_drawn;
                    if (audit_on() && !rt_only) audit("O %08X %s\n", o.node, g ? "no_tris" : "no_mesh");
                    continue;
                }
                if (opt.debug_only_type != -2 && g->mesh_type != opt.debug_only_type) continue;
                if (rt_only && !mesh_cache.count(g) && !rt_world_room(*g)) continue;     // keep room in the static buffers for what is drawn
                if (rt_only && !rt->has_mesh(g) && rt->blas_count() >= world_blas_cap) continue;
                const bool prof_new_mesh = prof_on && !mesh_cache.count(g);
                const auto prof_m0 = prof_new_mesh ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
                round_see(o, g);
                const GpuMesh& gm = gpu_mesh(ram, *g);
                if (prof_new_mesh) { prof_mesh_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - prof_m0).count(); ++prof_meshes; }
                if (gm.batches.empty()) continue;
                // keyframe morph: the creature's body blended towards the neighbouring key of its flipbook (scene_interp.h)
                const int32_t draw_vbase = rt_only || prop || ooze || prop_fx > 0.0f || o_src.limb_piece ? static_cast<int32_t>(gm.vbase)
                                                                                                          : morph_vertices(ram, o_src, gm);
                const int draw_vb = draw_vbase != static_cast<int32_t>(gm.vbase) ? 1 : 0;
                DrawState ds = object_state(o, *g, o.model_view[11], st.shade);
                if (hands_in_view && (!ds.zwrite || (o.flags & 0x80000u))) ds.depth_test = true;
                // The game's blob shadows (the disc under each player: object 0 of the player's model, 1 / 3 / 5 / 7, on the C path;
                // under enemies, pickups and props: mesh type 2; both node flags 0x880, a negative depth bias and no depth write,
                // docs/render_pipeline_5.md section 3) are left out while the ray-traced key-light shadows are on: the casters' own
                // shadows replace them. The ground effect with the same flags (mesh type 9, bias -128) stays.
                if (!rt_only && rt_frame && rt_level > 0 && !opt.exact565 && !ds.zwrite && (o.flags & 0x880u) == 0x880u && o.bias < 0 &&
                    (g->mesh_type == 2 || (o.path == kPathC && (o.obj_id & 0xFFFFu) == 0u))) {
                    ++stats.blob_shadows_hidden;
                    if (audit_on()) audit("O %08X blob_shadow_hidden obj %08X type %d\n", o.node, o.obj_id, g->mesh_type);
                    continue;
                }
                if (rt_only && !ds.zwrite) continue;
                // summoning: a creature still materialising is left out of the ray-traced scene (no shadow before its body)
                const SummonTarget* summon = summon_target(ram, o);
                if (rt_only && summon && summon->form) continue;
                float ring_ratio = 0.0f, ring_mean = 1.0f;
                const bool backdrop = rt_frame && !opt.exact565 && ds.zwrite && g->lightmaps.empty() &&
                                      backdrop_ring(*g, o.model_view, &ring_ratio, &ring_mean, debug_log ? nullptr : &gm);   // sky ring: left as drawn
                if (debug_log && rt_frame && ring_ratio > 0.1f)
                    std::fprintf(stderr, "backdrop? %08X ratio %.3f mean %.3f -> %d\n", o.node, ring_ratio, ring_mean, backdrop ? 1 : 0);
                if (rt_only && backdrop) continue;
                // Realm hub: the sky curtains (kSkyAlpha: the castle's night panels in front of the sky ring) go in right after
                // the ring, before the dioramas. Drawn after the scene they were cut out by every tree card's depth and the
                // card edges kept the bright painted sky: hard rectangles / light rims round the forest trees.
                if (hub_hide_on && !rt_only && !hub_sky_early_ && (!rt_frame || rt_applied)) {
                    const bool ring = ds.zwrite && g->lightmaps.empty() && (backdrop || backdrop_ring(*g, o.model_view, nullptr, nullptr, &gm));
                    if (ring) hub_ring_seen_ = true;
                    else if (hub_ring_seen_) {
                        set_primitive_topology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
                        realm_hub_pass(ram, f, v, pv, xs, ys, cx, cy, pxs, pys, pcx, pcy, targets, dsv, 1u << realm_hub::kSkyAlpha);
                        exit_soft_depth_ro();
                        hub_sky_early_ = true;
                    }
                }
                const bool rt_inst = rt_frame && !rt_applied && ds.zwrite && !(summon && summon->form) && !backdrop && !hero_view_hides(o);   // opaque: casts and receives
                // Translucent shadows (opt.translucent_shadows): blended, non-depth-writing objects join the ray-traced scene
                // as shadow-only instanced occluders (InstanceMask bit 8, GeoRecord.tint.w = 2). They are still drawn blended
                // after the composite; only their shadow is added. Inert without ray tracing or the option.
                const bool rt_shadow_obj = rt_frame && !rt_applied && opt.translucent_shadows > 0 && !rt_inst && !rt_only &&
                                           !backdrop && !ds.zwrite && g && !g->tris.empty();
                if (rt_inst || rt_shadow_obj) { rt_recs.clear(); rt_batches.clear(); rt_incomplete = rt_animated = false; }
                const Mat34* pm = &o.model_view;
                if (prop || prop_fx > 0.0f) pm = &prop_prev;
                else if (ooze) pm = &ooze_prev;
                else if (prev && prev_index && oi < prev_index->size() && (*prev_index)[oi] >= 0) pm = &prev->objects[(*prev_index)[oi]].model_view;
                else if (prev) {
                    // no partner: camera-only reprojection (own world matrix under the previous view)
                    static thread_local Mat34 tmp;
                    tmp = mat_concat(pv.view_matrix, o.world);
                    pm = &tmp;
                }
                if (gore_gpu_on && o_src.limb_piece && !rt_only) gore_want_cap(ram, o_src, *g, o.model_view, *pm);
                if (gore_gpu_on && opt.gore_level && ds.zwrite && !o_src.limb_piece && !rt_only && !(summon && summon->form) && gore_gpu->has_wounds()) gore_want_body(ram, f, o, *g, gm, o.model_view, *pm);
                if (opt.exact565) copy_destination();
                if (!rt_only) bind_vb(draw_vb);
                if (debug_log) std::fprintf(stderr, "obj %08X type %d flags %08X lodflags %08X tris %zu batches %zu fbz %08X c0 %.2f %.2f %.2f %.2f c1 %.2f %.2f %.2f %.2f blend %u/%u atest %u z %d/%d shade %u mvT %.1f %.1f %.1f\n",
                    o.node, g->mesh_type, o.flags, o.lod_flags, g->tris.size(), gm.batches.size(), ds.fbz, ds.c0[0], ds.c0[1], ds.c0[2], ds.c0[3],
                    ds.c1[0], ds.c1[1], ds.c1[2], ds.c1[3], ds.blend_src, ds.blend_dst, ds.atest_ref, ds.depth_test, ds.zwrite, gm.shade,
                    o.model_view[9], o.model_view[10], o.model_view[11]);
                uint32_t impact_rgb = 0, impact_strength = 0;
                if (has_hits && !rt_only) {
                    uint32_t node = o.node;
                    for (unsigned depth = 0; node && depth < 12; ++depth) {
                        const auto found = std::find_if(f.gore.hits.begin(), f.gore.hits.end(), [&](const SceneHit& hit) {
                            return node == hit.node && st.game_time >= hit.born && st.game_time - hit.born < kHitFlashLife;
                        });
                        if (found != f.gore.hits.end()) {
                            for (unsigned k = 0; k < 3; ++k)
                                impact_rgb |= static_cast<uint32_t>(std::clamp(found->colour[k] * 255.0f, 0.0f, 255.0f)) << (k * 8);   // a colour above 1 must not spill into the next byte
                            const float left = 1.0f - (st.game_time - found->born) / kHitFlashLife;   // snappy: bright, then quickly gone
                            // special_fx: the flash follows the weight of the attacker's move (hit_reaction.h, plan 4F)
                                            impact_strength = static_cast<uint32_t>(std::min(255.0f, left * left * 255.0f * (spfx.on ? hit_attack_scale(f, *found) : 1.0f)));
                            break;
                        }
                        if (!ram.ok(node, 0x1Cu)) break;   // same guard as the gore walk below: node words may be stale
                        node = depth == 0 ? o.parent : ram.u32(node + 0x18u);
                    }
                }
                // Reuse the hit shader on the held model so the fracture reads even
                // when individual cracks are below pixel size at the gameplay camera.
                if (o.fracture_glow && o.fracture_element <= 4 && !rt_only && opt.gore_level >= 3 &&
                    !opt.exact565 && spfx.flash && !spfx.reduced_motion) {
                    static constexpr uint32_t tint[] = {0, 0x0942FF, 0xFF8C66, 0xFFD940, 0x14FF7A};
                    impact_rgb = tint[o.fracture_element];
                    impact_strength = o.fracture_glow;
                }
                std::array<SurfaceStain, 8> stains{};
                // Surface stains go on the level and its props only (2026-12-05). On characters the bead pattern of every
                // nearby kill stacked up: heroes ended up mottled all over and a crowd of enemies (and their dismembered
                // pieces, kept as non-body surfaces with no fade) turned near black under dark fluids such as zombie blood.
                // Characters show blood through the hit spray, drops and pools instead.
                if (opt.gore_level && ds.zwrite && !rt_only && !o.limb_piece && o.node < 0xC0000000u) {
                    bool body = false;
                    if (!actor_lineage_cache.empty()) {
                        uint32_t visited[24];
                        unsigned nvis = 0;
                        uint32_t node = o.node;
                        for (unsigned depth = 0; node && depth < 24; ++depth) {
                            if (const uint16_t tag = actor_lineage_cache.find(node); tag != gdl::spfx::SpfxFrameMap::kNone) {
                                body = tag == 2u;
                                break;
                            }
                            visited[nvis++] = node;
                            if (!ram.ok(node, 0x1Cu)) break;
                            node = depth == 0 ? o.parent : ram.u32(node + 0x18u);
                        }
                        const uint8_t tag = body ? 2u : 1u;
                        for (unsigned vi = 0; vi < nvis; ++vi) actor_lineage_cache.emplace(visited[vi], tag);
                    }
                    if (!body) { if (!gore_gpu_on) stains = gore_stains.sample(o, f.gore, st.game_time, false); }   // else real splashes (gore_gpu.inl)
                    else if (const GoreFx* afx = gore_fx_peek(f, v)) stains = gore_stains.sample_actor(o, *afx, st.game_time);   // GoreFxActorStain
                }
                DrawCB object_cb{};
                for (unsigned s = 0; s < stains.size(); ++s) {
                    std::copy_n(stains[s].sphere.data(), 4, object_cb.stain_sphere[s]);
                    std::copy_n(stains[s].pigment.data(), 4, object_cb.stain_pigment[s]);
                    if (stains[s].pigment[3] > 0.001f) object_cb.rtpad[2] = 1;
                }
                object_cb.rtpad[0] = impact_rgb; object_cb.rtpad[1] = impact_strength;
                if (summon && !rt_only) {
                    // the impact flash keeps its colour when both are on one body; summoning shares it then
                    if (!impact_strength) object_cb.rtpad[0] = summon->rgb;
                    object_cb.rtpad[1] |= (summon->form << 8) | (summon->glow << 16);
                    std::copy_n(summon->origin, 4, object_cb.summon_origin);
                    std::copy_n(summon->up, 4, object_cb.summon_up);
                }
                if (!rt_only) ssp_object(ram, o, gm, object_cb, summon != nullptr);   // living slime spawners (scene_slime_spawner.inl)
                if (ooze && slime_level) slime_pool_object(o, gm, object_cb);         // acid trap pool: wet goo surface (scene_slime.inl)
                object_cb.rtpad[0] |= character_flags(ram, o, *g, ds, gm.shade);   // character shading (scene_character.inl)
                if (object_cb.rtpad[0] & kCharFlag) object_cb.spfx[3] = character_pack_wear(ram, o);
                rows_from(o.model_view, object_cb.mv);
                rows_from(*pm, object_cb.pmv);
                if (Mat34 in_hand, prev_in_hand; hero_view_object(o, in_hand, &prev_in_hand)) { rows_from(in_hand, object_cb.mv); rows_from(prev_in_hand, object_cb.pmv); }   // a power-up's weapon (scene_viewmodel.inl)
                object_cb.tint[0] = object_cb.tint[1] = object_cb.tint[2] = 1.0f; object_cb.tint[3] = static_cast<float>(o.bright);
                bool hero_proxy = false;
                if (!rt_only && !(hero_proxy=bestiary_draw(ram,f,prev,o,v,pv,object_cb,ds,fog_on))) {
                    if (auto* actor = hero_instance(o)) hero_proxy = hero_draw(*actor, v, pv, object_cb, ds, fog_on);
                    else hero_proxy = hero_pending(o);
                }
                // Without ray tracing, a replaced or loading hero needs no arcade texture decode or batch setup.
                if (hero_proxy && !rt_inst && !rt_shadow_obj) continue;
                const bool death_flash = is_enemy_death_flash(ram, o);
                PropLight::Lit place;       // the baked light of the place where this prop stands (scene_prop_light.h)
                if (prop_light.active() && ds.zwrite && !backdrop && !hero_proxy && !ooze && !death_flash && !(prop_fx > 0.0f) && !(summon && summon->form) &&
                    !o_src.limb_piece && g->lightmaps.empty() && (relight_.big_radius <= 0.0f || o.radius <= relight_.big_radius) &&
                    ((ds.blend_src == 4 && ds.blend_dst == 0) || (ds.blend_src == 1 && ds.blend_dst == 5)))
                    place = prop_light.at(ram, light_sources, o, *g, gm.bmin, gm.bmax, gm.shade, PropLight::constant_level(ds), prop != nullptr, !rt_frame || k < rt_split);
                bool recorded_for_mirror = false;
                const Mat34 fluid_world = water_level ? mat_concat(v.cam_matrix, o.model_view) : Mat34{};
                for (const Batch& b : gm.batches) {
                    float ac[3] = {o.model_view[9], o.model_view[10], o.model_view[11]};      // audit: view position of the batch centre
                    if (audit_on()) mat_xform(o.model_view, b.center, ac);
                    if (fx_replaces(o.node, static_cast<size_t>(&b - gm.batches.data()))) {   // GPU flame instead (gpu_fx high)
                        if (audit_on()) audit("B %08X %zu %d %s fx_replaced\n", o.node, static_cast<size_t>(&b - gm.batches.data()), g->mesh_type, audit_tex_name(ram, b.tex));
                        continue;
                    }
                    if (is_broken_wood_barrel_puff(ram, o, b.tex)) {
                        if (audit_on()) audit("B %08X %zu %d %s wood_barrel_puff_suppressed\n", o.node, static_cast<size_t>(&b - gm.batches.data()), g->mesh_type, audit_tex_name(ram, b.tex));
                        continue;
                    }
                    DrawCB cb = object_cb;
                    batch_textures(ram, st, o, g, gm, b, death_flash, cb, batch_scratch);
                    auto& [frame_hold, mask_hold, authored_hold, t0, t1, mask_t1, tid, authored_lightmap] = batch_scratch;
                    const TexNameTraits tt = tex_traits(ram, tid);
                    const auto fin_tid = tt.finish_pair();
                    // depth bias (node +0xC): grDepthBiasLevel(bias * 32 / z) with z of the node origin
                    if (opt.depth_bias && o.bias) cb.zbias = o.bias * 32.0f / std::max(o.model_view[11], fc.screen[2]);
                    cb.rtclass = backdrop ? 0u : (t1 && t1->valid) ? 1u : ((gm.shade == 1 || gm.shade == 3) ? 2u : 3u);
                    if (cb.rtclass == 1u || tid != b.tex) cb.rtpad[0] &= 0x00FFFFFFu;   // light-mapped and texture-overridden batches are never character skin
                    const uint32_t char_srv = (cb.rtpad[0] & kCharFlag) && t0 && t0->valid ? character_class_map(*t0, cb) : 0u;   // scene_character.inl
                    const SurfaceDraw material_draw{ds.blend_src, ds.blend_dst, ds.zwrite, ds.c0[3], gm.shade};
                    SurfaceDraw material_input = material_draw;
                    if (t0 && t0->valid) std::copy(std::begin(t0->avg), std::end(t0->avg), std::begin(material_input.average_colour));
                    auto material = classify_surface(
                        o, *g, material_input, t1 && t1->valid, opt.material_model != 0);
                    // alpha-mask effect cards (combine modes 9/10, see the mask above): never material maps, relief, metal or de-lit
                    if ((cb.flags & F_ALPHA_MASK1) && (b.tex2_mode == 9 || b.tex2_mode == 10) && material.cls != MaterialClass::kEmissiveEffect)
                        material = material_profile_for(SurfaceMaterial{MaterialClass::kSmoke}, opt.material_model != 0);
                    if ((opt.material_model || opt.transparent_surfaces) && !ds.zwrite &&
                        (material.cls == MaterialClass::kWater || material.cls == MaterialClass::kGlass) &&
                        fin_tid.first == TextureFinish::Vapour)
                        material = material_profile_for(SurfaceMaterial{MaterialClass::kTransparentSurface}, opt.material_model != 0);
                    if (opt.transparent_surfaces && !ds.zwrite &&
                        (material.cls == MaterialClass::kWater || material.cls == MaterialClass::kGlass)) {
                        // The colour rule (neutral or blue, translucent) also matches blob shadows, light shafts, the Genie's tail
                        // and splashes. Refraction and absorption are for water and glass proper: a pack entry of that class, a
                        // glass / water texture name, or light-mapped world water. Everything else keeps the arcade blend
                        // (the temple's light shafts used to be replaced by a darkened copy of what lies behind them).
                        const bool pack_class = t0 && t0->mat_srv && t0->mat.cls == static_cast<uint32_t>(material.cls);
                        const bool named = material.cls == MaterialClass::kWater ? fin_tid.first == TextureFinish::Liquid
                                                                                 : tt.glass();
                        const bool map_water = material.cls == MaterialClass::kWater && g->mesh_type == 7 && t1 && t1->valid &&
                                               !(t0 && t0->mat_srv);
                        if (!pack_class && !named && !map_water)
                            material = material_profile_for(SurfaceMaterial{MaterialClass::kTransparentSurface}, opt.material_model != 0);
                    }
                    if (opt.material_model && opt.pbr_texture_detail != 2 && ds.zwrite &&
                        material.cls != MaterialClass::kEmissiveEffect && material.cls != MaterialClass::kSmoke &&
                        fin_tid.first == TextureFinish::Metal) {
                        // named metal (armour, steel, chainmail) is the only metal the PBR model knows
                        material.cls = MaterialClass::kReflectiveMetal;
                        material.metallic = 0.72f; material.roughness = 0.38f;
                    }
                    if (opt.pbr_texture_detail == 2 && ds.zwrite) {
                        const auto finish = fin_tid.first;
                        cb.rtpad[2] |= static_cast<uint32_t>(finish) << 1;
                        if (finish != TextureFinish::Painted && finish != TextureFinish::Liquid && finish != TextureFinish::Vapour &&
                            material.cls != MaterialClass::kEmissiveEffect && material.cls != MaterialClass::kSmoke) {
                            material.cls = finish == TextureFinish::Metal ? MaterialClass::kReflectiveMetal :
                                (cb.rtclass == 1u ? MaterialClass::kLightmappedWorld : MaterialClass::kLitSurface);
                            material.metallic = finish == TextureFinish::Metal ? 0.72f : 0.0f;
                            material.roughness = finish == TextureFinish::Metal ? 0.38f :
                                finish == TextureFinish::Skin ? 0.58f : finish == TextureFinish::Timber ? 0.76f : 0.93f;
                        }
                    }
                    // Luminous glow cards (the Sky decks' post lamps BEACONBRIGHT, lamp and candle glows): alpha-blended art whose
                    // colour is light. Classified by their blend as a pre-lit / translucent surface they were shaded like a wall,
                    // and the depth-writing card claimed the ray-tracing G-buffer over its whole quad: a dark disc and a dark square
                    // card around each Spire / Docks lamp, pulsing with the beacon. Emissive; the G-buffer is alpha-tested
                    // (F_GLOW_CARD, pso()): opaque texels are self-lit art, the surface seen through the rest keeps its own lighting.
                    // Its light reaches the scene as a dynamic light (gather_dynamic_lights, luminous names).
                    const bool beacon_card = !opt.exact565 && tt.beacon();
                    bool glow_card = false;
                    if (beacon_card || (!opt.exact565 && t0 && t0->valid && !t0->opaque && material.cls != MaterialClass::kEmissiveEffect &&
                        material.cls != MaterialClass::kSmoke && fin_tid.second &&
                        fin_tid.first != TextureFinish::Vapour &&      // light shafts (LIGHTRAY) keep the soft-shaft path
                        tt.fx_kind == 0)) {      // fire, lava and spell art keep their measured look (GPU flames stand in)
                        material = material_profile_for(SurfaceMaterial{MaterialClass::kEmissiveEffect}, opt.material_model != 0);
                        material.emission = std::clamp(static_cast<float>(o.bright) / 255.0f + 0.5f, 0.5f, 2.0f);
                        glow_card = true;
                        if (beacon_card) { cb.uvs[0] = 2.0f / 256.0f; cb.uvs[1] = 1.0f / 256.0f; }
                    }
                    // Spectral wound caps (ghost / wraith / spirit dismemberment, limb_anatomy.h): the cut face is the creature's
                    // own glow, so it is self-lit like a glow card instead of shaded as a lit wall (dark caps in a dark room).
                    if (!opt.exact565 && tid == kLimbCapSpectralTex && material.cls != MaterialClass::kEmissiveEffect) {
                        material = material_profile_for(SurfaceMaterial{MaterialClass::kEmissiveEffect}, opt.material_model != 0);
                        material.emission = 1.4f;
                    }
                    if (water_level && !ds.zwrite && t0 && t0->valid && (fluid_hash::is_water(t0->content_hash) || tt.water()) &&
                        material.cls != MaterialClass::kWater && material.cls != MaterialClass::kEmissiveEffect && material.cls != MaterialClass::kSmoke)
                        material = material_profile_for(SurfaceMaterial{MaterialClass::kWater}, opt.material_model != 0);   // known water texture the colour rule missed (green swamp)
                    float map_rt_emission = 0.0f;
                    // [matcheck] a pack entry that the colour rule called water / glass, drawn opaque, is a blue / grey wall, not a
                    // liquid: its near-mirror roughness map made brick and carpet glossy. Named liquids and panes (frozen pools) keep it.
                    const bool pack_liquid_on_opaque = t0 && t0->mat_srv && ds.zwrite &&
                        (t0->mat.cls == static_cast<uint32_t>(MaterialClass::kWater) || t0->mat.cls == static_cast<uint32_t>(MaterialClass::kGlass)) &&
                        fin_tid.first != TextureFinish::Liquid && !tt.glass();
                    if (maps_on && opt.material_model && t0 && t0->valid && t0->mat_srv && !pack_liquid_on_opaque) {
                        // authored material maps (material_pack.h): constants for the shader, class override, and the
                        // mean roughness / metallic / emission that the per-draw ray-tracing records carry
                        const MaterialInfo& mi = t0->mat;
                        if (mi.mesh_type_mask == 0 || (g->mesh_type >= 0 && g->mesh_type < 32 && ((mi.mesh_type_mask >> g->mesh_type) & 1u))) {
                            const bool plain = material.cls != MaterialClass::kEmissiveEffect && material.cls != MaterialClass::kSmoke;
                            if (mi.cls < 10 && mi.cls != 0 && plain) {
                                const auto want = static_cast<MaterialClass>(mi.cls);
                                const bool see_through = want == MaterialClass::kWater || want == MaterialClass::kGlass;
                                // water and glass only on surfaces the game already draws see-through; opaque stone never turns into water
                                if (see_through ? !ds.zwrite : ds.zwrite) {
                                    const float emission = material.emission;
                                    material = material_profile_for(SurfaceMaterial{want}, true);
                                    material.emission = emission;
                                }
                            }
                            if (mi.roughness_force >= 0.0f) material.roughness = mi.roughness_force;
                            if (mi.metallic_force >= 0.0f) material.metallic = mi.metallic_force;
                            cb.matmap[0] = static_cast<float>((mi.map_mask & 15u) | ((mi.map_mask & 4u) ? mi.height_lod_bias << 4 : 0u));
                            cb.matmap[1] = mi.normal_strength * (map_level >= 2 ? 1.2f : 1.0f);
                            cb.matmap[2] = mi.emissive_gain;
                            cb.matmap[3] = mi.height_scale;
                            std::copy_n(mi.tint, 3, cb.mattint);
                            cb.mattint[3] = mi.rough_bias;
                            map_rt_emission = mi.rt_emission;
                            ++stats.material_draws;
                        }
                    }
                    // de-lit albedo (scene_delit.inl): the ray tracing lights this surface, so it is drawn (and traced) with its
                    // texture minus the painted light. The draw's pixel shader, its G-buffer albedo and its ray-tracing record follow.
                    if (t0 && t0->delit_srv && delit_use(*t0, material, ds, cb.rtclass, fin_tid)) {
                        frame_hold = t0->shallow_copy();
                        frame_hold.srv = frame_hold.delit_srv;
                        t0 = &frame_hold;
                        ++stats.delit_draws;
                    }
                    bool displace_this = false;
                    if (relief_level && ds.zwrite && t0 && t0->valid && !t0->cutout && !t0->clamp_s && !t0->clamp_t &&
                        material.cls != MaterialClass::kEmissiveEffect && material.cls != MaterialClass::kSmoke &&
                        material.cls != MaterialClass::kWater && material.cls != MaterialClass::kGlass) {
                        float depth = 0.0f;
                        bool authored = false;
                        if (cb.matmap[0] > 0.5f && (static_cast<uint32_t>(cb.matmap[0]) & 4u) && cb.matmap[3] >= 0.008f &&
                            (relief_profile(t0->mat.profile) || (cb.rtclass == 1u && relief_ground_profile(t0->mat.profile)))) {
                            authored = true;
                            depth = cb.matmap[3] * (relief_level > 1 ? 0.62f : 0.45f);
                        } else if (cb.rtclass == 1u && fin_tid.first == TextureFinish::Stone) {
                            depth = relief_level > 1 ? 0.022f : 0.016f;       // derived height: the stone textures only
                        }
                        if (depth > 0.0f) {
                            // true displacement: close architecture with an authored height map (the world and its props), not
                            // characters (animated joints would crack): the draw becomes a patch list, and the parallax keeps
                            // the finer half of the relief (relief_disp_weight in the shaders splits it). Decided before the POM cull below, because the hull shader
                            // tessellates by view z and screen edge length, not by texel footprint.
                            const float disp_z = o.model_view[2] * b.center[0] + o.model_view[5] * b.center[1] + o.model_view[8] * b.center[2] + o.model_view[11];
                            // Nearest and farthest point of the batch, not its centre: a floor whose centre is behind the
                            // camera (right stick zoomed in) or beyond the fade keeps exactly the relief the shaders give it.
                            const float mv_z_s = std::sqrt(o.model_view[2] * o.model_view[2] + o.model_view[5] * o.model_view[5] + o.model_view[8] * o.model_view[8]);
                            const float reach = b.pom_radius * mv_z_s;
                            const float z_min = disp_z - reach, z_max = disp_z + reach;
                            const bool want_disp = relief_level > 1 && authored && ds.zwrite && displaced_budget > 0 &&
                                                   z_max > 1.0f && z_min < kReliefDispFar[opt.geometry_detail >= 3 ? 1 : 0] && b.triangles >= 2 && b.triangles <= 4000 && !b.bent;
                            // Conservative CPU distance cull for POM: parallax_uv() sets strength = 0 while the whole depth
                            // is below kReliefMinPixels. The batch's nearest possible view-space Z and the worst-case UV
                            // Jacobian Frobenius norm (an upper bound of the tile length) keep the parallax output identical
                            // while routing distant batches off the POM shader variant.
                            bool pom_culled = false;
                            if (!want_disp && b.pom_max_frob > 0.0f && draw_vb == 0) {
                                if (z_min > 1.0f) {
                                    const float c0s = o.model_view[0] * o.model_view[0] + o.model_view[1] * o.model_view[1] + o.model_view[2] * o.model_view[2];
                                    const float c1s = o.model_view[3] * o.model_view[3] + o.model_view[4] * o.model_view[4] + o.model_view[5] * o.model_view[5];
                                    const float c2s = o.model_view[6] * o.model_view[6] + o.model_view[7] * o.model_view[7] + o.model_view[8] * o.model_view[8];
                                    const float mv_max_s = std::sqrt(std::max({c0s, c1s, c2s}));
                                    const float focal_px = std::fabs(xs) * (static_cast<float>(opt.width) / game_w);
                                    const float uv_scale_min = std::min(std::fabs(cb.uvs[0] * cb.uvx[0]), std::fabs(cb.uvs[1] * cb.uvx[1]));
                                    if (uv_scale_min > 0.0f) {
                                        const float tile_ub = b.pom_max_frob * mv_max_s / uv_scale_min;
                                        if (depth * tile_ub * focal_px / z_min < kReliefMinPixels) pom_culled = true;
                                    }
                                }
                            }
                            if (!pom_culled) {
                                cb.relief[0] = relief_level > 1 ? 1.0f : 0.85f;
                                cb.relief[1] = depth;
                                // march layers (parallax_uv: 0.4x head-on to 1x grazing): deeper boosted rock relief (pack
                                // height_scale x1.7) needs the fine 16..40 on high; low marches 7..16 with one refinement step,
                                // the picture and cost it had before the 2026-12-17 shader change
                                cb.relief[2] = relief_level > 1 ? 40.0f : 16.0f;
                                uint32_t packed = (authored ? 1u : 0u) | ((relief_level > 1 ? 3u : 1u) << 2) | ((relief_level > 1 ? 10u : 4u) << 4);
                                if (want_disp) {
                                    const uint32_t max_f = opt.geometry_detail >= 3 ? 14u : 10u;
                                    packed |= 256u | (max_f << 9) | (opt.geometry_detail >= 3 ? 8192u : 0u);
                                    --displaced_budget;
                                    displace_this = true;
                                }
                                cb.relief[3] = static_cast<float>(packed);
                                ++stats.relief_draws;
                            }
                        }
                    }
                    const uint32_t fluid_k = water_level ? fluid_classify(t0, ds, tid, cb, map_rt_emission, tt.fx_kind == kFxLava, tt.water(), tt.goo(),
                                                                          g, fluid_world, b.tex) : 0u;     // lava, ice, opaque water: scene_fluids.inl ([art-surfaces] level only)
                    if (weathering_level && t0 && t0->valid) {
                        // surface weathering (scene_weathering.h mark_draw): the light-mapped world only; liquids, luminous, see-through,
                        // scrolling and animated surfaces never (rtpad[2] bits 9..11; particle.xyz = how far the piece has slid)
                        weathering::DrawInfo wi;
                        wi.mesh_type = g->mesh_type; wi.rtclass = cb.rtclass; wi.cls = material.cls; wi.finish = fin_tid.first;
                        wi.pack_profile = (cb.matmap[0] > 0.5f || t0->mat_srv) ? t0->mat.profile : 0u;
                        wi.texture_opaque = t0->opaque && !t0->cutout; wi.zwrite = ds.zwrite;
                        wi.plain = !backdrop && !(cb.flags & (F_SCREEN | F_PARTICLE | F_EXACT | F_HOST_GLOW | F_WATER | F_SOFT | F_ALPHA_MASK1)) && tid == b.tex;
                        wi.moving_texture = cb.uvx[0] != 1.0f || cb.uvx[1] != 1.0f || cb.uvx[2] != 0.0f || cb.uvx[3] != 0.0f || t0->uv_slot >= 0 ||
                                            (tsrc && tsrc->frame_id(ram, tid) != tid);
                        wi.liquid = fluid_k != 0u || (cb.rtpad[2] & ((3u << 12) | (7u << 18) | kSlimePoolBit)) != 0u || tt.water() ||
                                    tt.goo() != 0u || fluid_hash::is_water(t0->content_hash) || fluid_hash::is_lava(t0->content_hash);
                        wi.world = &o.world[0]; wi.node_key = world_node_key(o); wi.mesh = g;
                        wi.luminous = glow_card || fin_tid.second || tt.fx_kind != 0 || material.emission > 0.0f || map_rt_emission > 0.0f;
                        weathering::mark_draw(weathering_state, wi, cb.rtpad[2], cb.particle);
                        if (weathering::logging()) weathering::log_draw(tid, audit_tex_name(ram, tid), wi, cb.rtpad[2]);
                    }
                    cb.rtmaterial[0] = static_cast<float>(material.cls);
                    cb.rtmaterial[1] = material.roughness;
                    cb.rtmaterial[2] = material.metallic;
                    cb.rtmaterial[3] = material.emission;
                    // A translucent emissive card that writes depth (lamp / beacon glows) owns the G-buffer over its whole quad,
                    // transparent texels included. Its emission there made the composite take the ray-traced light back
                    // ("the surface is the light") from everything seen through the card: a dark disc / square around each lamp,
                    // strongest when its own dynamic light lit the deck. The card's emission stays in its ray-tracing record
                    // (bounce light) but not in the G-buffer.
                    if (material.cls == MaterialClass::kEmissiveEffect && ds.zwrite && t0 && t0->valid && (!t0->opaque || beacon_card))
                        cb.rtmaterial[3] = 0.0f;
                    const uint32_t material_id = static_cast<uint32_t>(material.cls);
                    // lighting mood (scene_relight.h): self-lit, liquid and sky-sized vertex-shaded art keeps its arcade level
                    if (relight_.shader_on() && relight::keeps_level(cb.rtclass, material_id, material.emission, tt.fx_kind == kFxLava || tt.water() ||
                            fin_tid.first == TextureFinish::Liquid || fin_tid.first == TextureFinish::Vapour, o.radius, relight_.big_radius))
                        cb.rtpad[2] |= relight::kKeepBit;
                    // place light: every solid part that is not its own light
                    else if (place.on && cb.rtclass >= 2u && !(t0 && PropLight::see_through(t0->partial_share, t0->mat_srv ? t0->mat.profile : 0u)) && !(place.floats && t0 && t0->partial_share > 0.15f) && !glow_card && !fin_tid.second && tt.fx_kind == 0 && material.emission <= 0.0f && map_rt_emission <= 0.0f && !fluid_k &&
                             material.cls != MaterialClass::kEmissiveEffect && material.cls != MaterialClass::kSmoke && material.cls != MaterialClass::kWater && material.cls != MaterialClass::kGlass)
                        cb.place = prop_light.thin(place, t0 ? t0->partial_share : 0.0f);
                    else if (cb.rtclass == 1u && prop_light.active()) cb.place.share = PropLight::kWorldStraw;
                    if (t0 && t0->mat_srv && t0->mat.profile < 24) ++stats.fluid_profile[t0->mat.profile];
                    if (!fluid_log_path.empty()) fluid_log(ram, tid, t0, t1, ds, g->mesh_type, material.cls, st, b.count / 3);
                    // water proper: the material pack calls the texture water, or (no pack entry) it is a light-mapped world surface; the
                    // colour rule alone also catches blue magic floors and spirit tails, which keep the arcade composition
                    const bool pack_water = (t0 && t0->mat_srv && t0->mat.cls == static_cast<uint32_t>(MaterialClass::kWater)) ||
                                            (t0 && t0->valid && (fluid_hash::is_water(t0->content_hash) || tt.water()));
                    const bool world_water = g->mesh_type == 7 && t1 && t1->valid && !(t0 && t0->mat_srv);
                    // ocean water (fluid_classify bit 17) the game draws in the alpha-sorted list: collected like translucent water, the run is resolved
                    // before the next other batch, so everything drawn before it in the sorted order lies in the picture and the depth the resolve reads
                    // RT frames resolve the sorted ocean water at the end, after everything: a light card (mesh type 12, node flag 0x80000) the game draws behind
                    // the water in the sorted list must not write the depth the water is tested against (a black half-quad over the lake, hairline along its diagonal)
                    if (rt_frame && ds.zwrite && ds.blend_src == 1 && ds.blend_dst == 5 && g->mesh_type == 12 && (o.flags & 0x80000u) && (!water_pending.empty() || !ocean_pending.empty())) ds.zwrite = false;
                    const bool ocean_batch = fluid_k == 3u && water_on && ((cb.rtpad[2] >> 17) & 1u) != 0u;
                    const bool ocean_sorted = ocean_batch && o_src.deferred;
                    const bool water_batch = ocean_sorted || (water_on && !ds.zwrite && material.cls == MaterialClass::kWater && (pack_water || world_water));
                    if (!water_batch && !water_pending.empty()) flush_water(mirror_view, targets, dsv, fog_on);
                    if (water_batch) {
                        // collected: drawn into the water targets at the end of the run (flush_water)
                        WaterBatch w;
                        w.ds = ds; w.cb = cb;
                        w.cb.flags |= F_WATER;
                        fluid_flow(w.cb, t0, g, fluid_world, b.tex);
                        w.plane_y = water_plane_y(fluid_world, b);
                        w.zw = ocean_sorted;
                        if (ocean_sorted) { ++stats.ocean_batches; }
                        w.cb.relief[0] = static_cast<float>(water_level);
                        if (t0 && t0->valid) { w.t0 = t0->shallow_copy(); w.has_t0 = true; }
                        if (t1 && t1->valid) { w.t1 = t1->shallow_copy(); w.has_t1 = true; }
                        w.cull = !(!opt.exact565 && opaque_world_two_sided(*g, ds, authored_lightmap, t0 && t0->valid && t0->opaque));
                        w.count = b.count; w.first = b.first; w.vbase = static_cast<int32_t>(gm.vbase);
                        if (!mesh_screen_rect(gm, &o.model_view[0], xs, ys, cx, cy, v.near_z > 0 ? v.near_z : 1.0f, w.rect)) std::fill(w.rect, w.rect + 4, 0);
                        water_pending.push_back(std::move(w));
                        ++stats.water_batches;
                        if (audit_on()) audit("B %08X %zu %d %s water_pass tex%d blend %u/%u z%d atest %u cls %s fl %08X x %.4f y %.4f r %.1f zv %.1f bright %d\n", o.node, static_cast<size_t>(&b - gm.batches.data()), g->mesh_type,
                                              audit_tex_name(ram, tid), (t0 && t0->valid) ? 1 : 0, ds.blend_src, ds.blend_dst, ds.zwrite ? 1 : 0, ds.atest_ref, material_class_name(material.cls), o.flags,
                                              (ac[0] / std::max(ac[2], 1.0f) * xs + cx) / game_w, (ac[1] / std::max(ac[2], 1.0f) * ys + cy) / 384.0f,
                                              o.radius * xs / std::max(ac[2], 1.0f), ac[2], static_cast<int>(o.bright));
                        continue;
                    }
                    // Refraction reads the picture behind the surface. One copy serves a run of consecutive water /
                    // glass batches (a water plane is many batches): they refract what lies behind the water, not
                    // each other, and a full-target copy per batch cost more than the shading at 4K.
                    const bool refraction = opt.transparent_surfaces && (material_id == 8u || material_id == 9u);
                    if (refraction && draw_count != refraction_copy_at) copy_destination_for_read(4);   // the shader bends by at most 3 pixels
                    if (rt_inst || rt_shadow_obj) {
                        gdl::rt::GeoRecord r;
                        r.vbase = gm.vbase; r.ibase = b.first;
                        r.tex = (t0 && t0->valid) ? t0->srv : 0u; r.lm = (t1 && t1->valid) ? t1->srv : 0u;
                        r.uvs[0] = cb.uvs[0]; r.uvs[1] = cb.uvs[1]; r.lms[0] = cb.uvs[2]; r.lms[1] = cb.uvs[3];
                        std::memcpy(r.uvx, cb.uvx, 16);
                        r.c0[0] = static_cast<float>(o.bright); r.c0[1] = ds.atest_ref >= 0x80 ? 0.5f : 0.25f;
                        r.c0[2] = static_cast<float>(gm.shade); r.c0[3] = static_cast<float>(cb.rtclass) + cb.place.fraction();   // + place light (shade_hit)
                        if (t0 && t0->valid) { r.tint[0] = t0->avg[0]; r.tint[1] = t0->avg[1]; r.tint[2] = t0->avg[2]; }
                        r.tint[3] = (t0 && t0->valid && t0->cutout) ? 1.0f : 0.0f;
                        r.material[0] = static_cast<float>(material.cls);
                        r.material[1] = material.roughness;
                        r.material[2] = material.metallic;
                        // RT only: emission of the surface for bounce rays (lava, glowing meshes light their surroundings)
                        r.material[3] = material.cls == MaterialClass::kEmissiveEffect ? material.emission :
                                        (fin_tid.second ? 1.6f : 0.0f);
                        r.material[3] = std::max(r.material[3], map_rt_emission);
                        rt_recs.push_back(r);
                        rt_batches.push_back({b.first, b.count, t0 && t0->valid && t0->cutout});
                        if (world_mode > 0) {
                            // cached records hold texture slots: a missing texture or a moving one needs a later rebuild
                            if ((tid != kNoTexture && !(t0 && t0->valid)) || (opt.lightmaps && authored_lightmap && !(t1 && t1->valid))) rt_incomplete = true;
                            if (cb.uvx[0] != 1.0f || cb.uvx[1] != 1.0f || cb.uvx[2] != 0.0f || cb.uvx[3] != 0.0f ||
                                (tid != kNoTexture && tsrc && tsrc->frame_id(ram, tid) != tid)) rt_animated = true;
                        }
                    }
                    if (rt_only || hero_proxy) continue;       // world geometry and hero shadow proxies: records only
                    const bool two_sided = !opt.exact565 && opaque_world_two_sided(
                        *g, ds, authored_lightmap, t0 && t0->valid && t0->opaque);
                    bool pn_this = false;
                    if (!displace_this && opt.geometry_detail >= 3 && !opt.exact565 && hs_pn && ds_pn && pn_budget > 0 &&
                        !prop && !backdrop && ds.zwrite && !water_batch && !ocean_batch && !gm.round && g->mesh_type != 7 && g->mesh_type != 9 &&
                        !(cb.flags & (F_SCREEN | F_PARTICLE | F_EXACT | F_HOST_GLOW | F_WATER | F_SOFT | F_GLOW_CARD)) &&
                        b.triangles >= 4 && b.triangles <= 4000) {
                        const float z = o.model_view[2] * b.center[0] + o.model_view[5] * b.center[1] + o.model_view[8] * b.center[2] + o.model_view[11];
                        if (z > 0.5f && z < 75.0f) { pn_this = true; --pn_budget; }
                    }
                    tess_mode = (displace_this && hs_disp && ds_disp) ? 1u : (pn_this ? 2u : 0u);
                    // Soft light shaft: translucent, bright, not water or glass (those kept the arcade blend, 20.1): fades against the scene depth
                    const Tex* submit_t0 = t0;
                    std::optional<Tex> soft_t0;      // the soft draws' texture holds, built only for those draws (a Tex is ~250 bytes)
                    if (soft_debug && soft_on && !ds.zwrite && material.cls == MaterialClass::kTransparentSurface && t0 && t0->valid)
                        std::fprintf(stderr, "SOFTDBG node 0x%08X lod 0x%08X type %d shade %u blend %u/%u alpha %.2f avg %.2f %.2f %.2f tris %zu c0 %.2f %.2f %.2f %.2f flags %08X\n", o.flags, o.lod_flags, g->mesh_type, gm.shade,
                                     ds.blend_src, ds.blend_dst, ds.c0[3], t0->avg[0], t0->avg[1], t0->avg[2], gm.batches.size(), ds.c0[0], ds.c0[1], ds.c0[2], ds.c0[3], cb.flags);
                    if (soft_on && !ds.zwrite && !rt_only && material.cls == MaterialClass::kTransparentSurface && t0 && t0->valid &&
                        !(cb.flags & (F_PARTICLE | F_SCREEN)) &&
                        g->mesh_type == 12 && (o.flags & 0x80000u)) {
                        // mesh type 12 with node flag 0x80000: the light-shaft quads (temple: 0x00081880, pre-lit). Other translucent draws
                        // (blob shadows type 2, decals and sprites type 9, faded world pieces type 7, lava glow type 12 without the flag) keep the arcade blend.
                        if (soft_depth_dirty) resolve_soft_depth(targets, dsv);
                        soft_t0.emplace(t0->shallow_copy()); soft_t0->mat_srv = kSrvSoftBlock; submit_t0 = &*soft_t0;
                        cb.flags |= F_SOFT; cb.matmap[0] = 0.0f;
                        ++stats.soft_draws;
                    }
                    // special_fx L1: emissive lift and soft depth fade of a recognised additive effect draw (spfx_core.inl)
                    std::optional<Tex> spfx_t0;
                    if (spfx.scanned && !rt_only && !(cb.flags & F_SOFT) && submit_t0 &&
                        spfx_batch(o_src.node, static_cast<uint32_t>(&b - gm.batches.data()), 0, ds, cb) && spfx.soft && cb.spfx[1] > 0.0f) {
                        if (soft_depth_dirty) resolve_soft_depth(targets, dsv);
                        spfx_t0.emplace(submit_t0->shallow_copy()); spfx_t0->mat_srv = kSrvSoftBlock; submit_t0 = &*spfx_t0;
                        cb.flags |= F_SOFT; cb.matmap[0] = 0.0f;
                    }
                    char_map_srv = char_srv;
                    if (weather_level) cb.rtpad[2] |= (tt.flags & TexNameTraits::kRainCard) ? kRainCardBit : (tt.flags & TexNameTraits::kRainRing) ? kRainRingBit : 0u;
                    bool soft_glow_no_zwrite = false;
                    if (glow_card) {
                        cb.flags |= F_GLOW_CARD; glow_overlay = true;
                        if (beacon_card) {
                            cb.rtpad[2] |= kBeaconCardBit;
                            cb.particle[0] = f.state.game_time;
                            cb.particle[1] = static_cast<float>(o.node & 0xFFFFu) * (1.0f / 65536.0f);
                        }
                    }
                    else if (!opt.exact565 && opt.gpu_fx > 0 && fx_active() && !fin_tid.second && (tt.fx_kind & 15u) == kFxFuse &&
                             ds.zwrite && ds.blend_src == 1 && ds.blend_dst == 5 && t0 && t0->valid && t0->cutout) {
                        // Jester/Hyena lit bomb sprite (BOMB/BOMB00..04): when the GPU fuse fire is active, clip the old 2D spark top half
                        // and semi-transparent halo so only the crisp opaque bomb body writes depth and G-buffer (no phantom transparent outline).
                        cb.rtpad[2] |= kBombFuseCutoutBit;
                    }
                    else if (!opt.exact565 && ds.zwrite && ds.blend_src == 1 && ds.blend_dst == 5 &&
                             t0 && t0->valid && !t0->opaque && t0->partial_share > 0.5f && t0->max_alpha < 180u) {
                        // Purely soft translucent glow cards on depth-writing meshes (e.g. Wizard lvl 50..90 / Sumner crystal staff glow quads,
                        // max alpha ~0.45): never write depth without owning the G-buffer, or RT/fog/GPU FX see a phantom depth box.
                        soft_glow_no_zwrite = true;
                    }
                    else if (rt_frame && !opt.exact565 && ds.zwrite && ds.blend_src == 1 && ds.blend_dst == 5 && t0 && t0->valid && t0->cutout) {
                        cb.rtpad[2] |= 0x80000000u; cutout_overlay = true;     // alpha-owned G-buffer (pso(), PSRT RT_CUTOUT_CARD)
                    }
                    if (ocean_batch) {
                        // ocean (scene_fluids.inl fluid_classify): opaque named water is not drawn in the opaque pass; the batch waits for the end of the
                        // opaque objects, when the picture and the depth hold whatever lies under the surface (the shore, the hull, posts), and is
                        // resolved by the ocean shader (PSWaterResolve, ocean_resolve). Its surface pass writes the depth the arcade draw would have written.
                        WaterBatch w;
                        w.ds = ds; w.cb = cb;
                        w.cb.flags |= F_WATER;
                        w.cb.relief[0] = static_cast<float>(water_level);
                        if (t0 && t0->valid) { w.t0 = t0->shallow_copy(); w.has_t0 = true; }
                        if (t1 && t1->valid) { w.t1 = t1->shallow_copy(); w.has_t1 = true; }
                        w.cull = !two_sided;
                        w.zw = true;
                        w.plane_y = water_plane_y(fluid_world, b);
                        w.count = b.count; w.first = b.first; w.vbase = static_cast<int32_t>(gm.vbase);
                        if (!mesh_screen_rect(gm, &o.model_view[0], xs, ys, cx, cy, v.near_z > 0 ? v.near_z : 1.0f, w.rect)) std::fill(w.rect, w.rect + 4, 0);
                        ocean_pending.push_back(std::move(w));
                        ++stats.ocean_batches;
                        char_map_srv = 0; tess_mode = 0;
                        glow_overlay = false; cutout_overlay = false;
                        continue;
                    }
                    if (fluid_k >= 2u && water_on && water_level >= 2) {
                        // ice and opaque water: also collected for the reflection resolve (flush_water, solid run), drawn into the water targets at the end of the objects
                        WaterBatch w;
                        w.ds = ds; w.cb = cb;
                        w.cb.flags |= F_WATER;
                        w.cb.relief[0] = static_cast<float>(water_level);
                        if (t0 && t0->valid) { w.t0 = t0->shallow_copy(); w.has_t0 = true; }
                        if (t1 && t1->valid) { w.t1 = t1->shallow_copy(); w.has_t1 = true; }
                        w.cull = !two_sided;
                        w.count = b.count; w.first = b.first; w.vbase = static_cast<int32_t>(gm.vbase);
                        if (!mesh_screen_rect(gm, &o.model_view[0], xs, ys, cx, cy, v.near_z > 0 ? v.near_z : 1.0f, w.rect)) std::fill(w.rect, w.rect + 4, 0);
                        ice_pending.push_back(std::move(w));
                    }
                    // Depth-writing alpha-blended cut-out cards (trees, willows, fences: blend 1/5, z write, atest 0) pass every
                    // texel with alpha >= 1/255, so the near-empty part of the quad still writes depth and cuts the haze/shafts
                    // behind it into hard rectangles. Texels under 8/255 add at most 3% colour; dropping them removes the box.
                    DrawState card_ds = ds;
                    if (soft_glow_no_zwrite) card_ds.zwrite = false;
                    if (!glow_card && !opt.exact565 && card_ds.zwrite && card_ds.blend_src == 1 && card_ds.blend_dst == 5 && t0 && t0->valid && t0->cutout &&
                        card_ds.atest_ref < 8)
                        card_ds.atest_ref = 8;
                    if (slime_level && !rt_only) slime_batch(ram, o, *g, card_ds, cb, t0);   // living slime card (scene_slime.inl)
                    if (rt_frame && !rt_applied && (material_id == 7u || material_id == 8u || (character_level > 0 && (cb.rtpad[0] & kCharFlag) != 0u)))
                        rt_has_ssr_surface = true;
                    solid_draw = solid_ok(card_ds, cb, submit_t0);
                    const bool submitted = submit(card_ds, cb, submit_t0, (cb.flags & F_ALPHA_MASK1) ? mask_t1 : t1, !two_sided, fog_on);
                    glow_overlay = false; cutout_overlay = false;
                    char_map_srv = 0;
                    if (audit_on())
                        audit("B %08X %zu %d %s %s tex%d blend %u/%u z%d atest %u cls %s fl %08X x %.4f y %.4f r %.1f zv %.1f bright %d key %016llx rtc %u place %.3f late %d soft %.2f prof %u\n", o.node, static_cast<size_t>(&b - gm.batches.data()), g->mesh_type,
                              audit_tex_name(ram, tid), submitted ? "drawn" : "submit_fail", (t0 && t0->valid) ? 1 : 0, ds.blend_src, ds.blend_dst, ds.zwrite ? 1 : 0, ds.atest_ref,
                              material_class_name(material.cls), o.flags, (ac[0] / std::max(ac[2], 1.0f) * xs + cx) / (game_w), (ac[1] / std::max(ac[2], 1.0f) * ys + cy) / 384.0f,
                              o.radius * xs / std::max(ac[2], 1.0f), ac[2], static_cast<int>(o.bright), static_cast<unsigned long long>(t0 ? t0->pack_key : 0),
                              cb.rtclass, cb.place.mul ? cb.place.fraction() * 4.0f : (cb.rtpad[2] & relight::kKeepBit) ? -1.0f : 0.0f, rt_frame && k >= rt_split ? 1 : 0, t0 ? t0->partial_share : 0.0f, t0 && t0->mat_srv ? t0->mat.profile : 0u);
                    if (!submitted) { tess_mode = 0; break; }
                    if (water_on && card_ds.zwrite && !backdrop && !fluid_k && !(cb.flags & (F_SCREEN | F_PARTICLE | F_WATER | F_HOST_GLOW))) {
                        if (!recorded_for_mirror) { mirror_submitted.insert(o.node); recorded_for_mirror = true; }
                        remember_mirror_draw(b.count, b.first, draw_vbase, draw_vb, !two_sided);
                        if (g->mesh_type == 7 && !draw_vb && !(cb.rtpad[0] & (1u << 25)))
                            mirror_draws.back().bounds = mirror_bounds(b.center, b.mirror_extent, o.model_view);
                    }
                    const bool draw_patch = tess_mode != 0;
                    tess_mode = 0;
                    if (draw_patch) {
                        set_primitive_topology(D3D_PRIMITIVE_TOPOLOGY_3_CONTROL_POINT_PATCHLIST);
                        bind_vb(draw_vb);
                        cmd->DrawIndexedInstanced(b.count, 1, b.first, draw_vbase, 0);
                        ++stats.displaced_draws;
                        // Back to triangle lists at once: the draws that follow (hero_draw, gore, hub, mirror and water passes
                        // through submit()) bind triangle PSOs and do not set a topology, and a PATCHLIST IA with a PSO
                        // without hull shader is an invalid pair (dropped draw or device removal).
                        set_primitive_topology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
                    } else {
                        set_primitive_topology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
                        bind_vb(draw_vb);
                        cmd->DrawIndexedInstanced(b.count, 1, b.first, draw_vbase, 0);
                    }
                    if (refraction) refraction_copy_at = draw_count;
                    stats.triangles += b.count / 3;
                }
                if (rt_inst && rt_recs.size() == gm.batches.size()) {
                    bool ok = rt->has_mesh(g);
                    if (!ok) { const auto r0 = std::chrono::steady_clock::now(); ok = rt->add_mesh(g, gm.vbase, gm.vertex_count, rt_batches); prof_rt_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - r0).count(); ++prof_rt_meshes; }
                    bool cut = false;
                    for (const auto& r : rt_recs) cut = cut || r.tint[3] > 0.0f;
                    float rows[3][4];
                    rows_from(o.model_view, rows);
                    if (ok) rt->add_instance(g, rows, rt_recs.data(), static_cast<uint32_t>(rt_recs.size()), cb_class_mask(rt_recs), cut);
                    if (ok && world_mode > 0) rt_world_remember(o, g, cut, rt_only);
                    if (ok && rt_churn_on) rt_keys.push_back(o.node);
                    if (ok && !rt_only && !(world_mode > 0 && f.rt_world) && rt_ghosts.size() < 4096) {
                        // remember it as a possible off-screen caster; "still" counts sightings at an unchanged placement
                        RtGhost& gh = rt_ghosts[(static_cast<uint64_t>(o.node) << 32) | o.generation];
                        const Mat34 w = mat_concat(v.cam_matrix, o.model_view);
                        float d = 0.0f;
                        for (int k = 0; k < 12; ++k) d = std::max(d, std::fabs(w[k] - gh.world[k]) / (k >= 9 ? std::max(1.0f, std::fabs(w[k])) : 1.0f));
                        gh.still = (gh.mesh == g && d < 1e-3f) ? gh.still + 1 : 0;
                        gh.mesh = g; gh.world = w; gh.recs = rt_recs; gh.mask = cb_class_mask(rt_recs); gh.cut = cut; gh.last_seen = rt_frame_no;
                    }
                } else if (rt_shadow_obj && rt_recs.size() == gm.batches.size()) {
                    // Translucent shadow occluder: a shadow-only instance in mask group 8; tint.w = 2 marks it translucent so
                    // the soft shadow ray lets a share of the light through (trace_visibility_soft). The object is still drawn
                    // blended after the composite; only its shadow joins the ray-traced scene.
                    bool ok = rt->has_mesh(g);
                    if (!ok) { const auto r0 = std::chrono::steady_clock::now(); ok = rt->add_mesh(g, gm.vbase, gm.vertex_count, rt_batches); prof_rt_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - r0).count(); ++prof_rt_meshes; }
                    if (ok) {
                        for (auto& r : rt_recs) r.tint[3] = std::max(r.tint[3], 2.0f);
                        float rows[3][4];
                        rows_from(o.model_view, rows);
                        rt->add_instance(g, rows, rt_recs.data(), static_cast<uint32_t>(rt_recs.size()), 8u /* translucent */, true);
                    }
                }
            }
            exit_soft_depth_ro();
            set_primitive_topology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            if (rt_frame && !rt_applied) { gore_solid_pass(); prof_mark("before_rt"); rt_apply(ram, f, prev, vp, v, targets, dsv, jx, jy); prof_mark("rt_apply"); }
            if (pass_on && !rt_frame && !fx_decals_done) gpu_mark("rt_begin");
            flush_water(mirror_view, targets, dsv, fog_on);
            flush_water(mirror_view, targets, dsv, fog_on, false, true);
            flush_water(mirror_view, targets, dsv, fog_on, true);
            if (!fx_decals_done) { fx_decals_done = true; gore_solid_pass(); fx_decals(f, v, jx, jy, targets, dsv); spfx_stage(gdl::spfx::kStageAfterOpaque, targets, dsv); if (pass_on) gpu_mark("decals"); }
            if (sky && !sky_done) { sky_aerial_apply(v, vp, targets, dsv); if (pass_on) gpu_mark("sky_aerial"); }
            gore_pass();     // no translucent object this frame: still before the polygon list (trails) and particles

            hero_light_finish(fc, vp, targets, dsv);
            draw_sprites(-1.0f);
            hero_sparks(v,wide_dx);

            gpu_mark("objects");
            // ---- polygon list (world-space fans, view matrix only)
            for (const Poly& p : f.polys) {
                if (p.count < 3) continue;
                Tex poly_hold;
                const Tex& t0 = texture_ref(ram, p.tex, poly_hold);
                const float big = static_cast<float>(std::max(t0.w, t0.h));
                uint32_t first = 0;
                Vertex* vv = dyn(static_cast<uint32_t>(p.count - 2) * 3, first);
                if (!vv) break;
                Vertex fan[128];
                for (int k = 0; k < p.count; ++k) {
                    const PolyVertex& q = f.poly_vertices[p.first_vertex + k];
                    Vertex& vertex = fan[k];
                    vertex = {};
                    mat_xform(v.view_matrix, q.pos, vertex.pos);
                    mat_xform(pv.view_matrix, q.pos, vertex.nrm);
                    vertex.uv[0] = q.uv[0] * big / (256.0f * std::max<uint32_t>(t0.w, 1u));
                    vertex.uv[1] = q.uv[1] * big / (256.0f * std::max<uint32_t>(t0.h, 1u));
                }
                for (int k = 1; k + 1 < p.count; ++k) { *vv++ = fan[0]; *vv++ = fan[k]; *vv++ = fan[k + 1]; }
                if (opt.exact565) copy_destination();
                bind_vb(1);
                DrawCB cb{};
                cb.flags = F_SCREEN | F_WORLD_FAN;
                if (opt.depth_bias && ram.ok(p.header, 0x10) && ram.ok(v.address, 0xCA))
                    cb.zbias = static_cast<int16_t>(ram.u16(v.address + 0xC8) + ram.u16(p.header + 0x0C));
                cb.tint[0] = cb.tint[1] = cb.tint[2] = 1.0f;
                const DrawState poly_ds = poly_state(p.colour, p.alpha);
                if (spfx.scanned) spfx_batch(0, static_cast<uint32_t>(&p - f.polys.data()), 1, poly_ds, cb);   // special_fx L1 (trails)
                if (!submit(poly_ds, cb, &t0, nullptr, false, fog_on)) break;
                cmd->DrawInstanced(static_cast<UINT>(p.count - 2) * 3, 1, first, 0);
                ++stats.polys;
                if (audit_on()) audit("Y %08X %s %d\n", p.header, audit_tex_name(ram, p.tex), static_cast<int>(p.count));
            }

            gpu_mark("polys");
            // ---- particle systems: one triangle per particle, as MBDrawPsys sends them
            if (opt.particles) {
                bool lo_open = false;       // an arcade-grid smoke pass is collecting consecutive multiply systems
                no_motion = true;           // particles never own the motion vector of a pixel (docs/upscalers.md 12)
                previous_particles.clear();
                if (prev) {
                    previous_particles.reserve(prev->psys.size());
                    // Reuse contiguous storage instead of allocating a hash node per system
                    // on every frame. Index breaks ties so duplicate keys keep the first slot.
                    for (size_t j=0;j<prev->psys.size();++j)
                        previous_particles.emplace_back(prev->psys[j].psys,j);
                    std::sort(previous_particles.begin(),previous_particles.end());
                }
                for (const ParticleSystem& ps : f.psys) {
                    if (ps.evaluator == 255 || ps.particle_count == 0) continue;
                    const uint32_t tid = record_tid(ram, ps.texture_record, st.model_count);
                    Tex ps_hold;
                    Tex t0 = texture_ref(ram, tid, ps_hold).shallow_copy();
                    t0.clamp_s = t0.clamp_t = true;                 // preset 0x8C2410C8: clamp S and T
                    const float big = static_cast<float>(std::max(t0.w, t0.h));
                    const float us = big / (256.0f * std::max<uint32_t>(t0.w, 1u)), vs_ = big / (256.0f * std::max<uint32_t>(t0.h, 1u));
                    const ParticleSystem* previous = nullptr;
                    const auto previous_it = std::lower_bound(previous_particles.begin(),previous_particles.end(),
                        std::pair<uint32_t,size_t>{ps.psys,0});
                    if (previous_it != previous_particles.end() && previous_it->first==ps.psys)
                        previous = &prev->psys[previous_it->second];
                    bool indexed = false;
                    DrawState ds = particle_state(ps.flags, ps.node_flags);
                    if (hands_in_view) ds.depth_test = true;
                    if (opt.debug_particles_write_depth) ds.zwrite = true;
                    const ParticleProfile profile = particle_profile(
                        ps, ps.particle_count ? f.particles.data() + ps.first_particle : nullptr,
                        ps.particle_count, ds.blend_src, ds.blend_dst);
                    uint32_t first = 0, n = 0;
                    Vertex* vv = dyn(ps.particle_count * 3, first);
                    if (!vv) break;
                    for (uint32_t k = 0; k < ps.particle_count; ++k) {
                        const Particle& q = f.particles[ps.first_particle + k];
                        float c[3];
                        mat_xform(v.view_matrix, q.pos, c);
                        if (c[2] < 10.0f) continue;
                        const float oow = 1.0f / c[2];
                        const float sx = c[0] * oow * xs + cx, sy = c[1] * oow * ys + cy, r = oow * q.size;
                        // previous position: the same ring slot in the previous frame, else this position under the previous view
                        const float* wp = q.pos;
                        if (previous) {
                            if (!indexed) {
                                const ParticleSystem& pps = *previous;
                                if (++particle_serial == 0) { particle_slots.clear(); ++particle_serial; }
                                for (uint32_t j = 0; j < pps.particle_count; ++j) {
                                    const Particle& pq = prev->particles[pps.first_particle + j];
                                    if (pq.age != pq.age) continue;
                                    if (pq.slot >= particle_slots.size()) particle_slots.resize(size_t(pq.slot) + 1);
                                    PreviousParticleSlot& slot = particle_slots[pq.slot];
                                    const PreviousParticleMatch match{pq.age, &pq};
                                    // Running age minima are exactly the entries that can be the first match;
                                    // they decrease in scan order and are therefore binary-searchable.
                                    if (slot.serial != particle_serial) {
                                        slot.serial = particle_serial;
                                        slot.first = match;
                                        slot.later.clear();
                                    }
                                    else {
                                        const float last_age = slot.later.empty() ? slot.first.age : slot.later.back().age;
                                        if (pq.age < last_age) slot.later.push_back(match);
                                    }
                                }
                                indexed = true;
                            }
                            if (q.age == q.age) {
                                if (q.slot < particle_slots.size() && particle_slots[q.slot].serial == particle_serial) {
                                    const PreviousParticleSlot& slot = particle_slots[q.slot];
                                    const PreviousParticleMatch* match = nullptr;
                                    if (slot.first.age <= q.age) match = &slot.first;
                                    else {
                                        const auto match_it = std::lower_bound(
                                            slot.later.begin(), slot.later.end(), q.age,
                                            [](const PreviousParticleMatch& candidate, float age) { return candidate.age > age; });
                                        if (match_it != slot.later.end()) match = &*match_it;
                                    }
                                    if (match) wp = match->particle->pos;
                                }
                            }
                        }
                        float pc[3];
                        mat_xform(pv.view_matrix, wp, pc);
                        const float poow = pc[2] > 1e-6f ? 1.0f / pc[2] : oow;
                        const float psx = pc[0] * poow * pxs + pcx, psy = pc[1] * poow * pys + pcy, pr = poow * q.size;
                        const float rgb[3] = {q.bgra[2] / 255.0f, q.bgra[1] / 255.0f, q.bgra[0] / 255.0f};
                        // particle_quality: the ring slot rides in the alpha attribute (a + 2 * slot; the vertex shader
                        // splits it) so that the decorative copies of the geometry shader have a seed per particle that
                        // stays with it from frame to frame
                        const float a = q.bgra[3] / 255.0f + (opt.particle_quality && !opt.exact565 ? 2.0f * static_cast<float>(q.slot & 4095u) : 0.0f);
                        screen_vertex(vv[n++], sx + r, sy + r, oow, 384.0f * us, 0.0f, psx + pr, psy + pr, rgb, a);
                        screen_vertex(vv[n++], sx, sy - r, oow, 128.0f * us, 512.0f * vs_, psx, psy - pr, rgb, a);
                        screen_vertex(vv[n++], sx - r, sy + r, oow, -128.0f * us, 0.0f, psx - pr, psy + pr, rgb, a);
                    }
                    bind_vb(1);
                    DrawCB cb{};
                    cb.flags = F_SCREEN | F_AFFINE | F_PARTICLE;
                    cb.tint[0] = cb.tint[1] = cb.tint[2] = 1.0f;
                    cb.particle[0] = static_cast<float>(static_cast<uint8_t>(profile.element)) + 1.0f;
                    cb.particle[1] = profile.energy;
                    cb.particle[2] = profile.seed;
                    cb.particle[3] = profile.motion;
                    const bool multiply = ds.blend_src == 2 && ds.blend_dst == 0;
                    if (n && out.particle_mask) mask_draws.push_back({first, n, ds, cb, t0});
                    const bool ratio = n && multiply && !opt.exact565 && opt.smoke == SmokeMode::kArcadeRatio;
                    if (lo_open && !ratio && n) { smoke_lo_end(targets, dsv, vp, v); lo_open = false; }
                    if (ratio) {
                        // exact ordered 5-6-5 path on the arcade grid; applied to the picture as a ratio
                        if (!lo_open) { smoke_lo_begin(v); lo_open = true; }
                        DrawCB c2 = cb;
                        c2.flags |= F_EXACT;
                        override_pso = ds.depth_test ? pso_lo_exact.get() : pso_lo_exact_noz.get();
                        const bool ok = smoke_lo_draw(vv, n, first, ds, c2, t0);
                        override_pso = nullptr;
                        if (!ok) break;
                    } else if (opt.exact565) {
                        // overlapping layers: one draw per particle with a fresh destination copy
                        for (uint32_t k = 0; k < n; k += 3) {
                            copy_destination();
                            DrawCB c2 = cb;
                            if (!submit(ds, c2, &t0, nullptr, false, fog_on)) break;
                            cmd->DrawInstanced(3, 1, first + k, 0);
                        }
                    } else if (n && opt.smoke == SmokeMode::kReplay && multiply) {
                        // stacked multiply layers: accumulate the layer count and log-sum in one pass,
                        // then replay the 5-6-5 recurrence per pixel (no per-particle target copies)
                        const D3D12_CPU_DESCRIPTOR_HANDLE acc = rtv(2);
                        cmd->OMSetRenderTargets(1, &acc, FALSE, &dsv);
                        cmd->ClearRenderTargetView(acc, zero, 0, nullptr);
                        override_pso = pso_accum.get();
                        const bool ok = submit(ds, cb, &t0, nullptr, false, false);
                        override_pso = nullptr;
                        if (!ok) { cmd->OMSetRenderTargets(n_targets, targets, FALSE, &dsv); break; }   // not the accumulation target for what follows
                        cmd->DrawInstanced(n, 1, first, 0);
                        smoke_resolve();
                        cmd->OMSetRenderTargets(n_targets, targets, FALSE, &dsv);
                        ++stats.smoke_passes;
                    } else if (n) {
                        if (!submit(ds, cb, &t0, nullptr, false, fog_on)) break;
                        cmd->DrawInstanced(n, 1, first, 0);
                    }
                    stats.particles += n / 3;
                    if (audit_on()) audit("P %08X %s element %d count %u drawn %u blend %u/%u z%d\n", ps.psys, audit_tex_name(ram, tid), static_cast<int>(profile.element), ps.particle_count, n / 3, ds.blend_src, ds.blend_dst, ds.zwrite ? 1 : 0);
                }
                if (lo_open) smoke_lo_end(targets, dsv, vp, v);
                no_motion = false;
            }
        }

        gpu_mark("particles");
        if (opt.three_d) fx_particles(f, v, jx, jy, targets, dsv);
        if (pass_on) gpu_mark("fx_particles");
        if (opt.three_d) pfx_draw(f, v, jx, jy, targets, dsv);
        if (pass_on) gpu_mark("pickup_fx");
        if (opt.three_d) spfx_stage(gdl::spfx::kStageAfterParticles, targets, dsv);
        gpu_mark("gpu_fx");
        // realm-select hub atmosphere: GDL_SCENE_REALM_HUB_FX=0 off, 1 on; default with the realm-atmosphere enhancement
        if (opt.three_d && !opt.exact565 && realm_hub::hub_state(f.state.game_state) &&
            (realm_hub::env_gate() > 0 || (realm_hub::env_gate() < 0 && (opt.enhancements & kRealmAtmosphere)))) {
            realm_hub_pass(ram, f, v, pv, xs, ys, cx, cy, pxs, pys, pcx, pcy, targets, dsv, hub_sky_early_ ? ~(1u << realm_hub::kSkyAlpha) : ~0u);
            exit_soft_depth_ro();
        }
        hub_built_ = hub_sky_early_ = hub_ring_seen_ = false;
        if (pass_on) gpu_mark("realm_hub");
        if (opt.three_d) clear_hud_band(v, clear, dsv);
        if (!rt_frame && opt.three_d) contact_screen_space(ram, f, prev, v, vp, targets, dsv, jx, jy);
        if (!rt_frame && opt.three_d) living_fog_screen_space(ram, f, prev, v, vp, targets, dsv, jx, jy);   // living fog without ray tracing (scene_volume.inl)
        gpu_mark("contact_ss");
        if (opt.three_d) spfx_stage(gdl::spfx::kStagePostScene, targets, dsv);
        // [exposure] auto exposure: meter, tone curve and the bloom of real intensities take the place of the emissive bloom
        const bool exposed = opt.three_d && exposure_apply(fc.gam, f, prev, v, vp, targets, dsv);
        if (bloom_on && opt.three_d && !exposed) {
            bloom_pass(v, vp);
            // bloom_pass leaves the colour target alone bound with no depth view; the HUD and text draws that follow use pipeline
            // states with a depth format (D3D12 debug layer: DrawInstanced error, one per blit), so bind the main pass again
            cmd->OMSetRenderTargets(n_targets, targets, FALSE, &dsv);
        }
        gpu_mark("bloom");
        // Skin-masked Jimenez SSSSS + Per-Realm SDR Cinematic Color Grading (before 2D HUD so menus/HUD stay 100% untouched)
        if (grade_pass.ready && opt.three_d && !opt.exact565 && (st.game_state == 0x400fu || st.game_state == 0x400bu)) {
            const bool sssss_on = character_level >= 2 && rt_frame && opt.msaa == 1 && material.get() != nullptr;
            const float gstr = color_grading_level >= 2 ? 1.0f : (color_grading_level == 1 ? 0.50f : 0.0f);
            if (sssss_on || gstr > 0.001f) {
                // the widest read is the skin scattering's outer ring: 3.0 x 1.15 pixels at 720 lines (scene_grade.h)
                copy_destination_for_read(static_cast<int>(std::ceil(3.45f * static_cast<float>(opt.height) / 720.0f)) + 2);
                D3D12_RESOURCE_BARRIER gb[2];
                if (sssss_on) {
                    gb[0] = transition(material.get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
                    gb[1] = transition(depth.get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
                    cmd->ResourceBarrier(2, gb);
                }
                const uint32_t realm_id = ram.ok(0x8021CE90u) ? ram.u32(0x8021CE90u) : 0u;
                const RealmGradeProfile gp = realm_grade_profile(realm_id);
                GradeCB gcb{};
                gcb.rt[0] = static_cast<float>(opt.width); gcb.rt[1] = static_cast<float>(opt.height);
                gcb.rt[2] = 1.0f / static_cast<float>(opt.width); gcb.rt[3] = 1.0f / static_cast<float>(opt.height);
                gcb.cfg[0] = gstr; gcb.cfg[1] = sssss_on ? 1.0f : 0.0f;
                gcb.cfg[2] = v.near_z > 0.0f ? v.near_z : 1.0f; gcb.cfg[3] = gp.vignette;
                gcb.shd[0] = gp.shadow[0]; gcb.shd[1] = gp.shadow[1]; gcb.shd[2] = gp.shadow[2]; gcb.shd[3] = gp.contrast;
                gcb.hlt[0] = gp.highlight[0]; gcb.hlt[1] = gp.highlight[1]; gcb.hlt[2] = gp.highlight[2]; gcb.hlt[3] = gp.saturation;
                gcb.ext[0] = gp.depth; gcb.ext[1] = gp.black; gcb.ext[2] = gp.vibrance; gcb.ext[3] = 0.0f;
                uint32_t gw[4] = {0, 0, opt.width, opt.height};
                pane_window(gw);                                // split screen: only the pane's rectangle is shown (and copied)
                const D3D12_RECT gsc{static_cast<LONG>(gw[0]), static_cast<LONG>(gw[1]), static_cast<LONG>(gw[2]), static_cast<LONG>(gw[3])};
                grade_pass.draw(cmd.get(), targets[0], srv_gpu(kSrvDst),
                                srv_gpu(sssss_on ? kSrvMaterial : kSrvWhite),
                                srv_gpu(sssss_on ? kSrvDepth : kSrvWhite), vp, gsc, gcb);
                if (sssss_on) {
                    std::swap(gb[0].Transition.StateBefore, gb[0].Transition.StateAfter);
                    std::swap(gb[1].Transition.StateBefore, gb[1].Transition.StateAfter);
                    cmd->ResourceBarrier(2, gb);
                }
                set_graphics_root_signature(root.get());
                cmd->SetGraphicsRootConstantBufferView(1, fx->cb_frame->GetGPUVirtualAddress());
                set_graphics_root_descriptor_table(4, kSrvDst);
                cmd->OMSetRenderTargets(n_targets, targets, FALSE, &dsv);
                cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            }
        }
        gpu_mark("grade");
        // ---- 2D: HUD blit lists, movie, text (MBDrawBlit 0x800ACBFC placement)
        gdl::movies::renderer_heartbeat_ms.store(gdl::movies::now_ms(), std::memory_order_relaxed);   // HD movies: drawn here, not by the overlay
        const bool layer = out.layer2d != 0 && !opt.exact565;
        // the layer on a grid of its own (the arcade grid): its width in game pixels is its width in texels
        const bool layer_grid = layer && opt.layer_width && opt.layer_height && (opt.layer_width != opt.width || opt.layer_height != opt.height);
        const float layer_game_w = layer_grid ? static_cast<float>(opt.layer_width) * 384.0f / static_cast<float>(opt.layer_height) : game_w;
        const float layer_x = game_w / layer_game_w;                                   // the vertex shader divides by game_w
        // Centre of the 512-pixel HUD in the layer. Whole game pixels on the arcade grid (384 rows), exact otherwise: at an
        // output-resolution layer an odd height gives a layer_game_w a hair under 512 and the floor moved the whole HUD
        // one game pixel (about two screen pixels at 1080p) to the left (docs/pc_graphics_options.md "HUD centring").
        const float anchor_centre = layer_grid ? (opt.layer_height == 384 ? std::floor((layer_game_w - 512.0f) * 0.5f) : (layer_game_w - 512.0f) * 0.5f) : wide_dx;
        if (layer_grid) {
            const D3D12_VIEWPORT lvp{0, 0, static_cast<float>(opt.layer_width), static_cast<float>(opt.layer_height), 0, 1};
            const D3D12_RECT lr{0, 0, static_cast<LONG>(opt.layer_width), static_cast<LONG>(opt.layer_height)};
            cmd->RSSetViewports(1, &lvp);
            cmd->RSSetScissorRects(1, &lr);
        }
        if (layer) {
            // 2D layer of its own, at output resolution, to be composited after an upscaler
            const D3D12_CPU_DESCRIPTOR_HANDLE lt{out.layer2d};
            const uint32_t lw = layer_grid ? opt.layer_width : opt.width, lh = layer_grid ? opt.layer_height : opt.height;
            if (!layer_depth || layer_depth_w != lw || layer_depth_h != lh) {
                D3D12_CLEAR_VALUE dv{}; dv.Format = kDepth; dv.DepthStencil.Depth = 0.0f;
                layer_depth = committed(tex_desc(lw, lh, kDepth, 1, 1, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_DEPTH_WRITE, &dv, "2D layer depth");
                D3D12_DEPTH_STENCIL_VIEW_DESC ld{}; ld.Format = kDepth; ld.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
                device->CreateDepthStencilView(layer_depth.get(), &ld, dsv_at(2));
                layer_depth_w = lw; layer_depth_h = lh;
            }
            const D3D12_CPU_DESCRIPTOR_HANDLE ldsv = dsv_at(2);
            cmd->OMSetRenderTargets(1, &lt, FALSE, &ldsv);
            cmd->ClearRenderTargetView(lt, zero, 0, nullptr);
            cmd->ClearDepthStencilView(ldsv, D3D12_CLEAR_FLAG_DEPTH, 0.0f, 0, 0, nullptr);
            override_pso = pso_layer.get();
        }
        if (opt.hud && !f.blits.empty()) {
            if (!layer_grid) set_scissor(false, v);
            // Panel item icons (the 16 x 16 key / potion / gem-key slots, HUD y 44..60 under the health bar) go last and
            // opaque: in play they were seen faded under the panel art (user 2026-11-28), and nothing in the HUD belongs
            // over them.
            std::vector<uint32_t>& blit_order = blit_order_scratch;   // member scratch: capacity kept across frames
            std::vector<uint32_t>& item_icons = item_icons_scratch;
            blit_order.clear();
            item_icons.clear();
            blit_order.reserve(f.blits.size());
            // Pick-up cards (PickupPopupsUpdate, src/game/pickups_hud.c: 24 slots at 0x8021E070, stride 0x20, states
            // 1..4 create / rise / hold / sink, blits icon +0x14, extra +0x18, label +0x1C) slide up over a player's
            // plate: they go after everything else of the HUD (panel item icons, relaid numbers, the Kills tally,
            // turbo cues), so nothing of the plate shows through them.
            std::array<uint32_t, 72> popup_blits{};
            size_t popup_count = 0;
            for (uint32_t slot = 0; slot < 24; ++slot) {
                const uint32_t pp = 0x8021E070u + slot * 0x20u;
                const int32_t pstate = ram.i32(pp);
                if (pstate < 1 || pstate > 4) continue;
                for (uint32_t field : {0x14u, 0x18u, 0x1Cu})
                    if (const uint32_t a = ram.u32(pp + field)) popup_blits[popup_count++] = a;
            }
            popup_order.clear();
            for (uint32_t i = 0; i < f.blits.size(); ++i) {
                const BlitRecord& b = f.blits[i];
                if (popup_count && b.address != 0 &&
                    std::find(popup_blits.begin(), popup_blits.begin() + popup_count, b.address) != popup_blits.begin() + popup_count) {
                    popup_order.push_back(i);
                    continue;
                }
                TextureDesc dd;
                const int ytop_hud = 383 - (b.y < 0 ? -b.y : b.y);
                const bool icon = b.cls == kBlitHud && tsrc && tsrc->describe(ram, b.tex, dd) && dd.width == 16 && dd.height == 16 &&
                                  ytop_hud >= 52 && ytop_hud <= 68 && b.x >= 0 && b.x < 512;
                (icon ? item_icons : blit_order).push_back(i);
            }
            const size_t first_icon = blit_order.size();
            blit_order.insert(blit_order.end(), item_icons.begin(), item_icons.end());
            const size_t first_popup = blit_order.size();
            blit_order.insert(blit_order.end(), popup_order.begin(), popup_order.end());
            // HelpMessageShow (missiles.c) sizes a 64x32 scroll to the text.
            // Long one-line messages need taller paper and unstretched ends.
            const BlitRecord* help = nullptr;
            float help_height = 0.0f, help_bottom = 0.0f, help_top = 0.0f, help_text_shift = 0.0f;
            const bool hd_paper = hud_hd_on() && gdl::textures::hud_enabled.load() &&
                gdl::textures::index(true)->files.count("09d7aa2f998b5f85");
            const uint32_t title_paper = hd_paper && st.game_state == 0x400fu ? ram.u32(0x8019253Cu) : 0; // G_CAM_OVERLAY_BLIT
            const uint32_t continue_paper = hd_paper && st.game_state == 0x4013u ? ram.u32(0x801524F8u) : 0; // G_CONTINUE_BOX
            if (hd_paper && st.game_state == 0x400fu && ram.u32(0x8021D09Cu) != 0) { // G_HELP_ACTIVE
                const uint32_t slot = ram.u32(0x8021D0B4u); // G_HELP_BLIT_SLOT
                const uint32_t address = slot < 4 ? ram.u32(0x80234D10u + slot * 4u) : 0; // G_HELP_BLITS
                for (const BlitRecord& blit : f.blits) {
                    if (!address || blit.address != address || blit.cls != kBlitHud || blit.w < 80 || blit.h < 16) continue;
                    help = &blit;
                    help_top = 383.0f - std::abs(static_cast<float>(blit.y));
                    help_bottom = help_top - blit.h;
                    const bool level_up = ram.u32(0x8021D0B8u) == 0x65u; // G_HELP_MSG = HELP_MSG_LEVEL_UP
                    const float minimum = level_up ? 52.0f : 0.0f;
                    help_height = std::max({float(blit.h), minimum, std::min(56.0f, std::round(blit.w / 6.4f))});
                    const float extra = help_height - blit.h;
                    if (extra > 0.0f) {
                        const float top = std::clamp(help_top + extra * 0.5f, 79.0f + help_height, 381.0f);
                        help_text_shift = top - help_top - extra * 0.5f;
                    }
                    break;
                }
            }
            const uint32_t help_colour = help ? ram.u32(0x8021D0BCu) & 0xFFFFFFu : 0; // G_HELP_COLOUR
            // In the English hub, MapLevelTitle queues its heading at y = 10 and
            // its localized secondary line at y = 0x90. Only replace a heading
            // when the game's own heading glyphs are present.
            const bool stage_select = st.game_state == 0x400cu && hud_hd_on();
            const uint32_t stage_phase = stage_select ? ram.u32(0x8021D05Cu) : 0; // CS_MAP_D05C
            // MapScreenUpdate steps CS_MAP_LEVEL after it has queued the old level's text, so on the step frame
            // the glyphs still belong to the previous level. While choosing (phase 2) the text exists only with
            // the camera at the level's yaw; elsewhere a change of level is one frame ahead of its text.
            static uint32_t stage_seen = ~0u, stage_held = ~0u, stage_seen_phase = ~0u;
            uint32_t stage = stage_select ? ram.u32(0x8021D064u) : 0; // CS_MAP_LEVEL
            if (stage_select) {
                const uint32_t raw = stage;
                if (stage_phase == 2) {
                    if (stage_held >= 12 || ram.u32(0x80237DDCu) == ram.u32(0x8021D068u)) stage_held = raw; // CS_CAM_YAW == CS_MAP_YAW
                    stage = stage_held;
                } else {
                    if (stage_seen_phase == stage_phase && stage_seen < 12 && stage_seen != raw) stage = stage_seen;
                    stage_held = raw;
                }
                stage_seen = raw; stage_seen_phase = stage_phase;
            } else {
                stage_seen = stage_held = stage_seen_phase = ~0u;
            }
            const bool english_title = stage_select && stage < 12 && ram.u32(0x8021CBFCu) == 0;
            const Tex* stage_title = english_title ? stage_hud_art(static_cast<int>(stage)) : nullptr;
            const Tex* stage_plate = stage_select ? stage_hud_art(12) : nullptr;
            // The settled realm menu prints 0x9A; the intro and rune gate use that row for different text.
            const bool difficulty_row = english_title && stage_phase == 2;
            const uint32_t difficulty = difficulty_row ? ram.u32(0x8015585Cu + stage * 0x24u) : 4; // CsLevel::realm
            const Tex* stage_difficulty = difficulty < 4 ? stage_hud_art(13 + static_cast<int>(difficulty)) : nullptr;
            // The text capture stores the guest queue slot in each glyph's owner. Match the complete
            // localized string so progress-dependent rune wording and the other language keep their own fallbacks.
            const bool english = ram.u32(0x8021CBFCu) == 0; // G_TEXT_LANGUAGE
            std::array<const scene::TextRun*, 300> captured_text_runs{};
            const bool have_captured_text = !f.text_runs.empty();
            for (const scene::TextRun& tr : f.text_runs)
                if (tr.owner < captured_text_runs.size()) captured_text_runs[tr.owner] = &tr;
            const Tex* boss_art = nullptr;
            int boss_owner = -1;
            float boss_growth = 0.0f;
            if (english && st.game_state == 0x400fu && hud_hd_on() && ram.u32(0x80192604u) > 0) {
                // Entrance level IDs and the arcade headings queued by camera_view.c::title_scroll.
                static constexpr struct { uint32_t level; std::string_view heading; int image; } bosses[] = {
                    {0x105, "Chimera", 24}, {0x205, "Dragon", 25}, {0x304, "Genie", 26},
                    {0x404, "Spider", 27}, {0x501, "Altar", 28}, {0x601, "Throne", 29},
                    {0x704, "Lich", 30}, {0x803, "Citadel", 31}, {0x904, "Yeti", 32},
                    {0xa05, "Wraith", 33}, {0xb04, "Fiend", 34},
                };
                const uint32_t level = ram.u32(0x8021CBE8u);
                for (const auto& boss : bosses) {
                    if (boss.level != level) continue;
                    for (const auto& glyph : f.blits) {
                        // Only the entrance heading (TextPrintfScaled at y = 0x30 - 16 * scale, top band); the status
                        // bar shows the same level name and must keep its own lettering.
                        if (glyph.cls != kBlitText || glyph.owner >= 300 || std::abs(static_cast<int>(glyph.y)) > 96) continue;
                        if (have_captured_text) {
                            if (!captured_text_runs[glyph.owner] || captured_text_runs[glyph.owner]->text != boss.heading) continue;
                        } else {
                            const uint32_t text = ram.u32(0x802053C8u + glyph.owner * 0x2Cu + 0xCu);
                            if (!ram.ok(text, boss.heading.size() + 1) || ram.u8(text + boss.heading.size()) != 0) continue;
                            size_t n = 0;
                            while (n < boss.heading.size() && ram.u8(text + n) == boss.heading[n]) ++n;
                            if (n != boss.heading.size()) continue;
                        }
                        boss_owner = glyph.owner;
                        boss_art = stage_hud_art(boss.image);
                        boss_growth = std::clamp(ram.f32(0x80192540u) * 0.5f, 0.0f, 1.0f);
                        break;
                    }
                    break;
                }
            }
            const bool objective_row = title_paper && english;
            const bool rune_row = stage_select && english && stage_phase == 9;
            const bool journey_row = stage_select && english && stage_phase == 0;
            const Tex* message_art = nullptr;
            int message_owner = -1;
            if (objective_row || rune_row || journey_row) {
                constexpr const char* messages[] = {
                    "FIND BOTH RUNE STONES", "FIND THE RUNE STONE", "FIND THE REMAINING RUNE STONE",
                    "SHOTS NOW STUN OTHER PLAYERS", "GRAB GOLD BEFORE TIME RUNS OUT", "FIND THE EXIT",
                    "SELECT A JOURNEY",
                };
                const int first = objective_row ? 3 : journey_row ? 6 : 0;
                const int end = journey_row ? 7 : first + 3;
                for (const BlitRecord& glyph : f.blits) {
                    if (glyph.cls != kBlitText || glyph.owner >= 300) continue;
                    const int y = std::abs(static_cast<int>(glyph.y));
                    if (objective_row ? y < 80 || y > 115 || (glyph.colour & 0xffffffu) != 0x160c03u : y != 0x90)
                        continue;
                    if (have_captured_text) {
                        const scene::TextRun* tr = captured_text_runs[glyph.owner];
                        if (!tr || tr->text.empty()) continue;
                        const std::string_view actual(tr->text);
                        for (int i = first; i < end; ++i) {
                            const std::string_view expected(messages[i]);
                            const bool same = journey_row
                                ? (actual.size() <= expected.size() && expected.substr(0, actual.size()) == actual)
                                : (actual == expected);
                            if (!same) continue;
                            message_art = stage_hud_art(17 + i);
                            message_owner = glyph.owner;
                            break;
                        }
                    } else {
                        const uint32_t text = ram.u32(0x802053C8u + glyph.owner * 0x2Cu + 0xCu); // G_TEXT_QUEUE
                        for (int i = first; i < end; ++i) {
                            const std::string_view expected(messages[i]);
                            bool same = true;
                            if (journey_row) {
                                // MapScreenUpdate (character_select_map2.c) reveals "SELECT A JOURNEY" character-by-character
                                // during the first 0.5 s of phase 0: match any non-empty prefix so the HD banner appears cleanly
                                // from frame 1 instead of flashing raw arcade text before snapping to HD.
                                size_t len = 0;
                                while (len < expected.size() && ram.ok(text + len, 1) && ram.u8(text + len) != 0) ++len;
                                if (len == 0 || !ram.ok(text + len, 1) || ram.u8(text + len) != 0) continue;
                                for (size_t j = 0; j < len; ++j)
                                    if (ram.u8(text + j) != static_cast<uint8_t>(expected[j])) { same = false; break; }
                            } else {
                                if (!ram.ok(text, expected.size() + 1) || ram.u8(text + expected.size()) != 0) continue;
                                for (size_t j = 0; j < expected.size(); ++j)
                                    if (ram.u8(text + j) != static_cast<uint8_t>(expected[j])) { same = false; break; }
                            }
                            if (!same) continue;
                            message_art = stage_hud_art(17 + i);
                            message_owner = glyph.owner;
                            break;
                        }
                    }
                    if (message_owner >= 0) break;
                }
            }
            const uint32_t stage_traveled = stage_title ? ram.u32(0x8021D07Cu) : 0; // CS_MAP_BLIT_DONE
            const uint32_t stage_complete = stage_title ? ram.u32(0x8021D060u) : 0; // CS_MAP_BLIT_OPEN
            bool stage_title_drawn = false, stage_plate_drawn = false, stage_difficulty_drawn = false;
            // The plaque backs only the intro message (phase 0): the difficulty label is bare lettering, and the
            // rune hint shown while leaving (phase 9) must not get a long plaque.
            const bool stage_row_plate = stage_plate && stage_phase == 0 &&
                !(journey_row && stage_hud_art(23));
            float stage_status_half = 80;
            if (stage_row_plate) {
                for (const BlitRecord& glyph : f.blits) {
                    const int y = std::abs(static_cast<int>(glyph.y));
                    if (glyph.cls != kBlitText || y < 136 || y > 153 || glyph.w <= 0) continue;
                    stage_status_half = std::max({stage_status_half, 272.0f - glyph.x,
                                                  glyph.x + glyph.w - 240.0f});
                }
                stage_status_half = std::min(250.0f, stage_status_half);
            }
            struct BlitBatch {
                bool active = false;
                uint32_t first = 0, count = 0;
                uint32_t fl = 0, colour = 0, cb_flags = 0;
                uint8_t alpha = 0;
                Tex t0;
            } blit_batch;
            auto flush_blits = [&]() -> bool {
                if (!blit_batch.active) return true;
                blit_batch.active = false;
                bind_vb(1);
                DrawCB cb{};
                cb.flags = blit_batch.cb_flags;
                cb.tint[0] = cb.tint[1] = cb.tint[2] = 1.0f;
                if (!submit(blit_state(blit_batch.fl, blit_batch.colour, blit_batch.alpha), cb, &blit_batch.t0, nullptr, false, false))
                    return false;
                cmd->DrawInstanced(blit_batch.count, 1, blit_batch.first, 0);
                return true;
            };
            auto draw_stage_hud = [&](const Tex& art, float x0, float x1, float top, float height) {
                flush_blits();
                x0 = (x0 * st.screen_w / 512.0f + anchor_centre) * layer_x;
                x1 = (x1 * st.screen_w / 512.0f + anchor_centre) * layer_x;
                const float ry = st.screen_h / 384.0f;
                top *= ry;
                const float bottom = top - height * ry;
                uint32_t first = 0;
                Vertex* vv = dyn(6, first);
                if (!vv) return false;
                Vertex q[4];
                screen_vertex(q[0], x0, top, v.wscale, 0, 0, x0, top, white, 1.0f);
                screen_vertex(q[1], x1, top, v.wscale, 1, 0, x1, top, white, 1.0f);
                screen_vertex(q[2], x0, bottom, v.wscale, 0, 1, x0, bottom, white, 1.0f);
                screen_vertex(q[3], x1, bottom, v.wscale, 1, 1, x1, bottom, white, 1.0f);
                vv[0] = q[0]; vv[1] = q[1]; vv[2] = q[2];
                vv[3] = q[1]; vv[4] = q[2]; vv[5] = q[3];
                if (opt.exact565) copy_destination();
                bind_vb(1);
                DrawCB cb{};
                cb.flags = F_SCREEN | F_AFFINE | (layer ? F_NOJIT : 0u);
                cb.tint[0] = cb.tint[1] = cb.tint[2] = 1.0f;
                if (!submit(blit_state(0, 0xFFFFFFu, 0), cb, &art, nullptr, false, false)) return false;
                cmd->DrawInstanced(6, 1, first, 0);
                return true;
            };
            // Text from the HD shop atlas (Grenze Gotisch, 16 x 8 cells of 64 px, printable ASCII; shop_typography.h).
            // x, top and height are in the 512 x 384 HUD space (top counted from the bottom); returns the drawn width.
            auto draw_hud_text = [&](const Tex& font, const char* text, float x, float top, float height, uint32_t colour,
                                     uint8_t alpha) {
                flush_blits();
                const float scale = height / 64.0f;
                const float ry = st.screen_h / 384.0f, y0 = top * ry, y1 = (top - height) * ry;
                if (opt.exact565) {
                    for (const char* c = text; *c; ++c) {
                        const int ch = static_cast<unsigned char>(*c);
                        if (ch < ' ' || ch > '~') continue;
                        const float adv = shop_advance[ch - 32];
                        if (ch != ' ') {
                            const float x0 = (x * st.screen_w / 512.0f + anchor_centre) * layer_x;
                            const float x1 = ((x + adv * scale) * st.screen_w / 512.0f + anchor_centre) * layer_x;
                            const float u0 = float(ch % 16) / 16.0f, u1 = u0 + adv / 1024.0f;
                            const float t0 = float(ch / 16) / 8.0f, t1 = t0 + 1.0f / 8.0f;
                            uint32_t first = 0;
                            Vertex* vv = dyn(6, first);
                            if (!vv) return 0.0f;
                            Vertex q[4];
                            screen_vertex(q[0], x0, y0, v.wscale, u0, t0, x0, y0, white, 1.0f);
                            screen_vertex(q[1], x1, y0, v.wscale, u1, t0, x1, y0, white, 1.0f);
                            screen_vertex(q[2], x0, y1, v.wscale, u0, t1, x0, y1, white, 1.0f);
                            screen_vertex(q[3], x1, y1, v.wscale, u1, t1, x1, y1, white, 1.0f);
                            vv[0] = q[0]; vv[1] = q[1]; vv[2] = q[2];
                            vv[3] = q[1]; vv[4] = q[2]; vv[5] = q[3];
                            copy_destination();
                            bind_vb(1);
                            DrawCB cb{};
                            cb.flags = F_SCREEN | F_AFFINE | (layer ? F_NOJIT : 0u);
                            cb.tint[0] = cb.tint[1] = cb.tint[2] = 1.0f;
                            if (!submit(blit_state(0, colour, alpha), cb, &font, nullptr, false, false)) return 0.0f;
                            cmd->DrawInstanced(6, 1, first, 0);
                        }
                        x += adv * scale;
                    }
                    return x;
                }
                uint32_t glyphs = 0;
                for (const char* c = text; *c; ++c) {
                    const int ch = static_cast<unsigned char>(*c);
                    if (ch > ' ' && ch <= '~') ++glyphs;
                }
                if (glyphs == 0) {
                    for (const char* c = text; *c; ++c) {
                        const int ch = static_cast<unsigned char>(*c);
                        if (ch >= ' ' && ch <= '~') x += shop_advance[ch - 32] * scale;
                    }
                    return x;
                }
                uint32_t first = 0;
                Vertex* vv = dyn(glyphs * 6, first);
                if (!vv) return 0.0f;
                Vertex* out = vv;
                for (const char* c = text; *c; ++c) {
                    const int ch = static_cast<unsigned char>(*c);
                    if (ch < ' ' || ch > '~') continue;
                    const float adv = shop_advance[ch - 32];
                    if (ch != ' ') {
                        const float x0 = (x * st.screen_w / 512.0f + anchor_centre) * layer_x;
                        const float x1 = ((x + adv * scale) * st.screen_w / 512.0f + anchor_centre) * layer_x;
                        const float u0 = float(ch % 16) / 16.0f, u1 = u0 + adv / 1024.0f;
                        const float t0 = float(ch / 16) / 8.0f, t1 = t0 + 1.0f / 8.0f;
                        Vertex q[4];
                        screen_vertex(q[0], x0, y0, v.wscale, u0, t0, x0, y0, white, 1.0f);
                        screen_vertex(q[1], x1, y0, v.wscale, u1, t0, x1, y0, white, 1.0f);
                        screen_vertex(q[2], x0, y1, v.wscale, u0, t1, x0, y1, white, 1.0f);
                        screen_vertex(q[3], x1, y1, v.wscale, u1, t1, x1, y1, white, 1.0f);
                        out[0] = q[0]; out[1] = q[1]; out[2] = q[2];
                        out[3] = q[1]; out[4] = q[2]; out[5] = q[3];
                        out += 6;
                    }
                    x += adv * scale;
                }
                bind_vb(1);
                DrawCB cb{};
                cb.flags = F_SCREEN | F_AFFINE | (layer ? F_NOJIT : 0u);
                cb.tint[0] = cb.tint[1] = cb.tint[2] = 1.0f;
                if (!submit(blit_state(0, colour, alpha), cb, &font, nullptr, false, false)) return 0.0f;
                cmd->DrawInstanced(glyphs * 6, 1, first, 0);
                return x;
            };
            auto hud_text_width = [](const char* text, float height) {
                float w = 0;
                for (const char* c = text; *c; ++c)
                    if (*c >= ' ' && *c <= '~') w += shop_advance[*c - 32];
                return w * height / 64.0f;
            };
            bool hud_panel_seen[4] = {};
            bool message_drawn = false;
            bool boss_drawn = false;
            // The game queues each stat as separate glyphs. Keep the whole run
            // together when fitting it under its label in the HD player panel.
            struct HudNumberRun { int left = 512, right = 0; };
            std::array<HudNumberRun, 300> hud_number_runs{};
            // The HD panels are drawn only with the HUD pack (hd_hud_textures enhanced): with the arcade's plates the
            // glyphs stay where the arcade puts them (a relaid run would overlap the arcade labels).
            const bool hud_pack_plates = hud_hd_on() && gdl::textures::hud_enabled.load();
            const bool gameplay_type = st.game_state == 0x400fu && hud_pack_plates;
            const bool select_type = st.game_state == 0x400au && hud_pack_plates;
            const bool shop_type = st.game_state == 0x4011u && hud_pack_plates;
            const Tex* shop_font = shop_type ? stage_hud_art(43) : nullptr;
            const auto shop_layout = shop_font ? shop_glyphs(ram, f) : std::vector<ShopGlyph>{};
            if (gameplay_type || select_type) {
                for (const BlitRecord& glyph : f.blits) {
                    if (glyph.cls != kBlitText || glyph.owner >= hud_number_runs.size()) continue;
                    const int row = std::abs(glyph.y);
                    if (row != 0x14a && row != 0x16d && row != 0x170 && row != 0x151 && row != 0x14e && row != 0x143) continue;
                    auto& run = hud_number_runs[glyph.owner];
                    run.left = std::min(run.left, glyph.x);
                    run.right = std::max(run.right, glyph.x + glyph.w);
                }
            }
            // The Kills tally and the turbo cues close the plate; drawn just before the first pick-up card (or after the
            // HUD when none is up), so a card rising over the plate covers them too.
            bool hud_tail_drawn = false;
            auto draw_hud_tail = [&]() {
                flush_blits();
                hud_tail_drawn = true;
                // Update per-game kill counts (gains made in play since this player joined the game;
                // excludes lifetime kills loaded from a saved hero's previous games).
                {
                    const uint32_t in_game = ram.u32(0x8021CC44u) & 0xFu;
                    const bool playing = st.game_state == 0x400fu;
                    const bool in_session_state = (st.game_state & 0xC000u) == 0x4000u;
                    for (unsigned player = 0; player < 4; ++player) {
                        const uint32_t base = 0x8021E3F0u + player * 0x964u;
                        const uint32_t pstate = ram.u32(base + 0xC8u);
                        const bool present = ((in_game >> player) & 1u) && pstate != 0 && in_session_state;
                        auto& ks = kill_session_[player];
                        if (!present) {
                            ks = {};
                            continue;
                        }
                        const uint32_t raw_kills = ram.u32(base + 0x1CCu);
                        if (st.game_state == 0x400au) {
                            // Character select always begins a fresh game.
                            ks.tracked = true;
                            ks.last_raw = raw_kills;
                            ks.total = 0;
                            continue;
                        }
                        if (!ks.tracked) {
                            ks.tracked = true;
                            ks.last_raw = raw_kills;
                            // On mid-level attach or offline snapshot, recover kills made in this level so far.
                            const uint32_t level_start = ram.u32(base + 0x1E8u);
                            ks.total = (playing && raw_kills >= level_start && raw_kills - level_start < 5000u)
                                           ? (raw_kills - level_start)
                                           : 0u;
                            continue;
                        }
                        if (playing && raw_kills >= ks.last_raw && raw_kills - ks.last_raw < 5000u)
                            ks.total += raw_kills - ks.last_raw;
                        ks.last_raw = raw_kills;
                    }
                }
                // Kill tally inside the bottom-left footer of each shown HD player panel
                // (paired with the Buy Health badge in the bottom-right footer).
                if (gameplay_type) {
                    const Tex* kill_font = nullptr;
                    for (unsigned player = 0; player < 4; ++player) {
                        if (!hud_panel_seen[player]) continue;
                        const uint32_t kills = kill_session_[player].total;
                        if (kills > 9999999u) continue;
                        if (!kill_font && !(kill_font = stage_hud_art(43))) break;
                        char number[12];
                        std::snprintf(number, sizeof(number), "%u", kills);
                        constexpr float label_h = 11.2f, number_h = 13.8f, gap = 2.5f, top = 17.0f;
                        const float left = ram.u16(0x80152ED0u + player * 2) - 8.0f;   // SS_POPUP_X
                        const float width = hud_text_width("Kills", label_h) + gap + hud_text_width(number, number_h);
                        const float x = std::max(left + 10.5f, left + 22.0f - width * 0.5f);
                        // Soft offset shadow first so the type reads cleanly over the plate.
                        for (int pass = 0; pass < 2; ++pass) {
                            const float dx = pass ? 0.0f : 0.7f, dy = pass ? 0.0f : -0.7f;
                            const uint8_t a = pass ? 0 : 95;
                            float px = draw_hud_text(*kill_font, "Kills", x + dx, top - (number_h - label_h) * 0.45f + dy,
                                                     label_h, pass ? 0xd8b25au : 0x000000u, a);
                            draw_hud_text(*kill_font, number, px + gap, top + dy, number_h, pass ? 0xffedc6u : 0x000000u, a);
                        }
                    }
                }
            };
            for (size_t oi = 0; oi < blit_order.size(); ++oi) {
                const BlitRecord& b = f.blits[blit_order[oi]];
                if (oi == first_popup && !hud_tail_drawn) draw_hud_tail();
                if (message_art && objective_row && b.cls == kBlitHud && b.address == title_paper) {
                    message_drawn = draw_stage_hud(*message_art, 44, 468, 328, 106);
                    if (message_drawn) continue;
                }
                if (b.cls == kBlitText) {
                    const int y = std::abs(static_cast<int>(b.y));
                    // Discard queued arcade countdown glyphs too, including a
                    // frame restored with the text already in the display list.
                    if ((b.colour & 0xFFFFFFu) == 0xFF0000u && b.x >= 218 && b.x <= 294 &&
                        ((st.game_state == 0x400au && y >= 243 && y <= 266) ||
                         (st.game_state == 0x400cu && y >= 275 && y <= 298))) continue;
                    // The arcade welcome/choose banners span all four slots. The model panels
                    // would occlude only some letters, leaving fragments over the centre statue or empty slots.
                    // Match their large-font row even during the letter-by-letter entrance.
                    if (st.game_state == 0x400au && opt.three_d && !opt.exact565 &&
                        y >= 136 && y <= 170 && b.tex == 0x0e && b.h == 32) continue;
                    if (boss_art && b.owner == boss_owner && boss_growth > 0.0f) {
                        if (!boss_drawn) {
                            const float half = 200.0f * boss_growth;   // full size 400 x 100 of the 512 x 384 HUD space
                            boss_drawn = draw_stage_hud(*boss_art, 256 - half, 256 + half, 192 + half / 4, half / 2);
                        }
                        if (boss_drawn) continue;
                    }
                    if (message_art && b.owner == message_owner) {
                        if (!objective_row && !message_drawn)
                            message_drawn = draw_stage_hud(*message_art, 36, 476, 294, 110);
                        if (message_drawn) continue;
                    }
                    if (stage_title && y <= 38) {
                        if (!stage_title_drawn) stage_title_drawn = draw_stage_hud(*stage_title, 56, 456, 382, 100);
                        if (stage_title_drawn) continue;
                    }
                    if (stage_row_plate && !stage_plate_drawn && y >= 136 && y <= 153)
                        stage_plate_drawn = draw_stage_hud(*stage_plate, 256 - stage_status_half, 256 + stage_status_half, 246, 48);
                    if (stage_difficulty && y == 0x90) {
                        if (!stage_difficulty_drawn)
                            stage_difficulty_drawn = draw_stage_hud(*stage_difficulty, 184, 328, 274, 36);
                        if (stage_difficulty_drawn) continue;
                    }
                }
                const bool item_icon = oi >= first_icon && oi < first_popup;
                if(b.cls==kBlitHud && b.address && b.y==-0x152) {
                    bool replaced=false;
                    for(unsigned seat=0;seat<4;++seat) {
                        const auto& body=bestiary_panels[seat];
                        if(!body || b.address!=ram.u32(0x8021E008u+seat*0x1c))continue;
                        const auto& plate=body->nameplate;
                        if(plate.rgba.empty())break;
                        auto& texture=bestiary_textures[0x80000000u|unsigned(body->id)];
                        if(!texture.valid)texture=upload(plate.rgba.data(),plate.width,plate.height,0);
                        if(!texture.valid)break;
                        const float x=ram.u16(0x80152ED0u+seat*2)-8.f+55.f;
                        const float top=gameplay_type?57.f:45.f;
                        replaced=draw_stage_hud(texture,x-34,x+34,top,14);
                        if(replaced)hud_panel_seen[seat]=true;
                        break;
                    }
                    if(replaced)continue;
                }
                TextureDesc d;
                if (!tsrc || !tsrc->describe(ram, b.tex, d)) { if (stats.blits_no_desc++ < 8) stats.blit_skip_tex[stats.blits_no_desc - 1] = b.tex; continue; }
                Tex blit_hold;
                const Tex& arcade_tex = texture_ref(ram, b.tex, blit_hold, false); // UI always uses a separate original-only cache
                if (!arcade_tex.valid) { if (stats.blits_no_tex++ < 8) stats.blit_skip_tex[stats.blits_no_tex - 1] = b.tex | 0x80000000u; continue; }
                // HD movies: the same blit with the HD frame (square like the arcade frame, so the same texture coordinates).
                const Tex* hd_movie = b.cls == kBlitMovie ? hd_movie_texture(ram, b, arcade_tex) : nullptr;
                const Tex* select_font = nullptr;
                if (select_type && b.cls == kBlitText && std::abs(b.y) >= 320 && d.width == 128 && d.height == 128) {
                    // Keep the original glyph cells, dynamic values and credit timing.
                    if (arcade_tex.hud_key == 0x83d7261cdd0572cdull) select_font = stage_hud_art(35);
                    if (arcade_tex.hud_key == 0x7c92eae781aa6335ull) select_font = stage_hud_art(36);
                }
                const Tex* select_face = nullptr;
                if (select_type && b.cls == kBlitHud && b.address != 0 && d.width == 32 && d.height == 32) {
                    // Falconess and Minotaur share one arcade face key across all four colours.
                    const int shared = arcade_tex.hud_key == 0xb86001d7b755b794ull ? 0 :
                                       arcade_tex.hud_key == 0x2cbd02499e005108ull ? 1 : -1;
                    if (shared >= 0) {
                        constexpr int colour_faces[2][4] = {{39, -1, 38, 37}, {42, -1, 41, 40}};
                        for (unsigned player = 0; player < 4; ++player) {
                            if (b.address != ram.u32(0x8021E00Cu + player * 0x1c)) continue;
                            const int art = colour_faces[shared][player];
                            if (art >= 0) select_face = stage_hud_art(art);
                            break;
                        }
                    }
                }
                const Tex* secret_hud = nullptr;
                bool secret_nameplate_hit = false;
                if (hud_hd_on() && b.cls == kBlitHud && b.address != 0) {
                    static constexpr const char* kBtmbkKeys[4] = {
                        "67c7fbca011e4310", // P1 YELO
                        "8131802f3627339b", // P2 BLUE
                        "25f21b25f70810c9", // P3 RED
                        "b2d924f9ebc36fbb", // P4 GREEN
                    };
                    for (unsigned player = 0; player < 4; ++player) {
                        const uint32_t tab = 0x8021E000u + player * 0x1cu; // G_HUD_BLITS_A
                        const bool is_plate = b.address == ram.u32(tab + 4u);
                        const bool is_name = b.address == ram.u32(tab + 8u);
                        if (!is_plate && !is_name) continue;
                        const uint32_t rec = 0x8021E3F0u + player * 0x964u;
                        const uint32_t off = ram.u32(rec + 0xD0u) - (0x80152F4Cu + 0x10u);
                        if (off % 0x24u != 0 || off / 0x24u >= 26u) break;
                        const int sc = static_cast<int>(off / 0x24u);
                        const int32_t panel = ram.i32(rec + 0x93Cu);
                        if (is_plate && (panel == 1 || panel == 2) && d.width == 128 && d.height == 64) {
                            secret_hud = hud_btmbk_art(player, kBtmbkKeys[player]);
                        } else if (is_name && (panel == 1 || panel == 5)) {
                            secret_hud = stage_hud_art(65 + sc);
                            secret_nameplate_hit = secret_hud != nullptr;
                        }
                        break;
                    }
                }
                const ShopGlyph* shop = shop_font && shop_layout[blit_order[oi]].ch ? &shop_layout[blit_order[oi]] : nullptr;
                const int shop_label = shop_type && b.cls == kBlitHud ? shop_label_art(arcade_tex.hud_key) : -1;
                const Tex* label_art = shop_label >= 0 ? stage_hud_art(shop_label) : nullptr;
                const Tex& t0 = secret_hud ? *secret_hud : label_art ? *label_art : shop ? *shop_font : select_face ? *select_face : select_font ? *select_font : hd_movie ? *hd_movie : arcade_tex;
                float tw = secret_nameplate_hit ? 128.0f : static_cast<float>(d.width);
                float th = secret_nameplate_hit ? 16.0f : static_cast<float>(d.height);
                if (!secret_nameplate_hit && (d.flags & 1)) { tw *= 2; th *= 2; }
                const float asp = tw / th;
                const float fs = asp > 1.0f ? 1.0f : asp, ft = asp > 1.0f ? 1.0f / asp : 1.0f;
                const uint16_t fl = b.flags;
                float sl = (fl & 2) ? b.s1 : b.s0, sr = (fl & 2) ? b.s0 : b.s1, tt = (fl & 8) ? b.t1 : b.t0, tb = (fl & 8) ? b.t0 : b.t1;
                sl *= 256.0f * fs; sr *= 256.0f * fs; tt *= 256.0f * ft; tb *= 256.0f * ft;
                float w = static_cast<float>(b.w), h = static_cast<float>(b.h);
                if (b.w < 0) w = b.w == -1 ? tw : d.width;
                if (b.h < 0) h = b.h == -1 ? th : d.height;
                float y = static_cast<float>(b.y);
                if (y >= 0) y = -y;
                const float sx = (fl & 4) ? 1.0f : st.screen_w / 512.0f, sy = (fl & 4) ? 1.0f : st.screen_h / 384.0f;
                float ytop = (y + 383.0f) * sy;
                float ybot = (fl & 0x10) ? ytop - h : (y + 383.0f - h) * sy;
                float xl = b.x * sx, xr = (b.x + w) * sx;
                if (select_type && b.cls == kBlitHud && b.address != 0) {
                    for (unsigned player = 0; player < 4; ++player) {
                        const uint32_t tab = 0x8021E000u + player * 0x1c; // CS_HUD_BLITS
                        const float left = ram.u16(0x80152ED0u + player * 2) - 8.0f;
                        if (b.address == ram.u32(0x8015B4D8u + player * 4) && d.width == 32 && d.height == 8) {
                            // 79fb6900e8bfcfd1 ink is x=8.125..18.875, y=0.125..5.125 of 32x8:
                            // scale up to 8 texels visible height centered at y=54 (matching the level number).
                            xl = (left + 42.0f) * sx; xr = (left + 93.2f) * sx;
                            ytop = 58.2f * sy; ybot = 45.4f * sy;
                            break;
                        }
                        if (b.address == ram.u32(tab + 3 * 4) && d.width == 32 && d.height == 32) {
                            // Fit the square portrait symmetrically inside the selector arrows (x=5..9 and x=39..43, centre 24).
                            xl = (left + 10.5f) * sx; xr = (left + 37.5f) * sx;
                            ytop = 57.5f * sy; ybot = 30.5f * sy;
                            break;
                        }
                        if (b.address == ram.u32(tab + 5 * 4) && d.width == 64 && d.height == 32) {
                            xl += 2 * sx; xr += 2 * sx;
                            break;
                        }
                    }
                }
                if (select_type && b.cls == kBlitText && b.owner < hud_number_runs.size()) {
                    const int row = std::abs(b.y);
                    if (row == 0x14a || row == 0x143) {
                        const auto& run = hud_number_runs[b.owner];
                        bool is_select_num = false;
                        if (run.left < run.right) {
                            if (have_captured_text) {
                                const scene::TextRun* tr = captured_text_runs[b.owner];
                                is_select_num = tr && tr->font == 1 && !tr->text.empty() && tr->text[0] >= '0' && tr->text[0] <= '9';
                            } else {
                                const uint32_t entry = 0x802053C8u + b.owner * 0x2cu;
                                const uint32_t string = ram.u32(entry + 0x0c);
                                is_select_num = ram.i32(entry + 0x20) == 1 && ram.ok(string, 1) &&
                                                ram.u8(string) >= '0' && ram.u8(string) <= '9';
                            }
                        }
                        if (is_select_num) {
                            const float centre = (run.left + run.right) * 0.5f;
                            for (unsigned player = 0; player < 4; ++player) {
                                const float left = ram.u16(0x80152ED0u + player * 2) - 8.0f;
                                const uint32_t face = ram.u32(0x8021E00Cu + player * 0x1c);
                                if (centre < left || centre >= left + 112 || !ram.ok(face, 5) || ram.u8(face + 4) != 0)
                                    continue;
                                const float scale = std::min(1.0f, 22.0f / (run.right - run.left));
                                xl = (left + 84.0f + (b.x - centre) * scale) * sx;
                                xr = xl + w * scale * sx;
                                ytop = 59.0f * sy; ybot = 49.0f * sy;
                                break;
                            }
                        }
                    } else if (row == 0x16d || row == 0x170) {
                        const auto& run = hud_number_runs[b.owner];
                        bool is_health_num = false;
                        if (run.left < run.right) {
                            if (have_captured_text) {
                                const scene::TextRun* tr = captured_text_runs[b.owner];
                                is_health_num = tr && tr->font == 4 && !tr->text.empty() && tr->text[0] >= '0' && tr->text[0] <= '9';
                            } else {
                                const uint32_t entry = 0x802053C8u + b.owner * 0x2cu;
                                const uint32_t string = ram.u32(entry + 0x0c);
                                is_health_num = ram.i32(entry + 0x20) == 4 && ram.ok(string, 1) &&
                                                ram.u8(string) >= '0' && ram.u8(string) <= '9';
                            }
                        }
                        if (is_health_num) {
                            const float centre = (run.left + run.right) * 0.5f;
                            for (unsigned player = 0; player < 4; ++player) {
                                const float left = ram.u16(0x80152ED0u + player * 2) - 8.0f;
                                const uint32_t face = ram.u32(0x8021E00Cu + player * 0x1c);
                                if (centre < left || centre >= left + 48 || !ram.ok(face, 5) || ram.u8(face + 4) != 0)
                                    continue;
                                const float scale = std::min(1.0f, 34.0f / (run.right - run.left));
                                xl = (left + 24.0f + (b.x - centre) * scale) * sx;
                                xr = xl + w * scale * sx;
                                break;
                            }
                        }
                    } else if (row == 0x151 || row == 0x14e) {
                        const auto& run = hud_number_runs[b.owner];
                        bool is_char_name = false;
                        if (run.left < run.right) {
                            if (have_captured_text) {
                                const scene::TextRun* tr = captured_text_runs[b.owner];
                                is_char_name = tr && tr->font == 9;
                            } else {
                                const uint32_t entry = 0x802053C8u + b.owner * 0x2cu;
                                is_char_name = ram.i32(entry + 0x20) == 9;
                            }
                        }
                        if (is_char_name) {
                            const float centre = (run.left + run.right) * 0.5f;
                            for (unsigned player = 0; player < 4; ++player) {
                                const float left = ram.u16(0x80152ED0u + player * 2) - 8.0f;
                                const uint32_t face = ram.u32(0x8021E00Cu + player * 0x1c);
                                if (centre < left || centre >= left + 112 || !ram.ok(face, 5) || ram.u8(face + 4) != 0)
                                    continue;
                                const float scale = std::min(1.0f, 62.0f / (run.right - run.left));
                                xl = (left + 75.5f + (b.x - centre) * scale) * sx;
                                xr = xl + w * scale * sx;
                                ytop += 2.0f * sy;
                                ybot += 2.0f * sy;
                                break;
                            }
                        }
                    }
                }
                if (gameplay_type && b.cls == kBlitHud) {
                    for (unsigned player = 0; player < 4; ++player) {
                        const float left = ram.u16(0x80152ED0u + player * 2) - 8.0f; // SS_POPUP_X
                        if (b.y == -0x152 && b.address == ram.u32(0x8021E008u + player * 0x1c)) {
                            hud_panel_seen[player] = true;
                            // The 128 x 16 name texture is centered at texel 56; scale up cleanly under the top arch.
                            xl = (left - 24.5f) * sx; xr = (left + 159.5f) * sx;
                            ytop = 61.0f * sy; ybot = 39.0f * sy;
                            break;
                        }
                        if (b.y == -0x143 && b.address != 0 && b.address == ram.u32(0x8015B488u + player * 4)) {
                            // Keep key icon tucked against the left frame edge, clear of the widest nameplate (x >= 23.1).
                            xl = (left + 2.5f) * sx; xr = (left + 14.5f) * sx;
                            ytop = 56.5f * sy; ybot = 44.5f * sy;
                            break;
                        }
                        if (b.y == -0x143 && b.address != 0 && b.address == ram.u32(0x8015B498u + player * 4)) {
                            // Keep potion icon tucked against the right frame edge, clear of the widest nameplate (x <= 88.9).
                            xl = (left + 89.5f) * sx; xr = (left + 103.0f) * sx;
                            ytop = 56.5f * sy; ybot = 44.5f * sy;
                            break;
                        }
                        constexpr float centres[] = {54.0f, 22.0f, 87.5f};
                        constexpr int ink_widths[] = {27, 25, 36};
                        constexpr float stretches[] = {1.56f, 1.62f, 1.44f};
                        const int32_t panel = ram.i32(0x8021E3F0u + player * 0x964u + 0x93Cu);
                        for (unsigned stat = 0; stat < 3; ++stat) {
                            if (b.address != ram.u32(0x8015B4D8u + stat * 16 + player * 4)) continue;
                            if (panel == 2) {
                                // Panel 2 shows a status caption ("IN SHOP", level name) across this band.
                                xl = xr = 0.0f;
                                break;
                            }
                            const float stretch = stretches[stat];
                            xl = (left + centres[stat] - ink_widths[stat] * stretch / 2) * sx;
                            xr = xl + w * stretch * sx;
                            ytop = 41.2f * sy; ybot = 24.2f * sy;
                            break;
                        }
                    }
                } else if (gameplay_type && b.cls == kBlitText && b.owner < hud_number_runs.size()) {
                    const auto& run = hud_number_runs[b.owner];
                    const int row = std::abs(b.y);
                    if (run.left < run.right && (row == 0x143 || row == 0x14a || row == 0x16d || row == 0x170)) {
                        int font = -1;
                        bool number = false;
                        if (have_captured_text) {
                            if (const scene::TextRun* tr = captured_text_runs[b.owner]) {
                                font = tr->font;
                                number = !tr->text.empty() && tr->text.size() <= 10 &&
                                         tr->text.find_first_not_of("0123456789") == std::string::npos;
                            }
                        } else {
                            const uint32_t entry = 0x802053C8u + b.owner * 0x2cu;
                            font = ram.i32(entry + 0x20);
                            const uint32_t string = ram.u32(entry + 0x0c);
                            unsigned length = 0;
                            while (length < 10 && ram.ok(string + length, 1) &&
                                   ram.u8(string + length) >= '0' && ram.u8(string + length) <= '9') ++length;
                            number = length && ram.ok(string + length, 1) && ram.u8(string + length) == 0;
                        }
                        if (number && font == (row == 0x14a ? 1 : 4)) {
                            const float centre = (run.left + run.right) * 0.5f;
                            for (unsigned player = 0; player < 4; ++player) {
                                const float left = ram.u16(0x80152ED0u + player * 2) - 8.0f;
                                if (centre < left || centre >= left + 112) continue;
                                if (row == 0x143) {
                                    const bool is_key = centre < left + 56.0f;
                                    const uint32_t icon = ram.u32((is_key ? 0x8015B488u : 0x8015B498u) + player * 4);
                                    if (!ram.ok(icon, 5) || ram.u8(icon + 4) != 0) break;
                                    const float anchor = left + (is_key ? 15.0f : 101.8f);
                                    const float max_w = is_key ? 7.0f : 7.2f;
                                    const float stretch = std::min(0.82f, max_w / (run.right - run.left));
                                    xl = (anchor + (b.x - run.left) * stretch) * sx;
                                    xr = xl + w * stretch * sx;
                                    ytop = 56.5f * sy; ybot = 44.5f * sy;
                                    break;
                                }
                                const unsigned stat = row == 0x14a ? 0 : centre < left + 56 ? 1 : 2;
                                const uint32_t label = ram.u32(0x8015B4D8u + stat * 16 + player * 4);
                                if (!ram.ok(label, 5) || ram.u8(label + 4) != 0) break;
                                if (ram.i32(0x8021E3F0u + player * 0x964u + 0x93Cu) == 2) {
                                    xl = xr = 0.0f;
                                    break;
                                }
                                constexpr float centres[] = {54.0f, 22.0f, 87.5f};
                                const float stretch = std::min(1.26f, 29.0f / (run.right - run.left));
                                xl = (left + centres[stat] + (b.x - centre) * stretch) * sx;
                                xr = xl + w * stretch * sx;
                                ytop = 28.5f * sy; ybot = 17.5f * sy;
                                break;
                            }
                        }
                    } else if (run.left < run.right && (row == 0x151 || row == 0x14e)) {
                        bool is_char_name = false;
                        if (have_captured_text) {
                            const scene::TextRun* tr = captured_text_runs[b.owner];
                            is_char_name = tr && tr->font == 9;
                        } else {
                            const uint32_t entry = 0x802053C8u + b.owner * 0x2cu;
                            is_char_name = ram.i32(entry + 0x20) == 9;
                        }
                        if (is_char_name) {
                            const float centre = (run.left + run.right) * 0.5f;
                            for (unsigned player = 0; player < 4; ++player) {
                                const float left = ram.u16(0x80152ED0u + player * 2) - 8.0f;
                                const uint32_t face = ram.u32(0x8021E00Cu + player * 0x1c);
                                if (centre < left || centre >= left + 112 || !ram.ok(face, 5) || ram.u8(face + 4) != 0)
                                    continue;
                                const float scale = std::min(1.0f, 62.0f / (run.right - run.left));
                                xl = (left + 75.5f + (b.x - centre) * scale) * sx;
                                xr = xl + w * scale * sx;
                                ytop += 2.0f * sy;
                                ybot += 2.0f * sy;
                                break;
                            }
                        }
                    }
                }
                if (b.address != 0 && (b.address == stage_traveled || b.address == stage_complete)) {
                    // Let the progress mark sit beside the painted title.
                    xl = 394 * sx; xr = 496 * sx;
                    ytop = 370 * sy; ybot = 268 * sy;
                }
                // split screen duplicates a global help scroll into every pane (scene_source.cpp split_pane_frame): each copy
                // is the same record, so each gets the taller paper
                const bool help_paper = help && (&b == help || (!f.blit_place.empty() && b.address == help->address && b.cls == kBlitHud && b.x == help->x &&
                                        b.y == help->y)) && d.width == 64 && d.height == 32;
                const bool event_paper = help_paper || (b.cls == kBlitHud && b.address != 0 &&
                    (b.address == title_paper || b.address == continue_paper) && d.width == 64 && d.height == 32);
                if (help_paper && help_height > h) {
                    ytop += (help_text_shift + (help_height - h) * 0.5f) * sy;
                    ybot = ytop - help_height * sy;
                } else if (help && help_text_shift != 0.0f && b.cls == kBlitText &&
                           (b.colour & 0xFFFFFFu) == help_colour && b.x >= help->x &&
                           b.x + w <= help->x + help->w && ytop / sy <= help_top &&
                           ybot / sy >= help_bottom) {
                    ytop += help_text_shift * sy;
                    ybot += help_text_shift * sy;
                }
                // split screen: a blit moved into a pane (the help scroll), after every arcade-space adjustment above
                if (blit_order[oi] < f.blit_place.size() && f.blit_place[blit_order[oi]][0] > 0.0f) {
                    const std::array<float, 3>& pl = f.blit_place[blit_order[oi]];
                    xl = xl * pl[0] + pl[1] * sx; xr = xr * pl[0] + pl[1] * sx;
                    ytop = ytop * pl[0] + pl[2] * sy; ybot = ybot * pl[0] + pl[2] * sy;
                }
                if (shop) {
                    const int ch = shop->ch;
                    xl = shop->left * sx; xr = xl + shop->width * sx;
                    ytop = (383.f - shop->top) * sy; ybot = ytop - shop->height * sy;
                    // Normalized square texture coordinates (the atlas is 1024 x 512).
                    sl = float(ch % 16) * 16.f; sr = sl + shop_advance[ch - 32] * 0.25f;
                    tt = float(ch / 16) * 16.f; tb = tt + 16.f;
                }
                if (!(xl < xr && ybot < ytop)) continue;
                // Coverage of the 4:3 frame by the game's own opaque 2D art (blits): a full-frame picture is a 2D screen,
                // and nothing outside its 4:3 area is shown (scene_source.cpp: GpuImage::layer_backdrop). Text and
                // special alpha blends are not the picture; translucent veils and flashes are not either.
                if (b.cls != kBlitText && b.alpha == 0 && !(fl & 0x20)) {
                    const float gx0 = xl / sx, gx1 = xr / sx, gy0 = ybot / sy, gy1 = ytop / sy;
                    if (gx1 > 0.0f && gy1 > 0.0f && gx0 < 512.0f && gy0 < 384.0f) {
                        const int c0 = std::clamp(int(std::floor(gx0 / 64.0f)), 0, 7), c1 = std::clamp(int(std::ceil(gx1 / 64.0f)) - 1, 0, 7);
                        const int r0 = std::clamp(int(std::floor(gy0 / 64.0f)), 0, 5), r1 = std::clamp(int(std::ceil(gy1 / 64.0f)) - 1, 0, 5);
                        for (int row = r0; row <= r1; ++row) for (int col = c0; col <= c1; ++col) blit_cover_ |= 1ull << (row * 8 + col);
                    }
                }
                static const bool blit_trace = std::getenv("GDL_BLIT_TRACE") != nullptr;   // HUD layout measurements
                if (blit_trace) std::fprintf(stderr, "BLIT tex=%08x %dx%d x=%.1f..%.1f y=%.1f..%.1f st=%.3g..%.3g,%.3g..%.3g state=%u colour=%08x alpha=%u fl=%x cls=%u\n",
                                             b.tex, int(d.width), int(d.height), xl / sx, xr / sx, ybot / sy, ytop / sy, sl, sr, tt, tb,
                                             unsigned(b.state), b.colour, unsigned(b.alpha), unsigned(fl), unsigned(b.cls));
                xl = (xl + anchor_centre) * layer_x; xr = (xr + anchor_centre) * layer_x;
                const float oow = (b.z != 0.0f ? 1.0f / b.z : 1.0f) * v.wscale;
                const float big = static_cast<float>(std::max(t0.w, t0.h));
                const float ku = big / (256.0f * std::max<uint32_t>(t0.w, 1u)), kv = big / (256.0f * std::max<uint32_t>(t0.h, 1u));
                const bool point_logo = layer && b.cls == kBlitAttractLogo;
                if (point_logo) {
                    const float px = (layer_grid ? opt.layer_width : opt.width) / game_w;
                    const float py = (layer_grid ? opt.layer_height : opt.height) / 384.0f;
                    const float texels_w = std::round(std::abs(sr - sl) * ku * t0.w);
                    const float texels_h = std::round(std::abs(tb - tt) * kv * t0.h);
                    if (texels_w > 0 && texels_h > 0) {
                        const float scale = std::round(std::min((xr - xl) * px / texels_w,
                                                               (ytop - ybot) * py / texels_h));
                        if (scale >= 1) {
                            const float width = texels_w * scale, height = texels_h * scale;
                            xl = std::round(((xl + xr) * px - width) * 0.5f) / px;
                            xr = xl + width / px;
                            ybot = std::round(((ybot + ytop) * py - height) * 0.5f) / py;
                            ytop = ybot + height / py;
                        }
                    }
                }
                uint32_t first = 0;
                const int slices = event_paper ? 3 : 1;
                Vertex* vv = dyn(6 * slices, first);
                if (!vv) break;
                const float cap = std::min((xr - xl) * 0.25f, (ytop - ybot) / sy * sx * layer_x * 0.30f);
                const float x_edges[4] = {xl, xl + cap, xr - cap, xr};
                const float s_edges[4] = {sl, sl + (sr - sl) * 0.15f, sr - (sr - sl) * 0.15f, sr};
                for (int slice = 0; slice < slices; ++slice) {
                    const int end = event_paper ? slice + 1 : 3;
                    const float left = x_edges[slice], right = x_edges[end];
                    const float u0 = s_edges[slice] * ku, u1 = s_edges[end] * ku;
                    Vertex q[4];
                    screen_vertex(q[0], left, ytop, oow, u0, tt * kv, left, ytop, white, 1.0f);
                    screen_vertex(q[1], right, ytop, oow, u1, tt * kv, right, ytop, white, 1.0f);
                    screen_vertex(q[2], left, ybot, oow, u0, tb * kv, left, ybot, white, 1.0f);
                    screen_vertex(q[3], right, ybot, oow, u1, tb * kv, right, ybot, white, 1.0f);
                    Vertex* segment = vv + 6 * slice;
                    segment[0] = q[0]; segment[1] = q[1]; segment[2] = q[2];
                    segment[3] = q[1]; segment[4] = q[2]; segment[5] = q[3];
                }
                const uint32_t eff_colour = shop ? shop->colour : b.colour;
                const uint8_t eff_alpha = item_icon ? uint8_t(0) : b.alpha;
                const uint32_t eff_cb_flags = F_SCREEN | F_AFFINE | (layer ? F_NOJIT : 0u) | (point_logo ? F_TEX0_POINT : 0u);
                if (opt.exact565) {
                    if (!flush_blits()) break;
                    copy_destination();
                    bind_vb(1);
                    DrawCB cb{};
                    cb.flags = eff_cb_flags;
                    cb.tint[0] = cb.tint[1] = cb.tint[2] = 1.0f;
                    if (!submit(blit_state(fl, eff_colour, eff_alpha), cb, &t0, nullptr, false, false)) break;
                    cmd->DrawInstanced(6 * slices, 1, first, 0);
                } else {
                    const bool same_batch = blit_batch.active &&
                        first == blit_batch.first + blit_batch.count &&
                        blit_batch.fl == fl &&
                        blit_batch.colour == eff_colour &&
                        blit_batch.alpha == eff_alpha &&
                        blit_batch.cb_flags == eff_cb_flags &&
                        blit_batch.t0.valid == t0.valid &&
                        (!t0.valid || (blit_batch.t0.srv == t0.srv && blit_batch.t0.clamp_s == t0.clamp_s &&
                                       blit_batch.t0.clamp_t == t0.clamp_t && blit_batch.t0.hd_art == t0.hd_art &&
                                       blit_batch.t0.mat_srv == t0.mat_srv));
                    if (same_batch) {
                        blit_batch.count += static_cast<uint32_t>(6 * slices);
                    } else {
                        if (!flush_blits()) break;
                        blit_batch.active = true;
                        blit_batch.first = first;
                        blit_batch.count = static_cast<uint32_t>(6 * slices);
                        blit_batch.fl = fl;
                        blit_batch.colour = eff_colour;
                        blit_batch.alpha = eff_alpha;
                        blit_batch.cb_flags = eff_cb_flags;
                        blit_batch.t0 = t0.shallow_copy();
                    }
                }
                if (point_logo && info) {
                    const float px = (layer_grid ? opt.layer_width : opt.width) / game_w;
                    const float py = (layer_grid ? opt.layer_height : opt.height) / 384.0f;
                    info->logo_rect[0] = xl * px;
                    info->logo_rect[1] = (384.0f - ytop) * py;
                    info->logo_rect[2] = xr * px;
                    info->logo_rect[3] = (384.0f - ybot) * py;
                }
                ++stats.blits;
            }
            flush_blits();
            if (!hud_tail_drawn) draw_hud_tail();
        }
        {
            unsigned cells = 0;
            for (uint64_t m = blit_cover_; m; m &= m - 1) ++cells;
            stats.full_frame_2d = cells >= 40;      // 83 % of the 8 x 6 grid (a full-frame backdrop, or art with one band)
        }

        override_pso = nullptr;
        if (layer_grid) cmd->RSSetViewports(1, &vp);
        gpu_mark("hud_2d");
        // ---- deliver into the targets of the caller: resolve, gamma, motion, depth
        set_scissor(false, v);
        if (opt.msaa > 1) {
            D3D12_RESOURCE_BARRIER b[4] = {transition(colour.get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_RESOLVE_SOURCE),
                                           transition(motion.get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_RESOLVE_SOURCE),
                                           transition(colour_res.get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RESOLVE_DEST),
                                           transition(motion_res.get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RESOLVE_DEST)};
            cmd->ResourceBarrier(4, b);
            cmd->ResolveSubresource(colour_res.get(), 0, colour.get(), 0, kColour);
            cmd->ResolveSubresource(motion_res.get(), 0, motion.get(), 0, kMotion);
            for (auto& x : b) std::swap(x.Transition.StateBefore, x.Transition.StateAfter);
            cmd->ResourceBarrier(4, b);
        } else {
            D3D12_RESOURCE_BARRIER b[2] = {transition(colour.get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
                                           transition(motion.get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE)};
            cmd->ResourceBarrier(2, b);
        }
        D3D12_RESOURCE_BARRIER db = transition(depth.get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        cmd->ResourceBarrier(1, &db);
        const D3D12_CPU_DESCRIPTOR_HANDLE ot[2] = {{out.colour}, {out.motion}};
        const D3D12_CPU_DESCRIPTOR_HANDLE od{out.depth};
        if (pane_slot == 1) {   // split screen: the first pane of a picture empties it (the dividers stay black, far, still)
            const float black[4] = {0.0f, 0.0f, 0.0f, 1.0f}, still[4] = {0.0f, 0.0f, 0.0f, 0.0f};
            cmd->ClearRenderTargetView(ot[0], black, 0, nullptr);
            cmd->ClearRenderTargetView(ot[1], still, 0, nullptr);
            cmd->ClearDepthStencilView(od, D3D12_CLEAR_FLAG_DEPTH, 0.0f, 0, 0, nullptr);
        }
        cmd->OMSetRenderTargets(2, ot, FALSE, &od);
        set_graphics_root_descriptor_table(2, kSrvPostCol);
        set_graphics_root_descriptor_table(3, kSrvPostMv);
        set_graphics_root_descriptor_table(4, kSrvDepth);
        set_pipeline_state(pso_deliver.get());
        cmd->DrawInstanced(3, 1, 0, 0);
        std::swap(db.Transition.StateBefore, db.Transition.StateAfter);
        cmd->ResourceBarrier(1, &db);
        if (opt.msaa == 1) {
            D3D12_RESOURCE_BARRIER b[2] = {transition(colour.get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET),
                                           transition(motion.get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET)};
            cmd->ResourceBarrier(2, b);
        }
        if (out.particle_mask) {
            // particle coverage (reactive mask): the particle triangles again, into the target of the caller
            const D3D12_CPU_DESCRIPTOR_HANDLE mt{out.particle_mask};
            cmd->OMSetRenderTargets(1, &mt, FALSE, &od);
            cmd->RSSetViewports(1, &vp);
            set_scissor(true, v);
            // split screen: later panes keep the coverage of the panes before them
            if (pane_slot > 1) cmd->ClearRenderTargetView(mt, zero, 1, &scissor_cur); else cmd->ClearRenderTargetView(mt, zero, 0, nullptr);
            bound_vb = -1;
            bind_vb(1);
            override_pso = pso_mask.get();
            for (MaskDraw& m : mask_draws) {
                DrawCB c2 = m.cb;
                if (!submit(m.ds, c2, &m.t0, nullptr, false, false)) break;
                cmd->DrawInstanced(m.n, 1, m.first, 0);
            }
            override_pso = nullptr;
            fx_particle_mask(mt);
            pfx_mask(mt);
            spfx_mask(mt);
        }
        cmd->EndQuery(query_heap.get(), D3D12_QUERY_TYPE_TIMESTAMP, 1);
        cmd->ResolveQueryData(query_heap.get(), D3D12_QUERY_TYPE_TIMESTAMP, 0, pass_query_count(), fx->query_buf.get(), 0);
        pass_list_end();
        fx_resolve_stamps();
        pfx_resolve();
        spfx_resolve();
        sky_end_frame();
        prof_end0 = std::chrono::steady_clock::now();
        pass_cpu("deliver");
        check(cmd->Close(), "Close");
        // One submission and one fence cover both allocators in this context.
        ID3D12CommandList* lists[] = {upload_list.get(), cmd.get()};
        if (uploading) check(upload_list->Close(), "close texture list");
        queue->ExecuteCommandLists(uploading ? 2 : 1, lists + (uploading ? 0 : 1));
        uploading = false;
        ++fence_value;
        check(queue->Signal(fence.get(), fence_value), "Signal");
        fx->fence = fence_value;
        fx->submitted = true;
        pass_cpu("submit");
        stats.pipeline_states = static_cast<uint32_t>(psos.size());
        stats.late_pso = gdl::pso::counters().late.load(std::memory_order_relaxed);
        stats.srv_used = next_srv - kSrvFirstTexture; stats.srv_capacity = kSrvTextureEnd - kSrvFirstTexture;
        if (audit_on()) {
            audit("T objects %u draws %u triangles %u particles %u polys %u blits %u textures %u missing %u srv %u/%u draws_dropped %u dyn_dropped %u fx_groups %u fx_spawned %u fx_decals %u\n",
                  stats.objects, stats.draws, stats.triangles, stats.particles, stats.polys, stats.blits, stats.textures, stats.textures_missing, stats.srv_used, stats.srv_capacity,
                  stats.draws_dropped, stats.dyn_dropped, stats.fx_groups, stats.fx_spawned, stats.fx_decals);
            // GDL_SCENE_AUDIT_APPEND=1: every frame is appended behind an "F" line (a scan over a stream); else the file holds the last frame
            const bool append = std::getenv("GDL_SCENE_AUDIT_APPEND") != nullptr;
            if (FILE* af = std::fopen(audit_path.c_str(), append ? "ab" : "wb")) {
                if (append) std::fprintf(af, "F %llu %.4f\n", static_cast<unsigned long long>(fence_value), f.state.game_time);
                std::fwrite(audit_buf.data(), 1, audit_buf.size(), af); std::fclose(af);
            }
            audit_buf.clear();
        }
        rt_prev_frame = rt_frame;
        if (rt_frame && rt_ext && rt_traced) {
            // guide buffers for DLSS Ray Reconstruction (runtime/upscale), valid until the next render()
            gdl::rt::RrGuides g;
            g.owner = guide_owner;
            g.normals = rt->rr_normals(); g.normals_state = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
            g.diffuse_albedo = albedo.get(); g.diffuse_state = D3D12_RESOURCE_STATE_RENDER_TARGET;
            g.specular_albedo = rt->rr_specular(); g.specular_state = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
            float rows[3][4];
            rows_from(f.view.view_matrix, rows);
            for (int r = 0; r < 3; ++r) for (int c = 0; c < 4; ++c) g.world_to_view[r * 4 + c] = rows[r][c];
            g.world_to_view[15] = 1.0f;
            g.width = opt.width; g.height = opt.height;
            gdl::rt::publish(g);
        } else {
            gdl::rt::clear(guide_owner);
        }
        if (rt_frame) { rt_prev_jit[0] = jx; rt_prev_jit[1] = jy; }
        stats.rt_level = rt_frame ? std::max({rt_level, rt_gi_level, rt_pt_level}) : 0;
        stats.pt_level = rt_frame ? rt_pt_level : 0;
        if (rt) {
            const gdl::rt::Timings& tm = rt->timings();
            stats.rt_pt_ms = tm.pt_ms; stats.pt_budget = tm.pt_budget;
            stats.rt_as_ms = tm.as_ms; stats.rt_trace_ms = tm.trace_ms; stats.rt_denoise_ms = tm.denoise_ms; stats.rt_composite_ms = tm.composite_ms;
            stats.rt_instances = rt->instances(); stats.rt_blas = rt->blas_count(); stats.rt_offscreen = rt_ghosts_added;
            stats.rt_world_instances = rt_frame ? world_emitted : 0; stats.rt_world_built = rt_frame ? world_built : 0;
            stats.rt_world_hyst = rt_frame ? world_hyst_kept : 0; stats.rt_world_capdrop = rt_frame ? world_dropped_cap : 0; stats.rt_world_deferred = rt_frame ? world_deferred : 0;
            stats.rt_world_resident = static_cast<uint32_t>(world_res.size()); stats.rt_world_bytes = world_bytes; stats.rt_blas_bytes = rt->blas_bytes();
            stats.static_vertex_bytes = vb_static_used; stats.static_index_bytes = ib_static_used;
            stats.rt_churn = rt_frame ? rt_churn : 0;
        }
        if (pass_on && gdl::perf::on()) {
            if (rt_frame && rt && rt_traced) {     // the parts of "rt_lighting" (newest finished frame)
                const gdl::perf::Item parts[] = {{"rt_lighting/bvh", stats.rt_as_ms}, {"rt_lighting/cache", stats.rt_pt_ms}, {"rt_lighting/trace", stats.rt_trace_ms},
                                                 {"rt_lighting/denoise", stats.rt_denoise_ms}, {"rt_lighting/composite", stats.rt_composite_ms}};
                gdl::perf::hub().gpu(parts, std::size(parts));
            }
            gdl::perf::Counters& pc = gdl::perf::g_counters;
            const auto put = [](std::atomic<uint32_t>& a, uint32_t value) { a.store(value, std::memory_order_relaxed); };
            put(pc.objects, stats.objects); put(pc.draws, stats.draws); put(pc.triangles, stats.triangles); put(pc.particles, stats.particles + stats.fx_spawned);
            put(pc.lights, stats.pt_lights); put(pc.textures, stats.textures); put(pc.rt_instances, rt_frame ? stats.rt_instances : 0);
            put(pc.width, opt.width); put(pc.height, opt.height);
        }
        stats.rt_volume_ms = vol_timings.volume_ms; stats.rt_contact_ms = vol_timings.contact_ms; stats.rt_volume_apply_ms = vol_timings.apply_ms;
        if (opt.sync) { wait_value(fence_value); read_gpu_time(*fx); fx_read_stamps(); pfx_read(); spfx_read(); }
        if (opt.sync) exposure_read();   // [exposure] development log of the meter (scene_exposure.inl)
        stats.cpu_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - cpu0).count();
        if (prof_on && stats.cpu_ms > prof_ms)   // GDL_SCENE_LOAD_PROFILE=1: where a long frame went (loads)
            std::fprintf(stderr, "SCENE RENDER slow: %.1f ms; install %zu textures %.1f ms; %u new meshes %.1f ms (decode %.1f); %u RT meshes %.1f ms; built %u textures %.1f ms; submit+rest %.1f ms; wait %.1f ms; stages over 5 ms:%s\n",
                         stats.cpu_ms, prof_installed, prof_install_ms, prof_meshes, prof_mesh_ms, stats.mesh_decode_ms, prof_rt_meshes, prof_rt_ms, stats.built_textures, stats.tex_load_ms,
                         std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - prof_end0).count(), prof_wait_ms, prof_marks.c_str());
        stats.material_textures = map_textures->load();
        stats.material_vram_bytes = map_resident->load();
    }

    static uint8_t cb_class_mask(const std::vector<gdl::rt::GeoRecord>& recs) {
        // 1 = light-mapped world (its static shadows are baked: it only takes shadows from mask 2), 2 = other objects
        for (const auto& r : recs) if (r.c0[3] != 1.0f) return 2;
        return 1;
    }

#include "scene_emitters.inl"
#include "scene_gpu_fx.inl"
#include "scene_pickup_fx.inl"
#include "special_fx/spfx_core.inl"
#include "scene_volume.inl"
#include "scene_sky.inl"
#include "scene_character.inl"
#include "scene_hero.inl"
#include "scene_hero_stage.inl"
#include "scene_hero_lighting.inl"
#include "scene_bestiary.inl"
#include "scene_delit.inl"
#include "scene_slime_spawner.inl"
#include "scene_slime.inl"
#include "scene_perf.inl"
#include "scene_fluids.inl"
#include "scene_world_sound.inl"
#include "scene_exposure.inl"

#include "scene_rt_smoke.inl"

    void compact_static_geometry() {
        const uint64_t vb_before = vb_static_used, ib_before = ib_static_used;
        wait();
        mesh_cache.clear(); shared_indices.clear();
        vb_static_used = 0;
        ib_static_used = 0;
        stats.meshes = 0;
        static_compact_needed_ = false;
        if (rt) { rt->forget_all(); rt->collect(); rt_ghosts.clear(); world_res.clear(); world_bytes = 0; }
        std::fprintf(stderr, "scene renderer: compacted static geometry buffers (vb %.1f/%llu MiB, ib %.1f/%llu MiB)\n",
                     vb_before / 1048576.0, static_cast<unsigned long long>(kStaticVb >> 20),
                     ib_before / 1048576.0, static_cast<unsigned long long>(kStaticIb >> 20));
    }

    void flush_caches() {
        if (prep_split_log && prep_count)
            std::fprintf(stderr, "SCENE PREP SPLIT: %llu textures prepared so far, thread-ms: mips %.1f, storage (heap + placed resource) %.1f, footprints+copy %.1f\n",
                         (unsigned long long)prep_count.load(), prep_ns_mips * 1e-6, prep_ns_storage * 1e-6, prep_ns_copy * 1e-6);
        const auto flush_t0 = std::chrono::steady_clock::now();
        wait();
        spfx_flush();
        fxr.invalidate_history();
        sky_reset_level();
        // A reload can reuse the same creature nodes and simulation time.
        // Start the new slimes without the old springs, glow or floor trails.
        for (SlimeSlot& slot : slime_slots) slot = SlimeSlot{};
        slime_splats = {};
        slime_splat_next = slime_frame_no = 0;
        slime_prev_time = -1.0;
        slime_clock = slime_clock_off = 0.0;
        adopt_textures.clear();
        pending_adopt_tex.clear();
        pending_adopt_lm.clear();
        model_traits_flat.clear();
        model_traits_overflow.clear();
        fog_logged_models.clear();
        broken_wood_barrels.clear();
        broken_wood_barrels_time = -1.0f;
        broken_wood_barrels_serial = ~0ull;
        for (ShelterMap& m : shelter_maps) m.serial = ~0ull;
        animated_tids.clear();
        arrow_solid_frames.clear();
        // texture ids are model slot << 16 | index and the slots are reused by the next level: what was learnt from the names
        // (water, goo, lava) must go with the textures, or the next level's sea keeps the previous level's "not water" verdict
        audit_names.clear(); audit_name_retry.clear(); fluid_forget_textures(); ws_forget(); ooze_models.clear();
        hero_forget();
        bestiary_textures.clear();
        hero_views = {};
        const uint64_t cur_hud_rev = gdl::textures::hud_revision.load(std::memory_order_relaxed);
        if (cur_hud_rev != hud_kept_rev) {
            hud_kept.clear();
            hud_art_kept.clear();
            hud_alias_kept.clear();
            hud_kept_rev = cur_hud_rev;
        }
        tex_cache.clear(); world_tex_ptrs.clear(); hud_tex_cache.clear(); hud_hd_tex_cache.clear(); hud_alias_cache.clear(); lm_cache.clear(); mesh_cache.clear(); mask_card_cache.clear(); glow_obj_cache.clear(); soft_obj_cache.clear(); limb_meshes.clear(); retire(textures); material_leases.clear(); character_maps.clear();
        hd_movie_res = {}; hd_movie_tex = Tex(); hd_movie_name.clear(); hd_movie_frame = -1;   // its descriptor is reused
        if (rtvol) rtvol->reset_history();
        exposure_reset = true;   // [exposure] a level load: the next frame adopts its metered exposure at once
        for (auto& h : exposure_hist) h.reset = true;   // every split-screen pane too
        living_fog_forget();            // living fog: source classes learnt from this level's texture names (scene_volume.inl)
        teleport_fx.clear();
        trap_fx.clear();
        magic_fx.clear();
        turbo_fx.clear();
        death_fx.clear();
        ssp.tracks.clear(); ssp.last_time = -1.0e9f;
        ripple_last_time = -1.0f; ripple_last_level = ~0u;
        if (rt) { rt->forget_all(); rt->collect(); rt->reset_history(); rt_ghosts.clear(); world_res.clear(); world_bytes = 0; ++tex_gen; }
        for (FrameCtx& c : ctx) retire(c.pending_uploads);
        geo.clear();
        round_forget();
        gore_fx_bounds_.clear();   // keyed by Mesh*: the meshes were just freed, an address can be reused by another mesh
        light_sources.flush();   // [lights]
        prop_light.flush(); solid_obj_cache.clear();
        next_srv = kSrvFirstTexture; vb_static_used = 0; ib_static_used = 0; static_compact_needed_ = false; shared_indices.clear();
        stats.textures = stats.lightmaps = stats.textures_missing = stats.meshes = 0;
        if (prep_split_log)
            std::fprintf(stderr, "SCENE FLUSH: flush_caches took %.2f ms\n", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - flush_t0).count());
    }
};

SceneRenderer::SceneRenderer(const RenderOptions& options, TextureSource* textures, const DeviceBinding& binding)
    : impl_(std::make_unique<Impl>(this, options, textures, binding)) {}
SceneRenderer::~SceneRenderer() = default;
void SceneRenderer::render(const GuestRam& ram, const SceneFrame& cur, const SceneFrame* prev, const std::vector<int>* prev_index,
                           const OutputTargets& out, FrameInfo* info) {
    impl_->render(ram, cur, prev, prev_index, out, info);
}
void SceneRenderer::flush_caches() { impl_->flush_caches(); }
std::shared_ptr<PreparedTexture> SceneRenderer::prepare_texture(const uint8_t* rgba, uint32_t width, uint32_t height, uint32_t texture_mode,
                                                               bool world_texture, const std::string& character_model) const {
    return impl_->prepare(rgba, width, height, texture_mode, world_texture, false, nullptr, character_model);
}
// Video memory a prepared texture holds while it is alive: its own allocation, its de-lit copy and its authored material maps.
uint64_t prepared_texture_bytes(const PreparedTexture& t) {
    return t.gpu_bytes + (t.delit ? t.delit->gpu_bytes : 0) + (t.material ? t.material->bytes : 0);
}
void SceneRenderer::adopt_texture(uint32_t tid, std::shared_ptr<PreparedTexture> texture, uint32_t texture_mode, int16_t uv_slot, uint8_t aspect) {
    impl_->character_async = !impl_->char_sync_env;   // the game: class maps off the frame
    if (impl_->character_async) impl_->prop_warm();
    impl_->adopt_textures.push_back(Impl::AdoptTex{false, tid, {0, 0}, std::move(texture), uv_slot, aspect, texture_mode});
}
void SceneRenderer::adopt_lightmap(uint32_t model, uint32_t offset_word_address, std::shared_ptr<PreparedTexture> texture) {
    const uint32_t mode = texture ? texture->texture_mode : 0;
    impl_->adopt_textures.push_back(Impl::AdoptTex{true, 0, {model, offset_word_address}, std::move(texture), -1, 0, mode});
}
void SceneRenderer::adopt_mesh(uint32_t lodrec, std::unique_ptr<gdl::scene::Mesh> mesh) { impl_->adopt_mesh(lodrec, std::move(mesh)); }
void SceneRenderer::forget_model(uint32_t model) {
    Impl& r = *impl_;
    if (model < r.model_traits_flat.size()) r.model_traits_flat[model] = {};
    r.model_traits_overflow.erase(model);
    r.fog_logged_models.erase(model);
    r.ooze_models.erase(model); r.audit_name_retry.erase(model);
    r.round_models.erase(model); r.ws_logged_models.erase(model); r.light_sources.forget_model(model);
    const auto of_model = [model](uint32_t tid) { return (tid >> 16) == model; };
    // The worker replaces world textures, but both HUD paths load lazily
    // by model slot. A new occupant can reuse the previous hero's texture
    // index for a different portrait or plate. GPU resources remain fenced.
    for (auto* cache : {&r.hud_tex_cache, &r.hud_hd_tex_cache})
        for (auto it = cache->begin(); it != cache->end();) it = of_model(it->first) ? cache->erase(it) : std::next(it);
    for (auto it = r.audit_names.begin(); it != r.audit_names.end();) it = of_model(it->first) ? r.audit_names.erase(it) : std::next(it);
    for (auto* kinds : {&r.fluid_sticky, &r.ws_tex, &r.fog_swamp_probe})   // what the names and texels of the slot's old textures said
        for (auto it = kinds->begin(); it != kinds->end();) it = of_model(it->first) ? kinds->erase(it) : std::next(it);
    for (auto* checked : {&r.lava_checked, &r.water_checked})
        for (auto it = checked->begin(); it != checked->end();) it = of_model(it->first) ? checked->erase(it) : std::next(it);
    for (auto it = r.arrow_solid_frames.begin(); it != r.arrow_solid_frames.end();) it = of_model(it->first) ? r.arrow_solid_frames.erase(it) : std::next(it);
    for (auto it = r.animated_tids.begin(); it != r.animated_tids.end();) it = of_model(*it) ? r.animated_tids.erase(it) : std::next(it);
    for (auto it = r.pending_adopt_tex.begin(); it != r.pending_adopt_tex.end();) it = of_model(it->first) ? r.pending_adopt_tex.erase(it) : std::next(it);
    for (auto it = r.pending_adopt_lm.begin(); it != r.pending_adopt_lm.end();) it = it->first.first == model ? r.pending_adopt_lm.erase(it) : std::next(it);
}
void SceneRenderer::set_retire_sink(std::function<void(std::shared_ptr<void>)> sink) { impl_->retire_sink = std::move(sink); }
uint32_t SceneRenderer::refresh_texture_state(const GuestRam& ram) { return impl_->refresh_texture_state(ram); }
void SceneRenderer::wait_for_gpu() { impl_->wait(); impl_->read_gpu_time(); }
void SceneRenderer::set_look_ahead(const LookAhead& ahead) { impl_->look_ahead = ahead; }
void SceneRenderer::set_hero_stage(std::vector<HeroChoice> wanted, unsigned keep) { impl_->hero_stage_wish.wanted = std::move(wanted); impl_->hero_stage_wish.keep = keep; }
bool SceneRenderer::hero_waiting(unsigned slot, unsigned cls, unsigned colour) const { return impl_->hero_waiting(slot, cls, colour); }
void SceneRenderer::set_title_finish(float weight) { impl_->title_finish = std::clamp(weight, 0.0f, 1.0f); }   // [title camera]
void SceneRenderer::set_dac_tables(const uint8_t* tables) {
    Impl& m = *impl_;
    m.dac_set = tables != nullptr;
    if (!tables) return;
    // The Voodoo scans out the dithered 5-6-5 pixel through red[32] / green[64] / blue[32]. Averaged over the
    // dither, an 8-bit value v comes out as the straight line between the table entries of the two 5 (6) bit
    // levels around it, which sit at the expanded values (i << 3) | (i >> 2) ((i << 2) | (i >> 4)). That
    // function, sampled at the 33 knots of the delivery shader (v = 8k), is what an undithered picture needs.
    const int count[3] = {32, 64, 32}, offset[3] = {0, 32, 96};
    for (int ch = 0; ch < 3; ++ch) {
        float vx[64], vy[64];
        const int n = count[ch];
        for (int i = 0; i < n; ++i) {
            vx[i] = static_cast<float>(n == 32 ? ((i << 3) | (i >> 2)) : ((i << 2) | (i >> 4)));
            vy[i] = static_cast<float>(tables[offset[ch] + i]);
        }
        for (int k = 0; k <= 32; ++k) {
            const float v = static_cast<float>(k * 8);
            int j = 1;
            while (j < n - 1 && vx[j] < v) ++j;            // segment j-1 .. j (the last one extrapolates past 255)
            const float t = (v - vx[j - 1]) / (vx[j] - vx[j - 1]);
            m.dac_knots[ch * 33 + k] = std::clamp(vy[j - 1] + (vy[j] - vy[j - 1]) * t, 0.0f, 255.0f);
        }
    }
}
const RenderStats& SceneRenderer::stats() const { return impl_->stats; }
unsigned SceneRenderer::sample_count() const { return impl_->opt.msaa; }
bool SceneRenderer::rt_available() const { return impl_->rt != nullptr; }
const std::string& SceneRenderer::rt_status() const { return impl_->rt_why; }
uint32_t SceneRenderer::texture_variant() const { return (impl_->maps_on ? impl_->map_level : 0u) | (impl_->delit_level << 4); }
int SceneRenderer::rt_level() const { return impl_->rt ? impl_->rt_level : 0; }
void SceneRenderer::rt_world_gap() { impl_->rt_ghosts.clear(); }
int SceneRenderer::rt_world_mode() const { return impl_->rt ? impl_->world_mode : 0; }
float SceneRenderer::rt_world_radius() const { return impl_->world_radius; }
int SceneRenderer::special_fx_level() const { return impl_->spfx.on ? impl_->spfx.level : 0; }
int SceneRenderer::rt_gi_level() const { return impl_->rt ? std::max(impl_->rt_gi_level, impl_->rt_pt_level) : 0; }
int SceneRenderer::pt_level() const { return impl_->rt ? impl_->rt_pt_level : 0; }
int SceneRenderer::lighting_mood() const { return impl_->relight_.mood; }
void SceneRenderer::set_pt_level(int level) {
    if (!impl_->rt || !impl_->rt_pt_requested) return;       // the cache and light grid exist only when it was asked for at construction
    const int l = std::clamp(level, 0, static_cast<int>(gdl::rt::kPtUltra));
    if (l != impl_->rt_pt_level) impl_->rt->reset_history();
    impl_->rt_pt_level = l;
}
void SceneRenderer::set_rt_level(int level) {
    if (!impl_->rt) return;
    const int l = std::clamp(level, 0, 4);
    if (l != impl_->rt_level) impl_->rt->reset_history();
    impl_->rt_level = l;
}
void SceneRenderer::set_rt_debug(int view) { impl_->opt.rt_debug = view; }
void SceneRenderer::rt_guides(ID3D12Resource** gbuffer, ID3D12Resource** albedo) const {
    if (gbuffer) *gbuffer = impl_->rt ? impl_->gbuf.get() : nullptr;   // see also gdl::rt::RrGuides (decoded guides)
    if (albedo) *albedo = impl_->rt ? impl_->albedo.get() : nullptr;
}
float SceneRenderer::game_width() const { return impl_->game_w; }
void SceneRenderer::set_pane_window(const float* window, int pane, int player) {
    impl_->pane_on = window != nullptr;
    impl_->pane_slot = pane >= 0 && pane < 4 ? unsigned(pane + 1) : 0u;
    // the exposure follows the player, not the pane (another arrangement moves the players between panes)
    impl_->exposure_key = window ? (player >= 0 && player < 4 ? unsigned(player + 1) : impl_->pane_slot) : 0u;
    if (window) for (int k = 0; k < 4; ++k) impl_->pane_win[k] = std::clamp(window[k], 0.0f, 1.0f);
}
ID3D12Device* SceneRenderer::device() const { return impl_->device.get(); }
ID3D12CommandQueue* SceneRenderer::queue() const { return impl_->queue.get(); }

uint32_t g_wide_distance_rejects = 0;

int rt_world_parse(const char* text) {
    if (!text || !*text) return -1;
    std::string s(text);
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (s == "off" || s == "0" || s == "none" || s == "false") return 0;
    if (s == "nearby" || s == "1" || s == "near" || s == "on" || s == "true") return 1;
    if (s == "full" || s == "2" || s == "all" || s == "whole") return 2;
    return -1;
}

float rt_world_default_radius() {
    if (const char* value = std::getenv("GDL_SCENE_RT_WORLD_RADIUS")) {
        const float r = std::strtof(value, nullptr);
        if (r >= 20.0f && r <= 5000.0f) return r;
    }
    return 140.0f;
}

uint32_t collect_rt_world(const GuestRam* ram, SceneFrame& f, float radius, uint32_t max_objects, bool strip_culled, float aspect) {
    struct Strip {
        SceneFrame& f; bool on;
        ~Strip() {
            if (!on) return;
            size_t w = 0;
            for (size_t i = 0; i < f.objects.size(); ++i)
                if (f.objects[i].vis & 0x10) { if (w != i) f.objects[w] = f.objects[i]; ++w; }
            if (w != f.objects.size()) { f.objects.resize(w); rebuild_draw_order(f); }
        }
    } strip{f, strip_culled};
    if (radius <= 0.0f || max_objects == 0) return 0;      // f.rt_world is replaced only when objects are found
    const ViewState& v = f.view;
    float key_ld[3];
    rtw::key_light_view(f.state.light_vec, v.view_matrix, &v.cam_matrix[3], key_ld);
    const rtw::Region region = rtw::make_region(v, aspect, radius, 1.0f, key_ld);      // sphere + the displayed view volume (side strips), rt_world_policy.h
    struct Candidate { float d2; uint32_t index; };
    static thread_local std::vector<Candidate> found;      // reused: no allocation per call
    found.clear();
    for (size_t i = 0; i < f.objects.size(); ++i) {
        const SceneObject& o = f.objects[i];
        if (o.vis & 0x10) continue;                                   // drawn by the game: the renderer has it
        if (!o.lodrec || o.billboard || o.billboard_applied) continue;
        if (o.transparency != 0 || (o.flags & 0x40800000u) || o.in_alpha_subtree) continue;   // opaque objects only (rt_order rule)
        const float dx = o.world[9] - v.cam_matrix[9], dy = o.world[10] - v.cam_matrix[10], dz = o.world[11] - v.cam_matrix[11];
        const float d2 = dx * dx + dy * dy + dz * dz;
        if (!rtw::relevant(region, &o.model_view[9], o.radius)) continue;
        found.push_back({d2, static_cast<uint32_t>(i)});
    }
    if (found.empty()) return 0;
    if (found.size() > max_objects) {
        std::nth_element(found.begin(), found.begin() + max_objects, found.end(), [](const Candidate& a, const Candidate& b) { return a.d2 < b.d2; });
        found.resize(max_objects);
    }
    // nearest first: rt_world_prepass builds records and applies the instance cap in list order, so the closest casters come
    // in first after a level start, cut or teleport (a sort of at most max_objects floats on the preparation thread)
    std::sort(found.begin(), found.end(), [](const Candidate& a, const Candidate& b) { return a.d2 < b.d2; });
    auto list = std::make_shared<std::vector<SceneObject>>();
    list->reserve(found.size());
    for (const Candidate& c : found) {
        SceneObject o = f.objects[c.index];
        if (ram) {
            // LOD rule of MBDrawObjectNode 0x800A18DC (the view-space distance of the object origin)
            const uint32_t od = o.objdef;
            if (!ram->ok(od, 0x8C)) continue;
            const float x = o.model_view[9], y = o.model_view[10], z = o.model_view[11];
            const float d2 = x * x + y * y + z * z;
            const float maxd = ram->f32(od);
            if (maxd > 0.0f && d2 >= maxd * maxd) continue;          // beyond its draw distance (MBObjectCull): the game never shows it
            const int32_t nl = ram->i32(od + 8);
            if (nl <= 0 || nl > 4) continue;
            int lod = 0;
            while (lod < nl - 1 && d2 > ram->f32(od + 0xC + lod * 0x20)) ++lod;
            o.lod = static_cast<uint8_t>(lod);
            o.lodrec = od + 0xC + lod * 0x20u;
            o.lod_flags = ram->u32(o.lodrec + 4);
            o.path = (o.lod_flags & 8) ? kPathMesh : kPathC;
            o.mesh_type = (o.lod_flags & 8) ? static_cast<int8_t>(ram->i32(o.lodrec + 0x1C)) : -1;
        }
        o.vis = static_cast<uint8_t>(o.vis | 0x10 | o.lod);
        o.deferred = alpha_deferred(o.flags, o.lod_flags, o.transparency, o.in_alpha_subtree != 0);
        if (o.deferred) continue;
        list->push_back(o);
    }
    const uint32_t n = static_cast<uint32_t>(list->size());
    if (n) f.rt_world = std::move(list);
    return n;
}

uint32_t select_wide(const GuestRam& s, SceneFrame& f, float aspect, uint32_t* removed_out, float margin, bool full_height) {
    g_wide_distance_rejects = 0;
    const ViewState& v = f.view;
    const float game_w = 512.0f * aspect / (4.0f / 3.0f);
    // The renderer offsets the arcade projection by half the added width.
    // Bound each side independently so an off-centre view cannot expose space
    // that the symmetric arcade frustum already discarded.
    const float extra = (game_w - 512.0f) * 0.5f;
    const float horizontal = v.xscale > 0 ? game_w * 0.5f / v.xscale : v.tan_h;
    struct Plane {
        float tangent, cosine;
        bool contains(float axis, float z, float radius) const {
            return (axis + z * tangent) * cosine > -radius;
        }
    };
    const auto plane = [margin](float tangent) {
        tangent *= margin;
        return Plane{tangent, 1.0f / std::sqrt(1.0f + tangent * tangent)};
    };
    const auto bound = [](float original, float pixels, float scale) {
        return scale > 0.0f ? std::max(original, pixels / scale) : original;
    };
    // Split screen (split_view.h, split_layout.h): every player's camera, the frustum widened to what the panes show
    // (stacked halves: twice the normal width; side by side: 1.41 times the normal height).
    gdl::scene::Mat34 views[8];
    int n_views = 1, overhead = 1;
    float split_x = 1.0f, split_y = 1.0f;
    if (split::active(f)) {
        int pl[4];
        const int n = split::players(f, pl);
        n_views = 0;
        for (int k = 0; k < n; ++k) views[n_views++] = gdl::scene::mat_rigid_inverse(split::relative(f, pl[k]));
        overhead = n_views;
        // Retain the union while a controller switches modes. Each eye
        // can face completely away from every overhead camera.
        const unsigned selected = fp::requested.load() | fp::active.load();
        if (selected && f.heroes_valid && camera_in_gameplay(f)) {
            for (int i = 0; i < n; ++i) {
                const int k = pl[i];
                if ((selected & (1u << k)) && f.heroes[k].present) {
                    const auto eye = FirstPersonCamera::capture_view(f, k, f.split_cam[k]);
                    views[n_views++] = mat_concat(eye, f.view.cam_matrix);
                }
            }
        }
        split::reach(n, split::side_by_side(n, aspect), split_x, split_y);
    }
    const Plane left = plane(split_x * bound(horizontal, v.xcenter + extra - std::max(0.0f, v.clip_xmin), v.xscale));
    const Plane right = plane(split_x * bound(horizontal, std::min(512.0f, v.clip_xmax) + extra - v.xcenter, v.xscale));
    // split panes draw the whole render, the arcade's HUD band too (scene_source.cpp split_pane_frame)
    const float bottom_y = (full_height && extra > 0.0f) || n_views > 1 ? 0.0f : std::max(0.0f, v.clip_ymin);
    const Plane bottom = plane(split_y * bound(v.tan_v, v.ycenter - bottom_y, v.yscale));
    const Plane top = plane(split_y * bound(v.tan_v, std::min(384.0f, v.clip_ymax) - v.ycenter, v.yscale));
    const float near_z = v.near_z;
    const float eye_tan = n_views > overhead ? std::tan(fp::fov.load()*.00872664626f) / (384.f*8.f/9.f) : 0.f;
    const Plane eye_x = plane(.5f * game_w * split_x * eye_tan);
    const Plane eye_y = plane(192.f * split_y * eye_tan);
    uint32_t kept = 0, removed = 0;
    size_t w = 0;
    for (size_t i = 0; i < f.objects.size(); ++i) {
        SceneObject& o = f.objects[i];       // edited in place (a removed object is overwritten by the compaction below)
        if ((o.vis & 0x10) && n_views > 1 && o.lodrec && !o.billboard && !o.billboard_applied && s.ok(o.objdef, 0x8C)) {
            // split screen: drawn for the drawn view, maybe nearer another player: only a finer LOD (scene_draw_distance.h)
            float d2 = 1e30f;
            for (int view = 0; view < n_views; ++view) {
                const float c[3] = {o.model_view[9], o.model_view[10], o.model_view[11]}; float q[3];
                gdl::scene::mat_xform(views[view], c, q);
                d2 = std::min(d2, q[0] * q[0] + q[1] * q[1] + q[2] * q[2]);
            }
            const uint32_t od = o.objdef;
            const int32_t nl = s.i32(od + 8);
            if (nl > 0 && nl <= 4) {
                int lod = 0;
                while (lod < nl - 1 && d2 > s.f32(od + 0xC + lod * 0x20)) ++lod;
                if (lod < o.lod) {
                    o.lod = static_cast<uint8_t>(lod);
                    o.vis = static_cast<uint8_t>((o.vis & ~7u) | 0x10 | lod);
                    o.lodrec = od + 0xC + lod * 0x20u;
                    o.lod_flags = s.u32(o.lodrec + 4);
                    o.path = (o.lod_flags & 8) ? kPathMesh : kPathC;
                    o.mesh_type = (o.lod_flags & 8) ? static_cast<int8_t>(s.i32(o.lodrec + 0x1C)) : -1;
                    o.deferred = alpha_deferred(o.flags, o.lod_flags, o.transparency, o.in_alpha_subtree != 0);
                }
            }
        }
        if (!(o.vis & 0x10)) {
            bool keep = false;
            const uint32_t od = o.objdef;
            if (s.ok(od, 0x8C)) {
                const float maxd = s.f32(od), r = s.f32(od + 4);
                float d2 = 0.0f;
                for (int view = 0; view < n_views && !keep; ++view) {
                    float x = o.model_view[9], y = o.model_view[10], z = o.model_view[11];
                    if (n_views > 1 || split_x > 1.0f || split_y > 1.0f) {
                        const float c[3] = {x, y, z}; float q[3];
                        gdl::scene::mat_xform(views[view], c, q);
                        x = q[0]; y = q[1]; z = q[2];
                    }
                    d2 = x * x + y * y + z * z;
                    // Keep hands and nearby surfaces through rapid turns.
                    if (view >= overhead && d2 < (32.f+r)*(32.f+r)) { keep = true; break; }
                    // MBObjectCull 0x800A4794: beyond the draw distance of the object record (+0) it is culled
                    if (!(maxd <= 0.0f || d2 < maxd * maxd)) { if (view == 0) ++g_wide_distance_rejects; continue; }
                    if (view >= overhead) {
                        keep = z+r > .035f && eye_x.contains(-std::fabs(x),z,r) && eye_y.contains(-std::fabs(y),z,r);
                        continue;
                    }
                    // MBFrustumCullSphere 0x800A47F0
                    keep = z + r > near_z && left.contains(x, z, r) && right.contains(-x, z, r) &&
                           bottom.contains(y, z, r) && top.contains(-y, z, r);
                }
                if (keep && n_views > 1) {   // split screen: the LOD of the nearest player's view, not the first that keeps it
                    for (int view = 0; view < n_views; ++view) {
                        const float c[3] = {o.model_view[9], o.model_view[10], o.model_view[11]}; float q[3];
                        gdl::scene::mat_xform(views[view], c, q);
                        d2 = std::min(d2, q[0] * q[0] + q[1] * q[1] + q[2] * q[2]);
                    }
                }
                if (keep) {
                    // LOD rule of MBDrawObjectNode 0x800A18DC: first LOD whose squared-distance threshold is not exceeded
                    const int32_t nl = s.i32(od + 8);
                    if (nl > 0 && nl <= 4) {
                        int lod = 0;
                        while (lod < nl - 1 && d2 > s.f32(od + 0xC + lod * 0x20)) ++lod;
                        o.lod = static_cast<uint8_t>(lod);
                        o.vis = static_cast<uint8_t>(o.vis | 0x10 | lod);
                        o.lodrec = od + 0xC + lod * 0x20u;
                        o.lod_flags = s.u32(o.lodrec + 4);
                        o.path = (o.lod_flags & 8) ? kPathMesh : kPathC;
                        o.mesh_type = (o.lod_flags & 8) ? static_cast<int8_t>(s.i32(o.lodrec + 0x1C)) : -1;
                        o.deferred = alpha_deferred(o.flags, o.lod_flags, o.transparency, o.in_alpha_subtree != 0);
                    } else keep = false;
                }
            }
            if (!keep) { ++removed; continue; }
            ++kept;
        }
        if (w != i) f.objects[w] = o;
        ++w;
    }
    f.objects.resize(w);
    rebuild_draw_order(f);
    if (removed_out) *removed_out = removed;
    return kept;
}

} // namespace gdl::scene_render
